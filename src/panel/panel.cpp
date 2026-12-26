#include "panel/panel.hpp"
#include "panel/system_controls.hpp"
#include "theme/theme_engine.hpp"

#include <QAction>
#include <QCalendarWidget>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QResizeEvent>
#include <QRegularExpression>
#include <QScreen>
#include <QScrollArea>
#include <QSet>
#include <QStandardPaths>
#include <QStyle>
#include <QUrl>
#include <algorithm>

namespace {

    constexpr int kMenuWidth = 456;
    constexpr int kMenuMaxHeight = 520;
    constexpr int kAvatarSize = 56;
    constexpr int kMaxSearchResults = 40;
    constexpr int kOverflowBtnWidth = 26;

    bool isTaskModeGrouped(const QString &mode) {
        return mode == QLatin1String("grouped") || mode == QLatin1String("grouped-icons");
    }

    bool isTaskModeIconOnly(const QString &mode) {
        return mode == QLatin1String("all-icons") || mode == QLatin1String("grouped-icons");
    }

    QString escapeMnemonic(QString text) {
        return text.replace(QLatin1Char('&'), QStringLiteral("&&"));
    }

    QIcon makeBadgedIcon(const QIcon &base, int count, int size, const QColor &accent, bool isDark) {
        if (count <= 1) return base;

        const int px = qBound(18, size, 24);
        QPixmap canvas(px, px);
        canvas.fill(Qt::transparent);

        QPainter p(&canvas);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::TextAntialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);

        const QPixmap src = base.pixmap(px, px);
        if (!src.isNull()) {
            const int drawSz = px - 2;
            p.drawPixmap(0, 0, src.scaled(drawSz, drawSz, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        }

        const QString badgeText = (count > 9) ? QStringLiteral("9+") : QString::number(count);
        QFont f = p.font();
        f.setBold(true);
        f.setPixelSize(qMax(9, px / 2 - 1));
        p.setFont(f);

        const QFontMetrics fm(f);
        const int bw = qMax(fm.horizontalAdvance(badgeText) + 5, 11);
        const int bh = qMax(fm.height() - 1, 11);
        const QRectF br(px - bw - 0.5, px - bh - 0.5, bw, bh);

        p.setBrush(accent);
        p.setPen(QPen(isDark ? QColor("#1a171d") : QColor("#eff0f1"), 1.0));
        p.drawRoundedRect(br, bh / 2.0, bh / 2.0);

        p.setPen(Qt::white);
        p.drawText(br, Qt::AlignCenter, badgeText);
        p.end();

        return QIcon(canvas);
    }

    QPixmap makeFramedAvatar(const QString &path, int size, const QColor &accent) {
        QPixmap src;
        if (!path.isEmpty() && QFileInfo::exists(path)) {
            src.load(path);
        }
        if (src.isNull()) {
            src = QIcon::fromTheme("user-identity", QIcon::fromTheme("avatar-default")).pixmap(size, size);
        }

        QPixmap out(size, size);
        out.fill(Qt::transparent);
        QPainter p(&out);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);

        const QRectF r(1.5, 1.5, size - 3.0, size - 3.0);
        QPainterPath clip;
        clip.addRoundedRect(r, 7.0, 7.0);
        p.save();
        p.setClipPath(clip);
        p.drawPixmap(r.toRect(),
                     src.scaled(size, size, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
        p.restore();

        QPen pen(accent, 1.5);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(r, 7.0, 7.0);
        p.end();
        return out;
    }

    void clearLayout(QLayout *layout) {
        if (!layout) return;
        while (QLayoutItem *item = layout->takeAt(0)) {
            if (QWidget *w = item->widget()) {
                w->deleteLater();
            }
            delete item;
        }
    }

} // namespace

QString XowmPanel::shellQuote(const QString &arg) {
    QString escaped = arg;
    escaped.replace('\'', "'\\''");
    return "'" + escaped + "'";
}

QString XowmPanel::detectTerminal() {
    for (const char *term : {"konsole", "kitty", "sakura", "xfce4-terminal",
        "alacritty", "xterm", "x-terminal-emulator"}) {
        if (!QStandardPaths::findExecutable(QLatin1String(term)).isEmpty()) {
            return QLatin1String(term);
        }
        }
        return "xterm";
}

QString XowmPanel::wrapInTerminal(const QString &execCmd) {
    const QString term = detectTerminal();
    return QString("%1 -e /bin/sh -c %2").arg(term, shellQuote(execCmd));
}

XowmPanel::XowmPanel(const XowmConfig &cfg, QWidget *parent)
: QWidget(parent), cfg_(cfg), panelHeight_(cfg.panelHeight) {
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::BypassWindowManagerHint);
    setAttribute(Qt::WA_X11DoNotAcceptFocus, true);
    setAttribute(Qt::WA_StyledBackground, true);

    const int itemH = qMax(22, panelHeight_ - 8);

    mainLayout_ = new QHBoxLayout(this);
    auto *mainLayout = mainLayout_;
    mainLayout->setContentsMargins(6, 0, 6, 0);
    mainLayout->setSpacing(6);
    mainLayout->setAlignment(Qt::AlignVCenter);

    menuBtn_ = new QPushButton("X.OWM", this);
    menuBtn_->setObjectName("MenuBtn");
    menuBtn_->setFixedHeight(itemH);
    menuBtn_->setCursor(Qt::PointingHandCursor);
    connect(menuBtn_, &QPushButton::clicked, this, &XowmPanel::toggleStartMenu);
    mainLayout->addWidget(menuBtn_, 0, Qt::AlignVCenter);

    // Workspace Switcher
    wsContainer_ = new QWidget(this);
    wsContainer_->setObjectName("WsContainer");
    wsLayout_ = new QHBoxLayout(wsContainer_);
    wsLayout_->setContentsMargins(2, 0, 2, 0);
    wsLayout_->setSpacing(2);
    mainLayout->addWidget(wsContainer_, 0, Qt::AlignVCenter);

    // Windows 7-style Two-Column Start Menu Popup
    menuPopup_ = new QWidget(nullptr);
    menuPopup_->setObjectName("MenuPopup");
    menuPopup_->setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::BypassWindowManagerHint);
    menuPopup_->setAttribute(Qt::WA_StyledBackground, true);
    menuPopup_->setFixedSize(kMenuWidth, kMenuMaxHeight);
    menuPopup_->installEventFilter(this);

    auto *popupOuter = new QVBoxLayout(menuPopup_);
    popupOuter->setContentsMargins(1, 1, 1, 1);
    popupOuter->setSpacing(0);

    auto *columnsWidget = new QWidget(menuPopup_);
    columnsWidget->setObjectName("MenuColumns");
    auto *columnsLay = new QHBoxLayout(columnsWidget);
    columnsLay->setContentsMargins(0, 0, 0, 0);
    columnsLay->setSpacing(0);

    // LEFT COLUMN
    auto *leftPane = new QWidget(columnsWidget);
    leftPane->setObjectName("MenuLeftPane");
    auto *leftPaneLay = new QVBoxLayout(leftPane);
    leftPaneLay->setContentsMargins(0, 0, 0, 0);
    leftPaneLay->setSpacing(0);

    leftStack_ = new QStackedWidget(leftPane);
    leftStack_->setObjectName("MenuLeftStack");

    // Page 0: Pinned apps
    auto *pinnedPage = new QWidget(leftStack_);
    pinnedPage->setObjectName("MenuPage");
    auto *pinnedPageLay = new QVBoxLayout(pinnedPage);
    pinnedPageLay->setContentsMargins(8, 10, 8, 6);
    pinnedPageLay->setSpacing(4);

    menuHeaderLabel_ = new QLabel(cfg.menuHeader.isEmpty() ? "X.OWM Menu" : cfg.menuHeader, pinnedPage);
    menuHeaderLabel_->setObjectName("MenuHeader");
    pinnedPageLay->addWidget(menuHeaderLabel_);

    auto *pinnedScroll = new QScrollArea(pinnedPage);
    pinnedScroll->setObjectName("MenuScroll");
    pinnedScroll->setWidgetResizable(true);
    pinnedScroll->setFrameShape(QFrame::NoFrame);
    pinnedScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    auto *pinnedContent = new QWidget(pinnedScroll);
    pinnedContent->setObjectName("MenuScrollContent");
    pinnedLayout_ = new QVBoxLayout(pinnedContent);
    pinnedLayout_->setContentsMargins(0, 2, 2, 2);
    pinnedLayout_->setSpacing(2);
    pinnedScroll->setWidget(pinnedContent);
    pinnedPageLay->addWidget(pinnedScroll, 1);

    auto *allSep = new QFrame(pinnedPage);
    allSep->setFrameShape(QFrame::HLine);
    allSep->setObjectName("MenuSep");
    pinnedPageLay->addWidget(allSep);

    allProgramsBtn_ = new QPushButton("All Programs   \xE2\x96\xB8", pinnedPage);
    allProgramsBtn_->setObjectName("AllProgramsBtn");
    allProgramsBtn_->setCursor(Qt::PointingHandCursor);
    connect(allProgramsBtn_, &QPushButton::clicked, this, [this]() {
        ensureAllProgramsBuilt(false);
        leftStack_->setCurrentIndex(1);
        if (allProgramsList_->isVisible() && allProgramsList_->count() > 0) {
            allProgramsList_->setFocus();
            if (allProgramsList_->currentRow() < 0) allProgramsList_->setCurrentRow(0);
        }
    });
    pinnedPageLay->addWidget(allProgramsBtn_);

    leftStack_->addWidget(pinnedPage);

    // Page 1: Flat All Programs list (A-Z, all categories merged)
    auto *allPage = new QWidget(leftStack_);
    allPage->setObjectName("MenuPage");
    auto *allPageLay = new QVBoxLayout(allPage);
    allPageLay->setContentsMargins(8, 8, 8, 6);
    allPageLay->setSpacing(4);

    auto *allTopBar = new QHBoxLayout();
    allTopBar->setContentsMargins(0, 0, 0, 0);
    allTopBar->setSpacing(4);

    backToPinnedBtn_ = new QPushButton("\xE2\x97\x82 Back", allPage);
    backToPinnedBtn_->setObjectName("AllProgramsBackBtn");
    backToPinnedBtn_->setCursor(Qt::PointingHandCursor);
    connect(backToPinnedBtn_, &QPushButton::clicked, this, [this]() {
        leftStack_->setCurrentIndex(0);
    });
    allTopBar->addWidget(backToPinnedBtn_);

    allProgramsTitleLabel_ = new QLabel("All Programs", allPage);
    allProgramsTitleLabel_->setObjectName("MenuSectionTitle");
    allTopBar->addWidget(allProgramsTitleLabel_, 1, Qt::AlignVCenter);

    refreshAppsBtn_ = new QPushButton("\xE2\x86\xBB", allPage);
    refreshAppsBtn_->setObjectName("RefreshAppsBtn");
    refreshAppsBtn_->setFixedSize(26, 26);
    refreshAppsBtn_->setToolTip("Rescan installed applications");
    refreshAppsBtn_->setCursor(Qt::PointingHandCursor);
    connect(refreshAppsBtn_, &QPushButton::clicked, this, [this]() {
        ensureAllProgramsBuilt(true);
    });
    allTopBar->addWidget(refreshAppsBtn_);

    allPageLay->addLayout(allTopBar);

    allProgramsEmptyLabel_ = new QLabel(allPage);
    allProgramsEmptyLabel_->setObjectName("MenuEmptyHint");
    allProgramsEmptyLabel_->setWordWrap(true);
    allProgramsEmptyLabel_->setVisible(false);
    allPageLay->addWidget(allProgramsEmptyLabel_);

    allProgramsSetupBtn_ = new QPushButton("Open X.OWM Setup", allPage);
    allProgramsSetupBtn_->setObjectName("MenuItemBtn");
    allProgramsSetupBtn_->setIcon(resolveIcon("preferences-system"));
    allProgramsSetupBtn_->setIconSize(QSize(18, 18));
    allProgramsSetupBtn_->setCursor(Qt::PointingHandCursor);
    allProgramsSetupBtn_->setVisible(false);
    connect(allProgramsSetupBtn_, &QPushButton::clicked, this, [this]() {
        launchAction("setup");
    });
    allPageLay->addWidget(allProgramsSetupBtn_);

    allProgramsList_ = new QListWidget(allPage);
    allProgramsList_->setObjectName("AllProgramsList");
    allProgramsList_->setFrameShape(QFrame::NoFrame);
    allProgramsList_->setIconSize(QSize(20, 20));
    allProgramsList_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    allProgramsList_->setUniformItemSizes(true);
    allProgramsList_->setCursor(Qt::PointingHandCursor);
    allProgramsList_->installEventFilter(this);
    connect(allProgramsList_, &QListWidget::itemClicked, this, &XowmPanel::launchListItem);
    allPageLay->addWidget(allProgramsList_, 1);

    leftStack_->addWidget(allPage);

    // Page 2: Search results
    auto *searchPage = new QWidget(leftStack_);
    searchPage->setObjectName("MenuPage");
    auto *searchPageLay = new QVBoxLayout(searchPage);
    searchPageLay->setContentsMargins(8, 10, 8, 6);
    searchPageLay->setSpacing(4);

    searchCountLabel_ = new QLabel("Search results", searchPage);
    searchCountLabel_->setObjectName("MenuSection");
    searchPageLay->addWidget(searchCountLabel_);

    searchList_ = new QListWidget(searchPage);
    searchList_->setObjectName("SearchResultsList");
    searchList_->setFrameShape(QFrame::NoFrame);
    searchList_->setIconSize(QSize(22, 22));
    searchList_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    searchList_->setUniformItemSizes(true);
    searchList_->setCursor(Qt::PointingHandCursor);
    searchList_->installEventFilter(this);
    connect(searchList_, &QListWidget::itemClicked, this, &XowmPanel::launchListItem);
    searchPageLay->addWidget(searchList_, 1);

    leftStack_->addWidget(searchPage);

    leftPaneLay->addWidget(leftStack_, 1);
    columnsLay->addWidget(leftPane, 1);

    // RIGHT COLUMN (User portrait + Quick Places)
    auto *rightPane = new QWidget(columnsWidget);
    rightPane->setObjectName("MenuRightPane");
    rightPane->setAttribute(Qt::WA_StyledBackground, true);
    rightPane->setFixedWidth(170);
    auto *rightLay = new QVBoxLayout(rightPane);
    rightLay->setContentsMargins(10, 14, 10, 10);
    rightLay->setSpacing(4);

    userAvatarLabel_ = new QLabel(rightPane);
    userAvatarLabel_->setObjectName("UserAvatar");
    userAvatarLabel_->setFixedSize(kAvatarSize, kAvatarSize);
    userAvatarLabel_->setAlignment(Qt::AlignCenter);
    rightLay->addWidget(userAvatarLabel_, 0, Qt::AlignHCenter);

    userNameLabel_ = new QLabel(rightPane);
    userNameLabel_->setObjectName("UserName");
    userNameLabel_->setAlignment(Qt::AlignCenter);
    rightLay->addWidget(userNameLabel_);

    auto *profileSep = new QFrame(rightPane);
    profileSep->setFrameShape(QFrame::HLine);
    profileSep->setObjectName("MenuRightSep");
    rightLay->addWidget(profileSep);

    auto *placesHost = new QWidget(rightPane);
    placesHost->setObjectName("MenuPlacesHost");
    placesLayout_ = new QVBoxLayout(placesHost);
    placesLayout_->setContentsMargins(0, 0, 0, 0);
    placesLayout_->setSpacing(2);
    rightLay->addWidget(placesHost, 1);

    columnsLay->addWidget(rightPane);
    popupOuter->addWidget(columnsWidget, 1);

    // FOOTER BAR (Search left, split Power button right)
    auto *footer = new QWidget(menuPopup_);
    footer->setObjectName("MenuFooter");
    footer->setAttribute(Qt::WA_StyledBackground, true);
    footer->setFixedHeight(48);
    auto *footerLay = new QHBoxLayout(footer);
    footerLay->setContentsMargins(10, 8, 10, 8);
    footerLay->setSpacing(8);

    searchBox_ = new QLineEdit(footer);
    searchBox_->setObjectName("MenuSearch");
    searchBox_->setPlaceholderText("Search programs and places...");
    searchBox_->setClearButtonEnabled(true);
    searchBox_->setFixedHeight(30);
    searchBox_->installEventFilter(this);
    connect(searchBox_, &QLineEdit::textChanged, this, &XowmPanel::updateSearchResults);
    footerLay->addWidget(searchBox_, 1);

    auto *splitWrap = new QWidget(footer);
    splitWrap->setObjectName("PowerSplitWrap");
    auto *splitLay = new QHBoxLayout(splitWrap);
    splitLay->setContentsMargins(0, 0, 0, 0);
    splitLay->setSpacing(0);

    powerMainBtn_ = new QPushButton("Exit XOWM", splitWrap);
    powerMainBtn_->setObjectName("PowerMainBtn");
    powerMainBtn_->setIcon(QIcon::fromTheme("system-log-out", QIcon::fromTheme("application-exit")));
    powerMainBtn_->setIconSize(QSize(15, 15));
    powerMainBtn_->setFixedHeight(30);
    powerMainBtn_->setCursor(Qt::PointingHandCursor);
    powerMainBtn_->setToolTip("Exit XOWM session");
    connect(powerMainBtn_, &QPushButton::clicked, this, [this]() {
        hideMenuPopups();
        showNonBlockingConfirm("exit");
    });
    splitLay->addWidget(powerMainBtn_);

    powerArrowBtn_ = new QPushButton("\xE2\x96\xB8", splitWrap);
    powerArrowBtn_->setObjectName("PowerArrowBtn");
    powerArrowBtn_->setFixedSize(26, 30);
    powerArrowBtn_->setCursor(Qt::PointingHandCursor);
    powerArrowBtn_->setToolTip("More session actions");
    connect(powerArrowBtn_, &QPushButton::clicked, this, &XowmPanel::togglePowerPopup);
    splitLay->addWidget(powerArrowBtn_);

    footerLay->addWidget(splitWrap, 0, Qt::AlignVCenter);
    popupOuter->addWidget(footer);

    // Power Popup
    powerPopup_ = new QWidget(nullptr);
    powerPopup_->setObjectName("PowerPopup");
    powerPopup_->setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::BypassWindowManagerHint);
    powerPopup_->setAttribute(Qt::WA_StyledBackground, true);
    powerPopup_->installEventFilter(this);

    auto *pwLay = new QVBoxLayout(powerPopup_);
    pwLay->setContentsMargins(6, 6, 6, 6);
    pwLay->setSpacing(3);

    auto addPowerItem = [&](const QString &text, const QString &icon, const QString &mode) {
        auto *b = new QPushButton(text, powerPopup_);
        b->setObjectName("MenuItemBtn");
        b->setIcon(QIcon::fromTheme(icon));
        b->setIconSize(QSize(16, 16));
        b->setCursor(Qt::PointingHandCursor);
        connect(b, &QPushButton::clicked, this, [this, mode]() {
            powerPopup_->hide();
            showNonBlockingConfirm(mode);
        });
        pwLay->addWidget(b);
    };
    addPowerItem("Exit XOWM", "system-log-out", "exit");
    addPowerItem("Restart", "system-reboot", "restart");
    addPowerItem("Shutdown", "system-shutdown", "shutdown");
    powerPopup_->adjustSize();

    // Non-blocking session confirmation popup
    confirmPopup_ = new QWidget(nullptr);
    confirmPopup_->setObjectName("ConfirmPopup");
    confirmPopup_->setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::BypassWindowManagerHint);
    confirmPopup_->setAttribute(Qt::WA_StyledBackground, true);
    confirmPopup_->setFixedWidth(320);
    confirmPopup_->installEventFilter(this);

    auto *cfLay = new QVBoxLayout(confirmPopup_);
    cfLay->setContentsMargins(16, 14, 16, 14);
    cfLay->setSpacing(8);

    confirmTitle_ = new QLabel(confirmPopup_);
    confirmTitle_->setObjectName("MenuHeader");
    cfLay->addWidget(confirmTitle_);

    confirmBody_ = new QLabel(confirmPopup_);
    confirmBody_->setObjectName("ConfirmBody");
    confirmBody_->setWordWrap(true);
    cfLay->addWidget(confirmBody_);

    auto *cfBtnLay = new QHBoxLayout();
    cfBtnLay->addStretch(1);
    auto *cancelBtn = new QPushButton("Cancel", confirmPopup_);
    cancelBtn->setObjectName("CancelBtn");
    cancelBtn->setCursor(Qt::PointingHandCursor);
    connect(cancelBtn, &QPushButton::clicked, this, [this]() {
        confirmPopup_->hide();
        pendingConfirmMode_.clear();
        emit menuClosed();
    });
    cfBtnLay->addWidget(cancelBtn);

    confirmOkBtn_ = new QPushButton("Confirm", confirmPopup_);
    confirmOkBtn_->setObjectName("DangerBtn");
    confirmOkBtn_->setCursor(Qt::PointingHandCursor);
    connect(confirmOkBtn_, &QPushButton::clicked, this, [this]() {
        const QString mode = pendingConfirmMode_;
        pendingConfirmMode_.clear();
        confirmPopup_->hide();
        hideMenuPopups();
        if (!mode.isEmpty()) emit sessionActionRequested(mode);
    });
        cfBtnLay->addWidget(confirmOkBtn_);
        cfLay->addLayout(cfBtnLay);

        // Taskbar area (Ignored horizontal size policy ensures tray and clock never clip)
        taskArea_ = new QWidget(this);
        taskArea_->setObjectName("TaskArea");
        taskArea_->setFixedHeight(panelHeight_);
        taskArea_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        taskArea_->setMinimumWidth(0);
        taskArea_->installEventFilter(this);

        taskLayout_ = new QHBoxLayout(taskArea_);
        taskLayout_->setContentsMargins(0, 0, 0, 0);
        taskLayout_->setSpacing(4);
        taskLayout_->setAlignment(Qt::AlignVCenter);

        taskOverflowBtn_ = new QPushButton("\xC2\xBB", taskArea_);
        taskOverflowBtn_->setObjectName("TaskOverflowBtn");
        taskOverflowBtn_->setFixedSize(kOverflowBtnWidth, itemH);
        taskOverflowBtn_->setCursor(Qt::PointingHandCursor);
        taskOverflowBtn_->setVisible(false);
        connect(taskOverflowBtn_, &QPushButton::clicked, this, &XowmPanel::showOverflowMenu);

        taskLayout_->addStretch(1);
        mainLayout->addWidget(taskArea_, 1, Qt::AlignVCenter);

        // System Tray slot (populated by TrayService: XEmbed + SNI)
        trayContainer_ = new QWidget(this);
        trayContainer_->setObjectName("TrayContainer");
        trayContainer_->setFixedHeight(itemH);
        trayLayout_ = new QHBoxLayout(trayContainer_);
        trayLayout_->setContentsMargins(4, 0, 4, 0);
        trayLayout_->setSpacing(4);
        trayLayout_->setAlignment(Qt::AlignVCenter);
        trayContainer_->setVisible(false);
        trayContainer_->setFixedWidth(0);
        mainLayout->addWidget(trayContainer_, 0, Qt::AlignVCenter);

        systemControls_ = new SystemControls(cfg, this);
        connect(systemControls_, &SystemControls::openControlPanelRequested, this, [this]() {
            QString program = QCoreApplication::applicationDirPath() + "/xowm-controlpanel";
            if (!QFileInfo::exists(program)) program = QStandardPaths::findExecutable("xowm-controlpanel");
            if (program.isEmpty() || !QProcess::startDetached(program, {})) {
                qWarning() << "xowm: Could not start xowm-controlpanel.";
            }
        });
        mainLayout->addWidget(systemControls_, 0, Qt::AlignVCenter);

        // Clock
        clockLabel_ = new QLabel(this);
        clockLabel_->setObjectName("ClockLabel");
        clockLabel_->setFixedHeight(itemH);
        clockLabel_->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
        clockLabel_->setAlignment(Qt::AlignCenter);
        clockLabel_->setCursor(Qt::PointingHandCursor);
        clockLabel_->installEventFilter(this);
        mainLayout->addWidget(clockLabel_, 0, Qt::AlignVCenter);

        calendarPopup_ = new QFrame(nullptr, Qt::Popup | Qt::FramelessWindowHint);
        calendarPopup_->setObjectName("CalendarPopup");
        calendarPopup_->setAttribute(Qt::WA_StyledBackground, true);
        auto *calendarLayout = new QVBoxLayout(calendarPopup_);
        calendarLayout->setContentsMargins(8, 8, 8, 8);
        calendarWidget_ = new QCalendarWidget(calendarPopup_);
        calendarWidget_->setGridVisible(true);
        calendarWidget_->setSelectedDate(QDate::currentDate());
        calendarLayout->addWidget(calendarWidget_);
        calendarPopup_->adjustSize();

        timer_ = new QTimer(this);
        connect(timer_, &QTimer::timeout, this, [this]() {
            const QString oldText = clockLabel_->text();
            const int oldWidth = clockLabel_->sizeHint().width();
            updateClockDisplay();
            if (oldText != clockLabel_->text()) {
                if (layout()) layout()->activate();
                if (oldWidth != clockLabel_->sizeHint().width()) relayoutTasks();
            }
        });
        timer_->start(1000);
        updateClockDisplay();
        applyPanelWidgetOrder();

        autoHideTimer_ = new QTimer(this);
        autoHideTimer_->setSingleShot(true);
        autoHideTimer_->setInterval(500);
        connect(autoHideTimer_, &QTimer::timeout, this, [this]() {
            if (!cfg_.panelAutoHide) return;
            panelHidden_ = true;
            applyAutoHideGeometry();
        });

        rebuildStartMenu(cfg);
        updateWorkspaceState(0, cfg.workspaces);
        applyTheme(cfg);
}

XowmPanel::~XowmPanel() {
    delete calendarPopup_;
    delete confirmPopup_;
    delete powerPopup_;
    delete menuPopup_;
}

int XowmPanel::trayIconSize() const {
    const int itemH = qMax(22, panelHeight_ - 8);
    return qBound(16, itemH - 6, 22);
}

void XowmPanel::addTrayWidget(QWidget *widget) {
    if (!widget || !trayContainer_ || !trayLayout_) return;
    widget->setParent(trayContainer_);
    trayLayout_->addWidget(widget, 0, Qt::AlignVCenter);
    widget->show();
    syncTrayVisibility();
}

void XowmPanel::removeTrayWidget(QWidget *widget) {
    if (!widget || !trayLayout_) return;
    trayLayout_->removeWidget(widget);
    widget->hide();
    syncTrayVisibility();
}

void XowmPanel::syncTrayVisibility() {
    if (!trayContainer_ || !trayLayout_) return;

    const auto margins = trayLayout_->contentsMargins();
    int visibleCount = 0;
    int totalW = margins.left() + margins.right();
    for (int i = 0; i < trayLayout_->count(); ++i) {
        QWidget *w = trayLayout_->itemAt(i)->widget();
        if (w && !w->isHidden()) {
            if (visibleCount > 0) totalW += trayLayout_->spacing();
            totalW += qMax(w->width(), w->sizeHint().width());
            ++visibleCount;
        }
    }

    if (visibleCount == 0) {
        trayContainer_->setVisible(false);
        trayContainer_->setFixedWidth(0);
    } else {
        trayContainer_->setVisible(true);
        trayContainer_->setFixedWidth(totalW);
        trayContainer_->updateGeometry();
    }

    for (QFrame *separator : panelSeparators_) {
        if (!separator) continue;
        const bool adjacentToTray =
            separator->property("beforeId").toString() == "tray" ||
            separator->property("afterId").toString() == "tray";
        separator->setVisible(cfg_.panelShowSeparators &&
            (!adjacentToTray || trayContainer_->isVisible()));
    }

    if (layout()) layout()->activate();
    relayoutTasks();
}

void XowmPanel::applyPanelWidgetOrder() {
    if (!mainLayout_) return;
    while (QLayoutItem *item = mainLayout_->takeAt(0)) {
        QWidget *widget = item->widget();
        if (auto *separator = qobject_cast<QFrame *>(widget);
            separator && panelSeparators_.contains(separator)) {
            delete separator;
        }
        delete item;
    }
    panelSeparators_.clear();
    mainLayout_->setSpacing(qBound(0, cfg_.panelItemSpacing, 32));

    const QHash<QString, QWidget *> widgets = {
        {"menu", menuBtn_}, {"workspaces", wsContainer_}, {"tasks", taskArea_},
        {"tray", trayContainer_}, {"controlpanel", systemControls_}, {"clock", clockLabel_}
    };
    const QStringList validIds = {"menu", "workspaces", "tasks", "tray", "controlpanel", "clock"};
    QStringList order;
    for (const QString &id : cfg_.panelWidgetOrder) {
        if (validIds.contains(id) && !order.contains(id)) order.append(id);
    }
    for (const QString &id : validIds) {
        if (!order.contains(id)) order.append(id);
    }
    const int trayControlsPosition = qMin(
        order.indexOf("tray"), order.indexOf("controlpanel"));
    order.removeAll("tray");
    order.removeAll("controlpanel");
    order.insert(trayControlsPosition, "tray");
    order.insert(trayControlsPosition + 1, "controlpanel");

    QString previousId;
    for (const QString &id : order) {
        QWidget *widget = widgets.value(id);
        if (!widget) continue;
        if (cfg_.panelShowSeparators && !previousId.isEmpty()) {
            auto *separator = new QFrame(this);
            separator->setObjectName("PanelSeparator");
            separator->setFrameShape(QFrame::NoFrame);
            separator->setFixedWidth(qBound(1, cfg_.panelSeparatorWidth, 12));
            separator->setFixedHeight(qMax(14, (panelHeight_ - 8) * 2 / 3));
            separator->setProperty("beforeId", previousId);
            separator->setProperty("afterId", id);
            panelSeparators_.append(separator);
            mainLayout_->addWidget(separator, 0, Qt::AlignVCenter);
        }
        mainLayout_->addWidget(widget, id == "tasks" ? 1 : 0, Qt::AlignVCenter);
        previousId = id;
    }
    syncTrayVisibility();
}

void XowmPanel::reorderTrayWidgets(const QStringList &pinnedIds) {
    if (!trayLayout_ || pinnedIds.isEmpty()) return;

    QList<QWidget *> pinned;
    QList<QWidget *> others;
    for (const QString &id : pinnedIds) {
        for (int i = 0; i < trayLayout_->count(); ++i) {
            QWidget *widget = trayLayout_->itemAt(i)->widget();
            if (!widget) continue;
            const QString trayId = widget->property("trayId").toString();
            const QString itemId = widget->property("trayItemId").toString();
            const QString busName = widget->property("trayBusName").toString();
            if (trayId == id || itemId == id || busName == id || trayId.endsWith(id)) {
                if (!pinned.contains(widget)) pinned.append(widget);
            }
        }
    }
    for (int i = 0; i < trayLayout_->count(); ++i) {
        QWidget *widget = trayLayout_->itemAt(i)->widget();
        if (widget && !pinned.contains(widget)) others.append(widget);
    }
    for (QWidget *widget : pinned + others) {
        trayLayout_->removeWidget(widget);
    }
    for (QWidget *widget : pinned + others) {
        trayLayout_->addWidget(widget, 0, Qt::AlignVCenter);
    }
    syncTrayVisibility();
}

bool XowmPanel::ownsWindow(xcb_window_t win) const {
    if (win == static_cast<xcb_window_t>(winId())) return true;
    if (menuPopup_ && win == static_cast<xcb_window_t>(menuPopup_->winId())) return true;
    if (powerPopup_ && win == static_cast<xcb_window_t>(powerPopup_->winId())) return true;
    if (confirmPopup_ && win == static_cast<xcb_window_t>(confirmPopup_->winId())) return true;
    if (calendarPopup_ && win == static_cast<xcb_window_t>(calendarPopup_->winId())) return true;
    if (systemControls_ && systemControls_->ownsWindow(win)) return true;
    return false;
}

void XowmPanel::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    relayoutTasks();
}

bool XowmPanel::eventFilter(QObject *obj, QEvent *event) {
    if (obj == clockLabel_ && event->type() == QEvent::MouseButtonRelease) {
        toggleCalendarPopup();
        return true;
    }

    if (obj == taskArea_ && event->type() == QEvent::Resize) {
        relayoutTasks();
        return false;
    }

    if (event->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(event);
        const int key = ke->key();

        if (key == Qt::Key_Escape) {
            if (confirmPopup_ && confirmPopup_->isVisible()) {
                confirmPopup_->hide();
                pendingConfirmMode_.clear();
            } else if (powerPopup_ && powerPopup_->isVisible()) {
                powerPopup_->hide();
            } else if (obj == searchBox_ && !searchBox_->text().isEmpty()) {
                searchBox_->clear();
            } else if (obj == allProgramsList_) {
                leftStack_->setCurrentIndex(0);
            } else {
                hideMenuPopups();
            }
            return true;
        }

        if (obj == searchBox_ && leftStack_->currentIndex() == 2 && searchList_->count() > 0) {
            if (key == Qt::Key_Down) {
                const int next = qMin(searchList_->count() - 1, searchList_->currentRow() + 1);
                searchList_->setCurrentRow(next);
                return true;
            }
            if (key == Qt::Key_Up) {
                const int prev = qMax(0, searchList_->currentRow() - 1);
                searchList_->setCurrentRow(prev);
                return true;
            }
            if (key == Qt::Key_Return || key == Qt::Key_Enter) {
                QListWidgetItem *item = searchList_->currentItem()
                ? searchList_->currentItem()
                : searchList_->item(0);
                if (item) launchListItem(item);
                return true;
            }
        }

        if ((obj == searchList_ || obj == allProgramsList_) &&
            (key == Qt::Key_Return || key == Qt::Key_Enter)) {
            auto *list = qobject_cast<QListWidget *>(obj);
        if (list && list->currentItem()) {
            launchListItem(list->currentItem());
            return true;
        }
            }
    }
    return QWidget::eventFilter(obj, event);
}

bool XowmPanel::anyPopupVisible() const {
    return (menuPopup_ && menuPopup_->isVisible()) ||
    (powerPopup_ && powerPopup_->isVisible()) ||
    (confirmPopup_ && confirmPopup_->isVisible()) ||
    (calendarPopup_ && calendarPopup_->isVisible()) ||
    (systemControls_ && systemControls_->anyPopupVisible());
}

bool XowmPanel::isPointInsidePopups(const QPoint &globalPos) const {
    if (menuPopup_ && menuPopup_->isVisible() && menuPopup_->frameGeometry().contains(globalPos)) return true;
    if (powerPopup_ && powerPopup_->isVisible() && powerPopup_->frameGeometry().contains(globalPos)) return true;
    if (confirmPopup_ && confirmPopup_->isVisible() && confirmPopup_->frameGeometry().contains(globalPos)) return true;
    if (calendarPopup_ && calendarPopup_->isVisible() && calendarPopup_->frameGeometry().contains(globalPos)) return true;
    if (menuBtn_ && QRect(menuBtn_->mapToGlobal(QPoint(0, 0)), menuBtn_->size()).contains(globalPos)) return true;
    if (systemControls_ && systemControls_->isPointInsidePopups(globalPos)) return true;
    return false;
}

void XowmPanel::hideMenuPopups() {
    bool closedAny = false;
    if (confirmPopup_ && confirmPopup_->isVisible()) {
        confirmPopup_->hide();
        pendingConfirmMode_.clear();
        closedAny = true;
    }
    if (powerPopup_ && powerPopup_->isVisible()) {
        powerPopup_->hide();
        closedAny = true;
    }
    if (menuPopup_ && menuPopup_->isVisible()) {
        menuPopup_->hide();
        closedAny = true;
    }
    if (calendarPopup_ && calendarPopup_->isVisible()) {
        calendarPopup_->hide();
        closedAny = true;
    }
    if (systemControls_ && systemControls_->anyPopupVisible()) {
        systemControls_->hidePopups();
        closedAny = true;
    }
    if (closedAny) emit menuClosed();
}

void XowmPanel::positionPopupNearWidget(QWidget *popup, QWidget *anchor, bool alignRight) {
    if (popup != menuPopup_) popup->adjustSize();

    QScreen *scrObj = QGuiApplication::screenAt(anchor->mapToGlobal(QPoint(0, 0)));
    if (!scrObj) scrObj = QGuiApplication::primaryScreen();
    const QRect scr = scrObj ? scrObj->geometry() : QRect(0, 0, 1366, 768);

    const QPoint topLeft = anchor->mapToGlobal(QPoint(0, 0));
    int x = alignRight ? (topLeft.x() + anchor->width() - popup->width()) : topLeft.x();
    int y = (cfg_.panelPosition == "top")
    ? (this->y() + this->height() + 4)
    : (topLeft.y() - popup->height() - 6);

    x = qBound(scr.left() + 2, x, qMax(scr.left() + 2, scr.right() - popup->width() - 2));
    y = qBound(scr.top() + 2, y, qMax(scr.top() + 2, scr.bottom() - popup->height() - 2));
    popup->move(x, y);
}

void XowmPanel::positionMenuForWidget(QMenu *menu, QWidget *anchor) {
    if (!menu || !anchor) return;
    menu->ensurePolished();
    const QSize sz = menu->sizeHint();

    QScreen *scrObj = QGuiApplication::screenAt(anchor->mapToGlobal(QPoint(0, 0)));
    if (!scrObj) scrObj = QGuiApplication::primaryScreen();
    const QRect scr = scrObj ? scrObj->geometry() : QRect(0, 0, 1366, 768);

    const QPoint tl = anchor->mapToGlobal(QPoint(0, 0));
    const int x = qBound(scr.left() + 2, tl.x(), qMax(scr.left() + 2, scr.right() - sz.width() - 2));
    int y = (cfg_.panelPosition == "top")
    ? (this->y() + this->height() + 2)
    : (this->y() - sz.height() - 2);
    y = qBound(scr.top() + 2, y, qMax(scr.top() + 2, scr.bottom() - sz.height() - 2));
    menu->popup(QPoint(x, y));
}

void XowmPanel::toggleStartMenu() {
    if (menuPopup_->isVisible()) {
        hideMenuPopups();
        return;
    }

    QScreen *scrObj = QGuiApplication::screenAt(menuBtn_->mapToGlobal(QPoint(0, 0)));
    if (!scrObj) scrObj = QGuiApplication::primaryScreen();
    const int availH = scrObj ? (scrObj->geometry().height() - panelHeight_ - 16) : kMenuMaxHeight;
    menuPopup_->setFixedSize(kMenuWidth, qBound(360, availH, kMenuMaxHeight));

    if (searchBox_) searchBox_->clear();
    leftStack_->setCurrentIndex(0);

    positionPopupNearWidget(menuPopup_, menuBtn_, false);
    menuPopup_->show();
    menuPopup_->raise();
    menuPopup_->activateWindow();
    if (searchBox_ && searchBox_->isVisible()) searchBox_->setFocus();
    emit menuOpened(static_cast<xcb_window_t>(menuPopup_->winId()));
}

void XowmPanel::togglePowerPopup() {
    if (powerPopup_->isVisible()) {
        powerPopup_->hide();
        emit menuClosed();
        return;
    }
    if (menuPopup_ && menuPopup_->isVisible()) {
        menuPopup_->hide();
        emit menuClosed();
    }
    powerPopup_->adjustSize();
    QScreen *scrObj = QGuiApplication::screenAt(powerArrowBtn_->mapToGlobal(QPoint(0, 0)));
    if (!scrObj) scrObj = QGuiApplication::primaryScreen();
    const QRect scr = scrObj ? scrObj->geometry() : QRect(0, 0, 1366, 768);

    const QPoint btnTL = powerArrowBtn_->mapToGlobal(QPoint(0, 0));
    int x = btnTL.x() + powerArrowBtn_->width() + 4;
    if (x + powerPopup_->width() > scr.right()) {
        x = btnTL.x() + powerArrowBtn_->width() - powerPopup_->width();
    }
    int y = btnTL.y() + powerArrowBtn_->height() - powerPopup_->height();
    y = qBound(scr.top() + 2, y, qMax(scr.top() + 2, scr.bottom() - powerPopup_->height() - 2));
    powerPopup_->move(x, y);
    powerPopup_->show();
    powerPopup_->raise();
    powerPopup_->activateWindow();
    emit menuOpened(static_cast<xcb_window_t>(powerPopup_->winId()));
}

void XowmPanel::showNonBlockingConfirm(const QString &mode) {
    pendingConfirmMode_ = mode;
    if (mode == "exit") {
        confirmTitle_->setText("Exit XOWM Session?");
        confirmBody_->setText("Running applications will be preserved on the root window when XOWM exits.");
        confirmOkBtn_->setText("Exit");
    } else if (mode == "restart") {
        confirmTitle_->setText("Restart Computer?");
        confirmBody_->setText("Make sure all open work is saved before rebooting.");
        confirmOkBtn_->setText("Restart");
    } else if (mode == "shutdown") {
        confirmTitle_->setText("Shut Down Computer?");
        confirmBody_->setText("Make sure all open work is saved before powering off.");
        confirmOkBtn_->setText("Shutdown");
    } else {
        return;
    }

    confirmPopup_->adjustSize();
    QScreen *scrObj = QGuiApplication::screenAt(menuBtn_->mapToGlobal(QPoint(0, 0)));
    if (!scrObj) scrObj = QGuiApplication::primaryScreen();
    const QRect scr = scrObj ? scrObj->geometry() : QRect(0, 0, 1366, 768);
    confirmPopup_->move(scr.x() + (scr.width() - confirmPopup_->width()) / 2,
                        scr.y() + (scr.height() - confirmPopup_->height()) / 2);
    confirmPopup_->show();
    confirmPopup_->raise();
    confirmPopup_->activateWindow();
    emit menuOpened(static_cast<xcb_window_t>(confirmPopup_->winId()));
}

void XowmPanel::updateUserProfile(const XowmConfig &cfg) {
    if (userNameLabel_) userNameLabel_->setText(cfg.userName.isEmpty() ? "User" : cfg.userName);
    if (userAvatarLabel_) userAvatarLabel_->setPixmap(makeFramedAvatar(cfg.userIcon, kAvatarSize, cfg.accentColor));
}

QIcon XowmPanel::resolveIcon(const QString &iconName) {
    if (iconName.isEmpty()) {
        return QIcon::fromTheme("application-x-executable");
    }
    auto it = iconCache_.constFind(iconName);
    if (it != iconCache_.constEnd()) return it.value();

    QIcon ico;
    QString path = iconName;
    if (path.startsWith("file://")) path = QUrl(path).toLocalFile();
        if (QFileInfo::exists(path)) {
            ico = QIcon(path);
        } else {
            ico = QIcon::fromTheme(iconName);
        }
        if (ico.isNull()) {
            ico = QIcon::fromTheme("application-x-executable");
        }
        iconCache_.insert(iconName, ico);
    return ico;
}

void XowmPanel::launchAction(const QString &action) {
    hideMenuPopups();
    emit menuActionTriggered(action);
}

void XowmPanel::launchListItem(QListWidgetItem *item) {
    if (!item) return;
    const QString action = item->data(Qt::UserRole).toString();
    if (!action.isEmpty()) {
        if (item->data(Qt::UserRole + 1).toBool()) {
            recordRecentApp(item->data(Qt::UserRole + 2).toString());
        }
        launchAction(action);
    }
}

void XowmPanel::recordRecentApp(const QString &name) {
    const QString normalized = name.trimmed();
    if (normalized.isEmpty()) return;

    cfg_.recentApps.removeAll(normalized);
    cfg_.recentApps.prepend(normalized);
    while (cfg_.recentApps.size() > 20) cfg_.recentApps.removeLast();
    if (!cfg_.save()) qWarning() << "xowm: failed to save the recent application list.";
    allProgramsDirty_ = true;
}

void XowmPanel::rebuildStartMenu(const XowmConfig &cfg) {
    cfg_ = cfg;
    pinnedAndPlaces_.clear();
    allProgramsDirty_ = true;

    menuHeaderLabel_->setText(cfg.menuHeader.isEmpty() ? "X.OWM Menu" : cfg.menuHeader);
    searchBox_->setVisible(cfg.showMenuSearch);

    rebuildPinnedList();
    rebuildPlacesList();
    resetAllProgramsView();
    updateUserProfile(cfg);
}

void XowmPanel::rebuildPinnedList() {
    clearLayout(pinnedLayout_);

    if (cfg_.menuEntries.isEmpty()) {
        auto *empty = new QLabel("No pinned apps yet.\nConfigure them in X.OWM Setup \xE2\x86\x92 Menu.",
                                 pinnedLayout_->parentWidget());
        empty->setObjectName("MenuEmptyHint");
        empty->setWordWrap(true);
        pinnedLayout_->addWidget(empty);
    } else {
        for (const auto &me : cfg_.menuEntries) {
            auto *btn = new QPushButton(me.label, pinnedLayout_->parentWidget());
            btn->setObjectName("MenuItemBtn");
            btn->setIcon(resolveIcon(me.icon));
            btn->setIconSize(QSize(24, 24));
            btn->setCursor(Qt::PointingHandCursor);
            const QString action = me.action;
            const QString label = me.label;
            connect(btn, &QPushButton::clicked, this, [this, action, label]() {
                recordRecentApp(label);
                launchAction(action);
            });
            pinnedLayout_->addWidget(btn);

            pinnedAndPlaces_.append({me.label, "Pinned", me.icon, action,
                me.label.toLower() + " pinned"});
        }
    }
    pinnedLayout_->addStretch(1);
}

void XowmPanel::rebuildPlacesList() {
    clearLayout(placesLayout_);
    QWidget *host = placesLayout_->parentWidget();

    auto addPlace = [&](const QString &label, const QString &icon, const QString &action) {
        auto *btn = new QPushButton(label, host);
        btn->setObjectName("MenuPlaceBtn");
        btn->setIcon(resolveIcon(icon));
        btn->setIconSize(QSize(18, 18));
        btn->setCursor(Qt::PointingHandCursor);
        connect(btn, &QPushButton::clicked, this, [this, action]() {
            launchAction(action);
        });
        placesLayout_->addWidget(btn);

        pinnedAndPlaces_.append({label, "Place", icon, action, label.toLower() + " place folder"});
    };

    for (const auto &place : cfg_.menuPlaces) {
        if (place.action == "separator") {
            auto *sep = new QFrame(host);
            sep->setFrameShape(QFrame::HLine);
            sep->setObjectName("MenuRightSep");
            placesLayout_->addWidget(sep);
            continue;
        }
        const QString action = place.action == "terminal"
            ? "exec:" + detectTerminal()
            : place.action;
        addPlace(place.label, place.icon, action);
    }

    placesLayout_->addStretch(1);
}

void XowmPanel::resetAllProgramsView() {
    allProgramsList_->clear();
    allProgramsTitleLabel_->setText("All Programs");
    allProgramsEmptyLabel_->setVisible(false);
    allProgramsSetupBtn_->setVisible(false);
    allProgramsList_->setVisible(true);
    allProgramsDirty_ = true;
}

void XowmPanel::ensureAllProgramsBuilt(bool forceRescan) {
    if (!forceRescan && !allProgramsDirty_) return;

    allProgramsList_->clear();
    allProgramsEmptyLabel_->setVisible(false);
    allProgramsSetupBtn_->setVisible(false);

    if (!cfg_.showDetectedApps) {
        allProgramsTitleLabel_->setText("All Programs");
        allProgramsList_->setVisible(false);
        allProgramsEmptyLabel_->setText(
            "Detected applications are disabled.\nEnable \"Show detected apps\" in X.OWM Setup \xE2\x86\x92 Menu.");
        allProgramsEmptyLabel_->setVisible(true);
        allProgramsSetupBtn_->setVisible(true);
        allProgramsDirty_ = false;
        return;
    }

    appCatalog_.load(forceRescan);
    const auto &apps = appCatalog_.entries();

    if (apps.isEmpty()) {
        allProgramsTitleLabel_->setText("All Programs (0)");
        allProgramsList_->setVisible(false);
        allProgramsEmptyLabel_->setText("No desktop applications found.");
        allProgramsEmptyLabel_->setVisible(true);
        allProgramsDirty_ = false;
        return;
    }

    allProgramsList_->setVisible(true);
    allProgramsTitleLabel_->setText(QString("All Programs (%1)").arg(apps.size()));

    auto addSectionLabel = [this](const QString &text) {
        auto *item = new QListWidgetItem(text, allProgramsList_);
        item->setFlags(Qt::NoItemFlags);
        QFont font = item->font();
        font.setBold(true);
        item->setFont(font);
    };
    auto addApp = [this](const DesktopAppEntry &app) {
        auto *item = new QListWidgetItem(resolveIcon(app.icon), app.name, allProgramsList_);
        const QString cmd = app.isTerminal ? wrapInTerminal(app.execCmd) : app.execCmd;
        item->setData(Qt::UserRole, "exec:" + cmd);
        item->setData(Qt::UserRole + 1, true);
        item->setData(Qt::UserRole + 2, app.name);

        QString tip = app.name;
        if (cfg_.menuShowCategories && !app.category.isEmpty()) {
            tip += QString(" (%1)").arg(app.category);
        }
        if (!app.comment.isEmpty()) tip += "\n" + app.comment;
        item->setToolTip(tip);
    };

    QSet<QString> addedRecent;
    QList<DesktopAppEntry> recentEntries;
    if (cfg_.menuShowRecent && cfg_.menuRecentLimit > 0) {
        for (const QString &recent : cfg_.recentApps) {
            if (recentEntries.size() >= cfg_.menuRecentLimit) break;
            const auto it = std::find_if(apps.cbegin(), apps.cend(), [&recent](const DesktopAppEntry &app) {
                return app.name.compare(recent, Qt::CaseInsensitive) == 0;
            });
            if (it == apps.cend() || addedRecent.contains(it->id)) continue;
            recentEntries.append(*it);
            addedRecent.insert(it->id);
        }
    }

    if (!recentEntries.isEmpty()) {
        std::sort(recentEntries.begin(), recentEntries.end(),
            [](const DesktopAppEntry &a, const DesktopAppEntry &b) {
                const int nameOrder = QString::localeAwareCompare(a.name, b.name);
                return nameOrder == 0 ? a.id < b.id : nameOrder < 0;
            });
        addSectionLabel("Recently Used");
        for (const auto &app : recentEntries) addApp(app);
    }

    for (const auto &app : apps) {
        if (!addedRecent.contains(app.id)) addApp(app);
    }

    allProgramsDirty_ = false;
}

void XowmPanel::updateSearchResults(const QString &query) {
    const QString q = query.trimmed().toLower();
    if (q.isEmpty()) {
        searchList_->clear();
        leftStack_->setCurrentIndex(0);
        return;
    }

    if (cfg_.showDetectedApps && !appCatalog_.isLoaded()) {
        appCatalog_.load(false);
    }

    searchList_->clear();
    QSet<QString> seen;
    int matches = 0;

    auto addResult = [&](const QString &label, const QString &subtitle,
                         const QString &iconName, const QString &action,
                         bool isApplication = false) {
        const QString key = label.toLower() + '|' + action;
        if (seen.contains(key)) return;
        seen.insert(key);

        auto *item = new QListWidgetItem(resolveIcon(iconName), label, searchList_);
        item->setData(Qt::UserRole, action);
        item->setData(Qt::UserRole + 1, isApplication);
        item->setData(Qt::UserRole + 2, label);
        item->setToolTip(subtitle.isEmpty() ? label : QString("%1 — %2").arg(label, subtitle));
        ++matches;
                         };

                         for (const auto &p : pinnedAndPlaces_) {
                             if (matches >= kMaxSearchResults) break;
                             if (p.searchIndex.contains(q)) {
                                 addResult(p.label, p.subtitle, p.iconName, p.action);
                             }
                         }

                         if (cfg_.showDetectedApps) {
                             for (const auto &app : appCatalog_.entries()) {
                                 if (matches >= kMaxSearchResults) break;
                                 if (app.searchIndex.contains(q)) {
                                     const QString cmd = app.isTerminal ? wrapInTerminal(app.execCmd) : app.execCmd;
                                     addResult(app.name, app.category, app.icon, "exec:" + cmd, true);
                                 }
                             }
                         }

                         if (matches == 0) {
                             searchCountLabel_->setText("No matches found");
                         } else if (matches >= kMaxSearchResults) {
                             searchCountLabel_->setText(QString("Showing top %1 results").arg(kMaxSearchResults));
                         } else {
                             searchCountLabel_->setText(QString("%1 %2").arg(matches).arg(matches == 1 ? "result" : "results"));
                         }

                         if (searchList_->count() > 0) {
                             searchList_->setCurrentRow(0);
                         }
                         leftStack_->setCurrentIndex(2);
}

void XowmPanel::updateWorkspaceState(int current, int count) {
    currentWorkspace_ = current;
    const int safeCount = qBound(1, count, 9);
    const int itemH = qMax(22, panelHeight_ - 8);

    if (wsButtons_.size() != safeCount) {
        for (QPushButton *b : wsButtons_) {
            wsLayout_->removeWidget(b);
            b->deleteLater();
        }
        wsButtons_.clear();
        for (int i = 0; i < safeCount; ++i) {
            auto *btn = new QPushButton(QString::number(i + 1), wsContainer_);
            btn->setObjectName("WsBtn");
            btn->setCheckable(true);
            btn->setFixedSize(24, itemH);
            btn->setCursor(Qt::PointingHandCursor);
            connect(btn, &QPushButton::clicked, this, [this, i]() {
                hideMenuPopups();
                emit workspaceSwitchRequested(i);
            });
            wsLayout_->addWidget(btn);
            wsButtons_.append(btn);
        }
    }

    for (int i = 0; i < wsButtons_.size(); ++i) {
        wsButtons_[i]->setFixedHeight(itemH);
        wsButtons_[i]->setChecked(i == current);
    }
    wsContainer_->setVisible(safeCount > 1);
    workspaceCount_ = safeCount;

    if (layout()) layout()->activate();
    relayoutTasks();
}

void XowmPanel::showTaskContextMenu(xcb_window_t win, const QPoint &globalPos) {
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose, true);
    menu->setStyleSheet(currentQss_);
    menu->addAction("Minimize / Restore", this, [this, win]() {
        emit taskActionRequested(win, "minimize");
    });
    menu->addAction("Maximize / Restore", this, [this, win]() {
        emit taskActionRequested(win, "maximize");
    });
    if (workspaceCount_ > 1) {
        auto *wsMenu = menu->addMenu("Move to Workspace");
        for (int i = 0; i < workspaceCount_; ++i) {
            wsMenu->addAction(QString("Workspace %1").arg(i + 1), this, [this, win, i]() {
                emit taskActionRequested(win, QString("move_ws:%1").arg(i));
            });
        }
    }
    menu->addSeparator();
    menu->addAction("Close", this, [this, win]() {
        emit taskActionRequested(win, "close");
    });

    menu->ensurePolished();
    const QSize sz = menu->sizeHint();
    QScreen *scrObj = QGuiApplication::screenAt(globalPos);
    if (!scrObj) scrObj = QGuiApplication::primaryScreen();
    const QRect scr = scrObj ? scrObj->geometry() : QRect(0, 0, 1366, 768);
    const int x = qBound(scr.left() + 2, globalPos.x(), qMax(scr.left() + 2, scr.right() - sz.width() - 2));
    int y = (cfg_.panelPosition == "top") ? globalPos.y() : (this->y() - sz.height() - 2);
    y = qBound(scr.top() + 2, y, qMax(scr.top() + 2, scr.bottom() - sz.height() - 2));
    menu->popup(QPoint(x, y));
}

void XowmPanel::showGroupPopupMenu(const TaskGroup &group, QWidget *anchor) {
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose, true);
    menu->setStyleSheet(currentQss_);

    const QFontMetrics fm(menu->font());
    for (const auto &t : group.windows) {
        QString label = t.title.trimmed().isEmpty() ? QStringLiteral("(Untitled)") : t.title.trimmed();
        if (t.minimized) label = "[" + label + "]";
        label = fm.elidedText(label, Qt::ElideRight, 340);

        const QIcon ico = t.icon.isNull() ? QIcon::fromTheme("application-x-executable") : t.icon;
        QAction *act = menu->addAction(ico, escapeMnemonic(label), this, [this, win = t.window]() {
            hideMenuPopups();
            emit taskClicked(win);
        });
        if (t.active) {
            QFont boldFont = act->font();
            boldFont.setBold(true);
            act->setFont(boldFont);
        }
    }

    positionMenuForWidget(menu, anchor);
}

void XowmPanel::showGroupContextMenu(const TaskGroup &group, const QPoint &globalPos) {
    QList<xcb_window_t> wins;
    wins.reserve(group.windows.size());
    for (const auto &t : group.windows) wins.append(t.window);

    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose, true);
    menu->setStyleSheet(currentQss_);
    menu->addAction("Minimize / Restore All", this, [this, wins]() {
        for (xcb_window_t w : wins) emit taskActionRequested(w, "minimize");
    });
        menu->addAction("Maximize / Restore All", this, [this, wins]() {
            for (xcb_window_t w : wins) emit taskActionRequested(w, "maximize");
        });
            if (workspaceCount_ > 1) {
                auto *wsMenu = menu->addMenu("Move All to Workspace");
                for (int i = 0; i < workspaceCount_; ++i) {
                    wsMenu->addAction(QString("Workspace %1").arg(i + 1), this, [this, wins, i]() {
                        const QString act = QString("move_ws:%1").arg(i);
                        for (xcb_window_t w : wins) emit taskActionRequested(w, act);
                    });
                }
            }
            menu->addSeparator();
            menu->addAction(QString("Close All (%1)").arg(wins.size()), this, [this, wins]() {
                for (xcb_window_t w : wins) emit taskActionRequested(w, "close");
            });

                menu->ensurePolished();
                const QSize sz = menu->sizeHint();
                QScreen *scrObj = QGuiApplication::screenAt(globalPos);
                if (!scrObj) scrObj = QGuiApplication::primaryScreen();
                const QRect scr = scrObj ? scrObj->geometry() : QRect(0, 0, 1366, 768);
    const int x = qBound(scr.left() + 2, globalPos.x(), qMax(scr.left() + 2, scr.right() - sz.width() - 2));
    int y = (cfg_.panelPosition == "top") ? globalPos.y() : (this->y() - sz.height() - 2);
    y = qBound(scr.top() + 2, y, qMax(scr.top() + 2, scr.bottom() - sz.height() - 2));
    menu->popup(QPoint(x, y));
}

void XowmPanel::showOverflowMenu() {
    if (hiddenGroupKeys_.isEmpty()) return;

    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose, true);
    menu->setStyleSheet(currentQss_);

    const QFontMetrics fm(menu->font());
    for (const QString &key : hiddenGroupKeys_) {
        if (!currentGroups_.contains(key)) continue;
        const TaskGroup g = currentGroups_.value(key);
        if (g.windows.isEmpty()) continue;

        if (g.windows.size() == 1) {
            const TaskItem &t = g.windows.first();
            QString label = g.title;
            if (t.minimized) label = "[" + label + "]";
            label = fm.elidedText(label, Qt::ElideRight, 320);

            QAction *act = menu->addAction(g.icon, escapeMnemonic(label), this, [this, win = t.window]() {
                hideMenuPopups();
                emit taskClicked(win);
            });
            if (t.active) {
                QFont boldFont = act->font();
                boldFont.setBold(true);
                act->setFont(boldFont);
            }
        } else {
            const QString subTitle = escapeMnemonic(
                fm.elidedText(g.title, Qt::ElideRight, 280) + QString(" (%1)").arg(g.windows.size()));
            auto *sub = menu->addMenu(g.icon, subTitle);
            sub->setStyleSheet(currentQss_);
            for (const auto &t : g.windows) {
                QString label = t.title.trimmed().isEmpty() ? QStringLiteral("(Untitled)") : t.title.trimmed();
                if (t.minimized) label = "[" + label + "]";
                label = fm.elidedText(label, Qt::ElideRight, 320);
                const QIcon ico = t.icon.isNull() ? QIcon::fromTheme("application-x-executable") : t.icon;
                QAction *act = sub->addAction(ico, escapeMnemonic(label), this, [this, win = t.window]() {
                    hideMenuPopups();
                    emit taskClicked(win);
                });
                if (t.active) {
                    QFont boldFont = act->font();
                    boldFont.setBold(true);
                    act->setFont(boldFont);
                }
            }
        }
    }

    positionMenuForWidget(menu, taskOverflowBtn_);
}

void XowmPanel::rebuildTaskGroups() {
    currentGroups_.clear();
    orderedGroupKeys_.clear();

    const bool grouped = isTaskModeGrouped(cfg_.taskListMode);

    for (const auto &t : lastTasks_) {
        QString key;
        if (grouped) {
            const QString cls = t.wmClass.trimmed().toLower();
            key = cls.isEmpty() ? QString("win:%1").arg(t.window) : ("cls:" + cls);
        } else {
            key = QString("win:%1").arg(t.window);
        }

        if (!currentGroups_.contains(key)) {
            TaskGroup g;
            g.key = key;
            g.displayClass = t.wmClass.trimmed();
            g.minimized = true;
            currentGroups_.insert(key, g);
            orderedGroupKeys_.append(key);
        }

        TaskGroup &g = currentGroups_[key];
        g.windows.append(t);
        if (t.active) g.active = true;
        if (t.urgent) g.urgent = true;
        if (!t.minimized) g.minimized = false;
        if (t.active && !t.icon.isNull()) {
            g.icon = t.icon;
        } else if (g.icon.isNull() && !t.icon.isNull()) {
            g.icon = t.icon;
        }
    }

    for (const QString &key : orderedGroupKeys_) {
        TaskGroup &g = currentGroups_[key];
        if (g.icon.isNull()) {
            g.icon = QIcon::fromTheme("application-x-executable");
        }
        if (g.windows.size() == 1) {
            const QString raw = g.windows.first().title.trimmed();
            g.title = raw.isEmpty() ? QStringLiteral("(Untitled)") : raw;
        } else {
            QString name = g.displayClass;
            if (name.isEmpty()) {
                const QString raw = g.windows.first().title.trimmed();
                name = raw.isEmpty() ? QStringLiteral("Group") : raw;
            } else {
                name[0] = name[0].toUpper();
            }
            g.title = name;
        }
    }
}

void XowmPanel::relayoutTasks() {
    if (!taskArea_ || !taskLayout_ || !taskOverflowBtn_ || relayouting_) return;
    relayouting_ = true;

    // Detach all current items from taskLayout_ (without deleting persistent buttons)
    while (QLayoutItem *it = taskLayout_->takeAt(0)) {
        delete it;
    }

    // Delete buttons for groups that no longer exist
    for (auto it = taskButtons_.begin(); it != taskButtons_.end(); ) {
        if (!currentGroups_.contains(it.key())) {
            it.value()->hide();
            it.value()->deleteLater();
            it = taskButtons_.erase(it);
        } else {
            it.value()->hide();
            ++it;
        }
    }
    taskOverflowBtn_->hide();
    hiddenGroupKeys_.clear();

    const int n = orderedGroupKeys_.size();
    if (n == 0) {
        taskLayout_->addStretch(1);
        relayouting_ = false;
        return;
    }

    const bool iconOnly = isTaskModeIconOnly(cfg_.taskListMode);
    const bool isDark = ThemeEngine::isDarkTheme(cfg_);
    const int itemH = qMax(22, panelHeight_ - 8);
    const int spacing = taskLayout_->spacing();
    const int iconPx = iconOnly ? qBound(16, itemH - 6, 22) : qBound(16, itemH - 8, 20);

    int availW = taskArea_->width();
    if (availW <= 0) {
        const int used = (menuBtn_ ? menuBtn_->sizeHint().width() : 0)
        + (wsContainer_ && wsContainer_->isVisible() ? wsContainer_->sizeHint().width() : 0)
        + (trayContainer_ && trayContainer_->isVisible() ? trayContainer_->width() : 0)
        + (systemControls_ ? systemControls_->sizeHint().width() : 0)
        + (clockLabel_ ? clockLabel_->sizeHint().width() : 0)
        + 16;
        availW = qMax(0, width() - used);
    }

    const int maxBtnW = iconOnly ? qMax(28, itemH + 6) : 190;
    const int minBtnW = iconOnly ? qMax(28, itemH + 4) : 72;

    int visibleCount = n;
    int btnW = maxBtnW;
    bool needOverflow = false;

    const int totalMinNoOv = n * minBtnW + (n - 1) * spacing;
    if (availW >= totalMinNoOv) {
        const int usable = availW - (n - 1) * spacing;
        btnW = qBound(minBtnW, usable / n, maxBtnW);
    } else {
        needOverflow = true;
        const int availWithOv = qMax(0, availW - kOverflowBtnWidth - spacing);
        visibleCount = qBound(0, (availWithOv + spacing) / (minBtnW + spacing), n);
        if (visibleCount > 0) {
            const int usable = availWithOv - (visibleCount - 1) * spacing;
            btnW = qBound(minBtnW, usable / visibleCount, maxBtnW);
        }
    }

    for (int i = 0; i < visibleCount; ++i) {
        const QString &key = orderedGroupKeys_.at(i);
        const TaskGroup &g = currentGroups_.value(key);

        QPushButton *btn = taskButtons_.value(key, nullptr);
        if (!btn) {
            btn = new QPushButton(taskArea_);
            btn->setObjectName("TaskBtn");
            btn->setCheckable(true);
            btn->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(btn, &QPushButton::clicked, this, [this, key, btn]() {
                hideMenuPopups();
                if (!currentGroups_.contains(key)) return;
                const TaskGroup grp = currentGroups_.value(key);
                btn->setChecked(grp.active);
                if (grp.windows.size() == 1) {
                    emit taskClicked(grp.windows.first().window);
                } else {
                    showGroupPopupMenu(grp, btn);
                }
            });
            connect(btn, &QPushButton::customContextMenuRequested, this, [this, key, btn](const QPoint &pt) {
                if (!currentGroups_.contains(key)) return;
                const TaskGroup grp = currentGroups_.value(key);
                if (grp.windows.size() == 1) {
                    showTaskContextMenu(grp.windows.first().window, btn->mapToGlobal(pt));
                } else {
                    showGroupContextMenu(grp, btn->mapToGlobal(pt));
                }
            });
            taskButtons_.insert(key, btn);
        }

        btn->setFixedSize(btnW, itemH);
        btn->setIconSize(QSize(iconPx, iconPx));
        btn->setIcon(g.windows.size() > 1
        ? makeBadgedIcon(g.icon, g.windows.size(), iconPx, cfg_.accentColor, isDark)
        : g.icon);

        if (g.windows.size() == 1) {
            QString tip = g.title;
            if (g.minimized) tip += " (minimized)";
            btn->setToolTip(tip);
        } else {
            btn->setToolTip(QString("%1 (%2 windows)").arg(g.title).arg(g.windows.size()));
        }

        if (iconOnly) {
            btn->setText(QString());
        } else {
            QFont measureFont = btn->font();
            if (g.active) measureFont.setBold(true);
            const QFontMetrics fm(measureFont);

            const QString baseLabel = (g.windows.size() == 1 && g.minimized)
            ? ("[" + g.title + "]")
            : g.title;
            const QString suffix = (g.windows.size() > 1)
            ? QString(" (%1)").arg(g.windows.size())
            : QString();

            const int textAvail = qMax(0, btnW - (16 + iconPx + 6 + 6));
            QString elided;
            if (!suffix.isEmpty() && textAvail > fm.horizontalAdvance(suffix) + 12) {
                elided = fm.elidedText(baseLabel, Qt::ElideRight,
                                       textAvail - fm.horizontalAdvance(suffix)) + suffix;
            } else {
                elided = fm.elidedText(baseLabel + suffix, Qt::ElideRight, textAvail);
            }
            btn->setText(escapeMnemonic(elided));
        }

        btn->setChecked(g.active);
        const bool prevUrgent = btn->property("urgent").toBool();
        const bool prevIconOnly = btn->property("iconOnly").toBool();
        if (prevUrgent != g.urgent || prevIconOnly != iconOnly) {
            btn->setProperty("urgent", g.urgent);
            btn->setProperty("iconOnly", iconOnly);
            btn->style()->unpolish(btn);
            btn->style()->polish(btn);
        }

        taskLayout_->addWidget(btn, 0, Qt::AlignVCenter);
        btn->show();
    }

    if (needOverflow && visibleCount < n) {
        for (int i = visibleCount; i < n; ++i) {
            hiddenGroupKeys_.append(orderedGroupKeys_.at(i));
        }
        taskOverflowBtn_->setFixedSize(kOverflowBtnWidth, itemH);
        taskOverflowBtn_->setToolTip(QString("%1 more item%2")
        .arg(hiddenGroupKeys_.size())
        .arg(hiddenGroupKeys_.size() == 1 ? "" : "s"));
        taskLayout_->addWidget(taskOverflowBtn_, 0, Qt::AlignVCenter);
        taskOverflowBtn_->show();
    }

    taskLayout_->addStretch(1);
    relayouting_ = false;
}

void XowmPanel::updateTaskList(const QList<TaskItem> &tasks) {
    lastTasks_ = tasks;
    rebuildTaskGroups();
    relayoutTasks();
}

void XowmPanel::updateGeometryForScreen(int screenWidth, int screenHeight,
                                        const QRect &primaryOutput) {
    screenWidth_ = screenWidth;
    screenHeight_ = screenHeight;
    primaryOutputGeometry_ = primaryOutput.isValid()
        ? primaryOutput : QRect(0, 0, screenWidth, screenHeight);
    applyAutoHideGeometry();
    if (layout()) layout()->activate();
    relayoutTasks();
}

void XowmPanel::updateAutoHideForPointer(int rootX, int rootY) {
    if (!cfg_.panelAutoHide) {
        if (panelHidden_) {
            panelHidden_ = false;
            applyAutoHideGeometry();
        }
        return;
    }

    const bool withinPanelWidth = rootX >= primaryOutputGeometry_.left() &&
        rootX <= primaryOutputGeometry_.right();
    const bool atPanelEdge = withinPanelWidth && (cfg_.panelPosition == "top"
        ? (rootY <= primaryOutputGeometry_.top() + 3)
        : (rootY >= primaryOutputGeometry_.bottom() - 3));
    if (atPanelEdge) {
        if (autoHideTimer_) autoHideTimer_->stop();
        if (panelHidden_) {
            panelHidden_ = false;
            applyAutoHideGeometry();
        }
    } else if (!panelHidden_ && autoHideTimer_ && !autoHideTimer_->isActive()) {
        autoHideTimer_->start();
    }
}

void XowmPanel::applyAutoHideGeometry() {
    const int panelX = primaryOutputGeometry_.x();
    const int panelWidth = primaryOutputGeometry_.width();
    int y = (cfg_.panelPosition == "top")
        ? primaryOutputGeometry_.y()
        : (primaryOutputGeometry_.y() + primaryOutputGeometry_.height() - panelHeight_);
    if (cfg_.panelAutoHide && panelHidden_) {
        y = (cfg_.panelPosition == "top")
            ? (primaryOutputGeometry_.y() + 1 - panelHeight_)
            : (primaryOutputGeometry_.y() + primaryOutputGeometry_.height() - 1);
    }
    setGeometry(panelX, y, panelWidth, panelHeight_);
}

void XowmPanel::updateClockDisplay() {
    QString timeFormat = cfg_.clockTimeFormat.trimmed();
    if (timeFormat.isEmpty()) timeFormat = "HH:mm";
    if (cfg_.clockShowSeconds && !timeFormat.contains('s')) {
        static const QRegularExpression amPmSuffix(QStringLiteral("\\s+(AP|ap|A|a)$"));
        const auto match = amPmSuffix.match(timeFormat);
        if (match.hasMatch()) {
            timeFormat.insert(match.capturedStart(), ":ss");
        } else {
            timeFormat += ":ss";
        }
    }
    const QDateTime now = QDateTime::currentDateTime();
    const QString time = now.toString(timeFormat).toHtmlEscaped();
    const QString date = cfg_.clockShowDate && !cfg_.clockDateFormat.trimmed().isEmpty()
        ? now.toString(cfg_.clockDateFormat).toHtmlEscaped()
        : QString();
    QString text = time;
    if (!date.isEmpty() && cfg_.clockLayout == "stacked") {
        qreal timeSize = qBound(7, cfg_.clockFontSize, 24);
        qreal dateSize = qBound(6, cfg_.clockDateFontSize, 18);
        const qreal availablePoints = qMax(12, panelHeight_ - 6) * 0.72;
        const qreal requestedPoints = timeSize + dateSize;
        if (requestedPoints > availablePoints) {
            const qreal scale = availablePoints / requestedPoints;
            timeSize *= scale;
            dateSize *= scale;
        }
        text = QString("<div align=\"center\"><span style=\"font-size:%1pt\">%2</span>"
                       "<br/><span style=\"font-size:%3pt\">%4</span></div>")
            .arg(QString::number(timeSize, 'f', 1)).arg(time)
            .arg(QString::number(dateSize, 'f', 1)).arg(date);
    } else if (!date.isEmpty()) {
        text += "  |  " + date;
    }
    if (clockLabel_) clockLabel_->setText(text);
    if (calendarWidget_) calendarWidget_->setSelectedDate(now.date());
}

void XowmPanel::toggleCalendarPopup() {
    if (!calendarPopup_ || !clockLabel_) return;
    if (calendarPopup_->isVisible()) {
        calendarPopup_->hide();
        return;
    }

    const QPoint clockTopLeft = clockLabel_->mapToGlobal(QPoint(0, 0));
    const QRect clockRect(clockTopLeft, clockLabel_->size());
    QScreen *screen = QGuiApplication::screenAt(clockRect.center());
    if (!screen) screen = QGuiApplication::primaryScreen();
    const QRect available = screen ? screen->availableGeometry() : QRect(0, 0, screenWidth_, screenHeight_);
    calendarPopup_->adjustSize();

    int x = clockRect.right() - calendarPopup_->width() + 1;
    int y = cfg_.panelPosition == "top"
        ? clockRect.bottom() + 1
        : clockRect.top() - calendarPopup_->height();
    x = qBound(available.left(), x, available.right() - calendarPopup_->width() + 1);
    y = qBound(available.top(), y, available.bottom() - calendarPopup_->height() + 1);
    calendarPopup_->move(x, y);
    calendarPopup_->show();
    calendarPopup_->raise();
}

void XowmPanel::applyTheme(const XowmConfig &cfg) {
    cfg_ = cfg;
    if (!cfg_.panelAutoHide) {
        panelHidden_ = false;
        if (autoHideTimer_) autoHideTimer_->stop();
    }
    iconCache_.clear();
    panelHeight_ = cfg.panelHeight;
    const int itemH = qMax(22, panelHeight_ - 8);

    if (menuBtn_) menuBtn_->setFixedHeight(itemH);
    if (taskArea_) taskArea_->setFixedHeight(panelHeight_);
    if (taskOverflowBtn_) taskOverflowBtn_->setFixedHeight(itemH);
    if (trayContainer_) trayContainer_->setFixedHeight(itemH);
    if (clockLabel_) clockLabel_->setFixedHeight(itemH);
    if (systemControls_) systemControls_->applyTheme(cfg);
    for (QPushButton *btn : wsButtons_) btn->setFixedHeight(itemH);

    const auto palette = ThemeEngine::resolvePalette(cfg);
    const QString bg      = palette.bg.name();
    const QString pane    = palette.bgAlt.name();
    const QString surface = palette.viewBg.name();
    const QString subtle  = palette.border.name();
    const QString fg      = palette.fg.name();
    const QString muted   = palette.fgInactive.name();
    const QString acc     = palette.accent.name();
    const QString accFg   = palette.accentFg.name();
    if (clockLabel_) {
        QFont clockFont(cfg.fontFamily, qBound(7, cfg.clockFontSize, 24));
        clockLabel_->setFont(clockFont);
        clockLabel_->setTextFormat(Qt::RichText);
        const QString clockColor = cfg.clockUseAccentColor ? acc : fg;
        clockLabel_->setStyleSheet(QString("QLabel#ClockLabel { color: %1; padding: 0 8px; background: transparent; }")
            .arg(clockColor));
    }
    if (calendarWidget_) {
        calendarWidget_->setFirstDayOfWeek(static_cast<Qt::DayOfWeek>(
            qBound(1, cfg.calendarFirstDayOfWeek, 7)));
        calendarWidget_->setVerticalHeaderFormat(cfg.calendarShowWeekNumbers
            ? QCalendarWidget::ISOWeekNumbers
            : QCalendarWidget::NoVerticalHeader);
        calendarPopup_->setStyleSheet(QString(
            "QWidget#CalendarPopup { background: %1; color: %2; border: 1px solid %3; }"
            "QCalendarWidget QWidget { background: %1; color: %2; }"
            "QCalendarWidget QToolButton { background: %4; color: %5; border: 0; padding: 4px; }"
            "QCalendarWidget QToolButton:hover { background: %6; color: %7; }"
            "QCalendarWidget QAbstractItemView { background: %8; color: %2; selection-background-color: %6; selection-color: %7; }")
            .arg(bg, fg, subtle, pane, fg, acc, accFg, surface));
        calendarPopup_->adjustSize();
    }
    const QString edge    = (cfg.panelPosition == "top") ? "border-bottom" : "border-top";

    currentQss_ = QString(
        "QWidget { background: %1; color: %5; }"
        "XowmPanel { %8: 2px solid %7; }"
        "QWidget#TaskArea, QWidget#TrayContainer, QWidget#WsContainer, QWidget#MenuColumns,"
        " QWidget#MenuLeftPane, QWidget#MenuLeftStack, QWidget#MenuPage, QWidget#MenuPlacesHost,"
        " QWidget#PowerSplitWrap { background: transparent; }"
        "QWidget#MenuPopup, QWidget#PowerPopup, QWidget#ConfirmPopup { background: %1; border: 1px solid %7; border-radius: 0px; }"
        "QWidget#MenuRightPane { background: %2; border-left: 1px solid %4; }"
        "QWidget#MenuFooter { background: %2; border-top: 1px solid %4; }"
        "QWidget#MenuScroll, QWidget#MenuScrollContent { background: transparent; }"
        "QMenu { background: %1; color: %5; border: 1px solid %7; padding: 4px; }"
        "QMenu::item { padding: 5px 18px 5px 10px; border-radius: 3px; }"
        "QMenu::item:selected { background: %7; color: %9; }"
        "QMenu::item:disabled { color: %6; }"
        "QMenu::separator { height: 1px; background: %4; margin: 4px 6px; }"
        "QToolButton#SniTrayBtn { background: transparent; border: none; border-radius: 3px; padding: 2px; }"
        "QToolButton#SniTrayBtn:hover { background: %4; }"
        "QLabel#MenuHeader { color: %5; font-size: 13px; font-weight: bold; padding: 2px 4px; background: transparent; }"
        "QLabel#MenuSectionTitle { color: %5; font-size: 12px; font-weight: bold; padding: 0px 4px; background: transparent; }"
        "QLabel#MenuSection { color: %6; font-size: 10px; font-weight: bold; padding: 2px 4px; background: transparent; }"
        "QLabel#MenuEmptyHint { color: %6; font-size: 11px; padding: 10px 6px; background: transparent; }"
        "QLabel#ConfirmBody { color: %6; font-size: 11px; background: transparent; }"
        "QLabel#UserName { color: %5; font-weight: bold; font-size: 12px; padding: 2px 0px; background: transparent; }"
        "QLabel#UserAvatar { background: transparent; }"
        "QLineEdit#MenuSearch { background: %3; color: %5; border: 1px solid %4; border-radius: 3px; padding: 4px 8px; }"
        "QLineEdit#MenuSearch:focus { border: 1px solid %7; }"
        "QFrame#MenuSep, QFrame#MenuRightSep { background: %4; max-height: 1px; border: none; margin: 4px 2px; }"
        "QPushButton#MenuBtn { background: %7; color: %9; border: none; padding: 0px 12px; border-radius: 4px; font-weight: bold; }"
        "QPushButton#ControlPanelBtn { background: %3; color: %5; border: 1px solid %4; padding: 0px 8px; border-radius: 4px; }"
        "QPushButton#ControlPanelBtn:hover { background: %7; border-color: %7; color: %9; }"
        "QPushButton#WsBtn { background: %3; color: %6; border: 1px solid transparent; border-radius: 3px; font-weight: bold; font-size: 11px; padding: 0px; }"
        "QPushButton#WsBtn:hover { border: 1px solid %7; color: %5; }"
        "QPushButton#WsBtn:checked { background: %7; color: %9; }"
        "QPushButton#MenuItemBtn { background: transparent; color: %5; border: none; padding: 7px 8px; text-align: left; border-radius: 4px; }"
        "QPushButton#MenuItemBtn:hover { background: %7; color: %9; }"
        "QPushButton#MenuPlaceBtn { background: transparent; color: %5; border: none; padding: 6px 8px; text-align: left; border-radius: 4px; font-size: 12px; }"
        "QPushButton#MenuPlaceBtn:hover { background: %7; color: %9; }"
        "QPushButton#AllProgramsBtn { background: %3; color: %5; border: 1px solid %4; border-radius: 4px; padding: 6px 10px; text-align: left; font-weight: bold; }"
        "QPushButton#AllProgramsBtn:hover { background: %7; border-color: %7; color: %9; }"
        "QPushButton#AllProgramsBackBtn { background: %3; color: %5; border: 1px solid %4; border-radius: 3px; padding: 3px 8px; font-size: 11px; font-weight: bold; }"
        "QPushButton#AllProgramsBackBtn:hover { background: %7; border-color: %7; color: %9; }"
        "QPushButton#RefreshAppsBtn { background: %3; color: %5; border: 1px solid %4; border-radius: 3px; font-size: 13px; padding: 0px; }"
        "QPushButton#RefreshAppsBtn:hover { background: %7; border-color: %7; color: %9; }"
        "QListWidget#AllProgramsList, QListWidget#SearchResultsList { background: transparent; border: none; outline: none; }"
        "QListWidget#AllProgramsList::item, QListWidget#SearchResultsList::item { padding: 5px 8px; border-radius: 4px; color: %5; }"
        "QListWidget#AllProgramsList::item:hover, QListWidget#AllProgramsList::item:selected,"
        " QListWidget#SearchResultsList::item:hover, QListWidget#SearchResultsList::item:selected { background: %7; color: %9; }"
        "QPushButton#PowerMainBtn { background: %3; color: %5; border: 1px solid %4; border-top-left-radius: 3px; border-bottom-left-radius: 3px; padding: 0px 10px; font-size: 11px; font-weight: bold; }"
        "QPushButton#PowerMainBtn:hover { background: #da4453; border-color: #da4453; color: white; }"
        "QPushButton#PowerArrowBtn { background: %3; color: %5; border: 1px solid %4; border-left: none; border-top-right-radius: 3px; border-bottom-right-radius: 3px; padding: 0px; font-size: 11px; }"
        "QPushButton#PowerArrowBtn:hover { background: %7; border-color: %7; color: %9; }"
        "QPushButton#CancelBtn { background: %3; color: %5; border: 1px solid %4; border-radius: 4px; padding: 5px 12px; }"
        "QPushButton#DangerBtn { background: #da4453; color: white; border: none; border-radius: 4px; padding: 5px 12px; font-weight: bold; }"
        "QPushButton#TaskBtn { background: %3; color: %5; border: 1px solid transparent; padding: 0px 8px; border-radius: 4px; text-align: left; }"
        "QPushButton#TaskBtn[iconOnly=\"true\"] { padding: 0px; text-align: center; }"
        "QPushButton#TaskBtn:checked { border-bottom: 2px solid %7; background: %4; font-weight: bold; }"
        "QPushButton#TaskBtn[urgent=\"true\"] { border: 1px solid #f67400; }"
        "QPushButton#TaskBtn:hover { border: 1px solid %7; }"
        "QPushButton#TaskOverflowBtn { background: %3; color: %5; border: 1px solid %4; padding: 0px; border-radius: 4px; font-weight: bold; font-size: 13px; }"
        "QPushButton#TaskOverflowBtn:hover { border: 1px solid %7; background: %4; }"
        "QLabel#ClockLabel { padding: 0px 8px; font-weight: 500; background: transparent; }"
        "QScrollBar:vertical { background: transparent; width: 6px; margin: 0px; }"
        "QScrollBar::handle:vertical { background: %4; border-radius: 3px; min-height: 20px; }"
        "QScrollBar::handle:vertical:hover { background: %7; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }"
    ).arg(bg, pane, surface, subtle, fg, muted, acc, edge).arg(accFg);

    setStyleSheet(currentQss_);
    for (QFrame *separator : panelSeparators_) {
        if (separator) {
            separator->setStyleSheet(
                QString("QFrame#PanelSeparator { border-left: %1px solid %2; }")
                    .arg(qBound(1, cfg.panelSeparatorWidth, 12)).arg(subtle));
        }
    }
    applyPanelWidgetOrder();
    if (menuPopup_) menuPopup_->setStyleSheet(currentQss_);
    if (powerPopup_) powerPopup_->setStyleSheet(currentQss_);
    if (confirmPopup_) confirmPopup_->setStyleSheet(currentQss_);

    rebuildPinnedList();
    rebuildPlacesList();
    if (!allProgramsDirty_) {
        ensureAllProgramsBuilt(false);
    }
    updateUserProfile(cfg);
    updateClockDisplay();
    syncTrayVisibility();
    rebuildTaskGroups();
    if (layout()) layout()->activate();
    relayoutTasks();
}
