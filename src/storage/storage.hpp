#pragma once

#include <QJsonArray>
#include <QString>

namespace fogline {
struct Settings {
    QString binary;
    QString bind = QStringLiteral("127.0.0.1");
    int port = 2080;
    QString probe = QStringLiteral("https://example.com/");
    QString theme = QStringLiteral("Roadside Night");
    bool animations = true;
    QString xrayBinary;
    QString coreChoice = QStringLiteral("auto");
};

struct Store {
    Settings settings;
    QJsonArray profiles;
    QJsonArray subscriptions;
    QString selected;
    QString error;
    bool keyring = false;
};

QString runtimeDirectory();
Store loadStore();
QString saveProfiles(const QJsonArray &profiles, const QString &selected, const QJsonArray &subscriptions, bool keyring);
QString saveSettings(const Settings &settings);
}
