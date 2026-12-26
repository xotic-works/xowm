#include "notifs/notif_service.hpp"
#include "theme/theme_engine.hpp"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusVariant>
#include <QDebug>
#include <QEnterEvent>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QMouseEvent>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QUrl>
#include <QVBoxLayout>

namespace {

    constexpr int kIconSize = 36;
    constexpr int kToastWidth = 340;
    constexpr int kMaxActionButtons = 4;

    QVariant unwrapVariant(const QVariant &v) {
        if (v.metaType() == QMetaType::fromType<QDBusVariant>()) {
            return v.value<QDBusVariant>().variant();
        }
        return v;
    }

    QString sanitizeBodyMarkup(const QString &raw) {
        if (raw.isEmpty()) return {};

        // Escape first so arbitrary HTML/img/script tags stay inert text
        QString s = raw.toHtmlEscaped();
        s.replace("\r\n", "\n");
        s.replace('\n', "<br/>");

        // Re-enable safe inline tags only; strip <a> hrefs down to underlined text
        static const QRegularExpression reOpenA(
            "&lt;a\\b(?:(?!&gt;).)*?&gt;", QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression reCloseA(
            "&lt;/a&gt;", QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression reBr(
            "&lt;br\\s*/?&gt;", QRegularExpression::CaseInsensitiveOption);

        s.replace(reOpenA, "<u>");
        s.replace(reCloseA, "</u>");
        s.replace(reBr, "<br/>");

        for (const char *tag : {"b", "i", "u"}) {
            const QString t = QString::fromLatin1(tag);
            s.replace(QRegularExpression(QString("&lt;%1&gt;").arg(t),
                                         QRegularExpression::CaseInsensitiveOption),
                      QString("<%1>").arg(t));
            s.replace(QRegularExpression(QString("&lt;/%1&gt;").arg(t),
                                         QRegularExpression::CaseInsensitiveOption),
                      QString("</%1>").arg(t));
        }
        return s;
    }

    QPixmap decodeImageData(const QVariant &var) {
        if (var.metaType() != QMetaType::fromType<QDBusArgument>()) return {};
        const auto arg = var.value<QDBusArgument>();
        if (arg.currentType() != QDBusArgument::StructureType) return {};

        qint32 width = 0;
        qint32 height = 0;
        qint32 rowstride = 0;
        bool hasAlpha = false;
        qint32 bitsPerSample = 0;
        qint32 channels = 0;
        QByteArray data;

        arg.beginStructure();
        arg >> width >> height >> rowstride >> hasAlpha >> bitsPerSample >> channels >> data;
        arg.endStructure();

        if (width <= 0 || height <= 0 || width > 1024 || height > 1024) return {};
        if (bitsPerSample != 8) return {};
        if (channels != 3 && channels != 4) return {};
        if (hasAlpha && channels != 4) return {};
        if (rowstride < width * channels) return {};

        const qsizetype needed = static_cast<qsizetype>(rowstride) * (height - 1) +
        static_cast<qsizetype>(width) * channels;
        if (data.size() < needed) return {};

        const QImage::Format fmt = (channels == 4)
        ? (hasAlpha ? QImage::Format_RGBA8888 : QImage::Format_RGBX8888)
        : QImage::Format_RGB888;

        QImage img(reinterpret_cast<const uchar *>(data.constData()),
                   width, height, rowstride, fmt);
        if (img.isNull()) return {};

        return QPixmap::fromImage(
            img.copy().scaled(kIconSize, kIconSize, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }

    QPixmap loadPathOrTheme(const QString &raw) {
        if (raw.isEmpty()) return {};
        QString path = raw;
        if (path.startsWith("file://")) {
            path = QUrl(path).toLocalFile();
        }
        if (QFileInfo::exists(path)) {
            QPixmap px(path);
            if (!px.isNull()) {
                return px.scaled(kIconSize, kIconSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            }
        }
        const QIcon ico = QIcon::fromTheme(raw);
        if (!ico.isNull()) {
            return ico.pixmap(kIconSize, kIconSize);
        }
        return {};
    }

    QPixmap resolveIconPixmap(const QString &appIcon, const QVariantMap &hints) {
        // Priority per freedesktop spec: image-data -> image-path -> app_icon -> icon_data -> fallback
        if (hints.contains("image-data")) {
            const QPixmap px = decodeImageData(unwrapVariant(hints.value("image-data")));
            if (!px.isNull()) return px;
        }
        if (hints.contains("image-path")) {
            const QPixmap px = loadPathOrTheme(unwrapVariant(hints.value("image-path")).toString());
            if (!px.isNull()) return px;
        }
        if (!appIcon.isEmpty()) {
            const QPixmap px = loadPathOrTheme(appIcon);
            if (!px.isNull()) return px;
        }
        if (hints.contains("icon_data")) {
            const QPixmap px = decodeImageData(unwrapVariant(hints.value("icon_data")));
            if (!px.isNull()) return px;
        }
        return QIcon::fromTheme("dialog-information").pixmap(kIconSize, kIconSize);
    }

    QList<NotificationAction> parseActions(const QStringList &raw) {
        QList<NotificationAction> out;
        for (int i = 0; i + 1 < raw.size(); i += 2) {
            const QString key = raw[i];
            const QString label = raw[i + 1];
            if (!key.isEmpty()) {
                out.append({key, label.isEmpty() ? key : label});
            }
        }
        return out;
    }

    int parseUrgency(const QVariantMap &hints) {
        if (!hints.contains("urgency")) return 1;
        bool ok = false;
        const int u = unwrapVariant(hints.value("urgency")).toInt(&ok);
        return ok ? qBound(0, u, 2) : 1;
    }

    int parseProgress(const QVariantMap &hints) {
        if (!hints.contains("value")) return -1;
        bool ok = false;
        const int val = unwrapVariant(hints.value("value")).toInt(&ok);
        return ok ? qBound(0, val, 100) : -1;
    }

    QString parseSyncKey(const QVariantMap &hints) {
        if (hints.contains("x-canonical-private-synchronous")) {
            return unwrapVariant(hints.value("x-canonical-private-synchronous")).toString();
        }
        if (hints.contains("synchronous")) {
            return unwrapVariant(hints.value("synchronous")).toString();
        }
        return {};
    }

} // namespace

ToastWidget::ToastWidget(uint id, const NotificationPayload &payload,
                         const XowmConfig &cfg, QWidget *parent)
: QWidget(parent), id_(id), cfg_(cfg) {
    setWindowFlags(Qt::ToolTip |
    Qt::FramelessWindowHint |
    Qt::WindowStaysOnTopHint |
    Qt::BypassWindowManagerHint);
    setAttribute(Qt::WA_X11DoNotAcceptFocus, true);
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    setAttribute(Qt::WA_StyledBackground, true);
    setFixedWidth(kToastWidth);

    auto *outer = new QHBoxLayout(this);
    outer->setContentsMargins(12, 10, 10, 10);
    outer->setSpacing(10);

    iconLabel_ = new QLabel(this);
    iconLabel_->setFixedSize(kIconSize, kIconSize);
    iconLabel_->setAlignment(Qt::AlignCenter);
    outer->addWidget(iconLabel_, 0, Qt::AlignTop);

    auto *contentLay = new QVBoxLayout();
    contentLay->setContentsMargins(0, 0, 0, 0);
    contentLay->setSpacing(3);

    auto *headerLay = new QHBoxLayout();
    headerLay->setContentsMargins(0, 0, 0, 0);
    headerLay->setSpacing(4);

    appLabel_ = new QLabel(this);
    appLabel_->setObjectName("NotifApp");
    headerLay->addWidget(appLabel_, 1, Qt::AlignVCenter);

    closeBtn_ = new QPushButton("\xC3\x97", this);
    closeBtn_->setObjectName("NotifCloseBtn");
    closeBtn_->setFixedSize(18, 18);
    closeBtn_->setCursor(Qt::PointingHandCursor);
    closeBtn_->setToolTip("Dismiss");
    connect(closeBtn_, &QPushButton::clicked, this, [this]() {
        emit dismissed(id_, 2);
    });
    headerLay->addWidget(closeBtn_, 0, Qt::AlignTop);
    contentLay->addLayout(headerLay);

    summaryLabel_ = new QLabel(this);
    summaryLabel_->setObjectName("NotifSummary");
    summaryLabel_->setTextFormat(Qt::PlainText);
    summaryLabel_->setTextInteractionFlags(Qt::NoTextInteraction);
    summaryLabel_->setWordWrap(true);
    contentLay->addWidget(summaryLabel_);

    bodyLabel_ = new QLabel(this);
    bodyLabel_->setObjectName("NotifBody");
    bodyLabel_->setTextFormat(Qt::RichText);
    bodyLabel_->setOpenExternalLinks(false);
    bodyLabel_->setTextInteractionFlags(Qt::NoTextInteraction);
    bodyLabel_->setWordWrap(true);
    contentLay->addWidget(bodyLabel_);

    progressBar_ = new QProgressBar(this);
    progressBar_->setObjectName("NotifProgress");
    progressBar_->setRange(0, 100);
    progressBar_->setTextVisible(false);
    progressBar_->setFixedHeight(5);
    progressBar_->setVisible(false);
    contentLay->addWidget(progressBar_);

    actionsContainer_ = new QWidget(this);
    actionsContainer_->setObjectName("NotifActions");
    actionsLayout_ = new QHBoxLayout(actionsContainer_);
    actionsLayout_->setContentsMargins(0, 4, 0, 0);
    actionsLayout_->setSpacing(6);
    actionsContainer_->setVisible(false);
    contentLay->addWidget(actionsContainer_);

    outer->addLayout(contentLay, 1);

    closeTimer_ = new QTimer(this);
    closeTimer_->setSingleShot(true);
    connect(closeTimer_, &QTimer::timeout, this, [this]() {
        emit dismissed(id_, 1); // expired
    });

    updateContent(payload);
}

void ToastWidget::updateContent(const NotificationPayload &payload) {
    urgency_ = qBound(0, payload.urgency, 2);

    iconLabel_->setPixmap(
        payload.iconPixmap.isNull()
        ? QIcon::fromTheme("dialog-information").pixmap(kIconSize, kIconSize)
        : payload.iconPixmap);

    appLabel_->setText(payload.appName.isEmpty() ? "Notification" : payload.appName);

    summaryLabel_->setText(payload.summary);
    summaryLabel_->setVisible(!payload.summary.isEmpty());

    const QString safeBody = sanitizeBodyMarkup(payload.body);
    bodyLabel_->setText(safeBody);
    bodyLabel_->setVisible(!safeBody.isEmpty());

    if (payload.progress >= 0) {
        progressBar_->setValue(qBound(0, payload.progress, 100));
        progressBar_->setVisible(true);
    } else {
        progressBar_->setVisible(false);
    }

    rebuildActions(payload.actions);
    applyTheme(cfg_);
    adjustSize();
    startOrStopTimer(payload.timeoutMs);
    emit contentResized();
}

void ToastWidget::rebuildActions(const QList<NotificationAction> &actions) {
    hasDefaultAction_ = false;
    while (QLayoutItem *item = actionsLayout_->takeAt(0)) {
        delete item->widget();
        delete item;
    }

    int count = 0;
    for (const auto &act : actions) {
        if (act.key == "default") {
            hasDefaultAction_ = true;
            continue;
        }
        if (count >= kMaxActionButtons) break;

        auto *btn = new QPushButton(act.label, actionsContainer_);
        btn->setObjectName("NotifActionBtn");
        btn->setCursor(Qt::PointingHandCursor);
        const QString key = act.key;
        connect(btn, &QPushButton::clicked, this, [this, key]() {
            emit actionTriggered(id_, key);
            emit dismissed(id_, 2);
        });
        actionsLayout_->addWidget(btn);
        ++count;
    }

    if (count > 0) {
        actionsLayout_->addStretch(1);
    }
    actionsContainer_->setVisible(count > 0);
}

void ToastWidget::startOrStopTimer(int timeoutMs) {
    if (timeoutMs == 0 || (timeoutMs < 0 && urgency_ == 2)) {
        isPersistent_ = true;
        remainingMs_ = 0;
        closeTimer_->stop();
        return;
    }

    int ms = cfg_.notifTimeoutMs;
    if (timeoutMs > 0) {
        ms = timeoutMs;
    } else if (urgency_ == 0) {
        ms = qMin(3000, cfg_.notifTimeoutMs);
    }

    isPersistent_ = false;
    remainingMs_ = qBound(1000, ms, 30000);
    if (!underMouse()) {
        closeTimer_->start(remainingMs_);
    } else {
        closeTimer_->stop();
    }
}

void ToastWidget::applyTheme(const XowmConfig &cfg) {
    cfg_ = cfg;
    const bool isDark = ThemeEngine::isDarkTheme(cfg_);
    const QString bg      = isDark ? "#1a171d" : "#eff0f1";
    const QString surface = isDark ? "#28232d" : "#fcfcfc";
    const QString subtle  = isDark ? "#352e3c" : "#dee0e2";
    const QString fg      = isDark ? "#eff0f1" : "#232629";
    const QString muted   = isDark ? "#a899bc" : "#6c757d";
    const QString acc     = (urgency_ == 2) ? "#da4453"
    : (urgency_ == 0) ? muted
    : cfg_.accentColor.name();

    setStyleSheet(QString(
        "ToastWidget { background: %1; border: 1px solid %6; border-left: 4px solid %6; border-radius: 6px; }"
        "QWidget#NotifActions { background: transparent; border: none; }"
        "QLabel { background: transparent; border: none; color: %4; }"
        "QLabel#NotifApp { color: %6; font-size: 10px; font-weight: bold; }"
        "QLabel#NotifSummary { color: %4; font-size: 12px; font-weight: bold; }"
        "QLabel#NotifBody { color: %5; font-size: 11px; }"
        "QPushButton#NotifCloseBtn { background: transparent; color: %5; border: none; border-radius: 3px; font-size: 13px; padding: 0px; }"
        "QPushButton#NotifCloseBtn:hover { background: #da4453; color: white; }"
        "QPushButton#NotifActionBtn { background: %2; color: %4; border: 1px solid %3; border-radius: 4px; padding: 3px 8px; font-size: 11px; }"
        "QPushButton#NotifActionBtn:hover { background: %6; border-color: %6; color: white; }"
        "QProgressBar#NotifProgress { background: %3; border: none; border-radius: 2px; }"
        "QProgressBar#NotifProgress::chunk { background: %6; border-radius: 2px; }"
    ).arg(bg, surface, subtle, fg, muted, acc));
}

void ToastWidget::mousePressEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton) {
        if (hasDefaultAction_) {
            emit actionTriggered(id_, "default");
        }
        emit dismissed(id_, 2);
        return;
    }
    if (event->button() == Qt::RightButton) {
        emit dismissed(id_, 2);
        return;
    }
    QWidget::mousePressEvent(event);
}

void ToastWidget::enterEvent(QEnterEvent *event) {
    if (!isPersistent_ && closeTimer_->isActive()) {
        remainingMs_ = qMax(1200, closeTimer_->remainingTime());
        closeTimer_->stop();
    }
    QWidget::enterEvent(event);
}

void ToastWidget::leaveEvent(QEvent *event) {
    if (!isPersistent_ && remainingMs_ > 0 && !closeTimer_->isActive()) {
        closeTimer_->start(remainingMs_);
    }
    QWidget::leaveEvent(event);
}

NotifService::NotifService(const XowmConfig &cfg, QObject *parent)
: QObject(parent), cfg_(cfg) {
    new NotificationsAdaptor(this);
}

NotifService::~NotifService() {
    shutdown();
}

bool NotifService::start() {
    if (running_) return true;

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        qWarning() << "xowm-notifs: D-Bus session bus is not available.";
        return false;
    }
    if (!bus.registerService("org.freedesktop.Notifications")) {
        qWarning() << "xowm-notifs: org.freedesktop.Notifications is already owned by another daemon.";
        return false;
    }
    if (!bus.registerObject("/org/freedesktop/Notifications", this, QDBusConnection::ExportAdaptors)) {
        qWarning() << "xowm-notifs: Failed to register /org/freedesktop/Notifications object.";
        bus.unregisterService("org.freedesktop.Notifications");
        return false;
    }
    running_ = true;
    return true;
}

void NotifService::shutdown() {
    qDeleteAll(toasts_);
    toasts_.clear();
    order_.clear();
    syncKeyToId_.clear();

    if (running_) {
        QDBusConnection bus = QDBusConnection::sessionBus();
        bus.unregisterObject("/org/freedesktop/Notifications");
        bus.unregisterService("org.freedesktop.Notifications");
        running_ = false;
    }
}

void NotifService::updateConfig(const XowmConfig &cfg) {
    cfg_ = cfg;
    if (!cfg_.notifEnabled || cfg_.notifDnd) {
        dismissAllVisible(3);
        return;
    }
    for (ToastWidget *t : toasts_) {
        t->applyTheme(cfg_);
    }
    relayoutToasts();
}

bool NotifService::ownsWindow(xcb_window_t win) const {
    for (ToastWidget *t : toasts_) {
        if (static_cast<xcb_window_t>(t->winId()) == win) return true;
    }
    return false;
}

void NotifService::raiseAll(xcb_connection_t *conn) {
    if (!conn) return;
    const uint32_t above = XCB_STACK_MODE_ABOVE;
    for (ToastWidget *t : toasts_) {
        if (t->isVisible()) {
            xcb_configure_window(conn, static_cast<xcb_window_t>(t->winId()),
                                 XCB_CONFIG_WINDOW_STACK_MODE, &above);
        }
    }
}

void NotifService::clearHistory() {
    history_.clear();
}

uint NotifService::showNotification(const QString &appName, uint replacesId,
                                    const QString &appIcon, const QString &summary,
                                    const QString &body, const QStringList &actions,
                                    const QVariantMap &hints, int expireTimeout) {
    const QString syncKey = parseSyncKey(hints);
    uint id = 0;

    if (replacesId > 0 && toasts_.contains(replacesId)) {
        id = replacesId;
    } else if (replacesId > 0) {
        id = replacesId;
        nextId_ = qMax(nextId_, id + 1);
    } else if (!syncKey.isEmpty() && syncKeyToId_.contains(syncKey) &&
        toasts_.contains(syncKeyToId_.value(syncKey))) {
        id = syncKeyToId_.value(syncKey);
        } else {
            id = nextId_++;
        }

        const int urgency = parseUrgency(hints);

    if (cfg_.notifEnabled) {
        NotificationRecord rec;
        rec.id = id;
        rec.appName = appName;
        rec.summary = summary;
        rec.body = body;
        rec.urgency = urgency;
        rec.timestamp = QDateTime::currentDateTime();
        rec.suppressedByDnd = cfg_.notifDnd;
        history_.prepend(rec);
        while (history_.size() > kMaxHistory) {
            history_.removeLast();
        }
    }

    if (cfg_.notifDnd || !cfg_.notifEnabled) {
        return id;
    }

    NotificationPayload payload;
    payload.appName = appName;
    payload.summary = summary;
    payload.body = body;
    payload.iconPixmap = resolveIconPixmap(appIcon, hints);
    payload.actions = parseActions(actions);
    payload.urgency = urgency;
    payload.progress = parseProgress(hints);
    payload.timeoutMs = expireTimeout;
    payload.syncKey = syncKey;

    if (!syncKey.isEmpty()) {
        syncKeyToId_.insert(syncKey, id);
    }

    if (ToastWidget *existing = toasts_.value(id, nullptr)) {
        existing->updateContent(payload);
        existing->show();
        existing->raise();
        relayoutToasts();
        return id;
    }

    while (order_.size() >= qBound(1, cfg_.notifMaxVisible, 10)) {
        removeToast(order_.last(), 1);
    }

    auto *toast = new ToastWidget(id, payload, cfg_);
    connect(toast, &ToastWidget::dismissed, this, [this](uint tid, uint reason) {
        removeToast(tid, reason);
    });
    connect(toast, &ToastWidget::actionTriggered, this, [this](uint tid, const QString &key) {
        emit actionInvoked(tid, key);
    });
    connect(toast, &ToastWidget::contentResized, this, [this]() {
        relayoutToasts();
    });

    toasts_.insert(id, toast);
    order_.prepend(id);
    toast->show();
    toast->raise();
    relayoutToasts();
    return id;
                                    }

                                    void NotifService::closeNotification(uint id) {
                                        removeToast(id, 3);
                                    }

                                    void NotifService::dismissAllVisible(uint reason) {
                                        const QList<uint> ids = order_;
                                        for (uint id : ids) {
                                            removeToast(id, reason);
                                        }
                                    }

                                    void NotifService::removeToast(uint id, uint reason) {
                                        if (ToastWidget *t = toasts_.take(id)) {
                                            order_.removeAll(id);
                                            for (auto it = syncKeyToId_.begin(); it != syncKeyToId_.end(); ) {
                                                if (it.value() == id) it = syncKeyToId_.erase(it);
                                                else ++it;
                                            }
                                            t->hide();
                                            t->deleteLater();
                                            relayoutToasts();
                                            emit notificationClosed(id, reason);
                                        }
                                    }

                                    void NotifService::relayoutToasts() {
                                        const QRect scr = QGuiApplication::primaryScreen()
                                        ? QGuiApplication::primaryScreen()->geometry()
                                        : QRect(0, 0, 1366, 768);
                                        constexpr int margin = 12;
                                        constexpr int spacing = 8;

                                        const bool isLeft = cfg_.notifPosition.endsWith("left");
                                        const bool isBottom = cfg_.notifPosition.startsWith("bottom");
                                        const int topOffset = (cfg_.panelPosition == "top" && !isBottom) ? cfg_.panelHeight : 0;
                                        const int botOffset = (cfg_.panelPosition == "bottom" && isBottom) ? cfg_.panelHeight : 0;

                                        int y = isBottom ? (scr.y() + scr.height() - botOffset - margin)
                                        : (scr.y() + topOffset + margin);
                                        for (uint id : order_) {
                                            ToastWidget *t = toasts_.value(id, nullptr);
                                            if (!t) continue;
                                            t->adjustSize();
                                            const int x = isLeft ? (scr.x() + margin)
                                            : (scr.x() + scr.width() - t->width() - margin);
                                            if (isBottom) {
                                                y -= t->height();
                                                t->move(x, y);
                                                y -= spacing;
                                            } else {
                                                t->move(x, y);
                                                y += t->height() + spacing;
                                            }
                                        }
                                    }

                                    NotificationsAdaptor::NotificationsAdaptor(NotifService *service)
                                    : QDBusAbstractAdaptor(service), service_(service) {
                                        connect(service_, &NotifService::notificationClosed,
                                                this, &NotificationsAdaptor::NotificationClosed);
                                        connect(service_, &NotifService::actionInvoked,
                                                this, &NotificationsAdaptor::ActionInvoked);
                                    }

                                    QStringList NotificationsAdaptor::GetCapabilities() {
                                        return {"body", "body-markup", "icon-static", "actions", "persistence"};
                                    }

                                    uint NotificationsAdaptor::Notify(const QString &app_name, uint replaces_id,
                                                                      const QString &app_icon, const QString &summary,
                                                                      const QString &body, const QStringList &actions,
                                                                      const QVariantMap &hints, int expire_timeout) {
                                        return service_->showNotification(app_name, replaces_id, app_icon,
                                                                          summary, body, actions, hints, expire_timeout);
                                                                      }

                                                                      void NotificationsAdaptor::CloseNotification(uint id) {
                                                                          service_->closeNotification(id);
                                                                      }

                                                                      QString NotificationsAdaptor::GetServerInformation(QString &vendor, QString &version, QString &spec_version) {
                                                                          vendor = "X.Otic";
                                                                          version = "0.3.0";
                                                                          spec_version = "1.2";
                                                                          return "xowm";
                                                                      }
