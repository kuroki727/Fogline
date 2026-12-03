#include "protocols/parser.hpp"

#include <algorithm>
#include <QHostAddress>
#include <QMap>
#include <QJsonDocument>
#include <QSet>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>

namespace fogline {
namespace {
std::expected<Profile, QString> parseVmess(const QString &input)
{
    using namespace Qt::StringLiterals;
    const auto encoded = input.mid(8).toLatin1();
    auto decoded = QByteArray::fromBase64Encoding(encoded, QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded)
        decoded = QByteArray::fromBase64Encoding(encoded, QByteArray::Base64UrlEncoding
            | QByteArray::AbortOnBase64DecodingErrors);
    const auto json = QJsonDocument::fromJson(decoded.decoded).object();
    const QSet<QString> fields{"v", "ps", "add", "port", "id", "aid", "scy", "net", "type",
        "host", "path", "tls", "sni", "alpn", "fp"};
    for (auto item = json.begin(); item != json.end(); ++item)
        if (!fields.contains(item.key()))
            return std::unexpected(u"Unsupported VMess option."_s);
    const auto value = [&json](const QString &key, const QString &fallback = {}) {
        return json.value(key).toVariant().toString().isEmpty() ? fallback : json.value(key).toVariant().toString();
    };
    bool portOk = false;
    bool alterOk = false;
    const auto port = value("port").toInt(&portOk);
    const auto alterId = value("aid", "0").toInt(&alterOk);
    const auto security = value("scy", "auto");
    const auto tls = value("tls", "none");
    const auto net = value("net", "tcp");
    if (!decoded || value("v") != "2" || !portOk || port < 1 || port > 65535
        || !alterOk || alterId != 0 || !QStringList{"auto", "none", "aes-128-gcm", "chacha20-poly1305", "zero"}.contains(security)
        || (tls != "tls" && tls != "none") || value("type", "none") != "none")
        return std::unexpected(u"Expected a VMess v2 profile with AEAD and supported transport settings."_s);
    QUrl url;
    url.setScheme("vless");
    url.setHost(value("add"));
    url.setPort(port);
    url.setUserName(value("id"));
    url.setFragment(value("ps"), QUrl::DecodedMode);
    QUrlQuery query;
    query.addQueryItem("type", net);
    query.addQueryItem("security", tls);
    for (const auto &key : QStringList{"sni", "alpn", "fp", "host", "path"}) {
        const auto text = value(key);
        if (!text.isEmpty())
            query.addQueryItem(net == "grpc" && key == "path" ? "serviceName" : key,
                               QString::fromLatin1(QUrl::toPercentEncoding(text)));
    }
    url.setQuery(query);
    auto profile = parseVless(url.toString(QUrl::FullyEncoded));
    if (!profile)
        return profile;
    profile->outbound.insert("type", "vmess");
    profile->outbound.insert("security", security);
    profile->outbound.insert("alter_id", alterId);
    return profile;
}
}
std::expected<Profile, QString> parseProfile(const QString &input)
{
    using namespace Qt::StringLiterals;
    if (input.size() > 8192)
        return std::unexpected(u"The link exceeds 8192 characters."_s);
    const auto link = input.trimmed();
    if (link.startsWith("vmess://", Qt::CaseInsensitive))
        return parseVmess(link);
    const QUrl url(link, QUrl::StrictMode);
    if (url.scheme() == "vless")
        return parseVless(input);
    const auto scheme = url.scheme();
    const auto host = url.host();
    const auto server = QHostAddress(host).isNull() ? QString::fromLatin1(QUrl::toAce(host)) : host;
    if (!url.isValid() || server.isEmpty() || host.contains('%') || (!url.path().isEmpty() && url.path() != "/"))
        return std::unexpected(u"Expected a valid server URI."_s);

    QMap<QString, QString> options;
    for (const auto &[name, value] : QUrlQuery(url).queryItems(QUrl::FullyDecoded)) {
        if (options.contains(name) || value.contains(QChar::Null) || value.contains(QChar::ReplacementCharacter))
            return std::unexpected(u"Duplicate or invalid URI option."_s);
        options.insert(name, value);
    }
    const auto take = [&options](const QString &key, const QString &fallback = {}) {
        return options.contains(key) ? options.take(key) : fallback;
    };
    const auto user = url.userName(QUrl::FullyDecoded);
    const auto password = url.password(QUrl::FullyDecoded);
    const auto credentialsValid = [](const QString &text) {
        return !std::ranges::any_of(text, [](QChar c) { return c.category() == QChar::Other_Control || c == QChar::ReplacementCharacter; });
    };
    if (!credentialsValid(user) || !credentialsValid(password))
        return std::unexpected(u"Credentials contain control characters."_s);

    auto port = url.port();
    QJsonObject outbound{{"server", server}};
    QJsonObject tls;
    if (scheme == "trojan" || scheme == "hy2" || scheme == "hysteria2" || scheme == "tuic") {
        port = url.port(443);
        if (user.isEmpty())
            return std::unexpected(u"This protocol requires credentials."_s);
        tls.insert("enabled", true);
        const auto sni = take("sni");
        if (!sni.isEmpty()) {
            const auto ace = QUrl::toAce(sni);
            if (ace.isEmpty())
                return std::unexpected(u"Invalid TLS server name."_s);
            tls.insert("server_name", QString::fromLatin1(ace));
        }
        const auto allowInsecure = take("allowInsecure", "0");
        const auto insecure = take("insecure", "0");
        if (allowInsecure != "0" || insecure != "0")
            return std::unexpected(u"Disabling TLS certificate validation is unsupported."_s);
        if (scheme == "tuic") {
            if (QUuid(user).isNull() || password.isEmpty())
                return std::unexpected(u"TUIC requires a UUID and password."_s);
            outbound.insert("type", "tuic");
            outbound.insert("uuid", QUuid(user).toString(QUuid::WithoutBraces));
            outbound.insert("password", password);
            const auto congestion = take("congestion_control");
            if (!congestion.isEmpty()) {
                if (!QStringList{"cubic", "new_reno", "bbr"}.contains(congestion))
                    return std::unexpected(u"Unsupported TUIC congestion control."_s);
                outbound.insert("congestion_control", congestion);
            }
        } else {
            if (!password.isEmpty())
                return std::unexpected(u"Percent-encode colons in the password."_s);
            outbound.insert("type", scheme == "trojan" ? "trojan" : "hysteria2");
            outbound.insert("password", user);
            if (scheme == "trojan" && take("type", "tcp") != "tcp")
                return std::unexpected(u"This Trojan importer supports TCP transport."_s);
        }
    } else if (scheme == "socks5" || scheme == "socks" || scheme == "http" || scheme == "https") {
        const bool socks = scheme == "socks5" || scheme == "socks";
        port = url.port(socks ? 1080 : scheme == "https" ? 443 : 80);
        if (user.isEmpty() != password.isEmpty())
            return std::unexpected(u"Provide both proxy username and password."_s);
        outbound.insert("type", socks ? "socks" : "http");
        if (socks)
            outbound.insert("version", "5");
        if (!user.isEmpty()) {
            outbound.insert("username", user);
            outbound.insert("password", password);
        }
        if (scheme == "https")
            tls.insert("enabled", true);
    } else if (scheme == "ss") {
        auto method = user;
        auto secret = password;
        if (password.isEmpty()) {
            const auto decoded = QByteArray::fromBase64Encoding(user.toLatin1(), QByteArray::Base64UrlEncoding
                | QByteArray::AbortOnBase64DecodingErrors);
            const auto standard = QByteArray::fromBase64Encoding(user.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
            const auto value = QString::fromUtf8(decoded ? decoded.decoded : standard.decoded);
            const auto delimiter = value.indexOf(':');
            if (delimiter < 0)
                return std::unexpected(u"Invalid Shadowsocks SIP002 credentials."_s);
            method = value.left(delimiter);
            secret = value.mid(delimiter + 1);
        }
        if (!QStringList{"aes-128-gcm", "aes-256-gcm", "chacha20-ietf-poly1305"}.contains(method)
            || secret.isEmpty() || !credentialsValid(secret) || secret.contains(QChar::ReplacementCharacter))
            return std::unexpected(u"Expected supported Shadowsocks AEAD credentials."_s);
        outbound.insert("type", "shadowsocks");
        outbound.insert("method", method);
        outbound.insert("password", secret);
    } else {
        return std::unexpected(u"Unsupported protocol URI."_s);
    }

    if (!options.isEmpty())
        return std::unexpected(u"Unsupported or misplaced URI options."_s);
    if (port < 1 || port > 65535)
        return std::unexpected(u"Invalid server port."_s);
    outbound.insert("server_port", port);
    if (!tls.isEmpty())
        outbound.insert("tls", tls);
    auto name = url.fragment(QUrl::FullyDecoded).simplified().left(160);
    return Profile{name.isEmpty() ? host : name, outbound};
}
}
