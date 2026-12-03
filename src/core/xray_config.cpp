#include "core/xray_config.hpp"

#include <QJsonArray>
#include <QSet>

namespace fogline {
namespace {
QString inspect(const QJsonValue &value, int depth = 0)
{
    if (depth > 48)
        return QStringLiteral("Xray JSON exceeds the nesting limit.");
    if (value.isString()) {
        const auto text = value.toString().trimmed();
        if (text.startsWith("ext:", Qt::CaseInsensitive) || text.startsWith("ext-ip:", Qt::CaseInsensitive)
            || text.startsWith("file:", Qt::CaseInsensitive) || text.startsWith("unix:", Qt::CaseInsensitive)
            || text.contains("+unix:", Qt::CaseInsensitive)
            || text.contains(QChar::Null))
            return QStringLiteral("Xray external rule files, file URLs and Unix sockets are disabled.");
    } else if (value.isArray()) {
        for (const auto &child : value.toArray())
            if (const auto error = inspect(child, depth + 1); !error.isEmpty())
                return error;
    } else if (value.isObject()) {
        static const QSet<QString> restricted{
            "webhook", "interface", "netns", "tproxy", "mark", "socket", "browserdialer",
            "masterkeylog", "geoipfile", "geositefile", "includes", "include", "script", "customsockopt", "customsockopts", "xdrivesettings"
        };
        const auto object = value.toObject();
        QSet<QString> keys;
        for (auto it = object.begin(); it != object.end(); ++it) {
            const auto key = it.key().toCaseFolded();
            if (keys.contains(key))
                return QStringLiteral("Xray JSON contains case-insensitive duplicate keys.");
            keys.insert(key);
            if (key.endsWith("file") || key.endsWith("filepath") || key.endsWith("directory")
                || restricted.contains(key))
                return QStringLiteral("Xray file, script, browser dialer, webhook or system socket option is disabled.");
            if ((key == "address" || key == "dest" || key == "target" || key == "server"
                 || key == "redirect" || key == "listen") && it.value().isString()) {
                const auto endpoint = it.value().toString().trimmed();
                if (endpoint.startsWith('/') || endpoint.startsWith('@'))
                    return QStringLiteral("Xray Unix socket endpoints are disabled.");
            }
            if (const auto error = inspect(it.value(), depth + 1); !error.isEmpty())
                return error;
        }
    }
    return {};
}

bool allowedKeys(const QJsonObject &object, const QSet<QString> &allowed)
{
    for (auto it = object.begin(); it != object.end(); ++it)
        if (!allowed.contains(it.key()))
            return false;
    return true;
}

std::expected<QList<ProxyEndpoint>, QString> listeners(const QJsonObject &document)
{
    QList<ProxyEndpoint> endpoints;
    QSet<QString> tags;
    for (const auto &entry : document.value("inbounds").toArray()) {
        const auto inbound = entry.toObject();
        const auto protocol = inbound.value("protocol").toString();
        if (protocol != "socks" && protocol != "http")
            return std::unexpected(QStringLiteral("Xray Proxy mode accepts only SOCKS5 and HTTP inbounds."));
        if (!allowedKeys(inbound, {"listen", "port", "protocol", "tag", "settings", "sniffing"}))
            return std::unexpected(QStringLiteral("Unsupported Xray inbound option. Use a plain local SOCKS5 or HTTP listener."));
        const QHostAddress address(inbound.value("listen").toString());
        const int port = inbound.value("port").toInt(-1);
        if (!address.isLoopback() || !address.scopeId().isEmpty() || port < 1024 || port > 65535)
            return std::unexpected(QStringLiteral("Xray listeners need an explicit loopback IP and a port from 1024 to 65535."));
        if (inbound.contains("settings") && !inbound.value("settings").isObject())
            return std::unexpected(QStringLiteral("Xray inbound settings must be an object."));
        const auto settings = inbound.value("settings").toObject();
        if (!allowedKeys(settings, {"auth", "accounts", "udp", "ip", "userLevel", "allowTransparent", "timeout"})
            || settings.value("auth").toString("noauth") != "noauth"
            || settings.value("allowTransparent").toBool()
            || (settings.contains("accounts") && settings.value("accounts") != QJsonArray{}))
            return std::unexpected(QStringLiteral("Xray Proxy mode requires plain local inbounds without authentication or transparent forwarding."));
        const auto tag = inbound.value("tag").toString();
        if (!tag.isEmpty() && tags.contains(tag))
            return std::unexpected(QStringLiteral("Xray inbound tags must be unique."));
        tags.insert(tag);
        for (const auto &endpoint : endpoints)
            if (endpoint.port == port && endpoint.address == address)
                return std::unexpected(QStringLiteral("Xray inbounds reuse a local proxy port."));
        endpoints.append({protocol == "socks" ? ProxyProtocol::Socks5 : ProxyProtocol::Http,
                          address, quint16(port)});
    }
    return endpoints;
}
}

CoreKind coreFor(const Profile &profile)
{
    // Stage B stores a single sing-box outbound. Xray stores a complete document in the same slot.
    return profile.outbound.contains("outbounds") ? CoreKind::Xray : CoreKind::SingBox;
}

std::expected<Profile, QString> parseXray(const QJsonObject &document)
{
    if (!allowedKeys(document, {"remarks", "log", "dns", "routing", "inbounds", "outbounds",
                               "policy", "stats", "observatory", "burstObservatory", "fakedns", "fakeDns", "version"}))
        return std::unexpected(QStringLiteral("Unsupported Xray top-level section. API, metrics, reverse and external modules are disabled."));
    if (document.contains("remarks") && !document.value("remarks").isString())
        return std::unexpected(QStringLiteral("Xray remarks must be a string."));
    for (const auto &key : {"log", "dns", "routing", "policy", "stats", "observatory", "burstObservatory", "version"})
        if (document.contains(key) && !document.value(key).isObject())
            return std::unexpected(QStringLiteral("An Xray configuration section has the wrong JSON type."));
    if (!document.value("outbounds").isArray() || document.value("outbounds").toArray().isEmpty()
        || (document.contains("inbounds") && !document.value("inbounds").isArray()))
        return std::unexpected(QStringLiteral("Xray requires a nonempty outbounds array and optional inbounds array."));
    const auto log = document.value("log").toObject();
    if (!allowedKeys(log, {"access", "error", "loglevel", "dnsLog", "maskAddress"}))
        return std::unexpected(QStringLiteral("Unsupported Xray logging option."));
    for (const auto &key : {"access", "error"})
        if (log.contains(key) && log.value(key) != QStringLiteral("none") && log.value(key) != QStringLiteral(""))
            return std::unexpected(QStringLiteral("Xray log file paths are disabled."));
    if (const auto error = inspect(document); !error.isEmpty())
        return std::unexpected(error);
    if (const auto local = listeners(document); !local)
        return std::unexpected(local.error());
    static const QSet<QString> protocols{"vless", "vmess", "trojan", "shadowsocks", "socks", "http",
                                          "freedom", "blackhole", "dns", "loopback"};
    for (const auto &entry : document.value("outbounds").toArray()) {
        const auto outbound = entry.toObject();
        if (!protocols.contains(outbound.value("protocol").toString()))
            return std::unexpected(QStringLiteral("Unsupported or missing Xray outbound protocol."));
        if (!allowedKeys(outbound, {"tag", "protocol", "settings", "streamSettings", "proxySettings",
                                    "sendThrough", "targetStrategy", "mux"}))
            return std::unexpected(QStringLiteral("Unsupported Xray outbound field."));
        for (const auto &key : {"settings", "streamSettings", "proxySettings", "mux"})
            if (outbound.contains(key) && !outbound.value(key).isObject())
                return std::unexpected(QStringLiteral("Xray outbound settings must be JSON objects."));
        const auto stream = outbound.value("streamSettings").toObject();
        if (!allowedKeys(stream, {"address", "port", "method", "network", "security", "finalmask",
                                  "tlsSettings", "realitySettings", "rawSettings", "tcpSettings",
                                  "xhttpSettings", "splithttpSettings", "kcpSettings", "grpcSettings",
                                  "wsSettings", "httpupgradeSettings", "hysteriaSettings", "masqueSettings", "sockopt"}))
            return std::unexpected(QStringLiteral("Unsupported Xray stream settings field."));

    }
    return Profile{document.value("remarks").toString(QStringLiteral("Xray profile")), document};
}

std::expected<ProxyConfiguration, QString> xrayProxyConfig(const Profile &profile,
                                                           const QHostAddress &address, int port)
{
    const auto checked = parseXray(profile.outbound);
    if (!checked)
        return std::unexpected(checked.error());
    if (!address.isLoopback() || !address.scopeId().isEmpty() || port < 1024 || port > 65535)
        return std::unexpected(QStringLiteral("Set a loopback address and a proxy port from 1024 to 65535."));
    auto document = checked->outbound;
    auto endpoints = *listeners(document);
    if (endpoints.isEmpty()) {
        auto inbounds = QJsonArray{};
        if (port == 65535)
            return std::unexpected(QStringLiteral("Xray needs two proxy ports. Set the base port below 65535."));
        // Absent inbounds have no routing tag to preserve. Use untagged listeners.
        inbounds.append(QJsonObject{{"listen", address.toString()}, {"port", port},
                                    {"protocol", "socks"}, {"settings", QJsonObject{{"auth", "noauth"}}}});
        inbounds.append(QJsonObject{{"listen", address.toString()}, {"port", port + 1}, {"protocol", "http"}});
        document.insert("inbounds", inbounds);
        endpoints = *listeners(document);
    }
    // Keep diagnostics on the private process channel and ensure a startup marker.
    auto log = document.value("log").toObject();
    log.insert("error", "");
    log.insert("access", "none");
    log.insert("loglevel", "warning");
    document.insert("log", log);
    return ProxyConfiguration{document, endpoints};
}
}
