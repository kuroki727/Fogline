#include "network/core_manager.hpp"
#include "core/config.hpp"

#include <QFutureWatcher>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTcpServer>
#include <QtConcurrent>
#include <csignal>
#include <sys/prctl.h>
#include <unistd.h>

namespace fogline {
CoreManager::CoreManager(QObject *parent) : QObject(parent)
{
    const auto parentPid = ::getpid();
    process_.setChildProcessModifier([parentPid] {
        if (::prctl(PR_SET_PDEATHSIG, SIGKILL) != 0 || ::getppid() != parentPid)
            ::_exit(125);
    });
    process_.setProcessChannelMode(QProcess::MergedChannels);
    deadline_.setSingleShot(true);
    retry_.setSingleShot(true);
    kill_.setSingleShot(true);
    connect(&deadline_, &QTimer::timeout, this, [this] {
        fail(stage_ == Stage::Run ? tr("Proxy readiness check timed out.") : tr("sing-box startup step timed out."));
    });
    connect(&retry_, &QTimer::timeout, this, &CoreManager::begin);
    connect(&kill_, &QTimer::timeout, &process_, &QProcess::kill);
    connect(&process_, &QProcess::readyRead, this, &CoreManager::readOutput);
    connect(&process_, &QProcess::finished, this, &CoreManager::finished);
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        if (state_ == State::Disconnecting) {
            terminate();
            setState(State::Disconnected);
        } else {
            fail(tr("Could not execute sing-box. Check the executable path and permissions."));
        }
    });
}

CoreManager::~CoreManager()
{
    if (process_.state() != QProcess::NotRunning)
        process_.kill();
}

void CoreManager::setState(State state)
{
    if (state_ != state) {
        state_ = state;
        emit changed();
    }
}

void CoreManager::start(Profile profile, Settings settings)
{
    if ((state_ != State::Disconnected && state_ != State::Error)
        || process_.state() != QProcess::NotRunning)
        return;
    profile_ = std::move(profile);
    settings_ = std::move(settings);
    attempts_ = 0;
    setState(State::Connecting);
    begin();
}

void CoreManager::begin()
{
    ++generation_;
    latency_ = -1;
    failure_ = false;
    started_ = false;
    const QUrl endpoint(settings_.probe, QUrl::StrictMode);
    if (!endpoint.isValid() || endpoint.scheme() != "https" || endpoint.host().isEmpty()
        || !endpoint.userInfo().isEmpty() || endpoint.hasQuery() || endpoint.hasFragment()) {
        fail(tr("Set an HTTPS readiness URL without credentials, query or fragment."));
        return;
    }
    program_ = settings_.binary.isEmpty() ? QStandardPaths::findExecutable("sing-box") : settings_.binary;
    if (!program_.startsWith('/')) {
        fail(tr("sing-box was not found. Set an absolute executable path in Settings."));
        return;
    }
    launch(Stage::Version, {"version"});
}

void CoreManager::prepare()
{
    const auto config = proxyConfig(profile_, QHostAddress(settings_.bind), settings_.port);
    if (!config) {
        fail(config.error());
        return;
    }
    stage_ = Stage::Preparing;
    deadline_.start(10000);
    auto *watcher = new QFutureWatcher<std::shared_ptr<QTemporaryFile>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, job = generation_] {
        auto file = watcher->result();
        watcher->deleteLater();
        if (job != generation_ || stage_ != Stage::Preparing || failure_)
            return;
        if (!file) {
            fail(tr("Could not create a private configuration. Check XDG_RUNTIME_DIR."));
            return;
        }
        file_ = std::move(file);
        launch(Stage::Check, {"check", "--disable-color", "-c", file_->fileName()});
    });
    watcher->setFuture(QtConcurrent::run([data = QJsonDocument(*config).toJson()] {
        const auto runtime = runtimeDirectory();
        if (runtime.isEmpty())
            return std::shared_ptr<QTemporaryFile>{};
        auto file = std::make_shared<QTemporaryFile>(runtime + "/config.XXXXXX");
        // QTemporaryFile creates its file with mode 0600.
        if (!file->open() || file->write(data) != data.size() || !file->flush())
            return std::shared_ptr<QTemporaryFile>{};
        file->close();
        return file;
    }));
}

void CoreManager::launch(Stage stage, const QStringList &arguments)
{
    stage_ = stage;
    output_.clear();
    deadline_.start(12000);
    process_.start(program_, arguments, QIODevice::ReadOnly);
}

void CoreManager::readOutput()
{
    output_.append(process_.readAll());
    if (output_.size() > 32768)
        output_ = output_.right(32768);
    if (stage_ != Stage::Run)
        return;
    while (true) {
        const auto end = output_.indexOf('\n');
        if (end < 0)
            break;
        const auto line = output_.first(end);
        static const QRegularExpression readyPattern(
            R"(^INFO(?:\[[0-9]+\])?\s+sing-box started \([0-9.]+s\)$)");
        const bool ready = readyPattern.match(QString::fromUtf8(line.trimmed())).hasMatch();
        const bool fatal = line.trimmed().startsWith("FATAL");
        const bool error = line.trimmed().startsWith("ERROR");
        const bool warning = line.trimmed().startsWith("WARN");
        output_.remove(0, end + 1);
        // Project only fixed messages. Raw core output may contain credentials,
        // endpoints or per-connection destinations.
        if (fatal || error || warning)
            emit log(warning ? "Warning" : "Error", tr("sing-box reported a diagnostic. Check profile, runtime and network settings."));
        if (ready && !started_ && !failure_ && (state_ == State::Connecting || state_ == State::Reconnecting)) {
            started_ = true;
            emit log("Info", tr("sing-box initialized the local listener. Checking HTTPS through the proxy."));
            probe();
        }
    }
}

void CoreManager::finished(int exitCode, QProcess::ExitStatus exitStatus)
{
    deadline_.stop();
    kill_.stop();
    const auto stage = stage_;
    stage_ = Stage::Idle;
    if (state_ == State::Disconnecting) {
        file_.reset();
        setState(State::Disconnected);
        return;
    }
    if (failure_) {
        file_.reset();
        return;
    }
    const bool success = exitStatus == QProcess::NormalExit && exitCode == 0;
    if (stage == Stage::Version && success) {
        readOutput();
        static const QRegularExpression pattern(R"((?:^|\n)sing-box version (\d+)\.(\d+)\.(\d+)(?:\s|$))");
        const auto version = pattern.match(QString::fromUtf8(output_));
        if (!version.hasMatch() || version.captured(1) != "1" || version.captured(2).toInt() < 12) {
            fail(tr("This release requires sing-box 1.x, version 1.12 or newer."));
            return;
        }
        emit log("Info", tr("Detected sing-box %1.%2.%3.").arg(version.captured(1), version.captured(2), version.captured(3)));
        prepare();
        return;
    }
    if (stage == Stage::Check && success) {
        emit log("Info", tr("sing-box accepted the generated configuration."));
        QTcpServer listener;
        if (!listener.listen(QHostAddress(settings_.bind), quint16(settings_.port))) {
            file_.reset();
            if (listener.serverError() == QAbstractSocket::AddressInUseError)
                fail(tr("The local proxy port is in use. Change the port in Settings."));
            else
                fail(tr("Could not open the local proxy listener (socket error %1).").arg(int(listener.serverError())));
            return;
        }
        listener.close();
        launch(Stage::Run, {"run", "--disable-color", "-c", file_->fileName()});
        return;
    }
    file_.reset();
    if (stage == Stage::Run && state_ == State::Connected && attempts_ < 2) {
        ++attempts_;
        latency_ = -1;
        setState(State::Reconnecting);
        emit log("Warning", tr("sing-box exited. Restart attempt %1 of 2.").arg(attempts_));
        retry_.start(1000 * attempts_);
        return;
    }
    if (stage == Stage::Check)
        fail(tr("sing-box rejected the configuration. Check protocol options and build features."));
    else
        fail(stage == Stage::Version ? tr("sing-box version command failed.")
                                    : tr("sing-box exited (code %1).").arg(exitCode));
}

void CoreManager::probe()
{
    // At initialization sing-box has consumed the configuration and owns the listener.
    if (file_) {
        auto file = std::move(file_);
        (void)QtConcurrent::run([file = std::move(file)] { file->remove(); });
    }
    network_.clearConnectionCache();
    network_.setProxy(QNetworkProxy(QNetworkProxy::Socks5Proxy, settings_.bind, quint16(settings_.port)));
    QNetworkRequest request{QUrl(settings_.probe)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(8000);
    probeClock_.start();
    auto *reply = network_.head(request);
    reply_ = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (reply_ != reply)
            return;
        reply_.clear();
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (stage_ != Stage::Run || process_.state() != QProcess::Running)
            return;
        if (reply->error() != QNetworkReply::NoError || status < 200 || status >= 300) {
            fail(tr("The HTTPS readiness check through the proxy failed (network code %1, HTTP %2).")
                     .arg(int(reply->error())).arg(status));
            return;
        }
        deadline_.stop();
        latency_ = int(probeClock_.elapsed());
        setState(State::Connected);
        emit log("Info", tr("HTTPS readiness check passed."));
    });
}

void CoreManager::terminate()
{
    ++generation_;
    deadline_.stop();
    retry_.stop();
    if (auto *reply = reply_.data()) {
        reply_.clear();
        reply->abort();
    }
    if (process_.state() != QProcess::NotRunning) {
        process_.terminate();
        kill_.start(1500);
    } else {
        file_.reset();
        stage_ = Stage::Idle;
    }
}

void CoreManager::fail(const QString &message)
{
    failure_ = true;
    latency_ = -1;
    emit log("Error", message);
    terminate();
    setState(State::Error);
}

void CoreManager::stop()
{
    if (state_ == State::Disconnected || state_ == State::Disconnecting)
        return;
    latency_ = -1;
    setState(State::Disconnecting);
    terminate();
    if (process_.state() == QProcess::NotRunning)
        setState(State::Disconnected);
}
}
