#pragma once

#include <QDBusAbstractAdaptor>
#include <QDBusContext>
#include <QDBusServiceWatcher>
#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QToolButton>
#include <QWidget>
#include <xcb/xcb.h>

#include "config/config.hpp"

class DBusMenuClient;
class TrayService;
class XowmPanel;

class SniTrayButton : public QToolButton {
    Q_OBJECT
public:
    explicit SniTrayButton(int iconSize, QWidget *parent = nullptr);

signals:
    void leftClicked(const QPoint &globalPos);
    void middleClicked(const QPoint &globalPos);
    void rightClicked(const QPoint &globalPos);
    void scrolled(int delta, const QString &orientation);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
};

class SniItem : public QObject {
    Q_OBJECT
public:
    SniItem(const QString &key, const QString &busName, const QString &objectPath,
            TrayService *owner);
    ~SniItem() override;

    QString key() const { return key_; }
    QString busName() const { return busName_; }
    QString objectPath() const { return objectPath_; }
    SniTrayButton *button() const { return button_; }
    void setIconSize(int iconSize);

public slots:
    void scheduleRefresh();

private:
    void fetchProperties();
    void applyProperties(const QVariantMap &props);
    void onLeftClick(const QPoint &globalPos);
    void onMiddleClick(const QPoint &globalPos);
    void onRightClick(const QPoint &globalPos);
    void onScroll(int delta, const QString &orientation);

    QString key_;
    QString busName_;
    QString objectPath_;
    TrayService *owner_ = nullptr;
    SniTrayButton *button_ = nullptr;
    QTimer *refreshTimer_ = nullptr;

    QString menuPath_;
    bool itemIsMenu_ = false;
    bool refreshing_ = false;
};

class StatusNotifierWatcherAdaptor : public QDBusAbstractAdaptor, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.StatusNotifierWatcher")
    Q_PROPERTY(QStringList RegisteredStatusNotifierItems READ registeredStatusNotifierItems)
    Q_PROPERTY(bool IsStatusNotifierHostRegistered READ isStatusNotifierHostRegistered)
    Q_PROPERTY(int ProtocolVersion READ protocolVersion)
public:
    explicit StatusNotifierWatcherAdaptor(TrayService *service);

    QStringList registeredStatusNotifierItems() const;
    bool isStatusNotifierHostRegistered() const { return true; }
    int protocolVersion() const { return 0; }

public slots:
    void RegisterStatusNotifierItem(const QString &service);
    void RegisterStatusNotifierHost(const QString &service);

signals:
    void StatusNotifierItemRegistered(const QString &service);
    void StatusNotifierItemUnregistered(const QString &service);
    void StatusNotifierHostRegistered();
    void StatusNotifierHostUnregistered();

private:
    TrayService *service_ = nullptr;
};

class TrayService : public QObject {
    Q_OBJECT
public:
    explicit TrayService(const XowmConfig &cfg, QObject *parent = nullptr);
    ~TrayService() override;

    bool start(xcb_connection_t *conn, xcb_window_t root, int screenNum, XowmPanel *panel);
    void shutdown();

    void applyTheme(const XowmConfig &cfg);
    bool ownsWindow(xcb_window_t win) const;
    bool handleXcbEvent(xcb_generic_event_t *event);

    QStringList registeredSniItems() const { return sniItems_.keys(); }
    void registerSniItem(const QString &serviceOrPath, const QString &callerBus);
    void registerSniHost(const QString &service);

    XowmPanel *panel() const { return panel_; }
    DBusMenuClient *menuClient() const { return menuClient_; }
    const XowmConfig &config() const { return cfg_; }

signals:
    void sniItemRegistered(const QString &service);
    void sniItemUnregistered(const QString &service);
    void sniHostRegistered();

private slots:
    void onServiceUnregistered(const QString &serviceName);

private:
    struct XEmbedClient {
        xcb_window_t iconWin = XCB_NONE;
        QWidget *host = nullptr;
    };

    bool startXEmbed();
    bool startSni();
    void stopXEmbed();
    void stopSni();

    void dockXEmbedClient(xcb_window_t iconWin);
    void removeXEmbedClient(xcb_window_t iconWin, bool reparentToRoot);
    void updateHostPalette(QWidget *host) const;
    void removeSniItemByKey(const QString &key);

    XowmConfig cfg_;
    xcb_connection_t *conn_ = nullptr;
    xcb_window_t root_ = XCB_NONE;
    int screenNum_ = 0;
    XowmPanel *panel_ = nullptr;
    DBusMenuClient *menuClient_ = nullptr;

    // XEmbed state
    xcb_window_t trayOwner_ = XCB_NONE;
    xcb_atom_t atomSelection_ = XCB_ATOM_NONE;
    xcb_atom_t atomOpcode_ = XCB_ATOM_NONE;
    xcb_atom_t atomOrientation_ = XCB_ATOM_NONE;
    xcb_atom_t atomManager_ = XCB_ATOM_NONE;
    xcb_atom_t atomXembed_ = XCB_ATOM_NONE;
    xcb_atom_t atomXembedInfo_ = XCB_ATOM_NONE;
    bool xembedActive_ = false;
    QHash<xcb_window_t, XEmbedClient> xembedClients_;

    // SNI Watcher & Host state
    bool sniActive_ = false;
    QDBusServiceWatcher *serviceWatcher_ = nullptr;
    QStringList registeredHosts_;
    QHash<QString, SniItem *> sniItems_;
};
