#pragma once

#include "network/network_core.hpp"
#include <QByteArray>

class QProcess;

namespace fogline {
void protectCoreProcess(QProcess &process);
class CoreDriver {
public:
    virtual ~CoreDriver() = default;
    virtual CoreCapabilities capabilities() const = 0;
    virtual QString executable() const = 0;
    virtual QString version(const QByteArray &output) const = 0;
    virtual QString versionError() const = 0;
    virtual std::expected<ProxyConfiguration, QString> prepare(const Profile &profile,
                                                               const Settings &settings) const = 0;
    virtual QStringList arguments(bool check, const QString &file) const = 0;
    virtual bool ready(const QByteArray &line) const = 0;

    QString discover(const Settings &settings) const;
};

const CoreDriver &driverFor(CoreKind kind);
CoreInstallation inspectInstallation(CoreKind kind, const Settings &settings);
std::expected<CoreKind, QString> selectCore(const Profile &profile, const QString &choice);
}
