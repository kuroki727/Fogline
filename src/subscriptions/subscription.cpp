#include "subscriptions/subscription.hpp"
#include "protocols/parser.hpp"
#include "core/xray_config.hpp"

#include <algorithm>
#include <QSet>
#include <QUrl>
#include <QUrlQuery>
#include <QJsonDocument>
#include <QHash>
#include <QStringDecoder>
#include <QUuid>

namespace fogline {
namespace {
std::expected<QList<Profile>, QString> parseJson(const QByteArray &data)
{
    using namespace Qt::StringLiterals;
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(data, &error);
    if (error.error != QJsonParseError::NoError)
        return std::unexpected(u"Invalid JSON at byte %1."_s.arg(error.offset));
    const auto entries = document.isArray() ? document.array() : QJsonArray{document.object()};
    if (entries.isEmpty() || entries.size() > 2000)
        return std::unexpected(u"Expected between 1 and 2000 JSON configurations."_s);
    QList<Profile> xray;
    bool nativeSingBox = false;
    for (const auto &entry : entries) {
        const auto object = entry.toObject();
        const auto outbounds = object.value("outbounds").toArray();
        if (outbounds.isEmpty())
            return std::unexpected(u"Every JSON configuration needs a nonempty outbounds array."_s);
        if (outbounds.first().toObject().contains("type") && !outbounds.first().toObject().contains("protocol")) {
            nativeSingBox = true;
            continue;
        }
        auto profile = parseXray(object);
        if (!profile)
            return std::unexpected(profile.error());
        xray.append(std::move(*profile));
    }
    if (!nativeSingBox)
        return xray;
    if (document.isArray())
        return std::unexpected(u"JSON arrays must contain full Xray configurations."_s);
    const auto outbounds = document.object().value("outbounds").toArray();
    QList<Profile> profiles;
    QSet<QByteArray> seen;
    for (const auto &entry : outbounds) {
        const auto item = entry.toObject();
        const auto type = item.value("type").toString();
        if (QStringList{"direct", "block", "selector", "urltest", "dns"}.contains(type))
            continue;
        QSet<QString> allowed{"type", "tag", "server", "server_port"};
        QUrl url;
        url.setHost(item.value("server").toString());
        const int port = item.value("server_port").toInt(-1);
        if (port < 1 || port > 65535)
            return std::unexpected(u"JSON outbound has an invalid port."_s);
        url.setPort(port);
        url.setFragment(item.value("tag").toString(), QUrl::DecodedMode);
        QUrlQuery query;
        if (type == "vless") {
            allowed.unite({"uuid", "flow", "tls"});
            url.setScheme("vless");
            url.setUserName(item.value("uuid").toString(), QUrl::DecodedMode);
            if (item.contains("flow"))
                query.addQueryItem("flow", item.value("flow").toString());
        } else if (type == "trojan" || type == "hysteria2" || type == "tuic") {
            allowed.unite({"password", "tls"});
            url.setScheme(type);
            if (type == "tuic") {
                allowed.insert("uuid");
                url.setUserName(item.value("uuid").toString(), QUrl::DecodedMode);
                url.setPassword(item.value("password").toString(), QUrl::DecodedMode);
            } else {
                url.setUserName(item.value("password").toString(), QUrl::DecodedMode);
            }
        } else if (type == "http" || type == "socks") {
            allowed.unite({"username", "password"});
            if (type == "socks") {
                allowed.insert("version");
                if (item.value("version").toString("5") != "5")
                    return std::unexpected(u"Only SOCKS5 JSON outbounds are supported."_s);
            }
            url.setScheme(type);
            url.setUserName(item.value("username").toString(), QUrl::DecodedMode);
            url.setPassword(item.value("password").toString(), QUrl::DecodedMode);
        } else if (type == "shadowsocks") {
            allowed.unite({"method", "password"});
            url.setScheme("ss");
            url.setUserName(item.value("method").toString(), QUrl::DecodedMode);
            url.setPassword(item.value("password").toString(), QUrl::DecodedMode);
        } else {
            return std::unexpected(u"Unsupported JSON outbound protocol."_s);
        }
        for (auto field = item.begin(); field != item.end(); ++field)
            if (!allowed.contains(field.key()))
                return std::unexpected(u"Unsupported JSON outbound option."_s);
        if (item.contains("tls")) {
            const auto tls = item.value("tls").toObject();
            for (auto field = tls.begin(); field != tls.end(); ++field)
                if (field.key() != "enabled" && field.key() != "server_name")
                    return std::unexpected(u"Unsupported JSON TLS option."_s);
            if (!tls.value("enabled").toBool())
                return std::unexpected(u"Expected explicitly enabled TLS in JSON outbound."_s);
            if (type == "vless")
                query.addQueryItem("security", "tls");
            if (tls.contains("server_name"))
                query.addQueryItem("sni", tls.value("server_name").toString());
        } else if (type == "trojan" || type == "hysteria2" || type == "tuic") {
            return std::unexpected(u"This JSON outbound requires explicit TLS."_s);
        }
        url.setQuery(query);
        auto profile = parseProfile(url.toString(QUrl::FullyEncoded));
        if (!profile)
            return std::unexpected(profile.error());
        const auto key = QJsonDocument(profile->outbound).toJson(QJsonDocument::Compact);
        if (!seen.contains(key)) {
            seen.insert(key);
            profiles.append(std::move(*profile));
        }
        if (profiles.size() > 2000)
            return std::unexpected(u"Subscription exceeds 2000 profiles."_s);
    }
    if (profiles.isEmpty())
        return std::unexpected(u"No supported JSON outbounds."_s);
    return profiles;
}
}
std::expected<QList<Profile>, QString> parseSubscription(const QByteArray &body)
{
    using namespace Qt::StringLiterals;
    if (body.isEmpty() || body.size() > maxSubscriptionBytes)
        return std::unexpected(u"Empty or oversized subscription."_s);
    auto data = body.trimmed();
    if (data.startsWith("\xef\xbb\xbf"))
        data.remove(0, 3);
    if (!data.contains("://") && !data.startsWith('{') && !data.startsWith('[')) {
        QByteArray encoded;
        encoded.reserve(data.size());
        for (const char ch : data) {
            if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n')
                encoded.append(ch);
        }
        auto decoded = QByteArray::fromBase64Encoding(encoded, QByteArray::AbortOnBase64DecodingErrors);
        if (!decoded)
            decoded = QByteArray::fromBase64Encoding(encoded, QByteArray::Base64UrlEncoding
                | QByteArray::AbortOnBase64DecodingErrors);
        if (!decoded)
            return std::unexpected(u"Expected a URI list or Base64 subscription."_s);
        data = std::move(decoded.decoded);
    }
    if (data.startsWith("\xef\xbb\xbf"))
        data.remove(0, 3);
    if (data.trimmed().startsWith('{') || data.trimmed().startsWith('['))
        return parseJson(data);
    QStringDecoder decoder(QStringDecoder::Utf8, QStringConverter::Flag::Stateless);
    const QString decoded = decoder(data);
    if (decoder.hasError())
        return std::unexpected(u"Subscription must contain valid UTF-8."_s);
    QList<Profile> profiles;
    QSet<QByteArray> seen;
    const auto lines = decoded.split('\n');
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const auto line = lines.at(i).trimmed();
        if (line.isEmpty() || line.startsWith('#'))
            continue;
        auto profile = parseProfile(line);
        if (!profile)
            return std::unexpected(u"Line %1: %2"_s.arg(i + 1).arg(profile.error()));
        const auto identity = QJsonDocument(profile->outbound).toJson(QJsonDocument::Compact);
        if (!seen.contains(identity)) {
            seen.insert(identity);
            profiles.append(std::move(*profile));
        }
        if (profiles.size() > 2000)
            return std::unexpected(u"Subscription exceeds 2000 profiles."_s);
    }
    if (profiles.isEmpty())
        return std::unexpected(u"No supported profiles in the subscription."_s);
    return profiles;
}

QJsonObject subscriptionUsage(const QByteArray &header)
{
    QJsonObject usage;
    for (auto item : header.split(';')) {
        const auto equals = item.indexOf('=');
        if (equals < 0)
            continue;
        const auto name = item.left(equals).trimmed();
        if (name != "upload" && name != "download" && name != "total" && name != "expire")
            continue;
        const auto value = item.mid(equals + 1).trimmed();
        bool valid = false;
        const auto number = value.toULongLong(&valid);
        if (valid && !value.isEmpty() && std::ranges::all_of(value, [](char c) { return c >= '0' && c <= '9'; }))
            usage.insert(QString::fromLatin1(name), QString::number(number));
    }
    return usage;
}

QJsonArray replaceGroup(const QJsonArray &old, const QString &group, const QList<Profile> &profiles)
{
    QJsonArray result;
    QHash<QByteArray, QJsonObject> previous;
    for (const auto &entry : old) {
        const auto item = entry.toObject();
        if (item.value("subscription") == group)
            previous.insert(QJsonDocument(item.value("outbound").toObject()).toJson(QJsonDocument::Compact), item);
        else
            result.append(item);
    }
    for (const auto &profile : profiles) {
        const auto key = QJsonDocument(profile.outbound).toJson(QJsonDocument::Compact);
        auto item = previous.take(key);
        if (item.isEmpty()) {
            item = QJsonObject{{"id", QUuid::createUuid().toString(QUuid::WithoutBraces)},
                {"subscription", group}, {"name", profile.name}, {"outbound", profile.outbound}};
        }
        result.append(item);
    }
    return result;
}
}
