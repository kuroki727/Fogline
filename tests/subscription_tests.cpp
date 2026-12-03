#include "core/config.hpp"
#include "protocols/parser.hpp"
#include "subscriptions/subscription.hpp"
#include "subscriptions/manager.hpp"
#include "storage/storage.hpp"

#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>
#include <QScopeGuard>
#include <QtTest>

using namespace fogline;

class SubscriptionTests : public QObject {
    Q_OBJECT

private slots:
    void importsTextAndBase64()
    {
        const auto text = QByteArray("\xef\xbb\xbf\r\n# test\r\nsocks5://127.0.0.1:1080#%E6%A3%AE\r\n"
                                     "trojan://synthetic@example.test?sni=example.test\r\n");
        for (const auto &data : {text, text.toBase64(), text.toBase64(QByteArray::Base64UrlEncoding
                                                                    | QByteArray::OmitTrailingEquals)}) {
            const auto result = parseSubscription(data);
            QVERIFY(result.has_value());
            QCOMPARE(result->size(), 2);
            QCOMPARE(result->first().name, QStringLiteral("森"));
        }
        QVERIFY(!parseSubscription("!!!"));
        QVERIFY(!parseSubscription("socks5://127.0.0.1:1080\ninvalid"));
        QVERIFY(!parseSubscription("socks5://127.0.0.1:1080#\xff"));
        QVERIFY(!parseSubscription(QByteArray(maxSubscriptionBytes + 1, 'a')));
    }

    void convertsOnlySupportedJsonFields()
    {
        const auto result = parseSubscription(R"({
            "inbounds":[{"type":"tun"}],
            "outbounds":[{"type":"direct"},{"type":"socks","tag":"Local",
                         "server":"127.0.0.1","server_port":1080,"version":"5"}]})");
        QVERIFY(result.has_value());
        QCOMPARE(result->size(), 1);
        QCOMPARE(result->first().name, "Local");
        QVERIFY(!result->first().outbound.contains("inbounds"));
        QVERIFY(!parseSubscription(R"({"outbounds":[{"type":"socks","server":"127.0.0.1",
                                                    "server_port":1080,"detour":"secret"}]})"));
    }

    void metadataAndRefresh()
    {
        const auto usage = subscriptionUsage(" upload=9007199254740993; download=+1; total=400; expire=-1 ");
        QCOMPARE(usage.value("upload").toString(), "9007199254740993");
        QCOMPARE(usage.value("total").toString(), "400");
        QVERIFY(!usage.contains("expire"));
        QVERIFY(!usage.contains("download"));

        const auto parsed = parseSubscription("socks5://127.0.0.1:1080#Provider");
        QVERIFY(parsed.has_value());
        auto outbound = parsed->first().outbound;
        const QJsonArray existing{QJsonObject{{"id", "keep"}, {"subscription", "group"},
            {"favorite", true}, {"name", "User name"}, {"outbound", outbound}},
            QJsonObject{{"id", "manual"}}, QJsonObject{{"id", "drop"}, {"subscription", "group"}}};
        const auto updated = replaceGroup(existing, "group", *parsed);
        QCOMPARE(updated.size(), 2);
        QCOMPARE(updated.first().toObject().value("id").toString(), "manual");
        const auto preserved = updated.last().toObject();
        QCOMPARE(preserved.value("id").toString(), "keep");
        QCOMPARE(preserved.value("name").toString(), "User name");
        QVERIFY(preserved.value("favorite").toBool());
    }

    void catalogPersistsAsOnePrivateFile()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto oldData = qgetenv("XDG_DATA_HOME");
        const auto oldConfig = qgetenv("XDG_CONFIG_HOME");
        auto restore = qScopeGuard([&] {
            oldData.isNull() ? qunsetenv("XDG_DATA_HOME") : qputenv("XDG_DATA_HOME", oldData);
            oldConfig.isNull() ? qunsetenv("XDG_CONFIG_HOME") : qputenv("XDG_CONFIG_HOME", oldConfig);
        });
        QCoreApplication::setApplicationName("fogline-catalog-test");
        qputenv("XDG_DATA_HOME", QFile::encodeName(directory.path()));
        qputenv("XDG_CONFIG_HOME", QFile::encodeName(directory.path()));
        const QJsonArray profiles{QJsonObject{{"id", "sample"}, {"subscription", "group"}}};
        const QJsonArray subscriptions{QJsonObject{{"id", "group"}, {"url", "https://example.test/fixture"}}};
        QCOMPARE(saveProfiles(profiles, "sample", subscriptions, false), QString{});
        const auto stored = loadStore();
        QCOMPARE(stored.error, QString{});
        QCOMPARE(stored.profiles, profiles);
        QCOMPARE(stored.subscriptions, subscriptions);
        QCOMPARE(stored.selected, "sample");
        const auto path = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/profiles.json";
        QVERIFY(!(QFile::permissions(path) & (QFileDevice::ReadGroup | QFileDevice::ReadOther)));
    }

    void downloadsLoopbackSubscription()
    {
        QTcpServer server;
        if (!server.listen(QHostAddress::LocalHost))
            QSKIP("Loopback TCP unavailable.");
        connect(&server, &QTcpServer::newConnection, &server, [&server] {
            auto *socket = server.nextPendingConnection();
            if (!socket)
                return;
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QTcpSocket::readyRead, socket, [socket] {
                if (!socket->peek(4096).contains("\r\n\r\n"))
                    return;
                socket->readAll();
                const QByteArray body = "socks5://127.0.0.1:1080";
                socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\n"
                    "Subscription-Userinfo: upload=1; download=2; total=100\r\nContent-Length: "
                    + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
        SubscriptionManager manager;
        QSignalSpy spy(&manager, &SubscriptionManager::finished);
        manager.fetch(QUrl(QStringLiteral("http://127.0.0.1:%1/fixture").arg(server.serverPort())));
        QTRY_COMPARE_WITH_TIMEOUT(spy.size(), 1, 15000);
        const auto result = spy.first().first().value<SubscriptionResult>();
        QCOMPARE(result.error, QString{});
        QCOMPARE(result.profiles.size(), 1);
        QCOMPARE(result.usage.value("download").toString(), "2");
    }

    void protocols_data()
    {
        QTest::addColumn<QString>("uri");
        QTest::addColumn<QString>("type");
        QTest::newRow("HTTP") << QString("http://test:fixture@[::1]:8080") << QString("http");
        QTest::newRow("HTTPS") << QString("https://example.test") << QString("http");
        QTest::newRow("SOCKS") << QString("socks5://127.0.0.1:1080") << QString("socks");
        QTest::newRow("Trojan") << QString("trojan://test%3Afixture@example.test?sni=example.test") << QString("trojan");
        QTest::newRow("Hysteria2") << QString("hy2://test%3Afixture@example.test") << QString("hysteria2");
        QTest::newRow("TUIC") << QString("tuic://12345678-1234-1234-1234-123456789abc:fixture@example.test")
                             << QString("tuic");
        QTest::newRow("Shadowsocks") << QString("ss://") + QString::fromLatin1(
            QByteArray("aes-128-gcm:fixture").toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals))
            + "@example.test:8388" << QString("shadowsocks");
        QTest::newRow("VMess") << QString("vmess://") + QString::fromLatin1(QByteArray(R"({
           "v":"2","ps":"fixture","add":"example.test","port":"443","id":"12345678-1234-1234-1234-123456789abc",
           "aid":"0","net":"ws","tls":"tls","path":"/vmess"})").toBase64()) << QString("vmess");
    }

    void protocols()
    {
        QFETCH(QString, uri);
        QFETCH(QString, type);
        const auto profile = parseProfile(uri);
        if (!profile)
            QFAIL(qPrintable(profile.error()));
        QCOMPARE(profile->outbound.value("type").toString(), type);
        const auto config = proxyConfig(*profile, QHostAddress::LocalHost, 2080);
        QVERIFY(config.has_value());
        const auto executable = QStandardPaths::findExecutable("sing-box");
        if (executable.isEmpty())
            QSKIP("sing-box is unavailable for JSON validation.");
        QTemporaryFile file;
        QVERIFY(file.open());
        const auto data = QJsonDocument(*config).toJson();
        QCOMPARE(file.write(data), data.size());
        QVERIFY(file.flush());
        QProcess core;
        core.start(executable, {"check", "--disable-color", "-c", file.fileName()});
        QVERIFY(core.waitForStarted(3000));
        QVERIFY(core.waitForFinished(8000));
        QCOMPARE(core.exitStatus(), QProcess::NormalExit);
        QVERIFY2(core.exitCode() == 0, core.readAllStandardError().constData());
    }

    void rejectsUnsupportedOptions()
    {
        QVERIFY(!parseProfile("vmess://not-json"));
        QVERIFY(!parseProfile("ss://unknown:pass@example.test:8388"));
        QVERIFY(!parseProfile("trojan://fixture@example.test?allowInsecure=1"));
        QVERIFY(!parseProfile("hysteria2://fixture@example.test?obfs=unknown"));
        QVERIFY(!parseProfile("tuic://invalid:fixture@example.test"));
        QVERIFY(!parseProfile("socks5://username@example.test"));
        QVERIFY(!parseProfile("https://example.test?unexpected=1"));
    }
};
QTEST_GUILESS_MAIN(SubscriptionTests)
#include "subscription_tests.moc"
