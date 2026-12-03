#include "network/core_manager.hpp"
#include <QFileInfo>

#include <QFutureWatcher>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QSet>
#include <utility>
#include <QTcpServer>
#include <QtConcurrent>
#include <unistd.h>

namespace fogline {
CoreManager::CoreManager(QObject *parent) : NetworkCore(parent)
{
    protectCoreProcess(process_);
    process_.setProcessChannelMode(QProcess::MergedChannels);
    deadline_.setSingleShot(true);
    retry_.setSingleShot(true);
    kill_.setSingleShot(true);
    health_.setInterval(30000);
    connect(&health_, &QTimer::timeout, this, &CoreManager::checkReadiness);
    connect(&deadline_, &QTimer::timeout, this, [this] {
        fail(stage_ == Stage::Run ? tr("Proxy readiness check timed out.") : tr("The network core startup step timed out."));
    });
    connect(&retry_, &QTimer::timeout, this, &CoreManager::begin);
    connect(&kill_, &QTimer::timeout, &process_, &QProcess::kill);
    connect(&process_, &QProcess::started, this, [this] {
        if (state_ == State::Disconnecting || failure_)
            process_.terminate();
    });
    connect(&process_, &QProcess::readyRead, this, &CoreManager::readOutput);
    connect(&process_, &QProcess::finished, this, &CoreManager::finished);
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        if (state_ == State::Disconnecting) {
            terminate();
            setState(State::Disconnected);
        } else {
            fail(tr("Could not execute %1. Check the executable path and permissions.").arg(coreName()));
        }
    });
}

CoreManager::~CoreManager()
{
    if (process_.state() != QProcess::NotRunning) {
        process_.disconnect(this);
        process_.kill();
        process_.waitForFinished(1500);
    }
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
    beginOperation(std::move(profile), std::move(settings), false);
}

void CoreManager::checkConfiguration(Profile profile, Settings settings)
{
    beginOperation(std::move(profile), std::move(settings), true);
}

void CoreManager::beginOperation(Profile profile, Settings settings, bool checkOnly)
{
    if ((state_ != State::Disconnected && state_ != State::Error)
        || process_.state() != QProcess::NotRunning)
        return;
    restartPending_ = false;
    checkOnly_ = checkOnly;
    driver_ = nullptr;
    error_.clear();
    version_.clear();
    started_ = false;
    profile_ = std::move(profile);
    settings_ = std::move(settings);
    attempts_ = 0;
    setState(State::Connecting);
    const auto kind = selectCore(profile_, settings_.coreChoice);
    if (::geteuid() == 0 || !kind) {
        fail(kind ? tr("Run Fogline as a regular user.") : kind.error());
        return;
    }
    driver_ = &driverFor(*kind);
    emit changed();
    begin();
}

void CoreManager::begin()
{
    ++generation_;
    latency_ = -1;
    failure_ = false;
    bindConflict_ = false;
    started_ = false;
    const QUrl endpoint(settings_.probe, QUrl::StrictMode);
    if (!checkOnly_ && (!endpoint.isValid() || endpoint.scheme() != "https" || endpoint.host().isEmpty()
        || !endpoint.userInfo().isEmpty() || endpoint.hasQuery() || endpoint.hasFragment())) {
        fail(tr("Set an HTTPS readiness URL without credentials, query or fragment."));
        return;
    }
    program_ = driver_->discover(settings_);
    if (!program_.startsWith('/')) {
        fail(tr("%1 was not found. Set an absolute executable path in Settings.").arg(coreName()));
        return;
    }
    auto environment = QProcessEnvironment::systemEnvironment();
    if (driver_->capabilities().kind == CoreKind::Xray) {
        const auto runtime = runtimeDirectory();
        if (runtime.isEmpty()) {
            fail(tr("A private XDG runtime directory is required."));
            return;
        }
        process_.setWorkingDirectory(runtime);
        for (const auto &key : environment.keys())
            if (key.startsWith("XRAY_", Qt::CaseInsensitive) || key.startsWith("xray.", Qt::CaseInsensitive))
                environment.remove(key);
        const auto directory = QFileInfo(program_).canonicalPath();
        if (QFileInfo::exists(directory + "/geoip.dat") && QFileInfo::exists(directory + "/geosite.dat"))
            environment.insert("XRAY_LOCATION_ASSET", directory);
    } else {
        process_.setWorkingDirectory({});
    }
    process_.setProcessEnvironment(environment);
    launch(Stage::Version, {"version"});
}

void CoreManager::prepare()
{
    const auto config = driver_->prepare(profile_, settings_);
    if (!config) {
        fail(config.error());
        return;
    }
    endpoints_ = config->endpoints;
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
        launch(Stage::Check, driver_->arguments(true, file_->fileName()));
    });
    watcher->setFuture(QtConcurrent::run([data = QJsonDocument(config->document).toJson()] {
        const auto runtime = runtimeDirectory();
        if (runtime.isEmpty())
            return std::shared_ptr<QTemporaryFile>{};
        auto file = std::make_shared<QTemporaryFile>(runtime + "/config.XXXXXX.json");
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
        const bool ready = driver_->ready(line.trimmed());
        bindConflict_ |= line.startsWith("Failed to start:") && line.contains("address already in use");
        const bool fatal = line.trimmed().startsWith("FATAL");
        const bool error = line.trimmed().startsWith("ERROR");
        const bool warning = line.trimmed().startsWith("WARN");
        output_.remove(0, end + 1);
        // Project only fixed messages. Raw core output may contain credentials,
        // endpoints or per-connection destinations.
        if (fatal || error || warning)
            emit log(warning ? "Warning" : "Error", tr("%1 reported a diagnostic. Check profile, runtime and network settings.").arg(coreName()));
        if (ready && !started_ && !failure_ && (state_ == State::Connecting || state_ == State::Reconnecting)) {
            started_ = true;
            emit log("Info", tr("%1 initialized the local listener. Checking HTTPS through the proxy.").arg(coreName()));
            emit changed();
            checkReadiness();
        }
    }
}

void CoreManager::finished(int exitCode, QProcess::ExitStatus exitStatus)
{
    deadline_.stop();
    kill_.stop();
    const auto stage = stage_;
    started_ = false;
    health_.stop();
    stage_ = Stage::Idle;
    if (auto *reply = reply_.data()) {
        reply_.clear();
        reply->abort();
    }
    if (state_ == State::Disconnecting) {
        file_.reset();
        setState(State::Disconnected);
        if (std::exchange(restartPending_, false))
            start(profile_, settings_);
        return;
    }
    if (failure_) {
        file_.reset();
        return;
    }
    const bool success = exitStatus == QProcess::NormalExit && exitCode == 0;
    if (stage == Stage::Version && success) {
        readOutput();
        version_ = driver_->version(output_);
        output_.clear();
        if (version_.isEmpty()) {
            fail(driver_->versionError());
            return;
        }
        emit log("Info", tr("Detected %1 %2.").arg(coreName(), version_));
        emit changed();
        prepare();
        return;
    }
    if (stage == Stage::Check && success) {
        emit log("Info", tr("%1 accepted the generated configuration.").arg(coreName()));
        if (std::exchange(checkOnly_, false)) {
            file_.reset();
            output_.clear();
            setState(State::Disconnected);
            emit configurationChecked({});
            return;
        }
        QSet<quint16> checked;
        for (const auto &endpoint : endpoints_) {
            if (driver_->capabilities().mixed && checked.contains(endpoint.port))
                continue;
            QTcpServer listener;
            if (!listener.listen(endpoint.address, endpoint.port)) {
                if (listener.serverError() == QAbstractSocket::AddressInUseError)
                    fail(tr("The local proxy port is in use (%1). Change the listener port.").arg(endpoint.port));
                else
                    fail(tr("Could not open the local proxy listener (socket error %1).").arg(int(listener.serverError())));
                return;
            }
            checked.insert(endpoint.port);
        }
        launch(Stage::Run, driver_->arguments(false, file_->fileName()));
        return;
    }
    file_.reset();
    if (stage == Stage::Run && state_ == State::Connected && attempts_ < 2) {
        ++attempts_;
        latency_ = -1;
        setState(State::Reconnecting);
        emit log("Warning", tr("%1 exited. Restart attempt %2 of 2.").arg(coreName()).arg(attempts_));
        retry_.start(1000 * attempts_);
        return;
    }
    if (stage == Stage::Check) {
        const auto diagnostics = output_.toLower();
        QString reason = tr("Check transport options and core version.");
        if (diagnostics.contains("geosite.dat") || diagnostics.contains("geoip.dat"))
            reason = tr("Check installed GeoIP and Geosite datasets and requested categories.");
        else if (diagnostics.contains("failed to build mask"))
            reason = tr("The core rejected a FinalMask option or mask type.");
        else if (diagnostics.contains("xhttp") || diagnostics.contains("splithttp"))
            reason = tr("The core rejected the XHTTP transport settings.");
        else if (diagnostics.contains("reality"))
            reason = tr("The core rejected the Reality settings.");
        fail(tr("%1 rejected the configuration. %2").arg(coreName(), reason));
    } else if (stage == Stage::Run && bindConflict_) {
        fail(tr("The local proxy port is in use. Change the listener port."));
    } else {
        fail(stage == Stage::Version ? tr("%1 version command failed.").arg(coreName())
                                    : tr("%1 exited (code %2).").arg(coreName()).arg(exitCode));
    }
}

void CoreManager::checkReadiness()
{
    if (!started_ || reply_ || endpoints_.isEmpty())
        return;
    // At initialization sing-box has consumed the configuration and owns the listener.
    if (file_) {
        auto file = std::move(file_);
        (void)QtConcurrent::run([file = std::move(file)] { file->remove(); });
    }
    network_.clearConnectionCache();
    const auto &endpoint = endpoints_.first();
    const auto protocol = endpoint.protocol == ProxyProtocol::Socks5 ? QNetworkProxy::Socks5Proxy : QNetworkProxy::HttpProxy;
    network_.setProxy(QNetworkProxy(protocol, endpoint.address.toString(), endpoint.port));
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
        if (state_ != State::Connected) {
            setState(State::Connected);
            health_.start();
            emit log("Info", tr("HTTPS readiness check passed."));
        } else {
            emit changed();
        }
    });
}

void CoreManager::terminate()
{
    ++generation_;
    started_ = false;
    health_.stop();
    output_.clear();
    deadline_.stop();
    retry_.stop();
    if (auto *reply = reply_.data()) {
        reply_.clear();
        reply->abort();
    }
    if (process_.state() != QProcess::NotRunning) {
        if (process_.state() == QProcess::Running)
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
    error_ = message;
    latency_ = -1;
    emit log("Error", message);
    terminate();
    setState(State::Error);
    if (std::exchange(checkOnly_, false))
        emit configurationChecked(message);
}

void CoreManager::stop()
{
    if (state_ == State::Disconnecting) {
        restartPending_ = false;
        return;
    }
    if (state_ == State::Disconnected)
        return;
    latency_ = -1;
    checkOnly_ = false;
    setState(State::Disconnecting);
    terminate();
    if (process_.state() == QProcess::NotRunning) {
        setState(State::Disconnected);
        if (std::exchange(restartPending_, false))
            start(profile_, settings_);
    }
}
std::expected<ProxyConfiguration, QString> CoreManager::configuration(const Profile &profile,
                                                                   const Settings &settings) const
{
    const auto kind = selectCore(profile, settings.coreChoice);
    if (!kind)
        return std::unexpected(kind.error());
    return driverFor(*kind).prepare(profile, settings);
}

void CoreManager::restart()
{
    if (!driver_)
        return;
    if (state_ == State::Disconnected) {
        start(profile_, settings_);
        return;
    }
    if (state_ == State::Disconnecting) {
        restartPending_ = true;
        return;
    }
    restartPending_ = true;
    stop();
}

CoreCapabilities CoreManager::capabilities(CoreKind kind) const
{
    return driverFor(kind).capabilities();
}

CoreInstallation CoreManager::installation(CoreKind kind, const Settings &settings) const
{
    return inspectInstallation(kind, settings);
}
}
