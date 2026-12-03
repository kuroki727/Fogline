#include "core/config.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QtTest>

using namespace fogline;

class ProtocolTests : public QObject {
    Q_OBJECT
private slots:
    void importsEncodedIpv6()
    {
        const auto profile = parseVless("vless://12345678-1234-1234-1234-123456789abc@[2001:db8::1]:443"
                                       "?security=tls&sni=example.org&type=ws&path=%2Fa%3Fx%3D%2B%26y"
                                       "&host=edge.example.org#%D0%A2%D0%B5%D1%81%D1%82");
        QVERIFY(profile.has_value());
        QCOMPARE(profile->name, QStringLiteral("Тест"));
        QCOMPARE(profile->outbound.value("server").toString(), "2001:db8::1");
        QCOMPARE(profile->outbound.value("tls").toObject().value("server_name").toString(), "example.org");
        const auto transport = profile->outbound.value("transport").toObject();
        QCOMPARE(transport.value("type").toString(), "ws");
        QCOMPARE(transport.value("path").toString(), "/a?x=+&y");
        QCOMPARE(transport.value("headers").toObject().value("Host").toString(), "edge.example.org");
    }

    void rejectsUnsupported_data()
    {
        QTest::addColumn<QString>("query");
        for (const auto *query : {"security=tls&security=none", "security=reality", "x=y",
             "security=tls&allowInsecure=1", "type=kcp", "type=grpc&mode=multi", "type=ws&path=%FF",
             "type=tcp&headerType=http", "flow=xtls-rprx-vision", "type=ws&host=%0DInjected", "type=%Gg"})
            QTest::newRow(query) << QString::fromLatin1(query);
    }

    void rejectsUnsupported()
    {
        QFETCH(QString, query);
        QVERIFY(!parseVless("vless://12345678-1234-1234-1234-123456789abc@example.org:443?" + query));
    }

    void rejectsMalformedAuthority()
    {
        QVERIFY(!parseVless("vless://invalid@example.org:443"));
        QVERIFY(!parseVless("vless://12345678-1234-1234-1234-123456789abc@example.org"));
        QVERIFY(!parseVless("vless://12345678-1234-1234-1234-123456789abc@example.org:443/path"));
    }

    void reality()
    {
        const auto profile = parseVless("vless://12345678-1234-1234-1234-123456789abc@example.org:443"
                                       "?security=reality&sni=example.org&flow=xtls-rprx-vision"
                                       "&pbk=AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAE&sid=abcd");
        QVERIFY(profile.has_value());
        const auto tls = profile->outbound.value("tls").toObject();
        QCOMPARE(tls.value("reality").toObject().value("short_id").toString(), "abcd");
        QCOMPARE(tls.value("utls").toObject().value("fingerprint").toString(), "chrome");
    }

    void generatesProxyOnly()
    {
        const auto profile = parseVless("vless://12345678-1234-1234-1234-123456789abc@example.org:443");
        QVERIFY(profile.has_value());
        QVERIFY(!proxyConfig(*profile, QHostAddress::Any, 2080));
        QVERIFY(!proxyConfig(*profile, QHostAddress::LocalHost, 80));
        const auto config = proxyConfig(*profile, QHostAddress::LocalHostIPv6, 2080);
        QVERIFY(config.has_value());
        const auto inbound = config->value("inbounds").toArray().first().toObject();
        QCOMPARE(inbound.value("type").toString(), "mixed");
        QCOMPARE(inbound.value("listen").toString(), "::1");
        QCOMPARE(inbound.value("listen_port").toInt(), 2080);
        QCOMPARE(config->value("route").toObject().value("final").toString(), "proxy");
        const auto outbounds = config->value("outbounds").toArray();
        QCOMPARE(outbounds.size(), 1);
        QCOMPARE(outbounds.first().toObject().value("type").toString(), "vless");
    }

    void checksConfigWithInstalledCore_data()
    {
        QTest::addColumn<QString>("query");
        QTest::newRow("tcp") << QString{};
        QTest::newRow("tls-ws") << QStringLiteral("?security=tls&type=ws&path=%2Fvless");
        QTest::newRow("tls-grpc") << QStringLiteral("?security=tls&type=grpc&serviceName=test");
        QTest::newRow("tls-httpupgrade") << QStringLiteral("?security=tls&type=httpupgrade&path=%2Fupgrade");
        QTest::newRow("reality") << QStringLiteral("?security=reality&sni=example.org&flow=xtls-rprx-vision"
                                                  "&pbk=AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAE&sid=abcd");
    }

    void checksConfigWithInstalledCore()
    {
        QFETCH(QString, query);
        const auto executable = QStandardPaths::findExecutable("sing-box");
        if (executable.isEmpty())
            QSKIP("Install sing-box 1.12+ on PATH to validate the generated JSON with the real core.");
        if (query.startsWith("?security=reality")) {
            QProcess version;
            version.start(executable, {"version"});
            QVERIFY(version.waitForFinished(3000));
            QCOMPARE(version.exitCode(), 0);
            if (!version.readAllStandardOutput().contains("with_utls"))
                QSKIP("This sing-box build does not include uTLS support for Reality.");
        }
        const auto profile = parseVless("vless://12345678-1234-1234-1234-123456789abc@example.org:443" + query);
        QVERIFY(profile.has_value());
        const auto config = proxyConfig(*profile, QHostAddress::LocalHost, 2080);
        QVERIFY(config.has_value());
        QTemporaryFile file;
        QVERIFY(file.open());
        const auto data = QJsonDocument(*config).toJson();
        QCOMPARE(file.write(data), data.size());
        QVERIFY(file.flush());
        QProcess core;
        core.start(executable, {"check", "-c", file.fileName()});
        QVERIFY(core.waitForStarted(3000));
        QVERIFY(core.waitForFinished(8000));
        QCOMPARE(core.exitStatus(), QProcess::NormalExit);
        QVERIFY2(core.exitCode() == 0, core.readAllStandardError().constData());
    }
};

QTEST_APPLESS_MAIN(ProtocolTests)
#include "protocol_tests.moc"
