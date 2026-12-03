#include "protocols/vless.hpp"
#include "core/xray_config.hpp"
#include <QJsonDocument>

#include <QHostAddress>
#include <QJsonArray>
#include <QMap>
#include <QRegularExpression>
#include <QUrl>
#include <QUuid>

namespace fogline {
std::expected<Profile, QString> parseVless(const QString &input)
{
    if (input.size() > 8192)
        return std::unexpected(QStringLiteral("The link exceeds 8192 characters."));
    const QUrl url(input.trimmed(), QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != "vless" || url.host().isEmpty()
        || !url.password().isEmpty() || url.port() < 1 || url.port() > 65535
        || (!url.path().isEmpty() && url.path() != "/"))
        return std::unexpected(QStringLiteral("Expected vless://UUID@host:port with an optional query and name."));
    static const QRegularExpression uuidPattern(
        "^[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}$");
    if (!uuidPattern.match(url.userName()).hasMatch() || QUuid(url.userName()).isNull())
        return std::unexpected(QStringLiteral("The VLESS user ID must be a nonzero UUID."));

    QMap<QString, QString> params;
    for (const auto &entry : url.query(QUrl::FullyEncoded).split('&', Qt::SkipEmptyParts)) {
        const auto key = QUrl::fromPercentEncoding(entry.section('=', 0, 0).toLatin1());
        if (!entry.contains('=') || key.isEmpty() || params.contains(key))
            return std::unexpected(QStringLiteral("Malformed or repeated link parameter."));
        const auto decoded = QUrl::fromPercentEncoding(entry.section('=', 1).toLatin1());
        if (decoded.contains(QChar::ReplacementCharacter) || decoded.contains(QChar::Null))
            return std::unexpected(QStringLiteral("A link parameter contains invalid UTF-8 or a null character."));
        params.insert(key, decoded);
    }
    const auto value = [&params](const QString &key, const QString &fallback = {}) {
        return params.contains(key) ? params.take(key) : fallback;
    };
    const auto host = url.host();
    const auto server = QHostAddress(host).isNull() ? QString::fromLatin1(QUrl::toAce(host)) : host;
    if (server.isEmpty() || host.contains('%'))
        return std::unexpected(QStringLiteral("Invalid server hostname or IP address."));
    if (params.value("type") == "xhttp" || params.value("type") == "splithttp") {
        value("type");
        const auto mode = value("mode");
        if (!QStringList{"", "auto", "packet-up", "stream-up", "stream-one"}.contains(mode))
            return std::unexpected(QStringLiteral("Unsupported XHTTP mode."));
        const auto path = value("path", "/");
        const auto authority = value("host");
        if (!path.startsWith('/') || path.contains(QRegularExpression("[\\r\\n]"))
            || authority.contains(QRegularExpression("[\\s\\x00-\\x1f]")))
            return std::unexpected(QStringLiteral("Invalid XHTTP path or host."));
        QJsonObject xhttp{{"path", path}};
        if (!mode.isEmpty())
            xhttp.insert("mode", mode);
        if (!authority.isEmpty())
            xhttp.insert("host", authority);
        QJsonObject stream{{"network", "xhttp"}};
        for (const auto &field : {QStringLiteral("extra"), QStringLiteral("fm")}) {
            if (!params.contains(field))
                continue;
            const auto json = QJsonDocument::fromJson(value(field).toUtf8());
            if (!json.isObject())
                return std::unexpected(QStringLiteral("XHTTP extra and fm must contain JSON objects."));
            if (field == "extra")
                xhttp.insert(field, json.object());
            else
                stream.insert("finalmask", json.object());
        }
        stream.insert("xhttpSettings", xhttp);
        const auto security = value("security", "none");
        stream.insert("security", security);
        if (security == "reality") {
            const auto key = value("pbk");
            const auto sid = value("sid");
            const auto sni = value("sni");
            if (!QRegularExpression("^[A-Za-z0-9_-]{43}$").match(key).hasMatch()
                || !QRegularExpression("^(?:[0-9a-fA-F]{2}){0,8}$").match(sid).hasMatch()
                || QUrl::toAce(sni).isEmpty())
                return std::unexpected(QStringLiteral("Reality requires valid pbk, sni and optional hexadecimal sid."));
            QJsonObject reality{{"publicKey", key}, {"shortId", sid}, {"serverName", sni},
                                {"fingerprint", value("fp", "chrome")}, {"spiderX", value("spx", "/")}};
            if (params.contains("pqv"))
                reality.insert("mldsa65Verify", value("pqv"));
            stream.insert("realitySettings", reality);
        } else if (security == "tls") {
            QJsonObject tls;
            if (params.contains("sni"))
                tls.insert("serverName", value("sni"));
            if (params.contains("fp"))
                tls.insert("fingerprint", value("fp"));
            if (params.contains("alpn"))
                tls.insert("alpn", QJsonArray::fromStringList(value("alpn").split(',')));
            stream.insert("tlsSettings", tls);
        } else if (security != "none") {
            return std::unexpected(QStringLiteral("XHTTP security must be none, tls or reality."));
        }
        const auto encryption = value("encryption", "none");
        if (!value("flow").isEmpty())
            return std::unexpected(QStringLiteral("XHTTP VLESS links with flow are unsupported."));
        if (!params.isEmpty())
            return std::unexpected(QStringLiteral("Unsupported or misplaced XHTTP link parameter."));
        const QJsonObject user{{"id", url.userName().toLower()}, {"encryption", encryption}};
        const QJsonObject remote{{"address", server}, {"port", url.port()}, {"users", QJsonArray{user}}};
        const QJsonObject settings{{"vnext", QJsonArray{remote}}};
        const QJsonObject outbound{{"protocol", "vless"}, {"settings", settings}, {"streamSettings", stream}};
        const auto name = url.fragment(QUrl::FullyDecoded);
        return parseXray(QJsonObject{{"remarks", name.isEmpty() ? host : name},
                                     {"outbounds", QJsonArray{outbound}}});
    }
    QJsonObject outbound{{"type", "vless"}, {"server", server}, {"server_port", url.port()},
                         {"uuid", url.userName().toLower()}};
    if (value("encryption", "none") != "none")
        return std::unexpected(QStringLiteral("Only encryption=none is supported."));
    const auto packet = value("packetEncoding");
    if (!packet.isEmpty()) {
        if (packet != "xudp" && packet != "packetaddr")
            return std::unexpected(QStringLiteral("Unsupported packetEncoding."));
        outbound.insert("packet_encoding", packet);
    }
    const auto security = value("security", "none");
    const auto transport = value("type", "tcp");
    const auto flow = value("flow");
    if (!flow.isEmpty()) {
        if (flow != "xtls-rprx-vision" || security == "none"
            || (transport != "tcp" && transport != "raw"))
            return std::unexpected(QStringLiteral("Vision requires TLS or Reality over TCP."));
        outbound.insert("flow", flow);
    }
    if (security == "tls" || security == "reality") {
        QJsonObject tls{{"enabled", true}};
        const auto sni = value("sni");
        if (!sni.isEmpty()) {
            const auto ace = QUrl::toAce(sni);
            if (ace.isEmpty())
                return std::unexpected(QStringLiteral("Invalid TLS server name."));
            tls.insert("server_name", QString::fromLatin1(ace));
        }
        const auto alpn = value("alpn");
        if (!alpn.isEmpty())
            tls.insert("alpn", QJsonArray::fromStringList(alpn.split(',')));
        const auto fingerprint = value("fp", security == "reality" ? "chrome" : "");
        if (!fingerprint.isEmpty()) {
            const QStringList supported{"chrome", "firefox", "edge", "safari", "ios", "android", "random"};
            if (!supported.contains(fingerprint))
                return std::unexpected(QStringLiteral("Unsupported TLS fingerprint."));
            tls.insert("utls", QJsonObject{{"enabled", true}, {"fingerprint", fingerprint}});
        }
        if (security == "reality") {
            const auto key = value("pbk");
            const auto decoded = QByteArray::fromBase64Encoding(key.toLatin1(),
                QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
            static const QRegularExpression keyPattern("^[A-Za-z0-9_-]{43}$");
            const auto shortId = value("sid");
            static const QRegularExpression shortIdPattern("^(?:[0-9a-fA-F]{2}){0,8}$");
            if (!decoded || decoded.decoded.size() != 32 || !keyPattern.match(key).hasMatch()
                || !shortIdPattern.match(shortId).hasMatch() || sni.isEmpty())
                return std::unexpected(QStringLiteral("Reality requires valid pbk, sni and optional hexadecimal sid."));
            if (value("spx", "/") != "/")
                return std::unexpected(QStringLiteral("Custom Reality spider paths are unsupported."));
            tls.insert("reality", QJsonObject{{"enabled", true}, {"public_key", key}, {"short_id", shortId}});
        }
        outbound.insert("tls", tls);
    } else if (security != "none") {
        return std::unexpected(QStringLiteral("Unsupported security mode. Use none, tls or reality."));
    }

    if (transport == "tcp" || transport == "raw") {
        if (value("headerType", "none") != "none")
            return std::unexpected(QStringLiteral("TCP header obfuscation is unsupported."));
    } else if (transport == "ws" || transport == "httpupgrade" || transport == "grpc") {
        QJsonObject options{{"type", transport}};
        if (transport == "grpc") {
            const auto mode = value("mode", "gun");
            if (mode != "gun")
                return std::unexpected(QStringLiteral("Only gRPC gun mode is supported."));
            options.insert("service_name", value("serviceName"));
        } else {
            const auto path = value("path", "/");
            if (!path.startsWith('/') || path.contains(QRegularExpression("[\\r\\n]")))
                return std::unexpected(QStringLiteral("The transport path must start with /."));
            options.insert("path", path);
            const auto header = value("host");
            if (header.contains(QRegularExpression("[\\s\\x00-\\x1f]")))
                return std::unexpected(QStringLiteral("Invalid transport host."));
            if (!header.isEmpty()) {
                if (transport == "ws")
                    options.insert("headers", QJsonObject{{"Host", header}});
                else
                    options.insert("host", header);
            }
        }
        outbound.insert("transport", options);
    } else {
        return std::unexpected(QStringLiteral("Unsupported transport. Use TCP, WebSocket, HTTPUpgrade or gRPC."));
    }
    if (!params.isEmpty())
        return std::unexpected(QStringLiteral("Unsupported or misplaced VLESS link parameter."));
    auto name = url.fragment(QUrl::FullyDecoded).simplified().left(160);
    return Profile{name.isEmpty() ? host : name, outbound};
}
}
