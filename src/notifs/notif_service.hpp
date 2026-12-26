#pragma once

#include <QDBusAbstractAdaptor>
#include <QDateTime>
#include <QHash>
#include <QLabel>
#include <QList>
#include <QObject>
#include <QPixmap>
#include <QProgressBar>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>
#include <QWidget>
#include <xcb/xcb.h>

#include "config/config.hpp"

class QEnterEvent;
class QHBoxLayout;
class QPushButton;
class QVBoxLayout;

struct NotificationAction {
    QString key;
    QString label;
};

struct NotificationPayload {
    QString appName;
    QString summary;
    QString body;
    QPixmap iconPixmap;
    QList<NotificationAction> actions;
    int urgency = 1;       // 0 = low, 1 = normal, 2 = critical
    int progress = -1;     // -1 = hidden, 0..100 = shown
    int timeoutMs = -1;    // 0 = persistent, -1 = server default, >0 = ms
    QString syncKey;       // x-canonical-private-synchronous / synchronous
};

struct NotificationRecord {
    uint id = 0;
    QString appName;
    QString summary;
    QString body;
    int urgency = 1;
    QDateTime timestamp;
    bool suppressedByDnd = false;
};

class ToastWidget : public QWidget {
    Q_OBJECT
public:
    explicit ToastWidget(uint id, const NotificationPayload &payload,
                         const XowmConfig &cfg, QWidget *parent = nullptr);

    void updateContent(const NotificationPayload &payload);
    void applyTheme(const XowmConfig &cfg);
    int urgency() const { return urgency_; }

signals:
    void dismissed(uint id, uint reason);
    void actionTriggered(uint id, const QString &actionKey);
    void contentResized();

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    void rebuildActions(const QList<NotificationAction> &actions);
    void startOrStopTimer(int timeoutMs);

    uint id_ = 0;
    XowmConfig cfg_;
    int urgency_ = 1;
    bool hasDefaultAction_ = false;
    bool isPersistent_ = false;
    int remainingMs_ = 0;

    QLabel *iconLabel_ = nullptr;
    QLabel *appLabel_ = nullptr;
    QPushButton *closeBtn_ = nullptr;
    QLabel *summaryLabel_ = nullptr;
    QLabel *bodyLabel_ = nullptr;
    QProgressBar *progressBar_ = nullptr;
    QWidget *actionsContainer_ = nullptr;
    QHBoxLayout *actionsLayout_ = nullptr;
    QTimer *closeTimer_ = nullptr;
};

class NotifService : public QObject {
    Q_OBJECT
public:
    explicit NotifService(const XowmConfig &cfg, QObject *parent = nullptr);
    ~NotifService() override;

    bool start();
    void shutdown();
    bool isRunning() const { return running_; }

    void updateConfig(const XowmConfig &cfg);
    bool ownsWindow(xcb_window_t win) const;
    void raiseAll(xcb_connection_t *conn);

    uint showNotification(const QString &appName, uint replacesId,
                          const QString &appIcon, const QString &summary,
                          const QString &body, const QStringList &actions,
                          const QVariantMap &hints, int expireTimeout);
    void closeNotification(uint id);

    QList<NotificationRecord> history() const { return history_; }
    void clearHistory();

signals:
    void notificationClosed(uint id, uint reason);
    void actionInvoked(uint id, const QString &actionKey);

private:
    void removeToast(uint id, uint reason);
    void dismissAllVisible(uint reason);
    void relayoutToasts();

    static constexpr int kMaxHistory = 50;

    XowmConfig cfg_;
    bool running_ = false;
    uint nextId_ = 1;

    QHash<uint, ToastWidget *> toasts_;
    QList<uint> order_;                 // newest at front
    QHash<QString, uint> syncKeyToId_;  // synchronous replacement tracking
    QList<NotificationRecord> history_; // newest at front
};

class NotificationsAdaptor : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.Notifications")
public:
    explicit NotificationsAdaptor(NotifService *service);

public slots:
    QStringList GetCapabilities();
    uint Notify(const QString &app_name, uint replaces_id,
                const QString &app_icon, const QString &summary,
                const QString &body, const QStringList &actions,
                const QVariantMap &hints, int expire_timeout);
    void CloseNotification(uint id);
    QString GetServerInformation(QString &vendor, QString &version, QString &spec_version);

signals:
    void NotificationClosed(uint id, uint reason);
    void ActionInvoked(uint id, const QString &action_key);

private:
    NotifService *service_ = nullptr;
};
