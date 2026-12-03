#include "app/controller.hpp"

#include <QClipboard>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QTime>
#include <QUuid>
#include <QtConcurrent>

namespace fogline {
Controller::Controller(ThemeManager &theme, QObject *parent) : QObject(parent), theme_(theme)
{
    connect(&core_, &CoreManager::log, this, &Controller::log);
    connect(&core_, &CoreManager::changed, this, [this] {
        if (connected()) {
            connectedFor_.start();
            clock_.start();
        } else {
            clock_.stop();
            connectedFor_.invalidate();
        }
        emit connectionChanged();
        emit elapsedChanged();
        if (quitting_ && !active() && !busy_)
            QCoreApplication::quit();
    });
    clock_.setInterval(1000);
    connect(&clock_, &QTimer::timeout, this, &Controller::elapsedChanged);
    auto *watcher = new QFutureWatcher<Store>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        store_ = watcher->result();
        watcher->deleteLater();
        storageAvailable_ = store_.error.isEmpty();
        if (!theme_.apply(store_.settings.theme, false))
            store_.settings.theme = QStringLiteral("Roadside Night");
        emit profilesChanged();
        emit settingsChanged();
        if (!storageAvailable_)
            setError(store_.error);
        setBusy(false);
    });
    watcher->setFuture(QtConcurrent::run(loadStore));
}

QString Controller::appName() const { return QStringLiteral(FOGLINE_NAME); }
QString Controller::version() const { return QStringLiteral(FOGLINE_VERSION); }

QString Controller::status() const
{
    using enum CoreManager::State;
    switch (core_.state()) {
    case Disconnected: return tr("Disconnected");
    case Connecting: return tr("Connecting");
    case Connected: return tr("Connected");
    case Disconnecting: return tr("Disconnecting");
    case Reconnecting: return tr("Reconnecting");
    case Error: return tr("Error");
    }
    Q_UNREACHABLE();
}

bool Controller::active() const
{
    return core_.state() != CoreManager::State::Disconnected && core_.state() != CoreManager::State::Error;
}

QString Controller::elapsed() const
{
    if (!connectedFor_.isValid())
        return QStringLiteral("00:00:00");
    const auto seconds = connectedFor_.elapsed() / 1000;
    return QStringLiteral("%1:%2:%3").arg(seconds / 3600, 2, 10, QLatin1Char('0'))
        .arg(seconds / 60 % 60, 2, 10, QLatin1Char('0')).arg(seconds % 60, 2, 10, QLatin1Char('0'));
}

QVariantList Controller::profiles() const
{
    QVariantList result;
    for (const auto &value : store_.profiles) {
        const auto item = value.toObject();
        const auto profile = item.value("outbound").toObject();
        result.append(QVariantMap{{"id", item.value("id").toString()}, {"name", item.value("name").toString()},
                                  {"server", profile.value("server").toString()},
                                  {"port", profile.value("server_port").toInt()},
                                  {"protocol", profile.contains("tls") && profile.value("tls").toObject().contains("reality")
                                                   ? "VLESS / Reality" : "VLESS"}});
    }
    return result;
}

QJsonObject Controller::selectedProfile() const
{
    for (const auto &value : store_.profiles) {
        const auto entry = value.toObject();
        if (entry.value("id") == store_.selected)
            return entry;
    }
    return {};
}

QString Controller::selectedName() const { return selectedProfile().value("name").toString(); }

QVariantMap Controller::settings() const
{
    const auto &s = store_.settings;
    return {{"path", s.binary}, {"bind", s.bind}, {"port", s.port}, {"probe", s.probe},
            {"theme", s.theme}, {"animations", s.animations}, {"keyring", store_.keyring}};
}

void Controller::toggle()
{
    if (quitting_)
        return;
    if (active()) {
        core_.stop();
        return;
    }
    const auto profile = selectedProfile();
    if (busy_ || profile.isEmpty())
        return;
    setError({});
    core_.start({profile.value("name").toString(), profile.value("outbound").toObject()}, store_.settings);
}

QString Controller::importLink(const QString &link)
{
    if (busy_ || active() || quitting_ || !storageAvailable_)
        return tr("Profile storage is unavailable or the proxy is active.");
    const auto profile = parseVless(link);
    if (!profile)
        return profile.error();
    if (store_.profiles.size() >= 2000)
        return tr("The profile limit is 2000.");
    for (const auto &item : store_.profiles) {
        if (item.toObject().value("outbound").toObject() == profile->outbound)
            return tr("This profile is already saved.");
    }
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    auto entries = store_.profiles;
    entries.append(QJsonObject{{"id", id}, {"name", profile->name}, {"outbound", profile->outbound}});
    writeProfiles(std::move(entries), id);
    return {};
}

QString Controller::clipboardText() const { return QGuiApplication::clipboard()->text(); }
void Controller::copyText(const QString &text) { QGuiApplication::clipboard()->setText(text); }

void Controller::select(const QString &id)
{
    if (busy_ || active() || quitting_ || !storageAvailable_ || id == store_.selected)
        return;
    for (const auto &item : store_.profiles) {
        if (item.toObject().value("id") == id) {
            writeProfiles(store_.profiles, id);
            return;
        }
    }
}

void Controller::remove(const QString &id)
{
    if (busy_ || active() || quitting_ || !storageAvailable_)
        return;
    auto entries = store_.profiles;
    for (qsizetype index = 0; index < entries.size(); ++index) {
        if (entries.at(index).toObject().value("id") != id)
            continue;
        entries.removeAt(index);
        const auto next = store_.selected != id ? store_.selected
            : entries.isEmpty() ? QString{} : entries.first().toObject().value("id").toString();
        writeProfiles(std::move(entries), next);
        return;
    }
}

void Controller::writeProfiles(QJsonArray profiles, QString selected)
{
    setError({});
    setBusy(true);
    auto *watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, profiles, selected] {
        const auto result = watcher->result();
        watcher->deleteLater();
        if (result.isEmpty()) {
            store_.profiles = profiles;
            store_.selected = selected;
            emit profilesChanged();
        } else {
            setError(result);
        }
        setBusy(false);
    });
    watcher->setFuture(QtConcurrent::run(saveProfiles, profiles, selected, store_.keyring));
}

void Controller::save(const QString &path, const QString &bind, int port, const QString &probe,
                      const QString &theme, bool animations)
{
    if (busy_ || active() || quitting_ || !storageAvailable_)
        return;
    const QUrl endpoint(probe.trimmed(), QUrl::StrictMode);
    if (!QHostAddress(bind.trimmed()).isLoopback() || port < 1024 || port > 65535
        || (!path.trimmed().isEmpty() && !path.trimmed().startsWith('/'))
        || !endpoint.isValid() || endpoint.scheme() != "https" || endpoint.host().isEmpty()
        || !endpoint.userInfo().isEmpty() || endpoint.hasQuery() || endpoint.hasFragment()
        || !theme_.names().contains(theme)) {
        setError(tr("Check the loopback address, proxy port, executable path and HTTPS readiness URL."));
        return;
    }
    const Settings settings{path.trimmed(), bind.trimmed(), port, probe.trimmed(), theme, animations};
    setError({});
    setBusy(true);
    auto *watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, settings] {
        const auto result = watcher->result();
        watcher->deleteLater();
        if (result.isEmpty()) {
            const bool themeChanged = store_.settings.theme != settings.theme;
            store_.settings = settings;
            theme_.apply(settings.theme, settings.animations && themeChanged);
            emit settingsChanged();
        } else {
            setError(result);
        }
        setBusy(false);
    });
    watcher->setFuture(QtConcurrent::run(saveSettings, settings));
}

void Controller::setBusy(bool busy)
{
    if (busy_ != busy) {
        busy_ = busy;
        emit busyChanged();
    }
    if (!busy_ && quitting_ && !active())
        QCoreApplication::quit();
}

void Controller::setError(const QString &message)
{
    if (error_ != message) {
        error_ = message;
        emit errorChanged();
    }
}

void Controller::log(const QString &level, const QString &message)
{
    if (level == "Error")
        setError(message);
    if (logs_.size() == 400)
        logs_.removeFirst();
    logs_.append(QVariantMap{{"level", level}, {"text", QTime::currentTime().toString("HH:mm:ss")
                       + "  " + level + "  " + message}});
    emit logsChanged();
}

void Controller::clearLogs()
{
    logs_.clear();
    emit logsChanged();
}

void Controller::requestQuit()
{
    quitting_ = true;
    if (active())
        core_.stop();
    if (!busy_ && !active())
        QCoreApplication::quit();
}
}
