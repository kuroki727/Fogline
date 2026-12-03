#include "network/core_manager.hpp"
#include "subscriptions/manager.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QSslServer>
#include <QSslSocket>
#include <QSslKey>
#include <QNetworkReply>
#include <QNetworkProxy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QtTest>

using namespace fogline;

namespace {
QByteArray complexJson()
{
    QFile file(QStringLiteral(FOGLINE_TEST_DATA "/xray-complex.json"));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QJsonObject directConfig()
{
    return {{"outbounds", QJsonArray{QJsonObject{{"protocol", "freedom"}}}}};
}

QString executable()
{
    const auto explicitPath = qEnvironmentVariable("FOGLINE_TEST_XRAY");
    return explicitPath.isEmpty() ? QStandardPaths::findExecutable("xray") : explicitPath;
}

int command(const QString &program, const QStringList &arguments, const QByteArray &input = {})
{
    QProcess process;
    auto environment = QProcessEnvironment::systemEnvironment();
    const auto assets = QFileInfo(program).absolutePath();
    if (QFileInfo::exists(assets + "/geoip.dat"))
        environment.insert("XRAY_LOCATION_ASSET", assets);
    process.setProcessEnvironment(environment);
    process.start(program, arguments);
    if (!process.waitForStarted(4000))
        return -1;
    if (!input.isEmpty())
        process.write(input);
    process.closeWriteChannel();
    return process.waitForFinished(10000) && process.exitStatus() == QProcess::NormalExit
        ? process.exitCode() : -1;
}

QJsonObject withStream(QJsonObject document, const QJsonObject &stream)
{
    auto outbounds = document.value("outbounds").toArray();
    auto first = outbounds.first().toObject();
    first.insert("streamSettings", stream);
    outbounds.replace(0, first);
    document.insert("outbounds", outbounds);
    return document;
}
}

class XrayTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QVERIFY(runtime_.isValid());
        qputenv("XDG_RUNTIME_DIR", QFile::encodeName(runtime_.path()));
    }

    void formatsAndPreservation()
    {
        const auto data = complexJson();
        const auto document = QJsonDocument::fromJson(data).object();
        QVERIFY(!document.isEmpty());
        for (const auto &encoded : {data, data.toBase64(), "[" + data + "]",
                                    ("[" + data + "]").toBase64(QByteArray::Base64UrlEncoding)}) {
            const auto imported = parseSubscription(encoded);
            QVERIFY2(imported.has_value(), imported ? "" : qPrintable(imported.error()));
            QCOMPARE(imported->size(), 1);
            const auto &profile = imported->first();
            QCOMPARE(profile.name, QStringLiteral("Synthetic balanced XHTTP"));
            QCOMPARE(profile.outbound, document);
            QCOMPARE(selectCore(profile, "auto").value(), CoreKind::Xray);
            QVERIFY(!selectCore(profile, "sing-box"));
            const auto config = xrayProxyConfig(profile, QHostAddress::LocalHost, 2080);
            QVERIFY(config);
            for (const auto &key : {"inbounds", "outbounds", "routing", "dns", "burstObservatory"})
                QCOMPARE(config->document.value(key), document.value(key));
            QCOMPARE(config->endpoints.size(), 2);
            QCOMPARE(config->endpoints.first().port, 22080);
        }
        const auto file = SubscriptionManager::readFile(QStringLiteral(FOGLINE_TEST_DATA "/xray-complex.json"));
        QVERIFY(file.error.isEmpty());
        QCOMPARE(file.profiles.first().outbound, document);
        const auto profiles = parseSubscription("[" + data + "," + QJsonDocument(directConfig()).toJson() + "]");
        QVERIFY(profiles);
        QCOMPARE(profiles->size(), 2);
        const auto singBox = parseSubscription("socks5://127.0.0.1:1080");
        QVERIFY(singBox);
        QCOMPARE(selectCore(singBox->first(), "auto").value(), CoreKind::SingBox);
        QVERIFY(!selectCore(singBox->first(), "xray"));
        QVERIFY(!parseSubscription(QByteArray(maxSubscriptionBytes + 1, 'A')));
        QVERIFY(!parseSubscription("[{\"outbounds\":false}]"));
    }

    void xhttpUri()
    {
        const QByteArray uri = "vless://00000000-0000-4000-8000-000000000001@edge.example.test:443?"
            "type=xhttp&mode=packet-up&path=%2Ftransport&host=front.example.test&security=reality"
            "&sni=origin.example.test&pbk=CQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA&sid=1234"
            "&spx=%2Fsample&extra=%7B%22xmux%22%3A%7B%22maxConcurrency%22%3A%224-8%22%7D%7D#Fixture";
        const auto profiles = parseSubscription(uri);
        QVERIFY2(profiles.has_value(), profiles ? "" : qPrintable(profiles.error()));
        const auto stream = profiles->first().outbound.value("outbounds").toArray().first()
            .toObject().value("streamSettings").toObject();
        QCOMPARE(stream.value("network").toString(), QStringLiteral("xhttp"));
        QCOMPARE(stream.value("xhttpSettings").toObject().value("mode").toString(), QStringLiteral("packet-up"));
        QCOMPARE(stream.value("xhttpSettings").toObject().value("extra").toObject()
                     .value("xmux").toObject().value("maxConcurrency").toString(), QStringLiteral("4-8"));
        QCOMPARE(stream.value("realitySettings").toObject().value("spiderX").toString(), QStringLiteral("/sample"));
        QVERIFY(!parseSubscription(QByteArray(uri).replace("#Fixture", "&mode=bogus#Fixture")));
    }

    void policyRejectsUnsafeConfig()
    {
        const auto document = directConfig();
        for (const auto &override : QList<QJsonObject>{
            {{"api", QJsonObject{{"listen", "127.0.0.1:9999"}}}},
            {{"log", QJsonObject{{"error", "/tmp/secret-fixture"}}}},
            {{"dns", QJsonObject{{"servers", QJsonArray{"unix:///tmp/fixture"}}}}},
            {{"routing", QJsonObject{{"rules", QJsonArray{QJsonObject{{"domain", QJsonArray{"ext:../fixture:foo"}}}}}}}},
            {{"inbounds", QJsonArray{QJsonObject{{"protocol", "socks"}, {"listen", "0.0.0.0"}, {"port", 2080}}}}},
            {{"inbounds", QJsonArray{QJsonObject{{"protocol", "tun"}, {"listen", "127.0.0.1"}, {"port", 2080}}}}},
            {{"inbounds", QJsonArray{QJsonObject{{"protocol", "http"}, {"listen", "127.0.0.1"}, {"port", 2080},
                {"settings", QJsonObject{{"allowTransparent", true}}}}}}}
        }) {
            auto invalid = document;
            for (auto it = override.begin(); it != override.end(); ++it)
                invalid.insert(it.key(), it.value());
            const auto result = parseXray(invalid);
            QVERIFY(!result);
            QVERIFY(!result.error().contains("secret-fixture"));
        }
        QVERIFY(!parseXray(withStream(document, {{"tlsSettings", QJsonObject{{"CertificateFile", "/tmp/fixture"}}}})));
    }

    void nativeValidation()
    {
        const auto binary = executable();
        if (binary.isEmpty())
            QSKIP("Set FOGLINE_TEST_XRAY or install xray on PATH.");
        const auto installed = inspectInstallation(CoreKind::Xray, Settings{.xrayBinary = binary});
        QVERIFY2(installed.error.isEmpty(), qPrintable(installed.error));
        qInfo().noquote() << "Xray" << installed.version;
        auto document = QJsonDocument::fromJson(complexJson()).object();
        auto checked = xrayProxyConfig(*parseXray(document), QHostAddress::LocalHost, 2080);
        QVERIFY(checked);
        auto validate = [&binary](const QJsonObject &config) {
            return command(binary, {"run", "-test", "-c", "stdin:"}, QJsonDocument(config).toJson());
        };
        QCOMPARE(validate(checked->document), 0);
        CoreManager core;
        QSignalSpy checkedByBackend(&core, &NetworkCore::configurationChecked);
        core.checkConfiguration(*parseXray(document), Settings{.xrayBinary = binary});
        QTRY_COMPARE_WITH_TIMEOUT(checkedByBackend.size(), 1, 15000);
        QVERIFY2(checkedByBackend.first().first().toString().isEmpty(),
                 qPrintable(checkedByBackend.first().first().toString()));
        QCOMPARE(core.state(), NetworkCore::State::Disconnected);
        const auto stream = document.value("outbounds").toArray().first().toObject().value("streamSettings").toObject();
        // Negative controls establish that the real core reads these features rather than ignoring their keys.
        for (const auto &key : {"xhttpSettings", "finalmask", "realitySettings"}) {
            auto invalid = stream;
            invalid.insert(key, 17);
            QVERIFY(validate(withStream(document, invalid)) > 0);
        }
        document.insert("burstObservatory", 17);
        QVERIFY(validate(document) > 0);
    }

    void lifecycleAndRedaction()
    {
        CoreManager core;
        QSignalSpy logs(&core, &NetworkCore::log);
        const auto profile = parseXray(directConfig());
        QVERIFY(profile);
        Settings settings;
        settings.xrayBinary = runtime_.filePath("missing-xray");
        core.start(*profile, settings);
        QTRY_COMPARE(core.state(), NetworkCore::State::Error);
        QVERIFY(core.error().contains("execute Xray-core"));
        core.stop();
        QCOMPARE(core.state(), NetworkCore::State::Disconnected);

        QFile fake(runtime_.filePath("synthetic-xray"));
        QVERIFY(fake.open(QIODevice::WriteOnly));
        fake.write("#!/bin/sh\nif [ \"$1\" = version ]; then printf 'Xray 26.10.31\\n'; exit 0; fi\n"
                   "[ \"$1\" = run ] && [ \"$2\" = -test ] && [ \"$3\" = -c ] || exit 0\n"
                   "[ \"$(stat -c %a \"$4\")\" = 600 ] || exit 0\n"
                   "printf 'private-synthetic-key must not be logged\\n'\nexit 1\n");
        QVERIFY(fake.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        fake.close();
        settings.xrayBinary = fake.fileName();
        core.start(*profile, settings);
        core.stop();
        QTRY_COMPARE(core.state(), NetworkCore::State::Disconnected);
        QVERIFY(QDir(runtimeDirectory()).entryList({"config.*"}, QDir::Files).isEmpty());

        core.start(*profile, settings);
        QTRY_COMPARE(core.state(), NetworkCore::State::Error);
        QVERIFY(core.error().contains("rejected the configuration"));
        for (const auto &entry : logs)
            QVERIFY(!entry.at(1).toString().contains("private-synthetic-key"));
        QVERIFY(QDir(runtimeDirectory()).entryList({"config.*"}, QDir::Files).isEmpty());
        core.stop();
        QCOMPARE(core.state(), NetworkCore::State::Disconnected);
    }

    void loopbackConflict()
    {
        if (executable().isEmpty())
            QSKIP("Xray executable unavailable.");
        QTcpServer blocker;
        if (!blocker.listen(QHostAddress::LocalHost))
            QSKIP(qPrintable(blocker.errorString()));
        auto document = directConfig();
        document.insert("inbounds", QJsonArray{QJsonObject{{"protocol", "http"}, {"listen", "127.0.0.1"},
                                                           {"port", blocker.serverPort()}}});
        Settings settings;
        settings.xrayBinary = executable();
        CoreManager core;
        core.start(*parseXray(document), settings);
        QTRY_COMPARE(core.state(), NetworkCore::State::Error);
        QVERIFY(core.error().contains("proxy port is in use"));
    }

    void loopbackTrafficAndStop()
    {
        const auto openssl = QStandardPaths::findExecutable("openssl");
        if (executable().isEmpty() || openssl.isEmpty() || !QSslSocket::supportsSsl())
            QSKIP("Requires Xray, OpenSSL and Qt TLS.");
        QTcpServer socks, http;
        if (!socks.listen(QHostAddress::LocalHost))
            QSKIP(qPrintable(socks.errorString()));
        QVERIFY(http.listen(QHostAddress::LocalHost));
        auto document = directConfig();
        document.insert("inbounds", QJsonArray{
            QJsonObject{{"protocol", "socks"}, {"listen", "127.0.0.1"}, {"port", socks.serverPort()}},
            QJsonObject{{"protocol", "http"}, {"listen", "127.0.0.1"}, {"port", http.serverPort()}}
        });
        const auto httpPort = http.serverPort();
        const auto socksPort = socks.serverPort();
        const auto certPath = runtime_.filePath("xray-localhost.pem");
        const auto keyPath = runtime_.filePath("xray-localhost.key");
        QCOMPARE(command(openssl, {"req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
            "-subj", "/CN=127.0.0.1", "-addext", "subjectAltName=IP:127.0.0.1", "-out", certPath, "-keyout", keyPath}), 0);
        const auto certificates = QSslCertificate::fromPath(certPath);
        QCOMPARE(certificates.size(), 1);
        QFile keyFile(keyPath);
        QVERIFY(keyFile.open(QIODevice::ReadOnly));
        const auto savedTls = QSslConfiguration::defaultConfiguration();
        auto restoreTls = qScopeGuard([&] { QSslConfiguration::setDefaultConfiguration(savedTls); });
        auto clientTls = savedTls;
        clientTls.addCaCertificates(certificates);
        QSslConfiguration::setDefaultConfiguration(clientTls);
        auto tls = savedTls;
        tls.setLocalCertificate(certificates.first());
        tls.setPrivateKey(QSslKey(&keyFile, QSsl::Rsa));
        tls.setPeerVerifyMode(QSslSocket::VerifyNone);
        QSslServer https;
        https.setSslConfiguration(tls);
        int requests = 0;
        bool available = true;
        connect(&https, &QTcpServer::pendingConnectionAvailable, &https, [&] {
            auto *socket = https.nextPendingConnection();
            if (!socket)
                return;
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            const auto respond = [&, socket] {
                if (!socket->peek(4096).contains("\r\n\r\n"))
                    return;
                socket->readAll();
                ++requests;
                socket->write(available ? "HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n"
                                        : "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                socket->disconnectFromHost();
            };
            connect(socket, &QTcpSocket::readyRead, socket, respond);
            respond();
        });
        QVERIFY(https.listen(QHostAddress::LocalHost));
        Settings settings;
        settings.xrayBinary = executable();
        settings.probe = QStringLiteral("https://127.0.0.1:%1/ready").arg(https.serverPort());
        socks.close();
        http.close();
        CoreManager core;
        core.start(*parseXray(document), settings);
        QTRY_COMPARE_WITH_TIMEOUT(core.state(), NetworkCore::State::Connected, 15000);
        QCOMPARE(requests, 1);
        QNetworkAccessManager network;
        network.setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", httpPort));
        QNetworkRequest request{QUrl(settings.probe)};
        request.setTransferTimeout(5000);
        auto *reply = network.head(request);
        QTRY_VERIFY(reply->isFinished());
        QCOMPARE(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 204);
        core.restart();
        QTRY_COMPARE_WITH_TIMEOUT(core.state(), NetworkCore::State::Connected, 15000);
        QCOMPARE(requests, 3);
        available = false;
        core.checkReadiness();
        QTRY_COMPARE(core.state(), NetworkCore::State::Error);
        core.stop();
        QTRY_COMPARE(core.state(), NetworkCore::State::Disconnected);
        QVERIFY(socks.listen(QHostAddress::LocalHost, socksPort));
        QVERIFY(http.listen(QHostAddress::LocalHost, httpPort));
    }

private:
    QTemporaryDir runtime_;
};

QTEST_GUILESS_MAIN(XrayTests)
#include "xray_tests.moc"
