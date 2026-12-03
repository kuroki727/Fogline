#include "subscriptions/manager.hpp"

#include <QFile>
#include <QFileInfo>
#include <QNetworkReply>
#include <QTimer>
#include <QFutureWatcher>
#include <QtConcurrent>
#include <memory>

namespace fogline {
namespace {
SubscriptionResult parse(const QByteArray &body, const QByteArray &header = {})
{
    auto profiles = parseSubscription(body);
    if (!profiles)
        return {{}, {}, profiles.error()};
    return {std::move(*profiles), subscriptionUsage(header), {}};
}
}

bool SubscriptionManager::validUrl(const QUrl &url)
{
    return url.isValid() && (url.scheme() == "https" || url.scheme() == "http")
        && !url.host().isEmpty() && url.userInfo().isEmpty() && !url.hasFragment();
}

SubscriptionResult SubscriptionManager::readFile(const QString &path)
{
    if (!QFileInfo(path).isFile())
        return {{}, {}, tr("Choose a regular file.")};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {{}, {}, tr("Could not read the import file.")};
    return parse(file.read(maxSubscriptionBytes + 1));
}

void SubscriptionManager::fetch(const QUrl &url)
{
    if (!validUrl(url)) {
        emit finished({{}, {}, tr("Expected an HTTP or HTTPS subscription URL without userinfo or a fragment.")});
        return;
    }
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    request.setMaximumRedirectsAllowed(3);
    request.setTransferTimeout(10000);
    auto *reply = network_.get(request);
    reply->setReadBufferSize(65536);
    auto *deadline = new QTimer(reply);
    deadline->setSingleShot(true);
    deadline->start(20000);
    connect(deadline, &QTimer::timeout, reply, &QNetworkReply::abort);
    auto data = std::make_shared<QByteArray>();
    const auto drain = [reply, data] {
        data->append(reply->read(maxSubscriptionBytes + 1 - data->size()));
        if (data->size() > maxSubscriptionBytes && reply->isRunning())
            reply->abort();
    };
    connect(reply, &QNetworkReply::readyRead, this, drain);
    connect(reply, &QNetworkReply::finished, this, [this, reply, data, drain, deadline] {
        deadline->stop();
        drain();
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto header = reply->rawHeader("Subscription-Userinfo");
        reply->deleteLater();
        if (data->size() > maxSubscriptionBytes) {
            emit finished({{}, {}, tr("Subscription response exceeds 2 MiB.")});
        } else if (reply->error() != QNetworkReply::NoError || status < 200 || status >= 300) {
            emit finished({{}, {}, tr("Subscription download failed (network code %1, HTTP %2).")
                                       .arg(int(reply->error())).arg(status)});
        } else {
            auto *watcher = new QFutureWatcher<SubscriptionResult>(this);
            connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
                auto result = watcher->result();
                watcher->deleteLater();
                emit finished(std::move(result));
            });
            watcher->setFuture(QtConcurrent::run([data, header] { return parse(*data, header); }));
        }
    });
}
}
