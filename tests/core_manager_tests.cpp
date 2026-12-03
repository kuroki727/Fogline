#include "network/core_manager.hpp"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QtTest>
#include <csignal>
#include <unistd.h>

using namespace fogline;

namespace {
bool logged(const QSignalSpy &spy, const QString &message)
{
    return std::ranges::any_of(spy, [&message](const QList<QVariant> &event) {
        return event.at(1).toString().contains(message);
    });
}

Profile profileFor(quint16 port)
{
    return *parseVless(QStringLiteral("vless://12345678-1234-1234-1234-123456789abc@127.0.0.1:%1").arg(port));
}

QStringList temporaryConfigs()
{
    return QDir(runtimeDirectory()).entryList({"config.*"}, QDir::Files);
}

QList<pid_t> childProcesses()
{
    const auto pid = QCoreApplication::applicationPid();
    QFile children(QStringLiteral("/proc/%1/task/%1/children").arg(pid));
    if (!children.open(QIODevice::ReadOnly))
        return {};
    QList<pid_t> result;
    for (const auto &token : children.readAll().simplified().split(' ')) {
        bool ok = false;
        const auto child = token.toInt(&ok);
        if (ok && child > 0)
            result.append(child);
    }
    return result;
}

bool awaitCommand(const QString &command, const QStringList &arguments)
{
    QProcess process;
    process.start(command, arguments);
    return process.waitForStarted(3000) && process.waitForFinished(6000)
        && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
}
}

class CoreManagerTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QVERIFY(runtime_.isValid());
        qputenv("XDG_RUNTIME_DIR", QFile::encodeName(runtime_.path()));
        QVERIFY(!runtimeDirectory().isEmpty());
    }

    void badExecutableAndRestart()
    {
        CoreManager core;
        QSignalSpy log(&core, &CoreManager::log);
        Settings settings;
        settings.binary = runtime_.filePath("missing-core");
        for (int attempt = 0; attempt < 2; ++attempt) {
            core.start(profileFor(443), settings);
            QTRY_COMPARE_WITH_TIMEOUT(core.state(), CoreManager::State::Error, 4000);
            QVERIFY(logged(log, "Could not execute sing-box"));
            QCOMPARE(core.latency(), -1);
            QVERIFY(temporaryConfigs().isEmpty());
            core.stop();
            QCOMPARE(core.state(), CoreManager::State::Disconnected);
        }
    }

    void installedCoreValidatesAndReportsBindFailure()
    {
        const auto executable = QStandardPaths::findExecutable("sing-box");
        if (executable.isEmpty())
            QSKIP("sing-box is unavailable.");

        QTcpServer blocker;
        const bool hasTcp = blocker.listen(QHostAddress::LocalHost);
        Settings settings;
        settings.port = hasTcp ? blocker.serverPort() : 2080;

        CoreManager core;
        QSignalSpy log(&core, &CoreManager::log);
        core.start(profileFor(443), settings);
        QTRY_COMPARE_WITH_TIMEOUT(core.state(), CoreManager::State::Error, 15000);
        QVERIFY(logged(log, "Detected sing-box"));
        QVERIFY(logged(log, "accepted the generated configuration"));
        QVERIFY(logged(log, hasTcp ? "proxy port is in use" : "Could not open the local proxy listener"));
        QCOMPARE(core.latency(), -1);
        QVERIFY(temporaryConfigs().isEmpty());
    }

    void rejectedConfigurationKeepsSecretsOutOfLogs()
    {
        if (QStandardPaths::findExecutable("sing-box").isEmpty())
            QSKIP("sing-box is unavailable.");
        CoreManager core;
        QSignalSpy log(&core, &CoreManager::log);
        auto invalid = profileFor(443);
        constexpr auto secret = "invalid-private-test-value";
        invalid.outbound.insert("transport", QJsonObject{{"type", secret}});
        core.start(invalid, Settings{});
        QTRY_COMPARE_WITH_TIMEOUT(core.state(), CoreManager::State::Error, 15000);
        QVERIFY(logged(log, "rejected the configuration"));
        QVERIFY(!logged(log, secret));
        QVERIFY(temporaryConfigs().isEmpty());
        QVERIFY(childProcesses().isEmpty());
    }

    void loopbackTrafficStopAndReconnect()
    {
        const auto executable = QStandardPaths::findExecutable("sing-box");
        const auto openssl = QStandardPaths::findExecutable("openssl");
        if (executable.isEmpty() || openssl.isEmpty() || !QSslSocket::supportsSsl())
            QSKIP("The loopback fixture requires sing-box, openssl and Qt TLS.");
        QTcpServer portAllocator;
        if (!portAllocator.listen(QHostAddress::LocalHost))
            QSKIP(qPrintable(QStringLiteral("Loopback TCP unavailable (%1).").arg(portAllocator.errorString())));

        const auto proxyPort = portAllocator.serverPort();
        const auto certPath = runtime_.filePath("localhost.pem");
        const auto keyPath = runtime_.filePath("localhost.key");
        QVERIFY(awaitCommand(openssl, {"req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
            "-subj", "/CN=127.0.0.1", "-addext", "subjectAltName=IP:127.0.0.1",
            "-out", certPath, "-keyout", keyPath}));
        const auto certificates = QSslCertificate::fromPath(certPath);
        QCOMPARE(certificates.size(), 1);
        QFile keyFile(keyPath);
        QVERIFY(keyFile.open(QIODevice::ReadOnly));
        const QSslKey key(&keyFile, QSsl::Rsa);
        QVERIFY(!key.isNull());

        const auto defaultTls = QSslConfiguration::defaultConfiguration();
        auto restoreTls = qScopeGuard([&] { QSslConfiguration::setDefaultConfiguration(defaultTls); });
        auto clientTls = defaultTls;
        clientTls.addCaCertificates(certificates);
        QSslConfiguration::setDefaultConfiguration(clientTls);

        auto serverTls = defaultTls;
        serverTls.setLocalCertificate(certificates.first());
        serverTls.setPrivateKey(key);
        serverTls.setPeerVerifyMode(QSslSocket::VerifyNone);
        QSslServer https;
        https.setSslConfiguration(serverTls);
        int successfulRequests = 0;
        connect(&https, &QTcpServer::pendingConnectionAvailable, &https, [&] {
            auto *socket = https.nextPendingConnection();
            if (!socket)
                return;
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            const auto respond = [&, socket] {
                const auto request = socket->peek(4096);
                if (!request.contains("\r\n\r\n"))
                    return;
                socket->readAll();
                const bool available = request.startsWith("HEAD /ready HTTP/");
                successfulRequests += available;
                socket->write(available ? "HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n"
                                        : "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                socket->disconnectFromHost();
            };
            connect(socket, &QTcpSocket::readyRead, socket, respond);
            respond();
        });
        QVERIFY(https.listen(QHostAddress::LocalHost));

        QTcpServer upstreamAllocator;
        QVERIFY(upstreamAllocator.listen(QHostAddress::LocalHost));
        const auto upstreamPort = upstreamAllocator.serverPort();
        upstreamAllocator.close();
        const QJsonObject inbound{{"type", "vless"}, {"listen", "127.0.0.1"}, {"listen_port", upstreamPort},
            {"users", QJsonArray{QJsonObject{{"uuid", "12345678-1234-1234-1234-123456789abc"}}}}};
        const QJsonObject config{{"inbounds", QJsonArray{inbound}},
            {"outbounds", QJsonArray{QJsonObject{{"type", "direct"}, {"tag", "direct"}}}}};
        QTemporaryFile upstreamConfig(runtime_.filePath("fixture.XXXXXX"));
        QVERIFY(upstreamConfig.open());
        const auto data = QJsonDocument(config).toJson();
        QCOMPARE(upstreamConfig.write(data), data.size());
        QVERIFY(upstreamConfig.flush());

        QProcess upstream;
        upstream.setProcessChannelMode(QProcess::MergedChannels);
        upstream.start(executable, {"run", "--disable-color", "-c", upstreamConfig.fileName()});
        QVERIFY(upstream.waitForStarted(3000));
        auto stopUpstream = qScopeGuard([&] {
            upstream.terminate();
            if (!upstream.waitForFinished(2000)) {
                upstream.kill();
                upstream.waitForFinished(2000);
            }
        });
        QByteArray output;
        const auto upstreamReady = [&] {
            output += upstream.readAll();
            return output.contains("sing-box started");
        };
        QTRY_VERIFY_WITH_TIMEOUT(upstreamReady(), 5000);

        Settings settings;
        settings.port = proxyPort;
        settings.probe = QStringLiteral("https://127.0.0.1:%1/ready").arg(https.serverPort());
        CoreManager core;
        QSignalSpy log(&core, &CoreManager::log);
        portAllocator.close();
        core.start(profileFor(upstreamPort), settings);
        QTRY_COMPARE_WITH_TIMEOUT(core.state(), CoreManager::State::Connected, 15000);
        QVERIFY(core.latency() >= 0);
        QCOMPARE(successfulRequests, 1);

        QNetworkAccessManager http;
        http.setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", proxyPort));
        QNetworkRequest request{QUrl(settings.probe)};
        request.setTransferTimeout(5000);
        auto *reply = http.head(request);
        QTRY_VERIFY_WITH_TIMEOUT(reply->isFinished(), 7000);
        QCOMPARE(reply->error(), QNetworkReply::NoError);
        QCOMPARE(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 204);
        QCOMPARE(successfulRequests, 2);

        auto clientProcesses = childProcesses();
        clientProcesses.removeAll(pid_t(upstream.processId()));
        QCOMPARE(clientProcesses.size(), 1);
        QSignalSpy stateTransitions(&core, &CoreManager::changed);
        bool reconnecting = false;
        connect(&core, &CoreManager::changed, &core, [&] {
            reconnecting |= core.state() == CoreManager::State::Reconnecting;
        });
        QCOMPARE(::kill(clientProcesses.first(), SIGKILL), 0);
        QTRY_VERIFY_WITH_TIMEOUT(reconnecting, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(core.state(), CoreManager::State::Connected, 15000);
        QVERIFY(stateTransitions.size() >= 2);
        QCOMPARE(successfulRequests, 3);

        core.stop();
        QTRY_COMPARE_WITH_TIMEOUT(core.state(), CoreManager::State::Disconnected, 4000);
        QVERIFY(portAllocator.listen(QHostAddress::LocalHost, proxyPort));
        portAllocator.close();

        auto failedSettings = settings;
        failedSettings.probe.replace("/ready", "/unavailable");
        core.start(profileFor(upstreamPort), failedSettings);
        QTRY_COMPARE_WITH_TIMEOUT(core.state(), CoreManager::State::Error, 15000);
        QVERIFY(logged(log, "HTTPS readiness check through the proxy failed"));
        core.stop();
        QTRY_COMPARE_WITH_TIMEOUT(core.state(), CoreManager::State::Disconnected, 4000);

        core.start(profileFor(upstreamPort), settings);
        QTRY_COMPARE_WITH_TIMEOUT(core.state(), CoreManager::State::Connected, 15000);
        QCOMPARE(successfulRequests, 4);
        core.stop();
        QTRY_COMPARE_WITH_TIMEOUT(core.state(), CoreManager::State::Disconnected, 4000);
        QVERIFY(portAllocator.listen(QHostAddress::LocalHost, proxyPort));
        QTRY_VERIFY(temporaryConfigs().isEmpty());
        QCOMPARE(childProcesses(), QList<pid_t>{pid_t(upstream.processId())});
    }

private:
    QTemporaryDir runtime_;
};

QTEST_GUILESS_MAIN(CoreManagerTests)
#include "core_manager_tests.moc"
