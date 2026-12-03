#pragma once
#include "protocols/vless.hpp"
#include <QHostAddress>

namespace fogline {
std::expected<QJsonObject, QString> proxyConfig(const Profile &profile, const QHostAddress &address, int port);
}
