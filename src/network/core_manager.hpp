#pragma once

#include "network/network_core.hpp"
#include "network/core_drivers.hpp"
#include "storage/storage.hpp"
#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QProcess>
#include <QTemporaryFile>
#include <QTimer>
#include <memory>

class QNetworkReply;

namespace fogline {
class CoreManager final : public NetworkCore {
    Q_OBJECT
public:
    explicit CoreManager(QObject *parent = nullptr);
    ~CoreManager() override;
    CoreCapabilities capabilities(CoreKind kind) const override;
    CoreInstallation installation(CoreKind kind, const Settings &settings) const override;
    std::expected<ProxyConfiguration, QString> configuration(const Profile &profile,
                                                           const Settings &settings) const override;
    void checkConfiguration(Profile profile, Settings settings) override;
    void start(Profile profile, Settings settings) override;
    void stop() override;
    void restart() override;
    void checkReadiness() override;
    State state() const override { return state_; }
    int latency() const override { return latency_; }
    QString error() const override { return error_; }
    QString version() const override { return version_; }
    QList<ProxyEndpoint> endpoints() const override { return started_ ? endpoints_ : QList<ProxyEndpoint>{}; }
    QString coreName() const override { return driver_ ? driver_->capabilities().name : QString{}; }

private:
    enum class Stage { Idle, Version, Preparing, Check, Run };
    void beginOperation(Profile profile, Settings settings, bool checkOnly);
    void begin();
    void prepare();
    void launch(Stage stage, const QStringList &arguments);
    void readOutput();
    void finished(int exitCode, QProcess::ExitStatus exitStatus);

    void fail(const QString &message);
    void terminate();
    void setState(State state);

    QProcess process_;
    QTimer deadline_;
    QTimer retry_;
    QTimer kill_;
    QTimer health_;
    QNetworkAccessManager network_;
    QPointer<QNetworkReply> reply_;
    QElapsedTimer probeClock_;
    std::shared_ptr<QTemporaryFile> file_;
    Profile profile_;
    Settings settings_;
    QString program_;
    QString version_;
    QString error_;
    QList<ProxyEndpoint> endpoints_;
    const CoreDriver *driver_ = nullptr;
    QByteArray output_;
    quint64 generation_ = 0;
    int attempts_ = 0;
    int latency_ = -1;
    State state_ = State::Disconnected;
    Stage stage_ = Stage::Idle;
    bool started_ = false;
    bool failure_ = false;
    bool checkOnly_ = false;
    bool bindConflict_ = false;
    bool restartPending_ = false;
};
}
