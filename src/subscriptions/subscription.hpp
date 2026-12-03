#pragma once
#include "protocols/vless.hpp"

#include <QJsonArray>
#include <QList>

namespace fogline {
inline constexpr qsizetype maxSubscriptionBytes = 2 * 1024 * 1024;
std::expected<QList<Profile>, QString> parseSubscription(const QByteArray &body);
QJsonObject subscriptionUsage(const QByteArray &header);
QJsonArray replaceGroup(const QJsonArray &old, const QString &group, const QList<Profile> &profiles);
}
