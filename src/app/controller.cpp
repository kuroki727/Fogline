#include "app/controller.hpp"
#include "network/core_manager.hpp"
#include <QDateTime>
#include <QFileInfo>
#include <algorithm>

#include <QClipboard>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QTime>
#include <QUuid>
#include <QtConcurrent>

namespace fogline {
Controller::Controller(ThemeManager &theme, QObject *parent)
    : Controller(theme, std::make_unique<CoreManager>(), parent)
{
}

Controller::Controller(ThemeManager &theme, std::unique_ptr<NetworkCore> core, QObject *parent)
    : QObject(parent), theme_(theme), core_(std::move(core))
{
    connect(core_.get(), &NetworkCore::log, this, &Controller::log);
    connect(core_.get(), &NetworkCore::changed, this, [this] {
        if (connected()) {
            if (!connectedFor_.isValid()) {
                connectedFor_.start();
                clock_.start();
            }
        } else {
            clock_.stop();
            connectedFor_.invalidate();
        }
        emit connectionChanged();
        emit elapsedChanged();
        if (quitting_ && !active() && !busy_)
            QCoreApplication::quit();
    });
    connect(&subscriptions_, &SubscriptionManager::finished, this, &Controller::applyDownload);
    autoUpdate_.setInterval(60000);
    connect(&autoUpdate_, &QTimer::timeout, this, [this] {
        if (!canEdit())
            return;
        const auto now = QDateTime::currentSecsSinceEpoch();
        for (const auto &value : store_.subscriptions) {
            const auto entry = value.toObject();
            const auto minutes = entry.value("minutes").toInt();
            if (minutes > 0 && now - entry.value("attempt").toInteger() >= qint64(minutes) * 60)
                refreshQueue_.append(entry.value("id").toString());
        }
        refreshNext();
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
        if (!store_.subscriptions.isEmpty())
            autoUpdate_.start();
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
    using enum NetworkCore::State;
    switch (core_->state()) {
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
    return core_->state() != NetworkCore::State::Disconnected && core_->state() != NetworkCore::State::Error;
}

QString Controller::elapsed() const
{
    if (!connectedFor_.isValid())
        return QStringLiteral("00:00:00");
    const auto seconds = connectedFor_.elapsed() / 1000;
    return QStringLiteral("%1:%2:%3").arg(seconds / 3600, 2, 10, QLatin1Char('0'))
        .arg(seconds / 60 % 60, 2, 10, QLatin1Char('0')).arg(seconds % 60, 2, 10, QLatin1Char('0'));
}

QString Controller::activeCore() const
{
    if (core_->state() == NetworkCore::State::Disconnected)
        return {};
    const auto name = core_->coreName();
    return core_->version().isEmpty() ? name : name + " " + core_->version();
}

QString Controller::proxyEndpoints() const
{
    QStringList result;
    for (const auto &endpoint : core_->endpoints()) {
        auto host = endpoint.address.toString();
        if (endpoint.address.protocol() == QAbstractSocket::IPv6Protocol)
            host = "[" + host + "]";
        result.append(QStringLiteral("%1 %2:%3")
            .arg(endpoint.protocol == ProxyProtocol::Socks5 ? "SOCKS5" : "HTTP", host).arg(endpoint.port));
    }
    return result.join("\n");
}

void Controller::checkCores(const QString &singBoxPath, const QString &xrayPath)
{
    if (checkingCores_ || active())
        return;
    checkingCores_ = true;
    cores_ = {QVariantMap{{"name", tr("Checking executables…")}}};
    emit coresChanged();
    auto *watcher = new QFutureWatcher<QVariantList>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        cores_ = watcher->result();
        watcher->deleteLater();
        checkingCores_ = false;
        emit coresChanged();
    });
    watcher->setFuture(QtConcurrent::run([singBoxPath, xrayPath] {
        Settings settings;
        settings.binary = singBoxPath.trimmed();
        settings.xrayBinary = xrayPath.trimmed();
        QVariantList result;
        for (const auto kind : {CoreKind::SingBox, CoreKind::Xray}) {
            const auto checked = inspectInstallation(kind, settings);
            result.append(QVariantMap{{"name", driverFor(kind).capabilities().name},
                                      {"path", checked.path}, {"version", checked.version}, {"error", checked.error}});
        }
        return result;
    }));
}

QVariantList Controller::profiles() const
{
    QVariantList result;
    QHash<QString, QString> groups;
    for (const auto &value : store_.subscriptions) {
        const auto group = value.toObject();
        groups.insert(group.value("id").toString(), group.value("name").toString());
    }
    for (const auto &value : store_.profiles) {
        const auto item = value.toObject();
        const auto profile = item.value("outbound").toObject();
        const auto type = profile.value("type").toString();
        QString protocol = type.toUpper();
        const auto kind = coreFor({{}, profile});
        QString transport = profile.value("transport").toObject().value("type").toString("TCP");
        QString server = profile.value("server").toString();
        int port = profile.value("server_port").toInt();
        qsizetype count = 1;
        if (kind == CoreKind::Xray) {
            const auto outbounds = profile.value("outbounds").toArray();
            count = outbounds.size();
            QStringList protocols;
            QStringList transports;
            bool reality = false;
            for (const auto &entry : outbounds) {
                const auto outbound = entry.toObject();
                protocols.append(outbound.value("protocol").toString().toUpper());
                const auto stream = outbound.value("streamSettings").toObject();
                if (stream.contains("network"))
                    transports.append(stream.value("network").toString().toUpper());
                reality |= stream.value("security") == QStringLiteral("reality");
            }
            protocols.removeDuplicates();
            transports.removeDuplicates();
            protocol = protocols.join(", ");
            if (reality)
                protocol += " / Reality";
            transport = transports.isEmpty() ? QStringLiteral("TCP") : transports.join(", ");
        }
        if (type == "vless" && profile.value("tls").toObject().contains("reality"))
            protocol = "VLESS / Reality";
        if (type == "socks")
            protocol = "SOCKS5";
        result.append(QVariantMap{{"favorite", item.value("favorite").toBool()},
                                  {"subscription", item.value("subscription").toString()},
                                  {"group", groups.value(item.value("subscription").toString())}, {"id", item.value("id").toString()}, {"name", item.value("name").toString()},
                                  {"server", server}, {"port", port},
                                  {"core", core_->capabilities(kind).name},
                                  {"transport", transport}, {"outboundCount", count},
                                  {"protocol", protocol}});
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

QString Controller::selectedCore() const
{
    const auto profile = selectedProfile();
    if (profile.isEmpty())
        return {};
    return driverFor(coreFor({{}, profile.value("outbound").toObject()})).executable();
}

QVariantMap Controller::settings() const
{
    const auto &s = store_.settings;
    return {{"path", s.binary}, {"xrayPath", s.xrayBinary}, {"coreChoice", s.coreChoice}, {"bind", s.bind}, {"port", s.port}, {"probe", s.probe},
            {"theme", s.theme}, {"animations", s.animations}, {"keyring", store_.keyring}};
}

void Controller::toggle()
{
    if (quitting_)
        return;
    if (active()) {
        core_->stop();
        return;
    }
    const auto profile = selectedProfile();
    if (busy_ || profile.isEmpty())
        return;
    setError({});
    core_->start({profile.value("name").toString(), profile.value("outbound").toObject()}, store_.settings);
}

QString Controller::importManual(const QString &scheme, const QString &host, int port,
                                const QString &user, const QString &password, const QString &name)
{
    if (!QStringList{"socks5", "http", "https"}.contains(scheme) || port < 1 || port > 65535)
        return tr("Enter a valid HTTP or SOCKS5 proxy address and port.");
    QUrl url;
    url.setScheme(scheme);
    url.setHost(host.trimmed(), QUrl::DecodedMode);
    url.setPort(port);
    url.setFragment(name, QUrl::DecodedMode);
    url.setUserName(user, QUrl::DecodedMode);
    url.setPassword(password, QUrl::DecodedMode);
    return importLink(url.toString(QUrl::FullyEncoded));
}

QString Controller::importLink(const QString &link)
{
    if (busy_ || active() || quitting_ || !storageAvailable_)
        return tr("Profile storage is unavailable or the proxy is active.");
    if (link.size() > maxSubscriptionBytes)
        return tr("Import exceeds 2 MiB.");
    auto imported = parseSubscription(link.toUtf8());
    if (!imported)
        return imported.error();
    if (imported->size() != 1) {
        setBusy(true);
        importProfiles({std::move(*imported), {}, {}});
        return {};
    }
    const auto *profile = &imported->first();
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
    writeCatalog(std::move(profiles), std::move(selected), store_.subscriptions);
}

void Controller::writeCatalog(QJsonArray profiles, QString selected, QJsonArray subscriptions)
{
    setError({});
    setBusy(true);
    auto *watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, profiles, selected, subscriptions] {
        const auto result = watcher->result();
        watcher->deleteLater();
        if (result.isEmpty()) {
            store_.profiles = profiles;
            store_.selected = selected;
            store_.subscriptions = subscriptions;
            if (subscriptions.isEmpty())
                autoUpdate_.stop();
            else if (!autoUpdate_.isActive())
                autoUpdate_.start();
            emit profilesChanged();
        } else {
            refreshQueue_.clear();
            setError(result);
        }
        setBusy(false);
        refreshNext();
    });
    watcher->setFuture(QtConcurrent::run(saveProfiles, profiles, selected, subscriptions, store_.keyring));
}

bool Controller::canEdit() const
{
    return !busy_ && !active() && !quitting_ && storageAvailable_;
}

QVariantList Controller::subscriptions() const
{
    QVariantList result;
    for (const auto &value : store_.subscriptions) {
        auto item = value.toObject();
        item.remove("url");
        const auto id = item.value("id");
        const auto count = std::ranges::count_if(store_.profiles, [&id](const QJsonValue &profile) {
            return profile.toObject().value("subscription") == id;
        });
        item.insert("count", int(count));
        const auto time = item.take("updated").toInteger();
        if (time > 0)
            item.insert("lastUpdate", QDateTime::fromSecsSinceEpoch(time).toString(Qt::ISODate));
        result.append(item.toVariantMap());
    }
    return result;
}

void Controller::favorite(const QString &id)
{
    if (!canEdit())
        return;
    auto all = store_.profiles;
    for (qsizetype i = 0; i < all.size(); ++i) {
        auto item = all.at(i).toObject();
        if (item.value("id") == id) {
            item.insert("favorite", !item.value("favorite").toBool());
            all.replace(i, item);
            writeProfiles(all, store_.selected);
            return;
        }
    }
}

void Controller::importFile(const QUrl &file)
{
    if (!canEdit() || !file.isLocalFile())
        return;
    setBusy(true);
    auto *watcher = new QFutureWatcher<SubscriptionResult>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        importProfiles(watcher->result());
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run(SubscriptionManager::readFile, file.toLocalFile()));
}

void Controller::importList(const QString &text)
{
    if (!canEdit())
        return;
    if (text.size() > maxSubscriptionBytes) {
        setError(tr("Import exceeds 2 MiB."));
        return;
    }
    setBusy(true);
    auto *watcher = new QFutureWatcher<SubscriptionResult>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        importProfiles(watcher->result());
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run([text] {
        auto result = parseSubscription(text.toUtf8());
        return result ? SubscriptionResult{std::move(*result), {}, {}}
                      : SubscriptionResult{{}, {}, result.error()};
    }));
}

void Controller::importProfiles(SubscriptionResult result)
{
    auto entries = store_.profiles;
    auto selected = store_.selected;
    for (const auto &profile : result.profiles) {
        if (std::ranges::any_of(entries, [&profile](const QJsonValue &entry) {
                return entry.toObject().value("outbound").toObject() == profile.outbound;
            }))
            continue;
        const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        entries.append(QJsonObject{{"id", id}, {"name", profile.name}, {"outbound", profile.outbound}});
        if (selected.isEmpty())
            selected = id;
    }
    if (!result.error.isEmpty() || entries.size() > 2000) {
        setError(result.error.isEmpty() ? tr("The profile limit is 2000.") : result.error);
        setBusy(false);
        return;
    }
    writeProfiles(entries, selected);
}

void Controller::addSubscription(const QString &name, const QString &url)
{
    if (!canEdit())
        return;
    const QUrl endpoint(url.trimmed(), QUrl::StrictMode);
    if (!SubscriptionManager::validUrl(endpoint) || url.size() > 8192 || name.trimmed().isEmpty()
        || store_.subscriptions.size() >= 100) {
        setError(tr("Enter a name and a valid subscription URL. Up to 100 subscriptions are supported."));
        return;
    }
    auto entries = store_.subscriptions;
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    entries.append(QJsonObject{{"id", id}, {"name", name.trimmed().left(160)},
        {"url", endpoint.toString(QUrl::FullyEncoded)}, {"minutes", 0}, {"status", "pending"}});
    refreshQueue_.append(id);
    writeCatalog(store_.profiles, store_.selected, entries);
}

void Controller::changeSubscription(const QString &id, const QString &name, int minutes, const QString &url)
{
    if (!canEdit() || name.trimmed().isEmpty() || minutes < 0 || minutes > 10080
        || (minutes > 0 && minutes < 15))
        return;
    const QUrl endpoint(url.trimmed(), QUrl::StrictMode);
    if (!url.trimmed().isEmpty() && (!SubscriptionManager::validUrl(endpoint) || url.size() > 8192)) {
        setError(tr("Invalid subscription URL."));
        return;
    }
    auto entries = store_.subscriptions;
    for (qsizetype i = 0; i < entries.size(); ++i) {
        auto item = entries.at(i).toObject();
        if (item.value("id") == id) {
            item.insert("name", name.trimmed().left(160));
            item.insert("minutes", minutes);
            if (!url.trimmed().isEmpty()) {
                item.insert("url", endpoint.toString(QUrl::FullyEncoded));
                refreshQueue_.append(id);
            }
            entries.replace(i, item);
            writeCatalog(store_.profiles, store_.selected, entries);
            return;
        }
    }
}

void Controller::removeSubscription(const QString &id)
{
    if (!canEdit())
        return;
    auto entries = store_.subscriptions;
    for (qsizetype i = 0; i < entries.size(); ++i) {
        if (entries.at(i).toObject().value("id") != id)
            continue;
        entries.removeAt(i);
        const auto profiles = replaceGroup(store_.profiles, id, {});
        auto selected = store_.selected;
        if (!std::ranges::any_of(profiles, [&selected](const QJsonValue &entry) {
                return entry.toObject().value("id") == selected;
            }))
            selected = profiles.isEmpty() ? QString{} : profiles.first().toObject().value("id").toString();
        writeCatalog(profiles, selected, entries);
        return;
    }
}

void Controller::refreshSubscription(const QString &id)
{
    if (!canEdit())
        return;
    for (const auto &item : store_.subscriptions) {
        const auto current = item.toObject().value("id").toString();
        if (id.isEmpty() || current == id)
            refreshQueue_.append(current);
    }
    refreshNext();
}

void Controller::refreshNext()
{
    if (!canEdit() || refreshQueue_.isEmpty())
        return;
    downloading_ = refreshQueue_.takeFirst();
    for (const auto &value : store_.subscriptions) {
        const auto item = value.toObject();
        if (item.value("id") == downloading_) {
            setBusy(true);
            subscriptions_.fetch(QUrl(item.value("url").toString(), QUrl::StrictMode));
            return;
        }
    }
}

void Controller::applyDownload(const SubscriptionResult &result)
{
    auto entries = store_.subscriptions;
    for (qsizetype i = 0; i < entries.size(); ++i) {
        auto item = entries.at(i).toObject();
        if (item.value("id") != downloading_)
            continue;
        auto profiles = store_.profiles;
        auto selected = store_.selected;
        auto error = result.error;
        const auto now = QDateTime::currentSecsSinceEpoch();
        if (error.isEmpty()) {
            auto updated = replaceGroup(profiles, downloading_, result.profiles);
            if (updated.size() > 2000) {
                error = tr("The profile limit is 2000.");
            } else {
                profiles = std::move(updated);
                item.insert("updated", now);
                item.insert("usage", result.usage);
                if (!std::ranges::any_of(profiles, [&selected](const QJsonValue &entry) {
                        return entry.toObject().value("id") == selected;
                    }))
                    selected = profiles.first().toObject().value("id").toString();
            }
        }
        item.insert("attempt", now);
        item.insert("status", error.isEmpty() ? "ok" : "error");
        item.insert("error", error);
        entries.replace(i, item);
        downloading_.clear();
        writeCatalog(profiles, selected, entries);
        return;
    }
    downloading_.clear();
    setBusy(false);
}

void Controller::save(const QString &path, const QString &bind, int port, const QString &probe,
                      const QString &theme, bool animations, const QString &xrayPath, const QString &coreChoice)
{
    if (busy_ || active() || quitting_ || !storageAvailable_)
        return;
    const QUrl endpoint(probe.trimmed(), QUrl::StrictMode);
    if (!QHostAddress(bind.trimmed()).isLoopback() || port < 1024 || port > 65535
        || (!path.trimmed().isEmpty() && !path.trimmed().startsWith('/'))
        || !endpoint.isValid() || endpoint.scheme() != "https" || endpoint.host().isEmpty()
        || !endpoint.userInfo().isEmpty() || endpoint.hasQuery() || endpoint.hasFragment()
        || (!xrayPath.trimmed().isEmpty() && !xrayPath.trimmed().startsWith('/'))
        || !QStringList{"auto", "sing-box", "xray"}.contains(coreChoice)
        || !theme_.names().contains(theme)) {
        setError(tr("Check the loopback address, proxy port, executable path and HTTPS readiness URL."));
        return;
    }
    const Settings settings{path.trimmed(), bind.trimmed(), port, probe.trimmed(), theme, animations, xrayPath.trimmed(), coreChoice};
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
        core_->stop();
    if (!busy_ && !active())
        QCoreApplication::quit();
}
}
