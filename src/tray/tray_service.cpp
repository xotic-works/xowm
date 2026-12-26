#include "tray/tray_service.hpp"

#include <QColor>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusVariant>
#include <QDebug>
#include <QDirIterator>
#include <QFileInfo>
#include <QIcon>
#include <QImage>
#include <QMouseEvent>
#include <QPalette>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QRegularExpression>
#include <QVariantMap>
#include <QWheelEvent>
#include <algorithm>
#include <climits>
#include <cstdlib>
#include <cstring>

#include "panel/panel.hpp"
#include "theme/theme_engine.hpp"
#include "tray/dbus_menu.hpp"

namespace {

    constexpr const char *kSniWatcherService = "org.kde.StatusNotifierWatcher";
    constexpr const char *kSniWatcherPath = "/StatusNotifierWatcher";
    constexpr const char *kSniItemIface = "org.kde.StatusNotifierItem";
    constexpr const char *kDBusPropsIface = "org.freedesktop.DBus.Properties";

    constexpr uint32_t kSysTrayRequestDock = 0;
    constexpr uint32_t kXEmbedEmbeddedNotify = 0;
    constexpr uint32_t kXEmbedVersion = 0;
    constexpr uint32_t kXEmbedMapped = 1u;
    constexpr int kDbusTimeoutMs = 2000;

    xcb_atom_t internAtom(xcb_connection_t *conn, const char *name) {
        xcb_intern_atom_cookie_t cookie = xcb_intern_atom(conn, 0, std::strlen(name), name);
        xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(conn, cookie, nullptr);
        if (!reply) return XCB_ATOM_NONE;
        const xcb_atom_t atom = reply->atom;
        std::free(reply);
        return atom;
    }

    bool queryXEmbedMapped(xcb_connection_t *conn, xcb_window_t win, xcb_atom_t infoAtom) {
        xcb_get_property_cookie_t cookie = xcb_get_property(
            conn, 0, win, infoAtom, XCB_ATOM_ANY, 0, 2);
        xcb_get_property_reply_t *reply = xcb_get_property_reply(conn, cookie, nullptr);
        if (!reply) return true;
        bool mapped = true;
        if (xcb_get_property_value_length(reply) >= 8) {
            const auto *vals = static_cast<const uint32_t *>(xcb_get_property_value(reply));
            mapped = (vals[1] & kXEmbedMapped) != 0;
        }
        std::free(reply);
        return mapped;
    }

    QVariant unwrapVariant(const QVariant &v) {
        if (v.metaType() == QMetaType::fromType<QDBusVariant>()) {
            return v.value<QDBusVariant>().variant();
        }
        return v;
    }

    QPixmap decodeSniPixmapArray(const QVariant &var, int targetSize) {
        const QVariant unwrapped = unwrapVariant(var);
        if (unwrapped.metaType() != QMetaType::fromType<QDBusArgument>()) return {};
        const auto arg = unwrapped.value<QDBusArgument>();
        if (arg.currentType() != QDBusArgument::ArrayType) return {};

        int bestScore = INT_MAX;
        QImage bestImg;

        arg.beginArray();
        while (!arg.atEnd()) {
            if (arg.currentType() != QDBusArgument::StructureType) {
                arg.endArray();
                return {};
            }
            qint32 w = 0, h = 0;
            QByteArray raw;
            arg.beginStructure();
            arg >> w >> h >> raw;
            arg.endStructure();

            if (w <= 0 || h <= 0 || w > 512 || h > 512) continue;
            const qsizetype expected = static_cast<qsizetype>(w) * h * 4;
            if (raw.size() < expected) continue;

            const int score = qAbs(qMax(w, h) - targetSize);
            if (score < bestScore) {
                QImage img(w, h, QImage::Format_ARGB32);
                const auto *src = reinterpret_cast<const uchar *>(raw.constData());
                for (int y = 0; y < h; ++y) {
                    auto *dst = reinterpret_cast<QRgb *>(img.scanLine(y));
                    const uchar *row = src + static_cast<qsizetype>(y) * w * 4;
                    for (int x = 0; x < w; ++x) {
                        // SNI IconPixmap is network byte order (big-endian ARGB)
                        dst[x] = qRgba(row[x * 4 + 1], row[x * 4 + 2], row[x * 4 + 3], row[x * 4 + 0]);
                    }
                }
                bestScore = score;
                bestImg = std::move(img);
            }
        }
        arg.endArray();

        if (bestImg.isNull()) return {};
        return QPixmap::fromImage(
            bestImg.scaled(targetSize, targetSize, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }

    bool iconHasVisiblePixels(const QIcon &icon, int targetSize) {
        const QPixmap pixmap = icon.pixmap(targetSize, targetSize);
        if (pixmap.isNull()) return false;
        const QImage image = pixmap.toImage().convertToFormat(QImage::Format_ARGB32);
        for (int y = 0; y < image.height(); ++y) {
            const auto *row = reinterpret_cast<const QRgb *>(image.constScanLine(y));
            for (int x = 0; x < image.width(); ++x) {
                if (qAlpha(row[x]) > 8) return true;
            }
        }
        return false;
    }

    QIcon themeIconWithContrast(const QIcon &icon, int targetSize,
                                const QColor &background, const QColor &foreground) {
        const QPixmap pixmap = icon.pixmap(targetSize, targetSize);
        if (pixmap.isNull()) return icon;
        const QImage source = pixmap.toImage().convertToFormat(QImage::Format_ARGB32);
        qint64 luminanceTotal = 0;
        int visible = 0;
        int neutral = 0;
        for (int y = 0; y < source.height(); ++y) {
            const auto *row = reinterpret_cast<const QRgb *>(source.constScanLine(y));
            for (int x = 0; x < source.width(); ++x) {
                const QRgb pixel = row[x];
                if (qAlpha(pixel) < 24) continue;
                const int red = qRed(pixel);
                const int green = qGreen(pixel);
                const int blue = qBlue(pixel);
                luminanceTotal += 299 * red + 587 * green + 114 * blue;
                if (std::max({red, green, blue}) - std::min({red, green, blue}) < 24) ++neutral;
                ++visible;
            }
        }
        if (visible == 0 || neutral * 10 < visible * 9) return icon;
        const int iconLuminance = static_cast<int>(luminanceTotal / (1000 * visible));
        const int backgroundLuminance = qGray(background.rgb());
        if (qAbs(iconLuminance - backgroundLuminance) >= 72) return icon;

        QImage recolored(source.size(), QImage::Format_ARGB32);
        recolored.fill(Qt::transparent);
        for (int y = 0; y < source.height(); ++y) {
            const auto *sourceRow = reinterpret_cast<const QRgb *>(source.constScanLine(y));
            auto *destinationRow = reinterpret_cast<QRgb *>(recolored.scanLine(y));
            for (int x = 0; x < source.width(); ++x) {
                const int alpha = qAlpha(sourceRow[x]);
                if (alpha == 0) continue;
                destinationRow[x] = qRgba(foreground.red(), foreground.green(),
                                          foreground.blue(), alpha);
            }
        }
        return QIcon(QPixmap::fromImage(recolored));
    }

    QIcon loadIconFromThemePath(const QString &themePath, const QString &iconName) {
        if (iconName.isEmpty()) return {};
        if (QFileInfo::exists(iconName)) return QIcon(iconName);

        if (!themePath.isEmpty() && QFileInfo(themePath).isDir()) {
            for (const char *ext : {".png", ".svg", ".xpm", ""}) {
                const QString direct = themePath + "/" + iconName + QLatin1String(ext);
                if (QFileInfo::exists(direct)) return QIcon(direct);
            }
            if (themePath != "/usr/share/icons" && themePath != "/usr/local/share/icons") {
                QDirIterator it(themePath,
                                {iconName + ".png", iconName + ".svg", iconName + ".xpm"},
                                QDir::Files, QDirIterator::Subdirectories);
                if (it.hasNext()) return QIcon(it.next());
            }
        }
        return QIcon::fromTheme(iconName);
    }

    QString decodeSniToolTip(const QVariant &var) {
        const QVariant unwrapped = unwrapVariant(var);
        if (unwrapped.metaType() != QMetaType::fromType<QDBusArgument>()) return {};
        const auto arg = unwrapped.value<QDBusArgument>();
        if (arg.currentType() != QDBusArgument::StructureType) return {};

        QString iconName;
        QString title;
        QString desc;

        arg.beginStructure();
        arg >> iconName;
        if (arg.currentType() == QDBusArgument::ArrayType) {
            arg.beginArray();
            while (!arg.atEnd()) {
                qint32 w = 0, h = 0;
                QByteArray data;
                arg.beginStructure();
                arg >> w >> h >> data;
                arg.endStructure();
            }
            arg.endArray();
        }
        arg >> title >> desc;
        arg.endStructure();

        static const QRegularExpression reTags("<[^>]*>");
        QString text = title.remove(reTags).trimmed();
        const QString cleanDesc = desc.remove(reTags).trimmed();
        if (!cleanDesc.isEmpty()) {
            if (!text.isEmpty()) text += "\n";
            text += cleanDesc;
        }
        return text;
    }

} // namespace

SniTrayButton::SniTrayButton(int iconSize, QWidget *parent) : QToolButton(parent) {
    setObjectName("SniTrayBtn");
    setAutoRaise(true);
    setCursor(Qt::PointingHandCursor);
    setIconSize(QSize(iconSize, iconSize));
    setFixedSize(iconSize + 4, iconSize + 4);
}

void SniTrayButton::mousePressEvent(QMouseEvent *event) {
    const QPoint gp = event->globalPosition().toPoint();
    if (event->button() == Qt::LeftButton) {
        emit leftClicked(gp);
        return;
    }
    if (event->button() == Qt::MiddleButton) {
        emit middleClicked(gp);
        return;
    }
    if (event->button() == Qt::RightButton) {
        emit rightClicked(gp);
        return;
    }
    QToolButton::mousePressEvent(event);
}

void SniTrayButton::wheelEvent(QWheelEvent *event) {
    const QPoint angle = event->angleDelta();
    if (angle.y() != 0) {
        emit scrolled(angle.y(), "vertical");
    } else if (angle.x() != 0) {
        emit scrolled(angle.x(), "horizontal");
    }
    event->accept();
}

SniItem::SniItem(const QString &key, const QString &busName, const QString &objectPath,
                 TrayService *owner)
: QObject(owner), key_(key), busName_(busName), objectPath_(objectPath), owner_(owner) {
    const int iconSize = owner_->panel() ? owner_->panel()->trayIconSize() : 20;
    button_ = new SniTrayButton(iconSize);
    button_->setProperty("trayId", key_);
    button_->setProperty("trayBusName", busName_);
    button_->setProperty("trayObjectPath", objectPath_);

    connect(button_, &SniTrayButton::leftClicked, this, &SniItem::onLeftClick);
    connect(button_, &SniTrayButton::middleClicked, this, &SniItem::onMiddleClick);
    connect(button_, &SniTrayButton::rightClicked, this, &SniItem::onRightClick);
    connect(button_, &SniTrayButton::scrolled, this, &SniItem::onScroll);

    if (owner_->panel()) {
        owner_->panel()->addTrayWidget(button_);
    }

    refreshTimer_ = new QTimer(this);
    refreshTimer_->setSingleShot(true);
    refreshTimer_->setInterval(40);
    connect(refreshTimer_, &QTimer::timeout, this, &SniItem::fetchProperties);

    QDBusConnection bus = QDBusConnection::sessionBus();
    for (const char *sig : {"NewIcon", "NewAttentionIcon", "NewOverlayIcon",
        "NewTitle", "NewToolTip", "NewStatus"}) {
        bus.connect(busName_, objectPath_, kSniItemIface, QLatin1String(sig),
                    this, SLOT(scheduleRefresh()));
        }

        fetchProperties();
}

SniItem::~SniItem() {
    if (owner_ && owner_->panel() && button_) {
        owner_->panel()->removeTrayWidget(button_);
    }
    delete button_;
}

void SniItem::setIconSize(int iconSize) {
    if (!button_) return;
    button_->setIconSize(QSize(iconSize, iconSize));
    button_->setFixedSize(iconSize + 4, iconSize + 4);
}

void SniItem::scheduleRefresh() {
    if (refreshTimer_ && !refreshTimer_->isActive()) {
        refreshTimer_->start();
    }
}

void SniItem::fetchProperties() {
    if (refreshing_) return;
    refreshing_ = true;

    QDBusMessage msg = QDBusMessage::createMethodCall(
        busName_, objectPath_, kDBusPropsIface, "GetAll");
    msg << QString::fromLatin1(kSniItemIface);

    auto *watcher = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(msg, kDbusTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        refreshing_ = false;
        const QDBusMessage reply = w->reply();
        if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) {
            return;
        }
        const QVariant first = reply.arguments().at(0);
        if (first.metaType() != QMetaType::fromType<QDBusArgument>()) return;

        QVariantMap props;
        const auto arg = first.value<QDBusArgument>();
        arg >> props;
        applyProperties(props);
    });
}

void SniItem::applyProperties(const QVariantMap &props) {
    if (!button_) return;

    const QString status = unwrapVariant(props.value("Status")).toString();
    const bool visible = (status != "Passive");
    button_->setVisible(visible);

    const QString themePath = unwrapVariant(props.value("IconThemePath")).toString();
    const int targetSize = owner_->panel() ? owner_->panel()->trayIconSize() : 20;

    QIcon resolved;
    bool fromThemeName = false;
    if (status == "NeedsAttention") {
        resolved = loadIconFromThemePath(themePath, unwrapVariant(props.value("AttentionIconName")).toString());
        fromThemeName = iconHasVisiblePixels(resolved, targetSize);
        if (!fromThemeName) {
            resolved = {};
            const QPixmap px = decodeSniPixmapArray(props.value("AttentionIconPixmap"), targetSize);
            if (!px.isNull()) resolved = QIcon(px);
        }
    }
    if (!iconHasVisiblePixels(resolved, targetSize)) {
        resolved = loadIconFromThemePath(themePath, unwrapVariant(props.value("IconName")).toString());
        fromThemeName = iconHasVisiblePixels(resolved, targetSize);
    }
    if (!iconHasVisiblePixels(resolved, targetSize)) {
        resolved = {};
        const QPixmap px = decodeSniPixmapArray(props.value("IconPixmap"), targetSize);
        if (!px.isNull()) resolved = QIcon(px);
        fromThemeName = false;
    }
    if (!iconHasVisiblePixels(resolved, targetSize)) {
        QPixmap fallbackIcon(targetSize, targetSize);
        fallbackIcon.fill(Qt::transparent);
        QPainter painter(&fallbackIcon);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QColor foreground = ThemeEngine::resolvePalette(owner_->config()).fg;
        painter.setPen(QPen(foreground, 1.5));
        painter.setBrush(Qt::NoBrush);
        const QRectF windowRect(3, 4, targetSize - 6, targetSize - 8);
        painter.drawRoundedRect(windowRect, 2, 2);
        painter.drawLine(QPointF(windowRect.left(), windowRect.top() + 4),
                         QPointF(windowRect.right(), windowRect.top() + 4));
        painter.drawPoint(QPointF(windowRect.left() + 2, windowRect.top() + 2));
        painter.drawPoint(QPointF(windowRect.left() + 5, windowRect.top() + 2));
        resolved = QIcon(fallbackIcon);
    } else if (fromThemeName) {
        const auto palette = ThemeEngine::resolvePalette(owner_->config());
        resolved = themeIconWithContrast(resolved, targetSize, palette.bg, palette.fg);
    }
    button_->setIcon(resolved);

    QString tip = decodeSniToolTip(props.value("ToolTip"));
    if (tip.isEmpty()) tip = unwrapVariant(props.value("Title")).toString();
    if (tip.isEmpty()) tip = unwrapVariant(props.value("Id")).toString();
    button_->setToolTip(tip);
    const QString itemId = unwrapVariant(props.value("Id")).toString();
    if (!itemId.isEmpty()) {
        button_->setProperty("trayItemId", itemId);
    }

    itemIsMenu_ = unwrapVariant(props.value("ItemIsMenu")).toBool();
    const QVariant menuVar = unwrapVariant(props.value("Menu"));
    if (menuVar.metaType() == QMetaType::fromType<QDBusObjectPath>()) {
        menuPath_ = menuVar.value<QDBusObjectPath>().path();
    } else {
        menuPath_ = menuVar.toString();
    }
    if (menuPath_ == "/NO_DBUSMENU") menuPath_.clear();

    if (owner_->panel()) owner_->panel()->syncTrayVisibility();
}

void SniItem::onLeftClick(const QPoint &globalPos) {
    if (itemIsMenu_ && !menuPath_.isEmpty()) {
        onRightClick(globalPos);
        return;
    }
    QDBusMessage msg = QDBusMessage::createMethodCall(busName_, objectPath_, kSniItemIface, "Activate");
    msg << qint32(globalPos.x()) << qint32(globalPos.y());
    QDBusConnection::sessionBus().asyncCall(msg, kDbusTimeoutMs);
}

void SniItem::onMiddleClick(const QPoint &globalPos) {
    QDBusMessage msg = QDBusMessage::createMethodCall(busName_, objectPath_, kSniItemIface, "SecondaryActivate");
    msg << qint32(globalPos.x()) << qint32(globalPos.y());
    QDBusConnection::sessionBus().asyncCall(msg, kDbusTimeoutMs);
}

void SniItem::onRightClick(const QPoint &globalPos) {
    if (!menuPath_.isEmpty() && owner_->menuClient() && owner_->panel()) {
        const bool onTop = (owner_->config().panelPosition == "top");
        const int anchorY = onTop ? (owner_->panel()->y() + owner_->panel()->height())
        : owner_->panel()->y();
        owner_->menuClient()->openMenu(busName_, menuPath_, globalPos,
                                       owner_->panel()->popupStyleSheet(),
                                       anchorY, onTop);
        return;
    }
    QDBusMessage msg = QDBusMessage::createMethodCall(busName_, objectPath_, kSniItemIface, "ContextMenu");
    msg << qint32(globalPos.x()) << qint32(globalPos.y());
    QDBusConnection::sessionBus().asyncCall(msg, kDbusTimeoutMs);
}

void SniItem::onScroll(int delta, const QString &orientation) {
    QDBusMessage msg = QDBusMessage::createMethodCall(busName_, objectPath_, kSniItemIface, "Scroll");
    msg << qint32(delta) << orientation;
    QDBusConnection::sessionBus().asyncCall(msg, kDbusTimeoutMs);
}

StatusNotifierWatcherAdaptor::StatusNotifierWatcherAdaptor(TrayService *service)
: QDBusAbstractAdaptor(service), service_(service) {
    connect(service_, &TrayService::sniItemRegistered,
            this, &StatusNotifierWatcherAdaptor::StatusNotifierItemRegistered);
    connect(service_, &TrayService::sniItemUnregistered,
            this, &StatusNotifierWatcherAdaptor::StatusNotifierItemUnregistered);
    connect(service_, &TrayService::sniHostRegistered,
            this, &StatusNotifierWatcherAdaptor::StatusNotifierHostRegistered);
}

QStringList StatusNotifierWatcherAdaptor::registeredStatusNotifierItems() const {
    return service_->registeredSniItems();
}

void StatusNotifierWatcherAdaptor::RegisterStatusNotifierItem(const QString &service) {
    const QString caller = calledFromDBus() ? message().service() : QString();
    service_->registerSniItem(service, caller);
}

void StatusNotifierWatcherAdaptor::RegisterStatusNotifierHost(const QString &service) {
    service_->registerSniHost(service);
}

TrayService::TrayService(const XowmConfig &cfg, QObject *parent)
: QObject(parent), cfg_(cfg) {
    menuClient_ = new DBusMenuClient(this);
    serviceWatcher_ = new QDBusServiceWatcher(this);
    serviceWatcher_->setConnection(QDBusConnection::sessionBus());
    serviceWatcher_->setWatchMode(QDBusServiceWatcher::WatchForUnregistration);
    connect(serviceWatcher_, &QDBusServiceWatcher::serviceUnregistered,
            this, &TrayService::onServiceUnregistered);
    new StatusNotifierWatcherAdaptor(this);
}

TrayService::~TrayService() {
    shutdown();
}

bool TrayService::start(xcb_connection_t *conn, xcb_window_t root, int screenNum, XowmPanel *panel) {
    conn_ = conn;
    root_ = root;
    screenNum_ = screenNum;
    panel_ = panel;

    const bool okXEmbed = startXEmbed();
    const bool okSni = startSni();
    return okXEmbed || okSni;
}

void TrayService::shutdown() {
    stopSni();
    stopXEmbed();
}

bool TrayService::startXEmbed() {
    if (xembedActive_ || !conn_ || root_ == XCB_NONE || !panel_) return false;

    const QByteArray selName = QString("_NET_SYSTEM_TRAY_S%1").arg(screenNum_).toLatin1();
    atomSelection_ = internAtom(conn_, selName.constData());
    atomOpcode_ = internAtom(conn_, "_NET_SYSTEM_TRAY_OPCODE");
    atomOrientation_ = internAtom(conn_, "_NET_SYSTEM_TRAY_ORIENTATION");
    atomManager_ = internAtom(conn_, "MANAGER");
    atomXembed_ = internAtom(conn_, "_XEMBED");
    atomXembedInfo_ = internAtom(conn_, "_XEMBED_INFO");

    if (atomSelection_ == XCB_ATOM_NONE || atomOpcode_ == XCB_ATOM_NONE) {
        qWarning() << "xowm-tray: Failed to intern system tray atoms.";
        return false;
    }

    trayOwner_ = xcb_generate_id(conn_);
    const uint32_t mask = XCB_CW_EVENT_MASK;
    const uint32_t values[1] = {XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_PROPERTY_CHANGE};
    xcb_create_window(conn_, XCB_COPY_FROM_PARENT, trayOwner_, root_,
                      -1, -1, 1, 1, 0,
                      XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, mask, values);

    const uint32_t orient = 0; // horizontal
    xcb_change_property(conn_, XCB_PROP_MODE_REPLACE, trayOwner_,
                        atomOrientation_, XCB_ATOM_CARDINAL, 32, 1, &orient);

    xcb_set_selection_owner(conn_, trayOwner_, atomSelection_, XCB_CURRENT_TIME);
    xcb_get_selection_owner_reply_t *ownerReply = xcb_get_selection_owner_reply(
        conn_, xcb_get_selection_owner(conn_, atomSelection_), nullptr);
    const bool acquired = ownerReply && (ownerReply->owner == trayOwner_);
    std::free(ownerReply);

    if (!acquired) {
        qWarning() << "xowm-tray: Another system tray already owns" << selName;
        xcb_destroy_window(conn_, trayOwner_);
        trayOwner_ = XCB_NONE;
        xcb_flush(conn_);
        return false;
    }

    xcb_client_message_event_t ev{};
    ev.response_type = XCB_CLIENT_MESSAGE;
    ev.window = root_;
    ev.type = atomManager_;
    ev.format = 32;
    ev.data.data32[0] = XCB_CURRENT_TIME;
    ev.data.data32[1] = atomSelection_;
    ev.data.data32[2] = trayOwner_;
    xcb_send_event(conn_, 0, root_, XCB_EVENT_MASK_STRUCTURE_NOTIFY,
                   reinterpret_cast<const char *>(&ev));
    xcb_flush(conn_);

    xembedActive_ = true;
    return true;
}

void TrayService::stopXEmbed() {
    const QList<xcb_window_t> keys = xembedClients_.keys();
    for (xcb_window_t win : keys) {
        removeXEmbedClient(win, conn_ != nullptr);
    }

    if (conn_ && trayOwner_ != XCB_NONE) {
        if (xembedActive_) {
            xcb_set_selection_owner(conn_, XCB_NONE, atomSelection_, XCB_CURRENT_TIME);
        }
        xcb_destroy_window(conn_, trayOwner_);
        xcb_flush(conn_);
    }
    trayOwner_ = XCB_NONE;
    xembedActive_ = false;
}

bool TrayService::startSni() {
    if (sniActive_) return true;

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        qWarning() << "xowm-tray: D-Bus session bus unavailable; SNI disabled.";
        return false;
    }
    if (!bus.registerService(kSniWatcherService)) {
        qWarning() << "xowm-tray: org.kde.StatusNotifierWatcher is already owned by another shell.";
        return false;
    }
    if (!bus.registerObject(kSniWatcherPath, this, QDBusConnection::ExportAdaptors)) {
        qWarning() << "xowm-tray: Failed to register /StatusNotifierWatcher.";
        bus.unregisterService(kSniWatcherService);
        return false;
    }

    sniActive_ = true;
    emit sniHostRegistered();
    return true;
}

void TrayService::stopSni() {
    qDeleteAll(sniItems_);
    sniItems_.clear();
    registeredHosts_.clear();

    if (sniActive_) {
        QDBusConnection bus = QDBusConnection::sessionBus();
        bus.unregisterObject(kSniWatcherPath);
        bus.unregisterService(kSniWatcherService);
        sniActive_ = false;
    }
}

void TrayService::applyTheme(const XowmConfig &cfg) {
    cfg_ = cfg;
    const int iconSize = panel_ ? panel_->trayIconSize() : 20;

    for (auto &c : xembedClients_) {
        if (c.host) {
            c.host->setFixedSize(iconSize, iconSize);
            updateHostPalette(c.host);
        }
        if (conn_ && c.iconWin != XCB_NONE) {
            const uint32_t dims[2] = {static_cast<uint32_t>(iconSize),
                static_cast<uint32_t>(iconSize)};
                xcb_configure_window(conn_, c.iconWin,
                                     XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, dims);
        }
    }
    for (SniItem *item : sniItems_) {
        item->setIconSize(iconSize);
        item->scheduleRefresh();
    }
    if (panel_) panel_->reorderTrayWidgets(cfg.pinnedTrayIds);
    if (conn_) xcb_flush(conn_);
    if (panel_) panel_->syncTrayVisibility();
}

void TrayService::updateHostPalette(QWidget *host) const {
    const auto pal = ThemeEngine::resolvePalette(cfg_);
    QPalette qpal = host->palette();
    qpal.setColor(QPalette::Window, pal.bg);
    host->setAutoFillBackground(true);
    host->setPalette(qpal);
}

bool TrayService::ownsWindow(xcb_window_t win) const {
    if (win == XCB_NONE) return false;
    if (win == trayOwner_) return true;
    if (xembedClients_.contains(win)) return true;
    for (const auto &c : xembedClients_) {
        if (c.host && static_cast<xcb_window_t>(c.host->winId()) == win) return true;
    }
    return false;
}

bool TrayService::handleXcbEvent(xcb_generic_event_t *event) {
    if (!event || !xembedActive_ || !conn_) return false;
    const uint8_t type = event->response_type & ~0x80;

    if (type == XCB_CLIENT_MESSAGE) {
        const auto *cm = reinterpret_cast<const xcb_client_message_event_t *>(event);
        if (cm->window == trayOwner_ && cm->type == atomOpcode_) {
            if (cm->data.data32[1] == kSysTrayRequestDock) {
                dockXEmbedClient(cm->data.data32[2]);
            }
            return true;
        }
        return false;
    }

    if (type == XCB_SELECTION_CLEAR) {
        const auto *sc = reinterpret_cast<const xcb_selection_clear_event_t *>(event);
        if (sc->owner == trayOwner_ && sc->selection == atomSelection_) {
            qWarning() << "xowm-tray: Lost system tray selection.";
            xembedActive_ = false;
            return true;
        }
        return false;
    }

    if (type == XCB_DESTROY_NOTIFY) {
        const auto *dn = reinterpret_cast<const xcb_destroy_notify_event_t *>(event);
        if (xembedClients_.contains(dn->window)) {
            removeXEmbedClient(dn->window, false);
            return true;
        }
        return false;
    }

    if (type == XCB_REPARENT_NOTIFY) {
        const auto *rn = reinterpret_cast<const xcb_reparent_notify_event_t *>(event);
        if (xembedClients_.contains(rn->window)) {
            QWidget *host = xembedClients_.value(rn->window).host;
            if (!host || rn->parent != static_cast<xcb_window_t>(host->winId())) {
                removeXEmbedClient(rn->window, false);
            }
            return true;
        }
        return false;
    }

    if (type == XCB_UNMAP_NOTIFY) {
        const auto *un = reinterpret_cast<const xcb_unmap_notify_event_t *>(event);
        if (xembedClients_.contains(un->window)) {
            if (QWidget *host = xembedClients_.value(un->window).host) {
                host->hide();
                if (panel_) panel_->syncTrayVisibility();
            }
            return true;
        }
        return false;
    }

    if (type == XCB_MAP_NOTIFY) {
        const auto *mn = reinterpret_cast<const xcb_map_notify_event_t *>(event);
        if (xembedClients_.contains(mn->window)) {
            if (QWidget *host = xembedClients_.value(mn->window).host) {
                host->show();
                if (panel_) panel_->syncTrayVisibility();
            }
            return true;
        }
        return false;
    }

    if (type == XCB_CONFIGURE_REQUEST) {
        const auto *cr = reinterpret_cast<const xcb_configure_request_event_t *>(event);
        if (xembedClients_.contains(cr->window)) {
            const int iconSize = panel_ ? panel_->trayIconSize() : 20;
            const uint32_t vals[4] = {0, 0, static_cast<uint32_t>(iconSize),
                static_cast<uint32_t>(iconSize)};
                xcb_configure_window(conn_, cr->window,
                                     XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y |
                                     XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT,
                                     vals);
                xcb_flush(conn_);
                return true;
        }
        return false;
    }

    if (type == XCB_PROPERTY_NOTIFY) {
        const auto *pn = reinterpret_cast<const xcb_property_notify_event_t *>(event);
        if (xembedClients_.contains(pn->window) && pn->atom == atomXembedInfo_) {
            const bool mapped = queryXEmbedMapped(conn_, pn->window, atomXembedInfo_);
            if (mapped) xcb_map_window(conn_, pn->window);
            else xcb_unmap_window(conn_, pn->window);
            if (QWidget *host = xembedClients_.value(pn->window).host) {
                host->setVisible(mapped);
                if (panel_) panel_->syncTrayVisibility();
            }
            xcb_flush(conn_);
            return true;
        }
        return false;
    }

    return false;
}

void TrayService::dockXEmbedClient(xcb_window_t iconWin) {
    if (iconWin == XCB_NONE || xembedClients_.contains(iconWin) || !panel_ || !conn_) return;

    const int iconSize = panel_->trayIconSize();
    auto *host = new QWidget(panel_->trayContainer());
    host->setAttribute(Qt::WA_NativeWindow, true);
    host->setFixedSize(iconSize, iconSize);
    updateHostPalette(host);
    panel_->addTrayWidget(host);

    const auto hostWin = static_cast<xcb_window_t>(host->winId());

    const uint32_t evMask = XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_PROPERTY_CHANGE;
    xcb_change_window_attributes(conn_, iconWin, XCB_CW_EVENT_MASK, &evMask);
    xcb_change_save_set(conn_, XCB_SET_MODE_INSERT, iconWin);

    xcb_reparent_window(conn_, iconWin, hostWin, 0, 0);
    const uint32_t cfgVals[5] = {0, 0, static_cast<uint32_t>(iconSize),
        static_cast<uint32_t>(iconSize), 0};
        xcb_configure_window(conn_, iconWin,
                             XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y |
                             XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT |
                             XCB_CONFIG_WINDOW_BORDER_WIDTH,
                             cfgVals);

        xcb_client_message_event_t notify{};
        notify.response_type = XCB_CLIENT_MESSAGE;
        notify.window = iconWin;
        notify.type = atomXembed_;
        notify.format = 32;
        notify.data.data32[0] = XCB_CURRENT_TIME;
        notify.data.data32[1] = kXEmbedEmbeddedNotify;
        notify.data.data32[2] = 0;
        notify.data.data32[3] = hostWin;
        notify.data.data32[4] = kXEmbedVersion;
        xcb_send_event(conn_, 0, iconWin, XCB_EVENT_MASK_NO_EVENT,
                       reinterpret_cast<const char *>(&notify));

        const bool mapped = queryXEmbedMapped(conn_, iconWin, atomXembedInfo_);
        if (mapped) {
            xcb_map_window(conn_, iconWin);
            host->show();
        } else {
            host->hide();
        }
        xcb_flush(conn_);

        xembedClients_.insert(iconWin, {iconWin, host});
        panel_->syncTrayVisibility();
}

void TrayService::removeXEmbedClient(xcb_window_t iconWin, bool reparentToRoot) {
    if (!xembedClients_.contains(iconWin)) return;
    XEmbedClient client = xembedClients_.take(iconWin);

    if (conn_ && reparentToRoot && root_ != XCB_NONE) {
        xcb_unmap_window(conn_, iconWin);
        xcb_reparent_window(conn_, iconWin, root_, 0, 0);
        xcb_change_save_set(conn_, XCB_SET_MODE_DELETE, iconWin);
        xcb_flush(conn_);
    }

    if (client.host) {
        if (panel_) panel_->removeTrayWidget(client.host);
        client.host->deleteLater();
    }
}

void TrayService::registerSniItem(const QString &serviceOrPath, const QString &callerBus) {
    QString busName;
    QString objPath;

    if (serviceOrPath.startsWith('/')) {
        busName = callerBus;
        objPath = serviceOrPath;
    } else {
        busName = serviceOrPath;
        objPath = "/StatusNotifierItem";
    }

    if (busName.isEmpty()) return;
    const QString key = busName + objPath;
    if (sniItems_.contains(key)) return;

    serviceWatcher_->addWatchedService(busName);
    auto *item = new SniItem(key, busName, objPath, this);
    sniItems_.insert(key, item);
    if (panel_) panel_->reorderTrayWidgets(cfg_.pinnedTrayIds);
    emit sniItemRegistered(key);
}

void TrayService::registerSniHost(const QString &service) {
    if (!service.isEmpty() && !registeredHosts_.contains(service)) {
        registeredHosts_.append(service);
        emit sniHostRegistered();
    }
}

void TrayService::onServiceUnregistered(const QString &serviceName) {
    QStringList toRemove;
    for (auto it = sniItems_.constBegin(); it != sniItems_.constEnd(); ++it) {
        if (it.value()->busName() == serviceName) {
            toRemove.append(it.key());
        }
    }
    for (const QString &key : toRemove) {
        removeSniItemByKey(key);
    }
    serviceWatcher_->removeWatchedService(serviceName);
}

void TrayService::removeSniItemByKey(const QString &key) {
    if (SniItem *item = sniItems_.take(key)) {
        delete item;
        emit sniItemUnregistered(key);
    }
}
