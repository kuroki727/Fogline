#include "core/config.hpp"
#include <QJsonArray>

namespace fogline {
std::expected<QJsonObject, QString> proxyConfig(const Profile &profile, const QHostAddress &address, int port)
{
    if (!address.isLoopback() || port < 1024 || port > 65535)
        return std::unexpected(QStringLiteral("Use a loopback address and a port from 1024 to 65535."));
    static const QStringList protocols{"vless", "vmess", "trojan", "shadowsocks", "hysteria2", "tuic", "socks", "http"};
    if (!protocols.contains(profile.outbound.value("type").toString()))
        return std::unexpected(QStringLiteral("Select a supported profile."));
    auto outbound = profile.outbound;
    outbound.insert("tag", "proxy");
    return QJsonObject{
        {"log", QJsonObject{{"level", "info"}, {"timestamp", false}}},
        {"dns", QJsonObject{{"servers", QJsonArray{QJsonObject{{"type", "local"}, {"tag", "system"}}}}}},
        {"inbounds", QJsonArray{QJsonObject{{"type", "mixed"}, {"tag", "local-proxy"},
                                           {"listen", address.toString()}, {"listen_port", port}}}},
        {"outbounds", QJsonArray{outbound}},
        {"route", QJsonObject{{"final", "proxy"}, {"default_domain_resolver", "system"}}}
    };
}
}
