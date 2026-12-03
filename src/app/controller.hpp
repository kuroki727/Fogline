#pragma once

#include "appearance/theme.hpp"
#include "network/core_manager.hpp"
#include <QVariantList>

namespace fogline {
class Controller : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Managed by Fogline")
    Q_PROPERTY(QString appName READ appName CONSTANT FINAL)
    Q_PROPERTY(QString version READ version CONSTANT FINAL)
    Q_PROPERTY(QString status READ status NOTIFY connectionChanged FINAL)
    Q_PROPERTY(bool active READ active NOTIFY connectionChanged FINAL)
    Q_PROPERTY(bool connected READ connected NOTIFY connectionChanged FINAL)
    Q_PROPERTY(bool stopping READ stopping NOTIFY connectionChanged FINAL)
    Q_PROPERTY(int latency READ latency NOTIFY connectionChanged FINAL)
    Q_PROPERTY(QString elapsed READ elapsed NOTIFY elapsedChanged FINAL)
    Q_PROPERTY(QVariantList profiles READ profiles NOTIFY profilesChanged FINAL)
    Q_PROPERTY(QString selected READ selected NOTIFY profilesChanged FINAL)
    Q_PROPERTY(QString selectedName READ selectedName NOTIFY profilesChanged FINAL)
    Q_PROPERTY(QVariantMap settings READ settings NOTIFY settingsChanged FINAL)
    Q_PROPERTY(QVariantList logs READ logs NOTIFY logsChanged FINAL)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged FINAL)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged FINAL)
public:
    explicit Controller(ThemeManager &theme, QObject *parent = nullptr);
    QString appName() const;
    QString version() const;
    QString status() const;
    bool active() const;
    bool connected() const { return core_.state() == CoreManager::State::Connected; }
    bool stopping() const { return core_.state() == CoreManager::State::Disconnecting; }
    int latency() const { return core_.latency(); }
    QString elapsed() const;
    QVariantList profiles() const;
    QString selected() const { return store_.selected; }
    QString selectedName() const;
    QVariantMap settings() const;
    QVariantList logs() const { return logs_; }
    QString error() const { return error_; }
    bool busy() const { return busy_; }
    Q_INVOKABLE void toggle();
    Q_INVOKABLE QString importLink(const QString &link);
    Q_INVOKABLE QString clipboardText() const;
    Q_INVOKABLE void select(const QString &id);
    Q_INVOKABLE void remove(const QString &id);
    Q_INVOKABLE void save(const QString &path, const QString &bind, int port, const QString &probe,
                          const QString &theme, bool animations);
    Q_INVOKABLE void copyText(const QString &text);
    Q_INVOKABLE void clearLogs();
    Q_INVOKABLE void requestQuit();

signals:
    void connectionChanged();
    void elapsedChanged();
    void profilesChanged();
    void settingsChanged();
    void logsChanged();
    void errorChanged();
    void busyChanged();

private:
    QJsonObject selectedProfile() const;
    void writeProfiles(QJsonArray profiles, QString selected);
    void setBusy(bool busy);
    void setError(const QString &message);
    void log(const QString &level, const QString &message);
    ThemeManager &theme_;
    CoreManager core_;
    Store store_;
    QTimer clock_;
    QElapsedTimer connectedFor_;
    QVariantList logs_;
    QString error_;
    bool busy_ = true;
    bool storageAvailable_ = false;
    bool quitting_ = false;
};
}
