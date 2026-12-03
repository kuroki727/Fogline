#pragma once
#include "subscriptions/subscription.hpp"
#include <QNetworkAccessManager>
#include <QUrl>

namespace fogline {
struct SubscriptionResult {
    QList<Profile> profiles;
    QJsonObject usage;
    QString error;
};

class SubscriptionManager : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    static bool validUrl(const QUrl &url);
    static SubscriptionResult readFile(const QString &path);
    void fetch(const QUrl &url);

signals:
    void finished(fogline::SubscriptionResult result);

private:
    QNetworkAccessManager network_;
};
}
