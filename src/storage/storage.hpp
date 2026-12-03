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
};

struct Store {
    Settings settings;
    QJsonArray profiles;
    QString selected;
    QString error;
    bool keyring = false;
};

QString runtimeDirectory();
Store loadStore();
QString saveProfiles(const QJsonArray &profiles, const QString &selected, bool keyring);
QString saveSettings(const Settings &settings);
}
