#pragma once

#include <QFileSystemWatcher>
#include <QHash>
#include <QIcon>
#include <QLabel>
#include <QList>
#include <QObject>
#include <QPoint>
#include <QRect>
#include <QSocketNotifier>
#include <QTimer>
#include <QWidget>
#include <memory>
#include <unordered_map>
#include <xcb/xcb.h>
#include <xcb/xcb_ewmh.h>
#include <xcb/xcb_keysyms.h>

#include "config/config.hpp"
#include "core/display_power.hpp"
#include "core/wallpaper.hpp"
#include "core/window_frame.hpp"
#include "core/x11_atoms.hpp"

class NotifService;
class TrayService;
class XowmPanel;

struct SizeHints {
    int minW = 120;
    int minH = 80;
    int maxW = 0; // 0 = unbounded
    int maxH = 0;
    int incW = 1;
    int incH = 1;
    int baseW = 0;
    int baseH = 0;
    bool hasUserPos = false;
    bool hasProgPos = false;
    int posX = 0;
    int posY = 0;
};

struct ManagedClient {
    xcb_window_t client = XCB_NONE;
    std::unique_ptr<XcbWindowFrame> frame;

    QString title;
    QString wmClass;
    QString wmInstance;
    QIcon icon;

    int desktop = 0; // -1 = sticky / all desktops
    xcb_window_t transientFor = XCB_NONE;
    SizeHints hints;

    bool acceptsInput = true;
    bool supportsDelete = false;
    bool supportsTakeFocus = false;
    bool urgent = false;
    bool minimized = false;
    bool maximized = false;
    bool fullscreen = false;
    bool borderless = false;
    bool skipTaskbar = false;
    bool grabActive = false;

    QRect savedFrameGeo;
};

class WmCore : public QObject {
    Q_OBJECT
public:
    explicit WmCore(bool enableNotifs = true, QObject *parent = nullptr);
    ~WmCore() override;

    WmCore(const WmCore &) = delete;
    WmCore &operator=(const WmCore &) = delete;

    bool init();
    void requestReload();
    void shutdown();

private:
    struct GrabbedKey {
        uint16_t modMask = 0;
        xcb_keycode_t keycode = 0;
        QString action;
    };

    enum class DragMode {
        None,
        Move,
        Resize
    };

    // Initialization & cleanup
    void initCursors();
    void destroyCursors();
    void initWmCheckWindow();
    void advertiseEwmhSupported();
    void initKeybinds();
    void ungrabAllKeys();
    void applyDisplaySetup();
    void adoptExistingWindows();
    void setupPanelProperties();
    void updateWorkarea();
    void updateScreenGeometry();
    QList<WallpaperOutput> queryRandrOutputs();
    void reloadConfig();

    // Event loop dispatch
    void processXcbEvents();
    void handleMapRequest(xcb_map_request_event_t *e);
    void handleConfigureRequest(xcb_configure_request_event_t *e);
    void handlePropertyNotify(xcb_property_notify_event_t *e);
    void handleUnmapNotify(xcb_unmap_notify_event_t *e);
    void handleDestroyNotify(xcb_destroy_notify_event_t *e);
    void handleReparentNotify(xcb_reparent_notify_event_t *e);
    void handleClientMessage(xcb_client_message_event_t *e);
    void handleKeyPress(xcb_key_press_event_t *e);
    void handleKeyRelease(xcb_key_release_event_t *e);
    void handleButtonPress(xcb_button_press_event_t *e);
    void handleButtonRelease(xcb_button_release_event_t *e);
    void handleMotionNotify(xcb_motion_notify_event_t *e);
    void handleLeaveNotify(xcb_leave_notify_event_t *e);
    void handleEnterNotify(xcb_enter_notify_event_t *e);
    void handleExpose(xcb_expose_event_t *e);

    // Client lifecycle
    ManagedClient *findClient(xcb_window_t win) const;
    bool isOwnWindow(xcb_window_t win) const;
    bool shouldIgnoreWindowType(xcb_window_t win) const;
    void manageWindow(xcb_window_t win, bool alreadyMapped);
    void unmanageWindow(xcb_window_t win, bool reparentToRoot, bool destroyed);
    void readAllClientProperties(ManagedClient *mc);
    void readProtocols(ManagedClient *mc);
    void readWmHints(ManagedClient *mc);
    void readNormalHints(ManagedClient *mc);
    void readWmClass(ManagedClient *mc);
    void readMotifHints(ManagedClient *mc);
    xcb_window_t readTransientFor(xcb_window_t win) const;
    QString readWindowTitle(xcb_window_t win) const;
    QIcon readWindowIcon(xcb_window_t win) const;
    int readInitialDesktop(xcb_window_t win) const;
    bool readSkipTaskbar(xcb_window_t win) const;
    void updateClientWmState(ManagedClient *mc, uint32_t state);
    void updateClientNetWmState(ManagedClient *mc);
    void updateFrameExtents(ManagedClient *mc);
    void sendConfigureNotify(ManagedClient *mc);
    void sendTakeFocus(xcb_window_t win);
    void updatePassiveButtonGrabs(ManagedClient *mc);

    // Focus, stacking, workspaces & actions
    void focusWindow(xcb_window_t win, bool raise = true);
    void focusTopmostOnCurrentDesktop();
    void raiseClientInStack(xcb_window_t win);
    void restackAll();
    void updateClientLists();
    void updatePanelVisibilityForFullscreen();
    void syncPanelState();
    void toggleMinimize(xcb_window_t win);
    void toggleMaximize(xcb_window_t win);
    void setFullscreen(xcb_window_t win, bool enable);
    void closeWindow(xcb_window_t win);
    void moveClientToDesktop(xcb_window_t win, int desktop);
    void switchWorkspace(int desktop);
    QRect workareaRect() const;
    QSize clampClientSize(const ManagedClient *mc, const QSize &requested) const;
    FrameStyle currentFrameStyle() const;
    xcb_cursor_t cursorForHit(FrameHit hit) const;

    // Interactive move/resize
    void beginDrag(ManagedClient *mc, DragMode mode, FrameHit hit, int rootX, int rootY);
    void updateDrag(int rootX, int rootY);
    void endDrag();

    // Alt+Tab switcher
    QList<xcb_window_t> altTabCandidates() const;
    void stepAltTab(bool reverse);
    void showAltTabPopup(xcb_window_t target);
    void commitAltTab();
    void cancelAltTab();

    // Commands
    void runCommand(const QString &action);
    void handleSessionAction(const QString &mode);

    bool enableNotifs_ = true;
    bool shutDown_ = false;

    xcb_connection_t *conn_ = nullptr;
    int screenNum_ = 0;
    xcb_screen_t *screen_ = nullptr;
    mutable xcb_ewmh_connection_t ewmh_{};
    xcb_key_symbols_t *keySyms_ = nullptr;
    X11Atoms atoms_;
    WallpaperRenderer wallpaper_;
    QList<WallpaperOutput> randrOutputs_;
    QRect primaryOutputGeometry_;

    xcb_window_t wmCheckWin_ = XCB_NONE;
    uint8_t randrEventBase_ = 0;
    xcb_timestamp_t lastEventTime_ = XCB_CURRENT_TIME;

    // Core font cursors
    xcb_font_t cursorFont_ = XCB_NONE;
    xcb_cursor_t curNormal_ = XCB_NONE;
    xcb_cursor_t curMove_ = XCB_NONE;
    xcb_cursor_t curH_ = XCB_NONE;
    xcb_cursor_t curV_ = XCB_NONE;
    xcb_cursor_t curFDiag_ = XCB_NONE;
    xcb_cursor_t curBDiag_ = XCB_NONE;

    int screenW_ = 1024;
    int screenH_ = 768;
    int currentDesktop_ = 0;
    xcb_window_t focusedWin_ = XCB_NONE;

    XowmConfig config_;
    DisplayPowerController displayPower_;
    XowmPanel *panel_ = nullptr;
    NotifService *notifService_ = nullptr;
    TrayService *trayService_ = nullptr;
    QSocketNotifier *x11Notifier_ = nullptr;
    QFileSystemWatcher *configWatcher_ = nullptr;

    std::unordered_map<xcb_window_t, std::unique_ptr<ManagedClient>> clients_;
    QHash<xcb_window_t, xcb_window_t> frameToClient_;
    QList<xcb_window_t> clientOrder_;   // creation/taskbar order
    QList<xcb_window_t> stackingOrder_; // bottom -> top
    QList<xcb_window_t> focusHistory_;  // most recent at front
    QList<GrabbedKey> grabbedKeys_;

    // Move/resize drag state
    DragMode dragMode_ = DragMode::None;
    FrameHit dragHit_ = FrameHit::None;
    xcb_window_t dragClient_ = XCB_NONE;
    QPoint dragStartRoot_;
    QRect dragStartFrameGeo_;
    xcb_window_t activeBtnClient_ = XCB_NONE;
    FrameBtn pressedBtn_ = FrameBtn::None;

    // Alt+Tab state
    QWidget *altTabPopup_ = nullptr;
    QLabel *altTabLabel_ = nullptr;
    QTimer *altTabTimer_ = nullptr;
    bool altTabActive_ = false;
    bool altTabKeyboardGrabbed_ = false;
    QList<xcb_window_t> altTabList_;
    int altTabIndex_ = 0;
};
