#pragma once

#include "protocols/vless.hpp"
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
class CoreManager : public QObject {
    Q_OBJECT
public:
    enum class State { Disconnected, Connecting, Connected, Disconnecting, Reconnecting, Error };
    Q_ENUM(State)
    explicit CoreManager(QObject *parent = nullptr);
    ~CoreManager() override;
    void start(Profile profile, Settings settings);
    void stop();
    State state() const { return state_; }
    int latency() const { return latency_; }

signals:
    void changed();
    void log(const QString &level, const QString &message);

private:
    enum class Stage { Idle, Version, Preparing, Check, Run };
    void begin();
    void prepare();
    void launch(Stage stage, const QStringList &arguments);
    void readOutput();
    void finished(int exitCode, QProcess::ExitStatus exitStatus);
    void probe();
    void fail(const QString &message);
    void terminate();
    void setState(State state);

    QProcess process_;
    QTimer deadline_;
    QTimer retry_;
    QTimer kill_;
    QNetworkAccessManager network_;
    QPointer<QNetworkReply> reply_;
    QElapsedTimer probeClock_;
    std::shared_ptr<QTemporaryFile> file_;
    Profile profile_;
    Settings settings_;
    QString program_;
    QByteArray output_;
    quint64 generation_ = 0;
    int attempts_ = 0;
    int latency_ = -1;
    State state_ = State::Disconnected;
    Stage stage_ = Stage::Idle;
    bool started_ = false;
    bool failure_ = false;
};
}
