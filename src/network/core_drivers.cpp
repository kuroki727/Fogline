#include "network/core_drivers.hpp"
#include "core/config.hpp"
#include "storage/storage.hpp"

#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <unistd.h>
#include <sys/resource.h>
#include <csignal>
#ifdef Q_OS_LINUX
#include <sys/prctl.h>
#endif

namespace fogline {
namespace {
class SingBoxCore final : public CoreDriver {
public:
    CoreCapabilities capabilities() const override { return {CoreKind::SingBox, "sing-box", true, true, false, true}; }
    QString executable() const override { return QStringLiteral("sing-box"); }
    QString version(const QByteArray &output) const override
    {
        static const QRegularExpression pattern(R"((?:^|\n)sing-box version (1\.(\d+)\.\d+)(?:\s|$))");
        const auto match = pattern.match(QString::fromUtf8(output));
        return match.captured(2).toInt() >= 12 ? match.captured(1) : QString{};
    }
    QString versionError() const override
    {
        return QStringLiteral("This release requires sing-box 1.x, version 1.12 or newer.");
    }
    std::expected<ProxyConfiguration, QString> prepare(const Profile &profile, const Settings &settings) const override
    {
        const QHostAddress address(settings.bind);
        const auto document = proxyConfig(profile, address, settings.port);
        if (!document)
            return std::unexpected(document.error());
        const auto port = quint16(settings.port);
        return ProxyConfiguration{*document, {{ProxyProtocol::Socks5, address, port}, {ProxyProtocol::Http, address, port}}};
    }
    QStringList arguments(bool check, const QString &file) const override
    {
        return {check ? "check" : "run", "--disable-color", "-c", file};
    }
    bool ready(const QByteArray &line) const override
    {
        static const QRegularExpression pattern(R"(^INFO(?:\[[0-9]+\])?\s+sing-box started \([0-9.]+s\)$)");
        return pattern.match(QString::fromUtf8(line)).hasMatch();
    }
};

class XrayCore final : public CoreDriver {
public:
    CoreCapabilities capabilities() const override { return {CoreKind::Xray, "Xray-core"}; }
    QString executable() const override { return QStringLiteral("xray"); }
    QString version(const QByteArray &output) const override
    {
        static const QRegularExpression pattern(R"((?:^|\n)Xray (\d{1,4}\.\d{1,3}\.\d{1,3})(?:\s|$))");
        return pattern.match(QString::fromUtf8(output)).captured(1);
    }
    QString versionError() const override { return QStringLiteral("The selected executable did not report an Xray version."); }
    std::expected<ProxyConfiguration, QString> prepare(const Profile &profile, const Settings &settings) const override
    {
        return xrayProxyConfig(profile, QHostAddress(settings.bind), settings.port);
    }
    QStringList arguments(bool check, const QString &file) const override
    {
        QStringList args{"run"};
        if (check)
            args.append("-test");
        args.append({"-c", file});
        return args;
    }
    bool ready(const QByteArray &line) const override
    {
        static const QRegularExpression pattern(R"(^.*\[Warning\] core: Xray \d{1,4}\.\d{1,3}\.\d{1,3} started\s*$)");
        return pattern.match(QString::fromUtf8(line)).hasMatch();
    }
};
}

const CoreDriver &driverFor(CoreKind kind)
{
    static const SingBoxCore singBox;
    static const XrayCore xray;
    return kind == CoreKind::Xray ? static_cast<const CoreDriver &>(xray) : singBox;
}

QString CoreDriver::discover(const Settings &settings) const
{
    const auto path = capabilities().kind == CoreKind::Xray ? settings.xrayBinary : settings.binary;
    return path.isEmpty() ? QStandardPaths::findExecutable(executable()) : path;
}

void protectCoreProcess(QProcess &process)
{
#ifdef Q_OS_LINUX
    const auto parentPid = ::getpid();
    process.setChildProcessModifier([parentPid] {
        const rlimit noCoreDump{0, 0};
        if (::setrlimit(RLIMIT_CORE, &noCoreDump) != 0
            || ::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0
            || ::prctl(PR_SET_PDEATHSIG, SIGKILL) != 0 || ::getppid() != parentPid)
            ::_exit(125);
    });
#endif
}

CoreInstallation inspectInstallation(CoreKind kind, const Settings &settings)
{
    const auto &driver = driverFor(kind);
    CoreInstallation result{driver.discover(settings), {}, {}};
    const QFileInfo file(result.path);
    if (::geteuid() == 0 || !file.isAbsolute() || !file.isFile() || !file.isExecutable()) {
        result.error = QStringLiteral("Executable unavailable. Set an absolute path to the core.");
        return result;
    }
    QProcess process;
    protectCoreProcess(process);
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(result.path, {"version"}, QIODevice::ReadOnly);
    if (process.waitForStarted(2000) && process.waitForFinished(3000)
        && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0)
        result.version = driver.version(process.readAll());
    if (result.version.isEmpty())
        result.error = driver.versionError();
    return result;
}

std::expected<CoreKind, QString> selectCore(const Profile &profile, const QString &choice)
{
    const auto native = coreFor(profile);
    if (choice.isEmpty() || choice == "auto" || choice == driverFor(native).executable())
        return native;
    return std::unexpected(QStringLiteral("The selected network core cannot run this profile. Choose Automatic or its native core."));
}
}
