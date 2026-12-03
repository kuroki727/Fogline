#pragma once

#include <QJsonObject>
#include <QString>
#include <expected>

namespace fogline {
struct Profile {
    QString name;
    QJsonObject outbound;
};

std::expected<Profile, QString> parseVless(const QString &input);
}
