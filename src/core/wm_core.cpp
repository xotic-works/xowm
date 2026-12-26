#include "core/wm_core.hpp"
#include "notifs/notif_service.hpp"
#include "panel/panel.hpp"
#include "theme/theme_engine.hpp"
#include "tray/tray_service.hpp"

#include <xcb/randr.h>
#include <xcb/xcb_icccm.h>

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QImage>
#include <QPixmap>
#include <QProcess>
#include <QStandardPaths>
#include <QVector>
#include <QtGlobal>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

namespace {

    // Standard X11 core cursorfont glyph IDs
    constexpr uint16_t kCursorLeftPtr      = 68;
    constexpr uint16_t kCursorFleur        = 52;
    constexpr uint16_t kCursorHorz         = 108;
    constexpr uint16_t kCursorVert         = 116;
    constexpr uint16_t kCursorTopLeft      = 134;
    constexpr uint16_t kCursorTopRight     = 136;
    constexpr uint16_t kCursorBottomLeft   = 12;
    constexpr uint16_t kCursorBottomRight  = 14;

    constexpr int kSnapThreshold = 10;

    struct MotifWmHints {
        uint32_t flags = 0;
        uint32_t functions = 0;
        uint32_t decorations = 0;
        int32_t  inputMode = 0;
        uint32_t status = 0;
    };
    constexpr uint32_t kMwmHintsDecorations = (1u << 1);

    xcb_keysym_t keysymFromName(const QString &name) {
        const QString k = name.trimmed().toLower();
        if (k == "return" || k == "enter")                  return 0xff0d;
        if (k == "escape" || k == "esc")                    return 0xff1b;
        if (k == "tab")                                     return 0xff09;
        if (k == "space")                                   return 0x0020;
        if (k == "backspace")                               return 0xff08;
        if (k == "delete" || k == "del")                    return 0xffff;
        if (k == "insert" || k == "ins")                    return 0xff63;
        if (k == "home")                                    return 0xff50;
        if (k == "end")                                     return 0xff57;
        if (k == "prior" || k == "page_up" || k == "pgup")  return 0xff55;
        if (k == "next" || k == "page_down" || k == "pgdn") return 0xff56;
        if (k == "left")                                    return 0xff51;
        if (k == "up")                                      return 0xff52;
        if (k == "right")                                   return 0xff53;
        if (k == "down")                                    return 0xff54;
        if (k == "print")                                   return 0xff61;
        if (k == "minus")                                   return 0x002d;
        if (k == "equal")                                   return 0x003d;
        if (k == "plus")                                    return 0x002b;
        if (k == "bracketleft")                             return 0x005b;
        if (k == "bracketright")                            return 0x005d;
        if (k == "slash")                                   return 0x002f;
        if (k == "backslash")                               return 0x005c;
        if (k == "comma")                                   return 0x002c;
        if (k == "period")                                  return 0x002e;
        if (k == "grave")                                   return 0x0060;

        if (k == "xf86audioraisevolume")  return 0x1008ff13;
        if (k == "xf86audiolowervolume")  return 0x1008ff11;
        if (k == "xf86audiomute")         return 0x1008ff12;
        if (k == "xf86audioplay")         return 0x1008ff14;
        if (k == "xf86audioprev")         return 0x1008ff16;
        if (k == "xf86audionext")         return 0x1008ff17;
        if (k == "xf86monbrightnessup")   return 0x1008ff02;
        if (k == "xf86monbrightnessdown") return 0x1008ff03;

        if (k.startsWith('f') && k.size() <= 3) {
            bool ok = false;
            const int n = k.mid(1).toInt(&ok);
            if (ok && n >= 1 && n <= 12) {
                return static_cast<xcb_keysym_t>(0xffbe + (n - 1));
            }
        }
        if (k.size() == 1) {
            const char c = k[0].toLatin1();
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
                return static_cast<xcb_keysym_t>(c);
            }
        }
        return 0;
    }

    uint16_t modMaskFromString(const QString &maskStr) {
        uint16_t mask = 0;
        for (QChar ch : maskStr.toUpper()) {
            if (ch == 'A')                  mask |= XCB_MOD_MASK_1;
            else if (ch == 'C')             mask |= XCB_MOD_MASK_CONTROL;
            else if (ch == 'S')             mask |= XCB_MOD_MASK_SHIFT;
            else if (ch == '4' || ch == 'M') mask |= XCB_MOD_MASK_4;
        }
        return mask;
    }

    int snapEdge(int val, int target) {
        return (qAbs(val - target) <= kSnapThreshold) ? target : val;
    }

} // namespace

WmCore::WmCore(bool enableNotifs, QObject *parent)
: QObject(parent), enableNotifs_(enableNotifs) {}

WmCore::~WmCore() {
    shutdown();
}

ManagedClient *WmCore::findClient(xcb_window_t win) const {
    auto it = clients_.find(win);
    return (it == clients_.end()) ? nullptr : it->second.get();
}

void WmCore::shutdown() {
    if (shutDown_) return;
    shutDown_ = true;

    QString displayPowerError;
    if (!displayPower_.restore(&displayPowerError)) {
        qWarning() << "xowm: Could not restore the original screen-saver/DPMS settings:"
                   << displayPowerError;
    }

    endDrag();
    cancelAltTab();
    ungrabAllKeys();

    if (configWatcher_) {
        delete configWatcher_;
        configWatcher_ = nullptr;
    }
    if (x11Notifier_) {
        delete x11Notifier_;
        x11Notifier_ = nullptr;
    }
    if (notifService_) {
        notifService_->shutdown();
        delete notifService_;
        notifService_ = nullptr;
    }
    if (trayService_) {
        trayService_->shutdown();
        delete trayService_;
        trayService_ = nullptr;
    }

    // Safely return every managed client to the root window so exiting XOWM never kills apps
    if (conn_ && screen_) {
        const QList<xcb_window_t> keys = clientOrder_;
        for (xcb_window_t win : keys) {
            unmanageWindow(win, /*reparentToRoot=*/true, /*destroyed=*/false);
        }
        xcb_set_input_focus(conn_, XCB_INPUT_FOCUS_POINTER_ROOT, XCB_NONE, XCB_CURRENT_TIME);
    }
    clients_.clear();
    frameToClient_.clear();
    clientOrder_.clear();
    stackingOrder_.clear();
    focusHistory_.clear();

    delete altTabTimer_;
    altTabTimer_ = nullptr;
    delete altTabPopup_;
    altTabPopup_ = nullptr;
    delete panel_;
    panel_ = nullptr;

    wallpaper_.clear();
    destroyCursors();

    if (keySyms_) {
        xcb_key_symbols_free(keySyms_);
        keySyms_ = nullptr;
    }
    if (conn_) {
        if (wmCheckWin_ != XCB_NONE) {
            xcb_delete_property(conn_, screen_->root, ewmh_._NET_SUPPORTING_WM_CHECK);
            xcb_destroy_window(conn_, wmCheckWin_);
            wmCheckWin_ = XCB_NONE;
        }
        xcb_flush(conn_);
        xcb_ewmh_connection_wipe(&ewmh_);
        xcb_disconnect(conn_);
        conn_ = nullptr;
    }
}

bool WmCore::init() {
    config_.load();
    applyDisplaySetup();

    conn_ = xcb_connect(nullptr, &screenNum_);
    if (!conn_ || xcb_connection_has_error(conn_)) {
        qCritical() << "xowm: Failed to connect to X11 display.";
        return false;
    }

    const xcb_setup_t *setup = xcb_get_setup(conn_);
    auto iter = xcb_setup_roots_iterator(setup);
    for (int i = 0; i < screenNum_; ++i) xcb_screen_next(&iter);
    screen_ = iter.data;

    // Become window manager by claiming SubstructureRedirect on root
    const uint32_t rootMask = XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT |
    XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY |
    XCB_EVENT_MASK_STRUCTURE_NOTIFY |
    XCB_EVENT_MASK_PROPERTY_CHANGE |
    XCB_EVENT_MASK_POINTER_MOTION |
    XCB_EVENT_MASK_KEY_PRESS |
    XCB_EVENT_MASK_KEY_RELEASE |
    XCB_EVENT_MASK_BUTTON_PRESS |
    XCB_EVENT_MASK_FOCUS_CHANGE;
    auto cookie = xcb_change_window_attributes_checked(
        conn_, screen_->root, XCB_CW_EVENT_MASK, &rootMask);
    if (xcb_generic_error_t *err = xcb_request_check(conn_, cookie)) {
        std::free(err);
        qCritical() << "xowm: Another window manager is already running on this display.";
        return false;
    }

    xcb_intern_atom_cookie_t *ewmhCookies = xcb_ewmh_init_atoms(conn_, &ewmh_);
    if (!ewmhCookies || !xcb_ewmh_init_atoms_replies(&ewmh_, ewmhCookies, nullptr)) {
        qWarning() << "xowm: Partial EWMH atom initialization.";
    }
    atoms_.init(conn_, screenNum_);
    keySyms_ = xcb_key_symbols_alloc(conn_);

    initCursors();
    const uint32_t rootCursor = curNormal_;
    xcb_change_window_attributes(conn_, screen_->root, XCB_CW_CURSOR, &rootCursor);

    initWmCheckWindow();
    advertiseEwmhSupported();

    wallpaper_.init(conn_, screen_, &atoms_);

    const auto *randrExt = xcb_get_extension_data(conn_, &xcb_randr_id);
    if (randrExt && randrExt->present) {
        randrEventBase_ = randrExt->first_event;
        xcb_randr_select_input(conn_, screen_->root,
            XCB_RANDR_NOTIFY_MASK_SCREEN_CHANGE |
            XCB_RANDR_NOTIFY_MASK_CRTC_CHANGE |
            XCB_RANDR_NOTIFY_MASK_OUTPUT_CHANGE |
            XCB_RANDR_NOTIFY_MASK_OUTPUT_PROPERTY);
    }

    // Create desktop panel
    panel_ = new XowmPanel(config_);
    connect(panel_, &XowmPanel::menuActionTriggered, this, &WmCore::runCommand);
    connect(panel_, &XowmPanel::sessionActionRequested, this, &WmCore::handleSessionAction);
    connect(panel_, &XowmPanel::workspaceSwitchRequested, this, &WmCore::switchWorkspace);
    connect(panel_, &XowmPanel::menuOpened, this, [this](xcb_window_t popupWin) {
        const uint32_t above = XCB_STACK_MODE_ABOVE;
        xcb_configure_window(conn_, popupWin, XCB_CONFIG_WINDOW_STACK_MODE, &above);
        xcb_set_input_focus(conn_, XCB_INPUT_FOCUS_POINTER_ROOT, popupWin, lastEventTime_);
        xcb_flush(conn_);
    });
    connect(panel_, &XowmPanel::menuClosed, this, [this]() {
        if (focusedWin_ != XCB_NONE && findClient(focusedWin_)) {
            focusWindow(focusedWin_, /*raise=*/false);
        } else {
            xcb_set_input_focus(conn_, XCB_INPUT_FOCUS_POINTER_ROOT, wmCheckWin_, lastEventTime_);
            xcb_flush(conn_);
        }
    });
    connect(panel_, &XowmPanel::taskClicked, this, [this](xcb_window_t win) {
        ManagedClient *mc = findClient(win);
        if (!mc) return;
        if (mc->desktop >= 0 && mc->desktop != currentDesktop_) {
            switchWorkspace(mc->desktop);
        }
        if (mc->minimized) {
            toggleMinimize(win);
        } else if (focusedWin_ == win) {
            toggleMinimize(win);
        } else {
            focusWindow(win, true);
        }
    });
    connect(panel_, &XowmPanel::taskActionRequested, this, [this](xcb_window_t win, const QString &act) {
        if (act == "minimize") {
            toggleMinimize(win);
        } else if (act == "maximize") {
            toggleMaximize(win);
        } else if (act == "close") {
            closeWindow(win);
        } else if (act.startsWith("move_ws:")) {
            bool ok = false;
            const int target = act.mid(8).toInt(&ok);
            if (ok) moveClientToDesktop(win, target);
        }
    });

    // Alt+Tab OSD popup
    altTabPopup_ = new QWidget(nullptr);
    altTabPopup_->setWindowFlags(Qt::ToolTip | Qt::FramelessWindowHint |
    Qt::WindowStaysOnTopHint | Qt::BypassWindowManagerHint);
    altTabPopup_->setAttribute(Qt::WA_X11DoNotAcceptFocus, true);
    auto *atLay = new QHBoxLayout(altTabPopup_);
    atLay->setContentsMargins(18, 12, 18, 12);
    altTabLabel_ = new QLabel(altTabPopup_);
    altTabLabel_->setAlignment(Qt::AlignCenter);
    atLay->addWidget(altTabLabel_);
    altTabPopup_->setMinimumWidth(260);

    altTabTimer_ = new QTimer(this);
    altTabTimer_->setSingleShot(true);
    connect(altTabTimer_, &QTimer::timeout, this, &WmCore::commitAltTab);

    updateScreenGeometry();
    panel_->show();
    setupPanelProperties();
    initKeybinds();

    // Adopt already-mapped windows (seamless restart/handover)
    adoptExistingWindows();

    // Fault-isolated in-process notification daemon
    notifService_ = new NotifService(config_, this);
    if (enableNotifs_ && config_.notifEnabled) {
        if (!notifService_->start()) {
            qWarning() << "xowm: Notification service inactive; WM continues normally.";
        }
    }

    // Fault-isolated in-process system tray (XEmbed + SNI + DBusMenu)
    trayService_ = new TrayService(config_, this);
    if (!trayService_->start(conn_, screen_->root, screenNum_, panel_)) {
        qWarning() << "xowm: System tray inactive; WM continues normally.";
    }

    // Hook X11 event fd into Qt's main loop (zero busy-polling)
    x11Notifier_ = new QSocketNotifier(xcb_get_file_descriptor(conn_), QSocketNotifier::Read, this);
    connect(x11Notifier_, &QSocketNotifier::activated, this, &WmCore::processXcbEvents);

    // Watch config file for live reload
    configWatcher_ = new QFileSystemWatcher(this);
    const QString cfgPath = XowmConfig::defaultPath();
    if (QFileInfo::exists(cfgPath)) {
        configWatcher_->addPath(cfgPath);
    }
    connect(configWatcher_, &QFileSystemWatcher::fileChanged, this, [this](const QString &path) {
        QTimer::singleShot(150, this, [this, path]() {
            if (!shutDown_ && configWatcher_ && !configWatcher_->files().contains(path) &&
                QFileInfo::exists(path)) {
                configWatcher_->addPath(path);
                }
                if (!shutDown_) reloadConfig();
        });
    });

    // Launch configured startup commands after WM + EWMH + DBus notifs + tray are ready
    for (const QString &cmd : config_.startupCommands) {
        QProcess::startDetached("/bin/sh", {"-c", cmd});
    }

    xcb_flush(conn_);
    QString displayPowerError;
    if (!displayPower_.apply(config_, &displayPowerError)) {
        qWarning() << "xowm: Could not apply display power settings:" << displayPowerError;
    }
    processXcbEvents();
    return true;
}

void WmCore::requestReload() {
    reloadConfig();
}

void WmCore::applyDisplaySetup() {
    if (!config_.applyDisplayScript) return;
    const QString script = QDir::homePath() + "/.xowm-display.sh";
    const QFileInfo fi(script);
    if (fi.exists() && fi.isExecutable()) {
        QProcess p;
        p.start(script);
        p.waitForFinished(2500);
    } else if (!QStandardPaths::findExecutable("xrandr").isEmpty()) {
        QProcess p;
        p.start("xrandr", {"--auto"});
        p.waitForFinished(2000);
    }
}

void WmCore::initCursors() {
    cursorFont_ = xcb_generate_id(conn_);
    xcb_open_font(conn_, cursorFont_, 6, "cursor");

    auto makeCursor = [this](uint16_t glyph) -> xcb_cursor_t {
        const xcb_cursor_t c = xcb_generate_id(conn_);
        xcb_create_glyph_cursor(conn_, c, cursorFont_, cursorFont_,
                                glyph, glyph + 1,
                                0, 0, 0,
                                0xffff, 0xffff, 0xffff);
        return c;
    };

    curNormal_ = makeCursor(kCursorLeftPtr);
    curMove_   = makeCursor(kCursorFleur);
    curH_      = makeCursor(kCursorHorz);
    curV_      = makeCursor(kCursorVert);
    curFDiag_  = makeCursor(kCursorTopLeft);
    curBDiag_  = makeCursor(kCursorTopRight);
}

void WmCore::destroyCursors() {
    if (!conn_) return;
    for (xcb_cursor_t c : {curNormal_, curMove_, curH_, curV_, curFDiag_, curBDiag_}) {
        if (c != XCB_NONE) xcb_free_cursor(conn_, c);
    }
    curNormal_ = curMove_ = curH_ = curV_ = curFDiag_ = curBDiag_ = XCB_NONE;
    if (cursorFont_ != XCB_NONE) {
        xcb_close_font(conn_, cursorFont_);
        cursorFont_ = XCB_NONE;
    }
}

xcb_cursor_t WmCore::cursorForHit(FrameHit hit) const {
    switch (hit) {
        case FrameHit::EdgeLeft:
        case FrameHit::EdgeRight:  return curH_;
        case FrameHit::EdgeTop:
        case FrameHit::EdgeBottom: return curV_;
        case FrameHit::CornerTL:
        case FrameHit::CornerBR:   return curFDiag_;
        case FrameHit::CornerTR:
        case FrameHit::CornerBL:   return curBDiag_;
        default:                   return curNormal_;
    }
}

void WmCore::initWmCheckWindow() {
    wmCheckWin_ = xcb_generate_id(conn_);
    xcb_create_window(conn_, XCB_COPY_FROM_PARENT, wmCheckWin_, screen_->root,
                      -1, -1, 1, 1, 0,
                      XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT,
                      0, nullptr);

    const char *wmName = "XOWM";
    xcb_ewmh_set_supporting_wm_check(&ewmh_, screen_->root, wmCheckWin_);
    xcb_ewmh_set_supporting_wm_check(&ewmh_, wmCheckWin_, wmCheckWin_);
    xcb_ewmh_set_wm_name(&ewmh_, wmCheckWin_, static_cast<uint32_t>(std::strlen(wmName)), wmName);
    xcb_ewmh_set_wm_pid(&ewmh_, wmCheckWin_, static_cast<uint32_t>(::getpid()));

    // Keep WM check window focused initially until a client window claims focus
    xcb_set_input_focus(conn_, XCB_INPUT_FOCUS_POINTER_ROOT, wmCheckWin_, XCB_CURRENT_TIME);
}

void WmCore::advertiseEwmhSupported() {
    const xcb_atom_t supported[] = {
        ewmh_._NET_SUPPORTED,
        ewmh_._NET_SUPPORTING_WM_CHECK,
        ewmh_._NET_CLIENT_LIST,
        ewmh_._NET_CLIENT_LIST_STACKING,
        ewmh_._NET_ACTIVE_WINDOW,
        ewmh_._NET_NUMBER_OF_DESKTOPS,
        ewmh_._NET_CURRENT_DESKTOP,
        ewmh_._NET_DESKTOP_NAMES,
        ewmh_._NET_DESKTOP_GEOMETRY,
        ewmh_._NET_DESKTOP_VIEWPORT,
        ewmh_._NET_WORKAREA,
        ewmh_._NET_FRAME_EXTENTS,
        ewmh_._NET_REQUEST_FRAME_EXTENTS,
        ewmh_._NET_CLOSE_WINDOW,
        ewmh_._NET_MOVERESIZE_WINDOW,
        ewmh_._NET_WM_NAME,
        ewmh_._NET_WM_ICON,
        ewmh_._NET_WM_DESKTOP,
        ewmh_._NET_WM_STRUT,
        ewmh_._NET_WM_STRUT_PARTIAL,
        ewmh_._NET_WM_WINDOW_TYPE,
        ewmh_._NET_WM_STATE,
        ewmh_._NET_WM_STATE_FULLSCREEN,
        ewmh_._NET_WM_STATE_MAXIMIZED_HORZ,
        ewmh_._NET_WM_STATE_MAXIMIZED_VERT,
        ewmh_._NET_WM_STATE_HIDDEN,
        ewmh_._NET_WM_STATE_DEMANDS_ATTENTION,
        ewmh_._NET_WM_STATE_SKIP_TASKBAR,
        atoms_.netWmStateFocused,
    };
    xcb_ewmh_set_supported(&ewmh_, screenNum_,
                           static_cast<uint32_t>(sizeof(supported) / sizeof(supported[0])),
                           const_cast<xcb_atom_t *>(supported));

    const uint32_t wsCount = static_cast<uint32_t>(qBound(1, config_.workspaces, 9));
    xcb_ewmh_set_number_of_desktops(&ewmh_, screenNum_, wsCount);
    xcb_ewmh_set_current_desktop(&ewmh_, screenNum_, static_cast<uint32_t>(currentDesktop_));

    QByteArray names;
    for (uint32_t i = 0; i < wsCount; ++i) {
        names.append(QByteArray::number(i + 1));
        names.append('\0');
    }
    xcb_ewmh_set_desktop_names(&ewmh_, screenNum_, static_cast<uint32_t>(names.size()), names.constData());

    QVector<xcb_ewmh_coordinates_t> viewports(static_cast<int>(wsCount));
    for (int i = 0; i < viewports.size(); ++i) {
        viewports[i].x = 0;
        viewports[i].y = 0;
    }
    xcb_ewmh_set_desktop_viewport(&ewmh_, screenNum_, wsCount, viewports.data());
}

void WmCore::setupPanelProperties() {
    if (!panel_) return;
    const xcb_window_t pw = static_cast<xcb_window_t>(panel_->winId());
    xcb_atom_t dockType = ewmh_._NET_WM_WINDOW_TYPE_DOCK;
    xcb_ewmh_set_wm_window_type(&ewmh_, pw, 1, &dockType);

    xcb_ewmh_wm_strut_partial_t strut{};
    const QRect panelArea = primaryOutputGeometry_.isValid()
        ? primaryOutputGeometry_ : QRect(0, 0, screenW_, screenH_);
    if (config_.panelPosition == "top") {
        strut.top = static_cast<uint32_t>(qMax(0, panelArea.y() + config_.panelHeight));
        strut.top_start_x = static_cast<uint32_t>(qMax(0, panelArea.x()));
        strut.top_end_x = static_cast<uint32_t>(qMax(0, panelArea.right()));
    } else {
        const int panelTop = panelArea.y() + panelArea.height() - config_.panelHeight;
        strut.bottom = static_cast<uint32_t>(qMax(0, screenH_ - panelTop));
        strut.bottom_start_x = static_cast<uint32_t>(qMax(0, panelArea.x()));
        strut.bottom_end_x = static_cast<uint32_t>(qMax(0, panelArea.right()));
    }
    xcb_ewmh_set_wm_strut_partial(&ewmh_, pw, strut);
    updateWorkarea();
}

QRect WmCore::workareaRect() const {
    if (config_.panelPosition == "top") {
        return QRect(0, config_.panelHeight, screenW_, qMax(1, screenH_ - config_.panelHeight));
    }
    return QRect(0, 0, screenW_, qMax(1, screenH_ - config_.panelHeight));
}

void WmCore::updateWorkarea() {
    const uint32_t wsCount = static_cast<uint32_t>(qBound(1, config_.workspaces, 9));
    const QRect wa = workareaRect();
    QVector<xcb_ewmh_geometry_t> areas(static_cast<int>(wsCount));
    for (int i = 0; i < areas.size(); ++i) {
        areas[i].x = static_cast<uint32_t>(wa.x());
        areas[i].y = static_cast<uint32_t>(wa.y());
        areas[i].width = static_cast<uint32_t>(wa.width());
        areas[i].height = static_cast<uint32_t>(wa.height());
    }
    xcb_ewmh_set_workarea(&ewmh_, screenNum_, wsCount, areas.data());
    xcb_ewmh_set_desktop_geometry(&ewmh_, screenNum_,
                                  static_cast<uint32_t>(screenW_),
                                  static_cast<uint32_t>(screenH_));
}

void WmCore::updateScreenGeometry() {
    auto *geom = xcb_get_geometry_reply(conn_, xcb_get_geometry(conn_, screen_->root), nullptr);
    if (!geom) return;
    screenW_ = geom->width;
    screenH_ = geom->height;
    std::free(geom);

    randrOutputs_ = queryRandrOutputs();
    const bool isDark = ThemeEngine::isDarkTheme(config_);
    wallpaper_.applyForOutputs(screenW_, screenH_, config_.wallpaperPath, config_.wallpaperMode,
                               isDark ? QColor("#121016") : QColor("#d9dde2"),
                               config_.wallpaperPathsByOutput, randrOutputs_);

    if (panel_) {
        panel_->updateGeometryForScreen(screenW_, screenH_, primaryOutputGeometry_);
        setupPanelProperties();
    } else {
        updateWorkarea();
    }

    // Re-clamp maximized/fullscreen frames to updated output dimensions
    const QRect wa = workareaRect();
    for (auto &kv : clients_) {
        ManagedClient *mc = kv.second.get();
        if (mc->fullscreen) {
            mc->frame->setGeometry(QRect(0, 0, screenW_, screenH_));
            sendConfigureNotify(mc);
        } else if (mc->maximized) {
            mc->frame->setGeometry(wa);
            sendConfigureNotify(mc);
        }
    }

    updatePanelVisibilityForFullscreen();
    xcb_flush(conn_);
}

QList<WallpaperOutput> WmCore::queryRandrOutputs() {
    QList<WallpaperOutput> outputs;
    primaryOutputGeometry_ = QRect(0, 0, screenW_, screenH_);
    const auto *extension = xcb_get_extension_data(conn_, &xcb_randr_id);
    if (!extension || !extension->present) {
        return outputs;
    }

    const auto resourcesReply = xcb_randr_get_screen_resources_current_reply(
        conn_, xcb_randr_get_screen_resources_current(conn_, screen_->root), nullptr);
    if (!resourcesReply) return outputs;

    const auto primaryReply = xcb_randr_get_output_primary_reply(
        conn_, xcb_randr_get_output_primary(conn_, screen_->root), nullptr);
    const xcb_randr_output_t primaryOutput = primaryReply ? primaryReply->output : XCB_NONE;
    bool foundPrimary = false;
    const int outputCount = xcb_randr_get_screen_resources_current_outputs_length(resourcesReply);
    const xcb_randr_output_t *outputIds =
        xcb_randr_get_screen_resources_current_outputs(resourcesReply);
    for (int i = 0; i < outputCount; ++i) {
        const auto outputInfo = xcb_randr_get_output_info_reply(
            conn_, xcb_randr_get_output_info(conn_, outputIds[i], resourcesReply->config_timestamp),
            nullptr);
        if (!outputInfo) continue;
        if (outputInfo->connection != XCB_RANDR_CONNECTION_CONNECTED ||
            outputInfo->crtc == XCB_NONE) {
            std::free(outputInfo);
            continue;
        }

        const auto crtcInfo = xcb_randr_get_crtc_info_reply(
            conn_, xcb_randr_get_crtc_info(conn_, outputInfo->crtc,
                                           resourcesReply->config_timestamp), nullptr);
        if (crtcInfo) {
            const QString name = QString::fromLocal8Bit(
                reinterpret_cast<const char *>(xcb_randr_get_output_info_name(outputInfo)),
                outputInfo->name_len);
            const QRect geometry(crtcInfo->x, crtcInfo->y,
                                 crtcInfo->width, crtcInfo->height);
            if (!name.isEmpty() && geometry.isValid()) {
                outputs.append({name, geometry});
                if (outputIds[i] == primaryOutput) {
                    primaryOutputGeometry_ = geometry;
                    foundPrimary = true;
                }
            }
            std::free(crtcInfo);
        }
        std::free(outputInfo);
    }

    if (!foundPrimary && !outputs.isEmpty()) primaryOutputGeometry_ = outputs.constFirst().geometry;
    if (primaryReply) std::free(primaryReply);
    std::free(resourcesReply);
    return outputs;
}

void WmCore::ungrabAllKeys() {
    if (conn_ && screen_) {
        xcb_ungrab_key(conn_, XCB_GRAB_ANY, screen_->root, XCB_MOD_MASK_ANY);
    }
    grabbedKeys_.clear();
}

void WmCore::initKeybinds() {
    if (!conn_ || !screen_ || !keySyms_) return;
    ungrabAllKeys();

    auto grabCombo = [&](uint16_t modMask, xcb_keysym_t sym, const QString &action) {
        if (!sym) return;
        xcb_keycode_t *codes = xcb_key_symbols_get_keycode(keySyms_, sym);
        if (!codes) return;
        for (int i = 0; codes[i] != XCB_NO_SYMBOL; ++i) {
            const xcb_keycode_t kc = codes[i];
            for (uint16_t extra : {uint16_t(0), uint16_t(XCB_MOD_MASK_2),
                uint16_t(XCB_MOD_MASK_LOCK),
                 uint16_t(XCB_MOD_MASK_2 | XCB_MOD_MASK_LOCK)}) {
                xcb_grab_key(conn_, 1, screen_->root, static_cast<uint16_t>(modMask | extra), kc,
                             XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
                 }
                 grabbedKeys_.append({modMask, kc, action});
        }
        std::free(codes);
    };

    for (const auto &kb : config_.keybinds) {
        grabCombo(modMaskFromString(kb.mask), keysymFromName(kb.key), kb.action);
    }

    // Core WM shortcuts
    grabCombo(XCB_MOD_MASK_1, keysymFromName("F11"), "fullscreen");
    grabCombo(XCB_MOD_MASK_1, keysymFromName("Tab"), "alttab");
    grabCombo(static_cast<uint16_t>(XCB_MOD_MASK_1 | XCB_MOD_MASK_SHIFT), keysymFromName("Tab"), "alttab_prev");

    xcb_flush(conn_);
}

FrameStyle WmCore::currentFrameStyle() const {
    FrameStyle st;
    st.isDark = ThemeEngine::isDarkTheme(config_);
    st.accent = config_.accentColor;
    st.fontFamily = config_.fontFamily;
    st.fontSize = config_.fontSize;
    return st;
}

void WmCore::reloadConfig() {
    const int prevWorkspaces = config_.workspaces;
    config_.load();
    QString displayPowerError;
    if (!displayPower_.apply(config_, &displayPowerError)) {
        qWarning() << "xowm: Could not apply display power settings:" << displayPowerError;
    }

    if (currentDesktop_ >= config_.workspaces) {
        currentDesktop_ = qMax(0, config_.workspaces - 1);
    }
    if (prevWorkspaces != config_.workspaces) {
        for (auto &kv : clients_) {
            ManagedClient *mc = kv.second.get();
            if (mc->desktop >= config_.workspaces) {
                mc->desktop = config_.workspaces - 1;
                xcb_ewmh_set_wm_desktop(&ewmh_, mc->client, static_cast<uint32_t>(mc->desktop));
            }
        }
        advertiseEwmhSupported();
    }

    ThemeEngine::applyQtRuntime(config_);

    const FrameStyle st = currentFrameStyle();
    for (auto &kv : clients_) {
        ManagedClient *mc = kv.second.get();
        mc->frame->setStyle(st);
        const uint32_t mask = XCB_CW_EVENT_MASK;
        uint32_t fmask = XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT |
        XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY |
        XCB_EVENT_MASK_BUTTON_PRESS |
        XCB_EVENT_MASK_BUTTON_RELEASE |
        XCB_EVENT_MASK_POINTER_MOTION |
        XCB_EVENT_MASK_LEAVE_WINDOW |
        XCB_EVENT_MASK_EXPOSURE;
        if (config_.focusPolicy == "sloppy") {
            fmask |= XCB_EVENT_MASK_ENTER_WINDOW;
        }
        xcb_change_window_attributes(conn_, mc->frame->frameWin(), mask, &fmask);
        updateFrameExtents(mc);
    }

    if (panel_) {
        panel_->applyTheme(config_);
        panel_->rebuildStartMenu(config_);
        panel_->updateGeometryForScreen(screenW_, screenH_, primaryOutputGeometry_);
        setupPanelProperties();
    }

    if (trayService_) {
        trayService_->applyTheme(config_);
    }

    if (notifService_) {
        notifService_->updateConfig(config_);
    }

    const bool isDark = ThemeEngine::isDarkTheme(config_);
    wallpaper_.applyForOutputs(screenW_, screenH_, config_.wallpaperPath, config_.wallpaperMode,
                               isDark ? QColor("#121016") : QColor("#d9dde2"),
                               config_.wallpaperPathsByOutput, randrOutputs_);

    initKeybinds();
    restackAll();
    syncPanelState();
    xcb_flush(conn_);
}

void WmCore::adoptExistingWindows() {
    auto *tree = xcb_query_tree_reply(conn_, xcb_query_tree(conn_, screen_->root), nullptr);
    if (!tree) return;

    const int len = xcb_query_tree_children_length(tree);
    const xcb_window_t *children = xcb_query_tree_children(tree);
    for (int i = 0; i < len; ++i) {
        const xcb_window_t w = children[i];
        if (isOwnWindow(w)) continue;

        auto *attr = xcb_get_window_attributes_reply(conn_, xcb_get_window_attributes(conn_, w), nullptr);
        if (!attr) continue;
        const bool viewable = (attr->map_state == XCB_MAP_STATE_VIEWABLE);
        const bool isOverride = (attr->override_redirect != 0);
        std::free(attr);

        if (!viewable || isOverride || shouldIgnoreWindowType(w)) continue;
        manageWindow(w, /*alreadyMapped=*/true);
    }
    std::free(tree);
    focusTopmostOnCurrentDesktop();
}

bool WmCore::isOwnWindow(xcb_window_t win) const {
    if (win == XCB_NONE || win == screen_->root || win == wmCheckWin_) return true;
    if (frameToClient_.contains(win)) return true;
    if (panel_ && panel_->ownsWindow(win)) return true;
    if (altTabPopup_ && win == static_cast<xcb_window_t>(altTabPopup_->winId())) return true;
    if (notifService_ && notifService_->ownsWindow(win)) return true;
    if (trayService_ && trayService_->ownsWindow(win)) return true;
    return false;
}

bool WmCore::shouldIgnoreWindowType(xcb_window_t win) const {
    xcb_ewmh_get_atoms_reply_t types{};
    bool ignore = false;
    if (xcb_ewmh_get_wm_window_type_reply(
        &ewmh_, xcb_ewmh_get_wm_window_type(&ewmh_, win), &types, nullptr)) {
        for (uint32_t i = 0; i < types.atoms_len; ++i) {
            const xcb_atom_t a = types.atoms[i];
            if (a == ewmh_._NET_WM_WINDOW_TYPE_DOCK ||
                a == ewmh_._NET_WM_WINDOW_TYPE_DESKTOP ||
                a == ewmh_._NET_WM_WINDOW_TYPE_SPLASH ||
                a == ewmh_._NET_WM_WINDOW_TYPE_TOOLTIP ||
                a == ewmh_._NET_WM_WINDOW_TYPE_POPUP_MENU ||
                a == ewmh_._NET_WM_WINDOW_TYPE_DROPDOWN_MENU ||
                a == ewmh_._NET_WM_WINDOW_TYPE_MENU ||
                a == ewmh_._NET_WM_WINDOW_TYPE_COMBO ||
                a == ewmh_._NET_WM_WINDOW_TYPE_DND ||
                a == ewmh_._NET_WM_WINDOW_TYPE_NOTIFICATION) {
                ignore = true;
            break;
                }
        }
        xcb_ewmh_get_atoms_reply_wipe(&types);
        }
        return ignore;
}

void WmCore::processXcbEvents() {
    if (shutDown_ || !conn_) return;

    while (xcb_generic_event_t *event = xcb_poll_for_event(conn_)) {
        const uint8_t type = event->response_type & ~0x80;

        bool isWmClientMsg = false;
        if (type == XCB_CLIENT_MESSAGE) {
            const auto *cm = reinterpret_cast<const xcb_client_message_event_t *>(event);
            isWmClientMsg = (cm->type == ewmh_._NET_WM_STATE ||
            cm->type == ewmh_._NET_CURRENT_DESKTOP ||
            cm->type == ewmh_._NET_ACTIVE_WINDOW ||
            cm->type == ewmh_._NET_CLOSE_WINDOW ||
            cm->type == ewmh_._NET_WM_DESKTOP ||
            cm->type == ewmh_._NET_MOVERESIZE_WINDOW ||
            cm->type == ewmh_._NET_REQUEST_FRAME_EXTENTS ||
            cm->type == atoms_.wmChangeState ||
            findClient(cm->window) != nullptr);
        }

        if (!isWmClientMsg && trayService_ && trayService_->handleXcbEvent(event)) {
            std::free(event);
            continue;
        }

        if (randrEventBase_ &&
            (type == randrEventBase_ + XCB_RANDR_SCREEN_CHANGE_NOTIFY ||
             type == randrEventBase_ + XCB_RANDR_NOTIFY)) {
            updateScreenGeometry();
        } else {
            switch (type) {
                case XCB_MAP_REQUEST:
                    handleMapRequest(reinterpret_cast<xcb_map_request_event_t *>(event));
                    break;
                case XCB_CONFIGURE_REQUEST:
                    handleConfigureRequest(reinterpret_cast<xcb_configure_request_event_t *>(event));
                    break;
                case XCB_PROPERTY_NOTIFY:
                    handlePropertyNotify(reinterpret_cast<xcb_property_notify_event_t *>(event));
                    break;
                case XCB_UNMAP_NOTIFY:
                    handleUnmapNotify(reinterpret_cast<xcb_unmap_notify_event_t *>(event));
                    break;
                case XCB_DESTROY_NOTIFY:
                    handleDestroyNotify(reinterpret_cast<xcb_destroy_notify_event_t *>(event));
                    break;
                case XCB_REPARENT_NOTIFY:
                    handleReparentNotify(reinterpret_cast<xcb_reparent_notify_event_t *>(event));
                    break;
                case XCB_CLIENT_MESSAGE:
                    handleClientMessage(reinterpret_cast<xcb_client_message_event_t *>(event));
                    break;
                case XCB_KEY_PRESS:
                    handleKeyPress(reinterpret_cast<xcb_key_press_event_t *>(event));
                    break;
                case XCB_KEY_RELEASE:
                    handleKeyRelease(reinterpret_cast<xcb_key_release_event_t *>(event));
                    break;
                case XCB_BUTTON_PRESS:
                    handleButtonPress(reinterpret_cast<xcb_button_press_event_t *>(event));
                    break;
                case XCB_BUTTON_RELEASE:
                    handleButtonRelease(reinterpret_cast<xcb_button_release_event_t *>(event));
                    break;
                case XCB_MOTION_NOTIFY:
                    handleMotionNotify(reinterpret_cast<xcb_motion_notify_event_t *>(event));
                    break;
                case XCB_LEAVE_NOTIFY:
                    handleLeaveNotify(reinterpret_cast<xcb_leave_notify_event_t *>(event));
                    break;
                case XCB_ENTER_NOTIFY:
                    handleEnterNotify(reinterpret_cast<xcb_enter_notify_event_t *>(event));
                    break;
                case XCB_EXPOSE:
                    handleExpose(reinterpret_cast<xcb_expose_event_t *>(event));
                    break;
                default:
                    break;
            }
        }
        std::free(event);
    }
    xcb_flush(conn_);
}

void WmCore::handleMapRequest(xcb_map_request_event_t *e) {
    if (isOwnWindow(e->window)) {
        xcb_map_window(conn_, e->window);
        return;
    }

    auto *attr = xcb_get_window_attributes_reply(
        conn_, xcb_get_window_attributes(conn_, e->window), nullptr);
    if (attr) {
        const bool isOverride = (attr->override_redirect != 0);
        std::free(attr);
        if (isOverride) {
            xcb_map_window(conn_, e->window);
            return;
        }
    }

    if (shouldIgnoreWindowType(e->window)) {
        xcb_map_window(conn_, e->window);
        return;
    }

    if (ManagedClient *mc = findClient(e->window)) {
        if (mc->desktop >= 0 && mc->desktop != currentDesktop_) {
            switchWorkspace(mc->desktop);
        }
        mc->minimized = false;
        updateClientWmState(mc, XCB_ICCCM_WM_STATE_NORMAL);
        updateClientNetWmState(mc);
        mc->frame->map();
        focusWindow(e->window, true);
        return;
    }

    manageWindow(e->window, /*alreadyMapped=*/false);
}

void WmCore::manageWindow(xcb_window_t win, bool alreadyMapped) {
    if (findClient(win)) return;

    auto mc = std::make_unique<ManagedClient>();
    mc->client = win;

    // Query initial geometry before reparenting
    int reqX = 0, reqY = 0, reqW = 640, reqH = 420;
    if (auto *g = xcb_get_geometry_reply(conn_, xcb_get_geometry(conn_, win), nullptr)) {
        reqX = g->x;
        reqY = g->y;
        reqW = g->width;
        reqH = g->height;
        std::free(g);
    }

    readAllClientProperties(mc.get());

    const int initDesktop = readInitialDesktop(win);
    ManagedClient *parentClient = findClient(mc->transientFor);
    if (parentClient) {
        mc->desktop = parentClient->desktop;
    } else {
        mc->desktop = initDesktop;
    }

    mc->frame = std::make_unique<XcbWindowFrame>(conn_, screen_, win, currentFrameStyle());
    mc->frame->setTitle(mc->title);
    mc->frame->setIcon(mc->icon);
    mc->frame->setBorderless(mc->borderless);
    mc->frame->setUrgent(mc->urgent);

    if (config_.focusPolicy == "sloppy") {
        const uint32_t fmask = XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT |
        XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY |
        XCB_EVENT_MASK_BUTTON_PRESS |
        XCB_EVENT_MASK_BUTTON_RELEASE |
        XCB_EVENT_MASK_POINTER_MOTION |
        XCB_EVENT_MASK_LEAVE_WINDOW |
        XCB_EVENT_MASK_ENTER_WINDOW |
        XCB_EVENT_MASK_EXPOSURE;
        xcb_change_window_attributes(conn_, mc->frame->frameWin(), XCB_CW_EVENT_MASK, &fmask);
    }

    const QRect wa = workareaRect();
    const QSize clampedClient = clampClientSize(mc.get(), QSize(reqW, reqH));
    const QSize frameSize = mc->frame->frameSizeForClient(clampedClient);

    int fw = qMin(frameSize.width(), wa.width());
    int fh = qMin(frameSize.height(), wa.height());
    int fx = wa.x() + (wa.width() - fw) / 2;
    int fy = wa.y() + (wa.height() - fh) / 2;

    if (parentClient) {
        const QRect pgeo = parentClient->frame->geometry();
        fx = pgeo.x() + (pgeo.width() - fw) / 2;
        fy = pgeo.y() + (pgeo.height() - fh) / 2;
    } else if (alreadyMapped || mc->hints.hasUserPos || mc->hints.hasProgPos) {
        fx = (mc->hints.hasUserPos || mc->hints.hasProgPos) ? mc->hints.posX : reqX;
        fy = (mc->hints.hasUserPos || mc->hints.hasProgPos) ? mc->hints.posY : reqY;
    } else {
        const int cascade = (clientOrder_.size() % 6) * 26;
        fx = wa.x() + 40 + cascade;
        fy = wa.y() + 30 + cascade;
    }

    fx = qBound(wa.x(), fx, qMax(wa.x(), wa.right() - fw + 1));
    fy = qBound(wa.y(), fy, qMax(wa.y(), wa.bottom() - fh + 1));

    // Add to save-set so client survives even an unexpected WM crash
    xcb_change_save_set(conn_, XCB_SET_MODE_INSERT, win);

    const uint32_t zeroBorder = 0;
    xcb_configure_window(conn_, win, XCB_CONFIG_WINDOW_BORDER_WIDTH, &zeroBorder);

    const uint32_t clientMask = XCB_EVENT_MASK_PROPERTY_CHANGE |
    XCB_EVENT_MASK_STRUCTURE_NOTIFY |
    XCB_EVENT_MASK_FOCUS_CHANGE;
    xcb_change_window_attributes(conn_, win, XCB_CW_EVENT_MASK, &clientMask);

    // Single-layer pure-XCB reparenting: root -> frameWin -> clientWin
    xcb_reparent_window(conn_, win, mc->frame->frameWin(),
                        static_cast<int16_t>(mc->frame->clientOffsetX()),
                        static_cast<int16_t>(mc->frame->clientOffsetY()));

    mc->frame->setGeometry(QRect(fx, fy, fw, fh));

    // Check initial _NET_WM_STATE
    bool wantsFullscreen = false;
    bool wantsMax = false;
    xcb_ewmh_get_atoms_reply_t states{};
    if (xcb_ewmh_get_wm_state_reply(&ewmh_, xcb_ewmh_get_wm_state(&ewmh_, win), &states, nullptr)) {
        for (uint32_t i = 0; i < states.atoms_len; ++i) {
            if (states.atoms[i] == ewmh_._NET_WM_STATE_FULLSCREEN) wantsFullscreen = true;
            if (states.atoms[i] == ewmh_._NET_WM_STATE_MAXIMIZED_HORZ ||
                states.atoms[i] == ewmh_._NET_WM_STATE_MAXIMIZED_VERT) {
                wantsMax = true;
                }
        }
        xcb_ewmh_get_atoms_reply_wipe(&states);
    }

    const xcb_window_t fwId = mc->frame->frameWin();
    ManagedClient *raw = mc.get();
    clients_.emplace(win, std::move(mc));
    frameToClient_.insert(fwId, win);
    clientOrder_.append(win);
    stackingOrder_.append(win);

    xcb_ewmh_set_wm_desktop(&ewmh_, win, static_cast<uint32_t>(raw->desktop));
    updateFrameExtents(raw);
    updateClientWmState(raw, XCB_ICCCM_WM_STATE_NORMAL);

    // Map client inside frame first; map frame only if visible on current workspace
    xcb_map_window(conn_, win);
    if (raw->desktop < 0 || raw->desktop == currentDesktop_) {
        raw->frame->map();
    }

    // Deliver accurate root-relative geometry immediately for XDND hit-testing
    sendConfigureNotify(raw);

    if (wantsFullscreen) {
        setFullscreen(win, true);
    } else if (wantsMax) {
        toggleMaximize(win);
    }

    if (raw->desktop < 0 || raw->desktop == currentDesktop_) {
        focusWindow(win, true);
    } else {
        updatePassiveButtonGrabs(raw);
        updateClientLists();
        syncPanelState();
    }
}

void WmCore::unmanageWindow(xcb_window_t win, bool reparentToRoot, bool destroyed) {
    auto it = clients_.find(win);
    if (it == clients_.end()) return;

    if (dragClient_ == win) endDrag();
    if (activeBtnClient_ == win) {
        activeBtnClient_ = XCB_NONE;
        pressedBtn_ = FrameBtn::None;
    }

    ManagedClient *mc = it->second.get();
    const xcb_window_t fwId = mc->frame->frameWin();
    const QRect frameGeo = mc->frame->geometry();
    const int clientX = frameGeo.x() + mc->frame->clientOffsetX();
    const int clientY = frameGeo.y() + mc->frame->clientOffsetY();

    if (!destroyed) {
        if (mc->grabActive) {
            xcb_ungrab_button(conn_, XCB_BUTTON_INDEX_ANY, win, XCB_MOD_MASK_ANY);
            mc->grabActive = false;
        }
        if (reparentToRoot) {
            xcb_reparent_window(conn_, win, screen_->root,
                                static_cast<int16_t>(clientX),
                                static_cast<int16_t>(clientY));
            if (shutDown_) {
                xcb_map_window(conn_, win);
            } else {
                updateClientWmState(mc, XCB_ICCCM_WM_STATE_WITHDRAWN);
            }
        }
        xcb_change_save_set(conn_, XCB_SET_MODE_DELETE, win);
    }

    frameToClient_.remove(fwId);
    clientOrder_.removeAll(win);
    stackingOrder_.removeAll(win);
    focusHistory_.removeAll(win);
    clients_.erase(it); // Destroys XcbWindowFrame cleanly after client reparenting

    if (!shutDown_) {
        if (focusedWin_ == win) {
            focusedWin_ = XCB_NONE;
            focusTopmostOnCurrentDesktop();
        } else {
            updateClientLists();
            updatePanelVisibilityForFullscreen();
            syncPanelState();
        }
    }
}

void WmCore::readAllClientProperties(ManagedClient *mc) {
    mc->title = readWindowTitle(mc->client);
    mc->icon = readWindowIcon(mc->client);
    mc->transientFor = readTransientFor(mc->client);
    mc->skipTaskbar = readSkipTaskbar(mc->client);
    readProtocols(mc);
    readWmHints(mc);
    readNormalHints(mc);
    readWmClass(mc);
    readMotifHints(mc);
}

void WmCore::readProtocols(ManagedClient *mc) {
    mc->supportsDelete = false;
    mc->supportsTakeFocus = false;
    xcb_icccm_get_wm_protocols_reply_t protos{};
    if (xcb_icccm_get_wm_protocols_reply(
        conn_, xcb_icccm_get_wm_protocols(conn_, mc->client, atoms_.wmProtocols), &protos, nullptr)) {
        for (uint32_t i = 0; i < protos.atoms_len; ++i) {
            if (protos.atoms[i] == atoms_.wmDeleteWindow) mc->supportsDelete = true;
            if (protos.atoms[i] == atoms_.wmTakeFocus)    mc->supportsTakeFocus = true;
        }
        xcb_icccm_get_wm_protocols_reply_wipe(&protos);
        }
}

void WmCore::readWmHints(ManagedClient *mc) {
    mc->acceptsInput = true;
    mc->urgent = false;
    xcb_icccm_wm_hints_t hints{};
    if (xcb_icccm_get_wm_hints_reply(conn_, xcb_icccm_get_wm_hints(conn_, mc->client), &hints, nullptr)) {
        if (hints.flags & XCB_ICCCM_WM_HINT_INPUT) {
            mc->acceptsInput = (hints.input != 0);
        }
        if (hints.flags & XCB_ICCCM_WM_HINT_X_URGENCY) {
            mc->urgent = true;
        }
    }
}

void WmCore::readNormalHints(ManagedClient *mc) {
    SizeHints sh;
    xcb_size_hints_t nh{};
    if (xcb_icccm_get_wm_normal_hints_reply(
        conn_, xcb_icccm_get_wm_normal_hints(conn_, mc->client), &nh, nullptr)) {
        if (nh.flags & XCB_ICCCM_SIZE_HINT_P_MIN_SIZE) {
            sh.minW = qMax(1, static_cast<int>(nh.min_width));
            sh.minH = qMax(1, static_cast<int>(nh.min_height));
        }
        if (nh.flags & XCB_ICCCM_SIZE_HINT_P_MAX_SIZE) {
            if (nh.max_width > 0)  sh.maxW = static_cast<int>(nh.max_width);
            if (nh.max_height > 0) sh.maxH = static_cast<int>(nh.max_height);
        }
        if (nh.flags & XCB_ICCCM_SIZE_HINT_P_RESIZE_INC) {
            sh.incW = qMax(1, static_cast<int>(nh.width_inc));
            sh.incH = qMax(1, static_cast<int>(nh.height_inc));
        }
        if (nh.flags & XCB_ICCCM_SIZE_HINT_BASE_SIZE) {
            sh.baseW = qMax(0, static_cast<int>(nh.base_width));
            sh.baseH = qMax(0, static_cast<int>(nh.base_height));
        }
        if (nh.flags & XCB_ICCCM_SIZE_HINT_US_POSITION) {
            sh.hasUserPos = true;
            sh.posX = nh.x;
            sh.posY = nh.y;
        } else if (nh.flags & XCB_ICCCM_SIZE_HINT_P_POSITION) {
            sh.hasProgPos = true;
            sh.posX = nh.x;
            sh.posY = nh.y;
        }
        }
        mc->hints = sh;
}

void WmCore::readWmClass(ManagedClient *mc) {
    xcb_icccm_get_wm_class_reply_t cls{};
    if (xcb_icccm_get_wm_class_reply(conn_, xcb_icccm_get_wm_class(conn_, mc->client), &cls, nullptr)) {
        mc->wmInstance = QString::fromLatin1(cls.instance_name);
        mc->wmClass = QString::fromLatin1(cls.class_name);
        xcb_icccm_get_wm_class_reply_wipe(&cls);
    }
}

void WmCore::readMotifHints(ManagedClient *mc) {
    mc->borderless = false;
    if (!config_.respectMotifHints || atoms_.motifWmHints == XCB_NONE) return;

    auto cookie = xcb_get_property(conn_, 0, mc->client, atoms_.motifWmHints,
                                   atoms_.motifWmHints, 0, 5);
    auto *reply = xcb_get_property_reply(conn_, cookie, nullptr);
    if (reply) {
        if (xcb_get_property_value_length(reply) >= static_cast<int>(sizeof(uint32_t) * 3)) {
            MotifWmHints mh{};
            const int copyBytes = qMin(xcb_get_property_value_length(reply),
                                       static_cast<int>(sizeof(MotifWmHints)));
            std::memcpy(&mh, xcb_get_property_value(reply), static_cast<size_t>(copyBytes));
            if ((mh.flags & kMwmHintsDecorations) && mh.decorations == 0) {
                mc->borderless = true;
            }
        }
        std::free(reply);
    }
}

xcb_window_t WmCore::readTransientFor(xcb_window_t win) const {
    xcb_window_t transient = XCB_NONE;
    if (!xcb_icccm_get_wm_transient_for_reply(
        conn_, xcb_icccm_get_wm_transient_for(conn_, win), &transient, nullptr)) {
        return XCB_NONE;
        }
        return transient;
}

QString WmCore::readWindowTitle(xcb_window_t win) const {
    xcb_ewmh_get_utf8_strings_reply_t utf8{};
    if (xcb_ewmh_get_wm_name_reply(&ewmh_, xcb_ewmh_get_wm_name(&ewmh_, win), &utf8, nullptr)) {
        const QString res = QString::fromUtf8(utf8.strings, static_cast<qsizetype>(utf8.strings_len));
        xcb_ewmh_get_utf8_strings_reply_wipe(&utf8);
        return res;
    }
    xcb_icccm_get_text_property_reply_t prop{};
    if (xcb_icccm_get_wm_name_reply(conn_, xcb_icccm_get_wm_name(conn_, win), &prop, nullptr)) {
        const QString res = QString::fromLatin1(prop.name, static_cast<qsizetype>(prop.name_len));
        xcb_icccm_get_text_property_reply_wipe(&prop);
        return res;
    }
    return {};
}

QIcon WmCore::readWindowIcon(xcb_window_t win) const {
    xcb_ewmh_get_wm_icon_reply_t icons{};
    if (!xcb_ewmh_get_wm_icon_reply(&ewmh_, xcb_ewmh_get_wm_icon(&ewmh_, win), &icons, nullptr)) {
        return {};
    }

    auto it = xcb_ewmh_get_wm_icon_iterator(&icons);
    QIcon bestIcon;
    int bestDiff = 9999;
    while (it.rem > 0) {
        if (it.data && it.width > 0 && it.height > 0 && it.width <= 256 && it.height <= 256) {
            const int diff = qAbs(static_cast<int>(it.width) - 24);
            if (diff < bestDiff) {
                QImage img(reinterpret_cast<const uchar *>(it.data),
                           static_cast<int>(it.width),
                           static_cast<int>(it.height),
                           QImage::Format_ARGB32);
                bestIcon = QIcon(QPixmap::fromImage(img.copy()));
                bestDiff = diff;
                if (diff == 0) break;
            }
        }
        xcb_ewmh_get_wm_icon_next(&it);
    }
    xcb_ewmh_get_wm_icon_reply_wipe(&icons);
    return bestIcon;
}

int WmCore::readInitialDesktop(xcb_window_t win) const {
    uint32_t d = 0;
    if (xcb_ewmh_get_wm_desktop_reply(&ewmh_, xcb_ewmh_get_wm_desktop(&ewmh_, win), &d, nullptr)) {
        if (d == 0xffffffffu) return -1;
        return qBound(0, static_cast<int>(d), qMax(0, config_.workspaces - 1));
    }
    return currentDesktop_;
}

bool WmCore::readSkipTaskbar(xcb_window_t win) const {
    bool skip = false;
    xcb_ewmh_get_atoms_reply_t states{};
    if (xcb_ewmh_get_wm_state_reply(&ewmh_, xcb_ewmh_get_wm_state(&ewmh_, win), &states, nullptr)) {
        for (uint32_t i = 0; i < states.atoms_len; ++i) {
            if (states.atoms[i] == ewmh_._NET_WM_STATE_SKIP_TASKBAR) {
                skip = true;
                break;
            }
        }
        xcb_ewmh_get_atoms_reply_wipe(&states);
    }
    return skip;
}

void WmCore::updateClientWmState(ManagedClient *mc, uint32_t state) {
    const uint32_t data[2] = {state, XCB_NONE};
    xcb_change_property(conn_, XCB_PROP_MODE_REPLACE, mc->client,
                        atoms_.wmState, atoms_.wmState, 32, 2, data);
}

void WmCore::updateClientNetWmState(ManagedClient *mc) {
    QVector<xcb_atom_t> list;
    if (mc->fullscreen) list.append(ewmh_._NET_WM_STATE_FULLSCREEN);
    if (mc->maximized) {
        list.append(ewmh_._NET_WM_STATE_MAXIMIZED_HORZ);
        list.append(ewmh_._NET_WM_STATE_MAXIMIZED_VERT);
    }
    if (mc->minimized) list.append(ewmh_._NET_WM_STATE_HIDDEN);
    if (mc->urgent)    list.append(ewmh_._NET_WM_STATE_DEMANDS_ATTENTION);
    if (mc->skipTaskbar) list.append(ewmh_._NET_WM_STATE_SKIP_TASKBAR);
    if (mc->client == focusedWin_ && atoms_.netWmStateFocused != XCB_NONE) {
        list.append(atoms_.netWmStateFocused);
    }
    xcb_ewmh_set_wm_state(&ewmh_, mc->client,
                          static_cast<uint32_t>(list.size()),
                          list.isEmpty() ? nullptr : list.data());
}

void WmCore::updateFrameExtents(ManagedClient *mc) {
    const uint32_t b = static_cast<uint32_t>(mc->frame->borderSize());
    const uint32_t top = static_cast<uint32_t>(mc->frame->borderSize() + mc->frame->titleHeight());
    xcb_ewmh_set_frame_extents(&ewmh_, mc->client, b, b, top, b);
}

// ICCCM §4.1.5: Reparented clients MUST receive root-relative synthetic ConfigureNotify
// so XDND coordinate translation (Dolphin <-> Chromium / Kate) stays accurate.
void WmCore::sendConfigureNotify(ManagedClient *mc) {
    const QRect fg = mc->frame->geometry();
    const QSize csz = mc->frame->clientSizeForFrame(fg.size());

    xcb_configure_notify_event_t cn{};
    cn.response_type = XCB_CONFIGURE_NOTIFY;
    cn.event = mc->client;
    cn.window = mc->client;
    cn.x = static_cast<int16_t>(fg.x() + mc->frame->clientOffsetX());
    cn.y = static_cast<int16_t>(fg.y() + mc->frame->clientOffsetY());
    cn.width = static_cast<uint16_t>(csz.width());
    cn.height = static_cast<uint16_t>(csz.height());
    cn.border_width = 0;
    cn.above_sibling = XCB_NONE;
    cn.override_redirect = 0;

    xcb_send_event(conn_, 0, mc->client, XCB_EVENT_MASK_STRUCTURE_NOTIFY,
                   reinterpret_cast<const char *>(&cn));
}

void WmCore::sendTakeFocus(xcb_window_t win) {
    xcb_client_message_event_t ev{};
    ev.response_type = XCB_CLIENT_MESSAGE;
    ev.format = 32;
    ev.window = win;
    ev.type = atoms_.wmProtocols;
    ev.data.data32[0] = atoms_.wmTakeFocus;
    ev.data.data32[1] = lastEventTime_;
    xcb_send_event(conn_, 0, win, XCB_EVENT_MASK_NO_EVENT,
                   reinterpret_cast<const char *>(&ev));
}

// Only grab plain Button1/2/3 on UNFOCUSED clients so focused clients keep
// completely unimpeded pointer/XDND dragging!
void WmCore::updatePassiveButtonGrabs(ManagedClient *mc) {
    const bool wantGrab = (mc->client != focusedWin_);
    if (mc->grabActive == wantGrab) return;

    if (wantGrab) {
        for (uint16_t mod : {uint16_t(0), uint16_t(XCB_MOD_MASK_2),
            uint16_t(XCB_MOD_MASK_LOCK),
             uint16_t(XCB_MOD_MASK_2 | XCB_MOD_MASK_LOCK)}) {
            for (uint8_t btn : {uint8_t(XCB_BUTTON_INDEX_1),
                uint8_t(XCB_BUTTON_INDEX_2),
                 uint8_t(XCB_BUTTON_INDEX_3)}) {
                xcb_grab_button(conn_, 0, mc->client,
                                XCB_EVENT_MASK_BUTTON_PRESS,
                                XCB_GRAB_MODE_SYNC, XCB_GRAB_MODE_ASYNC,
                                XCB_NONE, XCB_NONE, btn, mod);
                 }
             }
             mc->grabActive = true;
    } else {
        xcb_ungrab_button(conn_, XCB_BUTTON_INDEX_ANY, mc->client, XCB_MOD_MASK_ANY);
        mc->grabActive = false;
    }
}

QSize WmCore::clampClientSize(const ManagedClient *mc, const QSize &requested) const {
    int w = qMax(mc->hints.minW, requested.width());
    int h = qMax(mc->hints.minH, requested.height());
    if (mc->hints.maxW > 0) w = qMin(w, mc->hints.maxW);
    if (mc->hints.maxH > 0) h = qMin(h, mc->hints.maxH);

    if (mc->hints.incW > 1 && w > mc->hints.baseW) {
        w = mc->hints.baseW + ((w - mc->hints.baseW) / mc->hints.incW) * mc->hints.incW;
        w = qMax(mc->hints.minW, w);
    }
    if (mc->hints.incH > 1 && h > mc->hints.baseH) {
        h = mc->hints.baseH + ((h - mc->hints.baseH) / mc->hints.incH) * mc->hints.incH;
        h = qMax(mc->hints.minH, h);
    }
    return QSize(qMax(1, w), qMax(1, h));
}

void WmCore::handleConfigureRequest(xcb_configure_request_event_t *e) {
    if (ManagedClient *mc = findClient(e->window)) {
        if (!mc->fullscreen && !mc->maximized) {
            QRect fg = mc->frame->geometry();
            QSize csz = mc->frame->clientSizeForFrame(fg.size());
            int cx = fg.x() + mc->frame->clientOffsetX();
            int cy = fg.y() + mc->frame->clientOffsetY();

            if (e->value_mask & XCB_CONFIG_WINDOW_X) cx = e->x;
            if (e->value_mask & XCB_CONFIG_WINDOW_Y) cy = e->y;
            if (e->value_mask & XCB_CONFIG_WINDOW_WIDTH)  csz.setWidth(qMax(1, int(e->width)));
            if (e->value_mask & XCB_CONFIG_WINDOW_HEIGHT) csz.setHeight(qMax(1, int(e->height)));

            csz = clampClientSize(mc, csz);
            const QSize nsz = mc->frame->frameSizeForClient(csz);
            fg = QRect(cx - mc->frame->clientOffsetX(),
                       cy - mc->frame->clientOffsetY(),
                       nsz.width(), nsz.height());
            mc->frame->setGeometry(fg);
        }
        if (e->value_mask & XCB_CONFIG_WINDOW_STACK_MODE) {
            if (e->stack_mode == XCB_STACK_MODE_ABOVE && !mc->minimized) {
                raiseClientInStack(mc->client);
                restackAll();
            }
        }
        sendConfigureNotify(mc);
        return;
    }

    // Pass through unmanaged windows directly
    uint16_t mask = 0;
    uint32_t values[7];
    int i = 0;
    if (e->value_mask & XCB_CONFIG_WINDOW_X)            { mask |= XCB_CONFIG_WINDOW_X; values[i++] = static_cast<uint32_t>(e->x); }
    if (e->value_mask & XCB_CONFIG_WINDOW_Y)            { mask |= XCB_CONFIG_WINDOW_Y; values[i++] = static_cast<uint32_t>(e->y); }
    if (e->value_mask & XCB_CONFIG_WINDOW_WIDTH)        { mask |= XCB_CONFIG_WINDOW_WIDTH; values[i++] = e->width; }
    if (e->value_mask & XCB_CONFIG_WINDOW_HEIGHT)       { mask |= XCB_CONFIG_WINDOW_HEIGHT; values[i++] = e->height; }
    if (e->value_mask & XCB_CONFIG_WINDOW_BORDER_WIDTH) { mask |= XCB_CONFIG_WINDOW_BORDER_WIDTH; values[i++] = e->border_width; }
    if (e->value_mask & XCB_CONFIG_WINDOW_SIBLING)      { mask |= XCB_CONFIG_WINDOW_SIBLING; values[i++] = e->sibling; }
    if (e->value_mask & XCB_CONFIG_WINDOW_STACK_MODE)   { mask |= XCB_CONFIG_WINDOW_STACK_MODE; values[i++] = e->stack_mode; }
    if (mask != 0) {
        xcb_configure_window(conn_, e->window, mask, values);
    }
}

void WmCore::handlePropertyNotify(xcb_property_notify_event_t *e) {
    lastEventTime_ = e->time;
    ManagedClient *mc = findClient(e->window);
    if (!mc) return;

    if (e->atom == ewmh_._NET_WM_NAME || e->atom == XCB_ATOM_WM_NAME) {
        mc->title = readWindowTitle(mc->client);
        mc->frame->setTitle(mc->title);
        syncPanelState();
    } else if (e->atom == ewmh_._NET_WM_ICON) {
        mc->icon = readWindowIcon(mc->client);
        mc->frame->setIcon(mc->icon);
        syncPanelState();
    } else if (e->atom == atoms_.wmHints) {
        readWmHints(mc);
        mc->frame->setUrgent(mc->urgent && mc->client != focusedWin_);
        updateClientNetWmState(mc);
        syncPanelState();
    } else if (e->atom == atoms_.wmNormalHints) {
        readNormalHints(mc);
    } else if (e->atom == atoms_.wmProtocols) {
        readProtocols(mc);
    } else if (e->atom == atoms_.motifWmHints) {
        const bool oldBorderless = mc->borderless;
        readMotifHints(mc);
        if (oldBorderless != mc->borderless) {
            mc->frame->setBorderless(mc->borderless);
            mc->frame->setGeometry(mc->frame->geometry());
            updateFrameExtents(mc);
            mc->frame->paint();
            sendConfigureNotify(mc);
        }
    }
}

void WmCore::handleUnmapNotify(xcb_unmap_notify_event_t *e) {
    ManagedClient *mc = findClient(e->window);
    if (!mc) return;

    if (mc->minimized) return;

    unmanageWindow(e->window, /*reparentToRoot=*/true, /*destroyed=*/false);
}

void WmCore::handleDestroyNotify(xcb_destroy_notify_event_t *e) {
    if (findClient(e->window)) {
        unmanageWindow(e->window, /*reparentToRoot=*/false, /*destroyed=*/true);
    }
}

void WmCore::handleReparentNotify(xcb_reparent_notify_event_t *e) {
    ManagedClient *mc = findClient(e->window);
    if (!mc) return;
    if (e->parent != mc->frame->frameWin()) {
        unmanageWindow(e->window, /*reparentToRoot=*/false, /*destroyed=*/false);
    }
}

void WmCore::handleClientMessage(xcb_client_message_event_t *e) {
    if (e->type == ewmh_._NET_CURRENT_DESKTOP) {
        switchWorkspace(static_cast<int>(e->data.data32[0]));
        return;
    }

    ManagedClient *mc = findClient(e->window);
    if (!mc) {
        if (e->type == ewmh_._NET_REQUEST_FRAME_EXTENTS) {
            const uint32_t b = XcbWindowFrame::kDefaultBorder;
            const uint32_t top = XcbWindowFrame::kDefaultBorder + XcbWindowFrame::kDefaultTitleHeight;
            xcb_ewmh_set_frame_extents(&ewmh_, e->window, b, b, top, b);
        }
        return;
    }

    if (e->type == ewmh_._NET_WM_STATE) {
        const uint32_t action = e->data.data32[0]; // 0 = REMOVE, 1 = ADD, 2 = TOGGLE
        const xcb_atom_t p1 = e->data.data32[1];
        const xcb_atom_t p2 = e->data.data32[2];
        bool handledMax = false;

        auto applyState = [&](xcb_atom_t prop) {
            if (prop == ewmh_._NET_WM_STATE_FULLSCREEN) {
                const bool en = (action == 1) ? true : (action == 0 ? false : !mc->fullscreen);
                setFullscreen(mc->client, en);
            } else if (prop == ewmh_._NET_WM_STATE_MAXIMIZED_HORZ ||
                prop == ewmh_._NET_WM_STATE_MAXIMIZED_VERT) {
                if (!handledMax) {
                    handledMax = true;
                    if (action == 2 || (action == 1 && !mc->maximized) || (action == 0 && mc->maximized)) {
                        toggleMaximize(mc->client);
                    }
                }
                } else if (prop == ewmh_._NET_WM_STATE_HIDDEN) {
                    if ((action == 1 && !mc->minimized) || (action == 0 && mc->minimized) || action == 2) {
                        toggleMinimize(mc->client);
                    }
                } else if (prop == ewmh_._NET_WM_STATE_SKIP_TASKBAR) {
                    mc->skipTaskbar = (action == 1) ? true : (action == 0 ? false : !mc->skipTaskbar);
                    updateClientNetWmState(mc);
                    syncPanelState();
                }
        };
        if (p1 != XCB_NONE) applyState(p1);
        if (p2 != XCB_NONE && p2 != p1) applyState(p2);
    } else if (e->type == atoms_.wmChangeState) {
        if (e->data.data32[0] == XCB_ICCCM_WM_STATE_ICONIC && !mc->minimized) {
            toggleMinimize(mc->client);
        }
    } else if (e->type == ewmh_._NET_CLOSE_WINDOW) {
        closeWindow(mc->client);
    } else if (e->type == ewmh_._NET_ACTIVE_WINDOW) {
        if (mc->desktop >= 0 && mc->desktop != currentDesktop_) {
            switchWorkspace(mc->desktop);
        }
        if (mc->minimized) {
            toggleMinimize(mc->client);
        }
        focusWindow(mc->client, true);
    } else if (e->type == ewmh_._NET_WM_DESKTOP) {
        const uint32_t d = e->data.data32[0];
        moveClientToDesktop(mc->client, (d == 0xffffffffu) ? -1 : static_cast<int>(d));
    } else if (e->type == ewmh_._NET_MOVERESIZE_WINDOW) {
        if (!mc->fullscreen && !mc->maximized) {
            QRect fg = mc->frame->geometry();
            const uint32_t flags = e->data.data32[0];
            if (flags & (1u << 8))  fg.moveLeft(static_cast<int>(e->data.data32[1]));
            if (flags & (1u << 9))  fg.moveTop(static_cast<int>(e->data.data32[2]));
            if (flags & (1u << 10)) fg.setWidth(qMax(120, static_cast<int>(e->data.data32[3])));
            if (flags & (1u << 11)) fg.setHeight(qMax(80, static_cast<int>(e->data.data32[4])));
            mc->frame->setGeometry(fg);
            sendConfigureNotify(mc);
        }
    }
}

void WmCore::handleKeyPress(xcb_key_press_event_t *e) {
    lastEventTime_ = e->time;

    if (altTabActive_) {
        const xcb_keysym_t sym = xcb_key_symbols_get_keysym(keySyms_, e->detail, 0);
        if (sym == 0xff1b) { // Escape
            cancelAltTab();
            return;
        }
        if (sym == 0xff09) { // Tab
            const bool rev = (e->state & XCB_MOD_MASK_SHIFT) != 0;
            stepAltTab(rev);
            return;
        }
    }

    const uint16_t cleanState = e->state & ~(XCB_MOD_MASK_2 | XCB_MOD_MASK_LOCK);
    for (const auto &gk : grabbedKeys_) {
        if (gk.keycode == e->detail && gk.modMask == cleanState) {
            runCommand(gk.action);
            return;
        }
    }
}

void WmCore::handleKeyRelease(xcb_key_release_event_t *e) {
    lastEventTime_ = e->time;
    if (!altTabActive_) return;

    const xcb_keysym_t sym = xcb_key_symbols_get_keysym(keySyms_, e->detail, 0);
    if (sym == 0xffe9 || sym == 0xffea) { // Alt_L or Alt_R
        commitAltTab();
    }
}

void WmCore::handleButtonPress(xcb_button_press_event_t *e) {
    lastEventTime_ = e->time;
    const QPoint globalPos(e->root_x, e->root_y);

    if (panel_ && panel_->anyPopupVisible() && !panel_->isPointInsidePopups(globalPos)) {
        panel_->hideMenuPopups();
    }

    // Click inside an unfocused client window (replayed immediately)
    if (findClient(e->event)) {
        if (focusedWin_ != e->event) {
            focusWindow(e->event, true);
        }
        xcb_allow_events(conn_, XCB_ALLOW_REPLAY_POINTER, e->time);
        return;
    }

    // Click on our pure-XCB window frame
    auto fit = frameToClient_.find(e->event);
    if (fit == frameToClient_.end()) return;
    ManagedClient *mc = findClient(fit.value());
    if (!mc) return;

    focusWindow(mc->client, true);

    if (e->detail != XCB_BUTTON_INDEX_1) return;

    const FrameHit hit = mc->frame->hitTest(e->event_x, e->event_y);
    if (hit == FrameHit::MinBtn || hit == FrameHit::MaxBtn || hit == FrameHit::CloseBtn) {
        activeBtnClient_ = mc->client;
        pressedBtn_ = (hit == FrameHit::MinBtn) ? FrameBtn::Minimize
        : (hit == FrameHit::MaxBtn ? FrameBtn::Maximize : FrameBtn::Close);
        mc->frame->setPressedButton(pressedBtn_);
        return;
    }
    if (hit == FrameHit::TitleBar && !mc->fullscreen && !mc->maximized) {
        beginDrag(mc, DragMode::Move, hit, e->root_x, e->root_y);
    } else if (hit != FrameHit::None && hit != FrameHit::TitleBar &&
        !mc->fullscreen && !mc->maximized) {
        beginDrag(mc, DragMode::Resize, hit, e->root_x, e->root_y);
        }
}

void WmCore::handleButtonRelease(xcb_button_release_event_t *e) {
    lastEventTime_ = e->time;

    if (dragMode_ != DragMode::None) {
        endDrag();
        return;
    }

    if (activeBtnClient_ != XCB_NONE) {
        const xcb_window_t target = activeBtnClient_;
        const FrameBtn btn = pressedBtn_;
        activeBtnClient_ = XCB_NONE;
        pressedBtn_ = FrameBtn::None;

        ManagedClient *mc = findClient(target);
        if (!mc) return;
        mc->frame->setPressedButton(FrameBtn::None);

        const FrameHit hit = mc->frame->hitTest(e->event_x, e->event_y);
        if (btn == FrameBtn::Minimize && hit == FrameHit::MinBtn) {
            toggleMinimize(target);
        } else if (btn == FrameBtn::Maximize && hit == FrameHit::MaxBtn) {
            toggleMaximize(target);
        } else if (btn == FrameBtn::Close && hit == FrameHit::CloseBtn) {
            closeWindow(target);
        }
    }
}

void WmCore::handleMotionNotify(xcb_motion_notify_event_t *e) {
    lastEventTime_ = e->time;

    if (panel_ && e->event == screen_->root) {
        panel_->updateAutoHideForPointer(e->root_x, e->root_y);
    }

    if (dragMode_ != DragMode::None) {
        updateDrag(e->root_x, e->root_y);
        return;
    }

    auto fit = frameToClient_.find(e->event);
    if (fit == frameToClient_.end()) return;
    ManagedClient *mc = findClient(fit.value());
    if (!mc) return;

    const FrameHit hit = mc->frame->hitTest(e->event_x, e->event_y);
    mc->frame->setCursor(cursorForHit(hit));

    const FrameBtn hover = (hit == FrameHit::MinBtn) ? FrameBtn::Minimize
    : (hit == FrameHit::MaxBtn ? FrameBtn::Maximize
    : (hit == FrameHit::CloseBtn ? FrameBtn::Close : FrameBtn::None));
    mc->frame->setHoveredButton(hover);
}

void WmCore::handleLeaveNotify(xcb_leave_notify_event_t *e) {
    auto fit = frameToClient_.find(e->event);
    if (fit == frameToClient_.end()) return;
    ManagedClient *mc = findClient(fit.value());
    if (!mc || dragMode_ != DragMode::None) return;

    mc->frame->setHoveredButton(FrameBtn::None);
    mc->frame->setCursor(curNormal_);
}

void WmCore::handleEnterNotify(xcb_enter_notify_event_t *e) {
    lastEventTime_ = e->time;
    if (config_.focusPolicy != "sloppy" || dragMode_ != DragMode::None || altTabActive_) return;

    auto fit = frameToClient_.find(e->event);
    if (fit == frameToClient_.end()) return;
    const xcb_window_t win = fit.value();
    if (win != focusedWin_) {
        focusWindow(win, /*raise=*/false);
    }
}

void WmCore::handleExpose(xcb_expose_event_t *e) {
    if (e->count > 0) return;
    auto fit = frameToClient_.find(e->window);
    if (fit == frameToClient_.end()) return;
    if (ManagedClient *mc = findClient(fit.value())) {
        mc->frame->paint();
    }
}

void WmCore::beginDrag(ManagedClient *mc, DragMode mode, FrameHit hit, int rootX, int rootY) {
    dragMode_ = mode;
    dragHit_ = hit;
    dragClient_ = mc->client;
    dragStartRoot_ = QPoint(rootX, rootY);
    dragStartFrameGeo_ = mc->frame->geometry();

    const xcb_cursor_t cur = (mode == DragMode::Move) ? curMove_ : cursorForHit(hit);
    xcb_grab_pointer(conn_, 0, mc->frame->frameWin(),
                     XCB_EVENT_MASK_BUTTON_RELEASE | XCB_EVENT_MASK_POINTER_MOTION,
                     XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC,
                     XCB_NONE, cur, lastEventTime_);
}

void WmCore::updateDrag(int rootX, int rootY) {
    ManagedClient *mc = findClient(dragClient_);
    if (!mc) {
        endDrag();
        return;
    }
    const QPoint delta(rootX - dragStartRoot_.x(), rootY - dragStartRoot_.y());
    const QRect wa = workareaRect();
    QRect ng = dragStartFrameGeo_;

    if (dragMode_ == DragMode::Move) {
        int nx = dragStartFrameGeo_.x() + delta.x();
        int ny = dragStartFrameGeo_.y() + delta.y();
        if (config_.edgeSnap) {
            nx = snapEdge(nx, wa.x());
            ny = snapEdge(ny, wa.y());
            if (qAbs((nx + ng.width()) - (wa.x() + wa.width())) <= kSnapThreshold) {
                nx = wa.x() + wa.width() - ng.width();
            }
            if (qAbs((ny + ng.height()) - (wa.y() + wa.height())) <= kSnapThreshold) {
                ny = wa.y() + wa.height() - ng.height();
            }
        }
        nx = qBound(wa.x(), nx, qMax(wa.x(), wa.right() - ng.width() + 1));
        ny = qBound(wa.y(), ny, qMax(wa.y(), wa.bottom() - ng.height() + 1));
        ng.moveTopLeft(QPoint(nx, ny));
        mc->frame->setGeometry(ng);
        sendConfigureNotify(mc);
        return;
    }

    // Resize
    const int minFW = mc->hints.minW + mc->frame->borderSize() * 2;
    const int minFH = mc->hints.minH + mc->frame->borderSize() * 2 + mc->frame->titleHeight();

    const bool left   = (dragHit_ == FrameHit::EdgeLeft || dragHit_ == FrameHit::CornerTL || dragHit_ == FrameHit::CornerBL);
    const bool right  = (dragHit_ == FrameHit::EdgeRight || dragHit_ == FrameHit::CornerTR || dragHit_ == FrameHit::CornerBR);
    const bool top    = (dragHit_ == FrameHit::EdgeTop || dragHit_ == FrameHit::CornerTL || dragHit_ == FrameHit::CornerTR);
    const bool bottom = (dragHit_ == FrameHit::EdgeBottom || dragHit_ == FrameHit::CornerBL || dragHit_ == FrameHit::CornerBR);

    if (left) {
        const int newLeft = qMin(dragStartFrameGeo_.left() + delta.x(), dragStartFrameGeo_.right() - minFW);
        ng.setLeft(newLeft);
    }
    if (right) {
        ng.setWidth(qMax(minFW, dragStartFrameGeo_.width() + delta.x()));
    }
    if (top) {
        const int newTop = qMax(wa.y(), qMin(dragStartFrameGeo_.top() + delta.y(), dragStartFrameGeo_.bottom() - minFH));
        ng.setTop(newTop);
    }
    if (bottom) {
        ng.setHeight(qMax(minFH, dragStartFrameGeo_.height() + delta.y()));
    }

    const QSize clampedClient = clampClientSize(mc, mc->frame->clientSizeForFrame(ng.size()));
    const QSize finalFrame = mc->frame->frameSizeForClient(clampedClient);
    if (left) ng.setLeft(ng.right() - finalFrame.width() + 1);
    else      ng.setWidth(finalFrame.width());
    if (top)  ng.setTop(ng.bottom() - finalFrame.height() + 1);
    else      ng.setHeight(finalFrame.height());

    ng.setLeft(qBound(wa.x(), ng.left(), wa.right()));
    ng.setTop(qBound(wa.y(), ng.top(), wa.bottom()));
    ng.setRight(qMin(wa.right(), ng.right()));
    ng.setBottom(qMin(wa.bottom(), ng.bottom()));

    mc->frame->setGeometry(ng);
    mc->frame->paint();
    sendConfigureNotify(mc);
}

void WmCore::endDrag() {
    if (dragMode_ == DragMode::None) return;
    dragMode_ = DragMode::None;
    dragHit_ = FrameHit::None;
    dragClient_ = XCB_NONE;
    if (conn_) {
        xcb_ungrab_pointer(conn_, XCB_CURRENT_TIME);
    }
}

void WmCore::focusWindow(xcb_window_t win, bool raise) {
    ManagedClient *mc = findClient(win);
    if (!mc || mc->minimized) return;

    const xcb_window_t prev = focusedWin_;
    focusedWin_ = win;

    focusHistory_.removeAll(win);
    focusHistory_.prepend(win);

    if (prev != XCB_NONE && prev != win) {
        if (ManagedClient *pmc = findClient(prev)) {
            pmc->frame->setActive(false);
            updateClientNetWmState(pmc);
            updatePassiveButtonGrabs(pmc);
        }
    }

    mc->urgent = false;
    mc->frame->setUrgent(false);
    mc->frame->setActive(true);
    updatePassiveButtonGrabs(mc);
    updateClientNetWmState(mc);

    if (raise) {
        raiseClientInStack(win);
        restackAll();
    } else {
        updatePanelVisibilityForFullscreen();
        updateClientLists();
    }

    if (mc->acceptsInput) {
        xcb_set_input_focus(conn_, XCB_INPUT_FOCUS_POINTER_ROOT, win, lastEventTime_);
    }
    if (mc->supportsTakeFocus) {
        sendTakeFocus(win);
    }
    xcb_ewmh_set_active_window(&ewmh_, screenNum_, win);

    syncPanelState();
}

void WmCore::focusTopmostOnCurrentDesktop() {
    for (xcb_window_t w : focusHistory_) {
        ManagedClient *mc = findClient(w);
        if (!mc) continue;
        if (!mc->minimized && (mc->desktop < 0 || mc->desktop == currentDesktop_)) {
            focusWindow(w, false);
            return;
        }
    }
    for (int i = stackingOrder_.size() - 1; i >= 0; --i) {
        const xcb_window_t w = stackingOrder_[i];
        ManagedClient *mc = findClient(w);
        if (!mc) continue;
        if (!mc->minimized && (mc->desktop < 0 || mc->desktop == currentDesktop_)) {
            focusWindow(w, false);
            return;
        }
    }
    focusedWin_ = XCB_NONE;
    xcb_set_input_focus(conn_, XCB_INPUT_FOCUS_POINTER_ROOT, wmCheckWin_, lastEventTime_);
    xcb_ewmh_set_active_window(&ewmh_, screenNum_, XCB_NONE);
    updateClientLists();
    updatePanelVisibilityForFullscreen();
    syncPanelState();
}

void WmCore::raiseClientInStack(xcb_window_t win) {
    stackingOrder_.removeAll(win);
    stackingOrder_.append(win);

    // Keep any transient dialogs belonging to this window directly above it
    for (xcb_window_t w : clientOrder_) {
        ManagedClient *mc = findClient(w);
        if (mc && mc->transientFor == win && w != win) {
            stackingOrder_.removeAll(w);
            stackingOrder_.append(w);
        }
    }
}

void WmCore::restackAll() {
    xcb_window_t prev = XCB_NONE;
    for (xcb_window_t w : stackingOrder_) {
        ManagedClient *mc = findClient(w);
        if (!mc) continue;
        const xcb_window_t fw = mc->frame->frameWin();
        if (prev == XCB_NONE) {
            const uint32_t vals[1] = {XCB_STACK_MODE_ABOVE};
            xcb_configure_window(conn_, fw, XCB_CONFIG_WINDOW_STACK_MODE, vals);
        } else {
            const uint32_t vals[2] = {prev, XCB_STACK_MODE_ABOVE};
            xcb_configure_window(conn_, fw, XCB_CONFIG_WINDOW_SIBLING | XCB_CONFIG_WINDOW_STACK_MODE, vals);
        }
        prev = fw;
    }
    updatePanelVisibilityForFullscreen();
    updateClientLists();
}

void WmCore::updateClientLists() {
    QVector<xcb_window_t> orderVec(clientOrder_.begin(), clientOrder_.end());
    QVector<xcb_window_t> stackVec(stackingOrder_.begin(), stackingOrder_.end());
    xcb_ewmh_set_client_list(&ewmh_, screenNum_, static_cast<uint32_t>(orderVec.size()), orderVec.data());
    xcb_ewmh_set_client_list_stacking(&ewmh_, screenNum_, static_cast<uint32_t>(stackVec.size()), stackVec.data());
}

void WmCore::updatePanelVisibilityForFullscreen() {
    if (!panel_) return;
    bool activeFs = false;
    if (ManagedClient *mc = findClient(focusedWin_)) {
        activeFs = mc->fullscreen && !mc->minimized &&
        (mc->desktop < 0 || mc->desktop == currentDesktop_);
    }

    const xcb_window_t pw = static_cast<xcb_window_t>(panel_->winId());
    if (activeFs) {
        panel_->hideMenuPopups();
        const uint32_t below = XCB_STACK_MODE_BELOW;
        xcb_configure_window(conn_, pw, XCB_CONFIG_WINDOW_STACK_MODE, &below);
    } else {
        if (!panel_->isVisible()) {
            panel_->show();
        }
        panel_->raise();
        const uint32_t above = XCB_STACK_MODE_ABOVE;
        xcb_configure_window(conn_, pw, XCB_CONFIG_WINDOW_STACK_MODE, &above);
    }

    // Keep notification toasts and Alt+Tab popup on the very top layer
    if (altTabPopup_ && altTabPopup_->isVisible()) {
        const uint32_t above = XCB_STACK_MODE_ABOVE;
        xcb_configure_window(conn_, static_cast<xcb_window_t>(altTabPopup_->winId()),
                             XCB_CONFIG_WINDOW_STACK_MODE, &above);
    }
    if (notifService_) {
        notifService_->raiseAll(conn_);
    }
}

void WmCore::syncPanelState() {
    if (!panel_) return;
    QList<TaskItem> items;
    for (xcb_window_t w : clientOrder_) {
        ManagedClient *mc = findClient(w);
        if (!mc) continue;
        if (mc->skipTaskbar) continue;
        if (!config_.showAllWorkspacesOnTaskbar && mc->desktop >= 0 && mc->desktop != currentDesktop_) {
            continue;
        }
        items.append({w, mc->title, mc->icon, w == focusedWin_, mc->minimized, mc->urgent, mc->desktop, mc->wmClass});
    }
    panel_->updateWorkspaceState(currentDesktop_, config_.workspaces);
    panel_->updateTaskList(items);
}

void WmCore::toggleMinimize(xcb_window_t win) {
    ManagedClient *mc = findClient(win);
    if (!mc) return;

    mc->minimized = !mc->minimized;
    if (mc->minimized) {
        mc->frame->unmap();
        updateClientWmState(mc, XCB_ICCCM_WM_STATE_ICONIC);
        updateClientNetWmState(mc);
        if (focusedWin_ == win) {
            focusedWin_ = XCB_NONE;
            focusTopmostOnCurrentDesktop();
            return;
        }
    } else {
        if (mc->desktop >= 0 && mc->desktop != currentDesktop_) {
            switchWorkspace(mc->desktop);
        }
        mc->frame->map();
        updateClientWmState(mc, XCB_ICCCM_WM_STATE_NORMAL);
        updateClientNetWmState(mc);
        focusWindow(win, true);
        return;
    }
    syncPanelState();
}

void WmCore::toggleMaximize(xcb_window_t win) {
    ManagedClient *mc = findClient(win);
    if (!mc || mc->fullscreen) return;

    mc->maximized = !mc->maximized;
    if (mc->maximized) {
        mc->savedFrameGeo = mc->frame->geometry();
        mc->frame->setMaximized(true);
        mc->frame->setGeometry(workareaRect());
    } else {
        mc->frame->setMaximized(false);
        if (mc->savedFrameGeo.isValid()) {
            mc->frame->setGeometry(mc->savedFrameGeo);
        }
    }
    mc->frame->paint();
    updateFrameExtents(mc);
    updateClientNetWmState(mc);
    sendConfigureNotify(mc);
    focusWindow(win, true);
}

void WmCore::setFullscreen(xcb_window_t win, bool enable) {
    ManagedClient *mc = findClient(win);
    if (!mc || mc->fullscreen == enable) return;

    if (enable) {
        if (!mc->maximized) {
            mc->savedFrameGeo = mc->frame->geometry();
        }
        mc->fullscreen = true;
        mc->frame->setFullscreen(true);
        mc->frame->setGeometry(QRect(0, 0, screenW_, screenH_));
    } else {
        mc->fullscreen = false;
        mc->frame->setFullscreen(false);
        const QRect fullRect(0, 0, screenW_, screenH_);
        if (mc->maximized) {
            mc->frame->setGeometry(workareaRect());
        } else if (mc->savedFrameGeo.isValid() && mc->savedFrameGeo != fullRect) {
            mc->frame->setGeometry(mc->savedFrameGeo);
        } else {
            const QRect wa = workareaRect();
            const int w = qMin(960, wa.width());
            const int h = qMin(640, wa.height());
            mc->frame->setGeometry(QRect(wa.x() + (wa.width() - w) / 2,
                                         wa.y() + (wa.height() - h) / 2,
                                         w, h));
        }
        mc->frame->paint();
    }

    updateFrameExtents(mc);
    updateClientNetWmState(mc);
    sendConfigureNotify(mc);
    focusWindow(win, true);
}

void WmCore::closeWindow(xcb_window_t win) {
    ManagedClient *mc = findClient(win);
    if (!mc) return;

    if (mc->supportsDelete) {
        xcb_client_message_event_t ev{};
        ev.response_type = XCB_CLIENT_MESSAGE;
        ev.format = 32;
        ev.window = win;
        ev.type = atoms_.wmProtocols;
        ev.data.data32[0] = atoms_.wmDeleteWindow;
        ev.data.data32[1] = lastEventTime_;
        xcb_send_event(conn_, 0, win, XCB_EVENT_MASK_NO_EVENT,
                       reinterpret_cast<const char *>(&ev));
    } else {
        xcb_kill_client(conn_, win);
    }
    xcb_flush(conn_);
}

void WmCore::moveClientToDesktop(xcb_window_t win, int desktop) {
    ManagedClient *mc = findClient(win);
    if (!mc) return;

    if (desktop < 0) {
        mc->desktop = -1;
        xcb_ewmh_set_wm_desktop(&ewmh_, win, 0xffffffffu);
    } else {
        const int clamped = qBound(0, desktop, qMax(0, config_.workspaces - 1));
        mc->desktop = clamped;
        xcb_ewmh_set_wm_desktop(&ewmh_, win, static_cast<uint32_t>(clamped));
    }

    const bool visibleNow = (!mc->minimized && (mc->desktop < 0 || mc->desktop == currentDesktop_));
    if (visibleNow) {
        mc->frame->map();
    } else {
        mc->frame->unmap();
        if (focusedWin_ == win) {
            focusedWin_ = XCB_NONE;
            focusTopmostOnCurrentDesktop();
            return;
        }
    }
    syncPanelState();
}

void WmCore::switchWorkspace(int desktop) {
    const int target = qBound(0, desktop, qMax(0, config_.workspaces - 1));
    if (target == currentDesktop_) return;

    endDrag();
    cancelAltTab();
    if (panel_) panel_->hideMenuPopups();

    currentDesktop_ = target;
    xcb_ewmh_set_current_desktop(&ewmh_, screenNum_, static_cast<uint32_t>(currentDesktop_));

    for (auto &kv : clients_) {
        ManagedClient *mc = kv.second.get();
        if (mc->minimized) continue;
        if (mc->desktop < 0 || mc->desktop == currentDesktop_) {
            mc->frame->map();
        } else {
            mc->frame->unmap();
        }
    }

    focusTopmostOnCurrentDesktop();
}

QList<xcb_window_t> WmCore::altTabCandidates() const {
    QList<xcb_window_t> out;
    for (xcb_window_t w : focusHistory_) {
        ManagedClient *mc = findClient(w);
        if (!mc || mc->skipTaskbar) continue;
        if (mc->desktop >= 0 && mc->desktop != currentDesktop_) continue;
        out.append(w);
    }
    for (xcb_window_t w : clientOrder_) {
        if (out.contains(w)) continue;
        ManagedClient *mc = findClient(w);
        if (!mc || mc->skipTaskbar) continue;
        if (mc->desktop >= 0 && mc->desktop != currentDesktop_) continue;
        out.append(w);
    }
    return out;
}

void WmCore::showAltTabPopup(xcb_window_t target) {
    ManagedClient *mc = findClient(target);
    if (!mc || !altTabPopup_) return;

    const bool isDark = ThemeEngine::isDarkTheme(config_);
    altTabPopup_->setStyleSheet(QString(
        "QWidget { background: %1; color: %2; border: 2px solid %3; border-radius: 6px; }"
        "QLabel { border: none; font-weight: bold; font-size: 13px; background: transparent; }"
    ).arg(isDark ? "#1a171d" : "#eff0f1",
          isDark ? "#eff0f1" : "#232629",
          config_.accentColor.name()));

    const QString title = mc->title.isEmpty() ? "(Untitled)" : mc->title;
    altTabLabel_->setText(title.left(52));
    altTabPopup_->adjustSize();
    altTabPopup_->move((screenW_ - altTabPopup_->width()) / 2,
                       (screenH_ - altTabPopup_->height()) / 2);
    altTabPopup_->show();
    altTabPopup_->raise();
    const uint32_t above = XCB_STACK_MODE_ABOVE;
    xcb_configure_window(conn_, static_cast<xcb_window_t>(altTabPopup_->winId()),
                         XCB_CONFIG_WINDOW_STACK_MODE, &above);
}

void WmCore::stepAltTab(bool reverse) {
    if (!altTabActive_) {
        altTabList_ = altTabCandidates();
        if (altTabList_.isEmpty()) return;
        altTabActive_ = true;
        altTabIndex_ = 0;

        auto *reply = xcb_grab_keyboard_reply(
            conn_,
            xcb_grab_keyboard(conn_, 1, screen_->root, lastEventTime_,
                              XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC),
                              nullptr);
        if (reply) {
            altTabKeyboardGrabbed_ = (reply->status == XCB_GRAB_STATUS_SUCCESS);
            std::free(reply);
        }
    }

    const int n = altTabList_.size();
    if (n <= 0) return;
    altTabIndex_ = reverse ? (altTabIndex_ - 1 + n) % n : (altTabIndex_ + 1) % n;
    showAltTabPopup(altTabList_[altTabIndex_]);

    if (!altTabKeyboardGrabbed_) {
        altTabTimer_->start(700);
    }
}

void WmCore::commitAltTab() {
    if (!altTabActive_) return;
    const xcb_window_t target = (altTabIndex_ >= 0 && altTabIndex_ < altTabList_.size())
    ? altTabList_[altTabIndex_]
    : XCB_NONE;
    cancelAltTab();

    if (ManagedClient *mc = findClient(target)) {
        if (mc->minimized) {
            toggleMinimize(target);
        } else {
            focusWindow(target, true);
        }
    }
}

void WmCore::cancelAltTab() {
    if (altTabTimer_) altTabTimer_->stop();
    if (altTabKeyboardGrabbed_ && conn_) {
        xcb_ungrab_keyboard(conn_, XCB_CURRENT_TIME);
        altTabKeyboardGrabbed_ = false;
    }
    altTabActive_ = false;
    altTabList_.clear();
    altTabIndex_ = 0;
    if (altTabPopup_) altTabPopup_->hide();
}

void WmCore::handleSessionAction(const QString &mode) {
    if (mode == "exit") {
        QCoreApplication::quit();
    } else if (mode == "restart") {
        bool started = QProcess::startDetached("systemctl", {"reboot"});
        if (!started) {
            started = QProcess::startDetached("loginctl", {"reboot"});
        }
        if (!started) {
            qWarning() << "xowm: Failed to invoke reboot.";
        }
    } else if (mode == "shutdown") {
        bool started = QProcess::startDetached("systemctl", {"poweroff"});
        if (!started) {
            started = QProcess::startDetached("loginctl", {"poweroff"});
        }
        if (!started) {
            qWarning() << "xowm: Failed to invoke poweroff.";
        }
    }
}

void WmCore::runCommand(const QString &action) {
    if (action.startsWith("exec:")) {
        QProcess::startDetached("/bin/sh", {"-c", action.mid(5)});
    } else if (action == "setup") {
        QProcess::startDetached(QCoreApplication::applicationFilePath(), {"--setup"});
    } else if (action == "fullscreen" && focusedWin_ != XCB_NONE) {
        if (ManagedClient *mc = findClient(focusedWin_)) {
            setFullscreen(focusedWin_, !mc->fullscreen);
        }
    } else if (action == "maximize" && focusedWin_ != XCB_NONE) {
        toggleMaximize(focusedWin_);
    } else if (action == "minimize" && focusedWin_ != XCB_NONE) {
        toggleMinimize(focusedWin_);
    } else if (action == "close" && focusedWin_ != XCB_NONE) {
        closeWindow(focusedWin_);
    } else if (action == "alttab") {
        stepAltTab(false);
    } else if (action == "alttab_prev") {
        stepAltTab(true);
    } else if (action == "ws_next") {
        switchWorkspace((currentDesktop_ + 1) % qMax(1, config_.workspaces));
    } else if (action == "ws_prev") {
        switchWorkspace((currentDesktop_ - 1 + qMax(1, config_.workspaces)) % qMax(1, config_.workspaces));
    } else if (action.startsWith("ws:")) {
        bool ok = false;
        const int n = action.mid(3).toInt(&ok);
        if (ok) switchWorkspace(n - 1);
    } else if (action.startsWith("movetows:") && focusedWin_ != XCB_NONE) {
        bool ok = false;
        const int n = action.mid(9).toInt(&ok);
        if (ok) moveClientToDesktop(focusedWin_, n - 1);
    } else if (action == "dnd_toggle") {
        config_.notifDnd = !config_.notifDnd;
        if (notifService_) notifService_->updateConfig(config_);
        config_.save();
    } else if (action == "menu" && panel_) {
        panel_->toggleStartMenu();
    } else if (action == "exit") {
        QCoreApplication::quit();
    }
}
