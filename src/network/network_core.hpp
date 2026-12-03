#pragma once

#include "core/xray_config.hpp"
#include <QObject>

namespace fogline {
struct Settings;

struct CoreCapabilities {
    CoreKind kind;
    QString name;
    bool socks5 = true;
    bool http = true;
    bool tun = false;
    bool mixed = false;
};

struct CoreInstallation {
    QString path;
    QString version;
    QString error;
};

class NetworkCore : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    enum class State { Disconnected, Connecting, Connected, Disconnecting, Reconnecting, Error };
    Q_ENUM(State)

    virtual CoreCapabilities capabilities(CoreKind kind) const = 0;
    virtual CoreInstallation installation(CoreKind kind, const Settings &settings) const = 0;
    virtual std::expected<ProxyConfiguration, QString> configuration(const Profile &profile,
                                                                    const Settings &settings) const = 0;
    virtual QString coreName() const = 0;
    virtual void checkConfiguration(Profile profile, Settings settings) = 0;
    virtual void start(Profile profile, Settings settings) = 0;
    virtual void stop() = 0;
    virtual void restart() = 0;
    virtual void checkReadiness() = 0;
    virtual State state() const = 0;
    virtual int latency() const = 0;
    virtual QString error() const = 0;
    virtual QString version() const = 0;
    virtual QList<ProxyEndpoint> endpoints() const = 0;

signals:
    void changed();
    void configurationChecked(const QString &error);
    void log(const QString &level, const QString &message);
};
}
