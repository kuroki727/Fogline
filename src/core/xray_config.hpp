#pragma once

#include "protocols/vless.hpp"
#include <QHostAddress>
#include <QList>

namespace fogline {
enum class CoreKind { SingBox, Xray };
enum class ProxyProtocol { Socks5, Http };

struct ProxyEndpoint {
    ProxyProtocol protocol;
    QHostAddress address;
    quint16 port;
};

struct ProxyConfiguration {
    QJsonObject document;
    QList<ProxyEndpoint> endpoints;
};

CoreKind coreFor(const Profile &profile);
std::expected<Profile, QString> parseXray(const QJsonObject &document);
std::expected<ProxyConfiguration, QString> xrayProxyConfig(const Profile &profile,
                                                           const QHostAddress &address, int port);
}
