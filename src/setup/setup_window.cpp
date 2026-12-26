#include "setup/setup_window.hpp"
#include "desktop/app_catalog.hpp"
#include "desktop/mime_database.hpp"
#include "config/settings_backup.hpp"
#include "theme/theme_engine.hpp"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QColor>
#include <QColorDialog>
#include <QComboBox>
#include <QDesktopServices>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontComboBox>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QHash>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSet>
#include <QSize>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStyleFactory>
#include <QTableWidget>
#include <QTextStream>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
#include <memory>

namespace {

    QStringList iconSearchRoots() {
        return {
            QDir::homePath() + "/.local/share/icons",
            QDir::homePath() + "/.icons",
            "/usr/local/share/icons",
            "/usr/share/icons"
        };
    }

    QStringList scanIconThemes(const QString &current) {
        QSet<QString> found;
        const QStringList subHints = {
            "apps", "actions", "places", "status", "categories",
            "16x16", "22x22", "24x24", "32x32", "48x48", "scalable"
        };

        for (const QString &rootPath : iconSearchRoots()) {
            QDir root(rootPath);
            if (!root.exists()) continue;
            const auto entries = root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
            for (const QFileInfo &fi : entries) {
                const QString name = fi.fileName();
                if (name.startsWith('.') || name == "default" || name == "hicolor") continue;
                const QString dirPath = fi.absoluteFilePath();
                if (!QFileInfo::exists(dirPath + "/index.theme")) continue;

                bool hasIconDir = false;
                for (const QString &hint : subHints) {
                    if (QDir(dirPath + "/" + hint).exists()) {
                        hasIconDir = true;
                        break;
                    }
                }
                if (hasIconDir) found.insert(name);
            }
        }

        if (!current.trimmed().isEmpty()) found.insert(current.trimmed());
        QStringList list = found.values();
        std::sort(list.begin(), list.end(), [](const QString &a, const QString &b) {
            return a.compare(b, Qt::CaseInsensitive) < 0;
        });
        return list;
    }

    QStringList scanCursorThemes(const QString &current) {
        QSet<QString> found;
        for (const QString &rootPath : iconSearchRoots()) {
            QDir root(rootPath);
            if (!root.exists()) continue;
            const auto entries = root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
            for (const QFileInfo &fi : entries) {
                const QString name = fi.fileName();
                if (name.startsWith('.') || name == "default") continue;
                if (QDir(fi.absoluteFilePath() + "/cursors").exists()) {
                    found.insert(name);
                }
            }
        }
        if (!current.trimmed().isEmpty()) found.insert(current.trimmed());
        QStringList list = found.values();
        std::sort(list.begin(), list.end(), [](const QString &a, const QString &b) {
            return a.compare(b, Qt::CaseInsensitive) < 0;
        });
        return list;
    }

    QIcon resolveEntryIcon(const QString &iconSpec) {
        const QString s = iconSpec.trimmed();
        if (s.isEmpty()) return {};
        if (QFileInfo::exists(s)) return QIcon(s);
        return QIcon::fromTheme(s);
    }

    QString formatMaskHuman(const QString &mask) {
        const QString u = mask.toUpper();
        QStringList parts;
        if (u.contains('C')) parts.append("Ctrl");
        if (u.contains('A')) parts.append("Alt");
        if (u.contains('S')) parts.append("Shift");
        if (u.contains('4') || u.contains('M')) parts.append("Super");
        return parts.isEmpty() ? "(None)" : parts.join('+');
    }

    QList<KeyBind> defaultKeybinds() {
        XowmConfig tmp;
        tmp.setDefaults();
        return tmp.keybinds;
    }

    QString readDisplayScript() {
        QFile f(QDir::homePath() + "/.xowm-display.sh");
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
        return QString::fromUtf8(f.readAll());
    }

} // namespace

SetupWindow::SetupWindow(QWidget *parent) : QWidget(parent) {
    cfg_.load();

    setWindowTitle("X.OWM Setup — Window Manager Settings");
    setMinimumSize(720, 480);
    resize(860, 580);

    auto *outerLay = new QHBoxLayout(this);
    outerLay->setContentsMargins(0, 0, 0, 0);
    outerLay->setSpacing(0);

    // Left KDE-style Sidebar
    auto *sidebar = new QFrame(this);
    sidebar->setObjectName("Sidebar");
    sidebar->setFixedWidth(220);
    auto *sideLay = new QVBoxLayout(sidebar);
    sideLay->setContentsMargins(10, 14, 10, 10);
    sideLay->setSpacing(8);

    auto *brandTitle = new QLabel("X.OWM Setup", sidebar);
    brandTitle->setObjectName("BrandTitle");
    auto *brandSub = new QLabel("Window Manager Settings", sidebar);
    brandSub->setObjectName("BrandSub");
    sideLay->addWidget(brandTitle);
    sideLay->addWidget(brandSub);

    navFilter_ = new QLineEdit(sidebar);
    navFilter_->setObjectName("NavFilter");
    navFilter_->setPlaceholderText("Filter settings...");
    navFilter_->setClearButtonEnabled(true);
    sideLay->addWidget(navFilter_);

    navList_ = new QListWidget(sidebar);
    navList_->setObjectName("NavList");
    navList_->setIconSize(QSize(18, 18));
    navList_->setUniformItemSizes(true);
    navList_->setFrameShape(QFrame::NoFrame);
    navList_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    sideLay->addWidget(navList_, 1);

    outerLay->addWidget(sidebar);

    // Right Main Content Area
    auto *contentShell = new QWidget(this);
    contentShell->setObjectName("ContentShell");
    auto *contentLay = new QVBoxLayout(contentShell);
    contentLay->setContentsMargins(0, 0, 0, 0);
    contentLay->setSpacing(0);

    auto *hdrFrame = new QFrame(contentShell);
    hdrFrame->setObjectName("PageHeader");
    auto *hdrLay = new QVBoxLayout(hdrFrame);
    hdrLay->setContentsMargins(20, 14, 20, 12);
    hdrLay->setSpacing(2);

    pageTitleLbl_ = new QLabel(hdrFrame);
    pageTitleLbl_->setObjectName("PageTitle");
    pageSubtitleLbl_ = new QLabel(hdrFrame);
    pageSubtitleLbl_->setObjectName("PageSubtitle");
    pageSubtitleLbl_->setWordWrap(true);
    hdrLay->addWidget(pageTitleLbl_);
    hdrLay->addWidget(pageSubtitleLbl_);
    contentLay->addWidget(hdrFrame);

    pages_ = new QStackedWidget(contentShell);
    contentLay->addWidget(pages_, 1);

    auto *footer = new QFrame(contentShell);
    footer->setObjectName("FooterBar");
    auto *footLay = new QHBoxLayout(footer);
    footLay->setContentsMargins(16, 10, 16, 10);
    footLay->setSpacing(8);

    statusLbl_ = new QLabel(footer);
    statusLbl_->setObjectName("StatusText");
    footLay->addWidget(statusLbl_, 1);

    auto *reloadBtn = new QPushButton("Reload", footer);
    reloadBtn->setToolTip("Discard unsaved edits and reload ~/.xowmrc");
    connect(reloadBtn, &QPushButton::clicked, this, &SetupWindow::reloadFromDisk);
    footLay->addWidget(reloadBtn);

    auto *defaultsBtn = new QPushButton("Defaults", footer);
    defaultsBtn->setToolTip("Load default X.OWM values into the editor (save to apply)");
    connect(defaultsBtn, &QPushButton::clicked, this, &SetupWindow::resetToDefaults);
    footLay->addWidget(defaultsBtn);

    saveBtn_ = new QPushButton("Apply && Save", footer);
    saveBtn_->setObjectName("PrimaryBtn");
    saveBtn_->setCursor(Qt::PointingHandCursor);
    connect(saveBtn_, &QPushButton::clicked, this, &SetupWindow::saveAll);
    footLay->addWidget(saveBtn_);

    contentLay->addWidget(footer);
    outerLay->addWidget(contentShell, 1);

    addPage({"Appearance", "Color scheme, accent color, widget style, icons, fonts, cursor, and desktop sync.",
        "preferences-desktop-theme", "theme dark light breeze krita qt style accent color icon font cursor kdeglobals gtk"},
        buildAppearancePage());
    addPage({"User Profile", "Display name and avatar shown inside the Start Menu sidebar.",
        "user-identity", "user name profile avatar icon photo picture"},
        buildUserProfilePage());
    addPage({"Start Menu", "Layout options, recent apps, and pinned launcher entries.",
        "start-here-kde", "menu start header search categories recent apps pinned launchers"},
        buildMenuPage());
    addPage({"Desktop & Wallpaper", "Background image file, scaling mode, and live preview.",
        "preferences-desktop-wallpaper", "desktop wallpaper background fill fit stretch center image"},
        buildWallpaperPage());
    addPage({"Panel & Tray", "Panel layout, application tray icons, and quick system controls.",
        "preferences-desktop-plasma", "panel bar height top bottom autohide taskbar task list grouped icons system tray xembed sni pinned network wifi audio volume power clock"},
        buildPanelPage());
    addPage({"Window Management", "Workspaces, focus behavior, edge snapping, and border hints.",
        "preferences-system-windows", "window workspaces focus click sloppy snap edge motif borderless"},
        buildWindowMgmtPage());
    addPage({"Notifications", "In-process D-Bus notification daemon toggles, placement, and timeout.",
        "preferences-desktop-notification", "notifications toast popup dnd do not disturb timeout daemon"},
        buildNotificationsPage());
    addPage({"Shortcuts", "Global keyboard shortcuts bound by X.OWM.",
        "preferences-desktop-keyboard", "shortcuts keys keybinds hotkeys alt ctrl shift super bindings"},
        buildShortcutsPage());
    addPage({"Display & Monitors", "Detect active xrandr outputs and manage startup display script.",
        "video-display", "display monitor screen resolution xrandr output hdmi vga primary off"},
        buildDisplayPage());
    addPage({"Session & Autostart", "Startup commands and configuration file tools.",
        "system-run", "session autostart startup commands .xowmrc config reset folder cache"},
        buildSessionPage());

    connect(navFilter_, &QLineEdit::textChanged, this, &SetupWindow::filterSidebar);
    connect(navList_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0 || row >= pages_->count()) return;
        pages_->setCurrentIndex(row);
        updatePageHeader(row);
    });

    loadValuesIntoUi();
    navList_->setCurrentRow(0);
    updatePageHeader(0);
    applyTheme();
    setStatus(QString("Config: %1").arg(XowmConfig::defaultPath()));
}

QWidget *SetupWindow::wrapScrollPage(QWidget *content) {
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(content);
    return scroll;
}

void SetupWindow::addPage(const PageMeta &meta, QWidget *content) {
    pageMeta_.append(meta);
    auto *item = new QListWidgetItem(QIcon::fromTheme(meta.iconName), meta.title, navList_);
    item->setData(Qt::UserRole, meta.keywords);
    item->setSizeHint(QSize(0, 34));
    pages_->addWidget(wrapScrollPage(content));
}

void SetupWindow::updatePageHeader(int index) {
    if (index < 0 || index >= pageMeta_.size()) return;
    pageTitleLbl_->setText(pageMeta_[index].title);
    pageSubtitleLbl_->setText(pageMeta_[index].subtitle);
}

void SetupWindow::filterSidebar(const QString &query) {
    const QString q = query.trimmed().toLower();
    int firstVisible = -1;
    bool currentHidden = false;
    const int cur = navList_->currentRow();

    for (int i = 0; i < navList_->count(); ++i) {
        QListWidgetItem *it = navList_->item(i);
        const bool match = q.isEmpty() ||
        it->text().toLower().contains(q) ||
        it->data(Qt::UserRole).toString().toLower().contains(q);
        it->setHidden(!match);
        if (match && firstVisible == -1) firstVisible = i;
        if (i == cur && !match) currentHidden = true;
    }

    if (currentHidden && firstVisible != -1) {
        navList_->setCurrentRow(firstVisible);
    }
}

void SetupWindow::markDirty() {
    if (loading_) return;
    dirty_ = true;
    setStatus("Unsaved changes — click Apply & Save to update X.OWM.");
}

void SetupWindow::setStatus(const QString &text) {
    if (statusLbl_) statusLbl_->setText(text);
}

QWidget *SetupWindow::buildAppearancePage() {
    auto *page = new QWidget(this);
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(20, 16, 20, 16);
    lay->setSpacing(14);

    auto *themeBox = new QGroupBox("Theme && Accent", page);
    auto *themeForm = new QFormLayout(themeBox);
    themeForm->setSpacing(10);

    themeCombo_ = new QComboBox(themeBox);
    connect(themeCombo_, &QComboBox::currentIndexChanged, this, [this]() {
        XowmConfig previewCfg = cfg_;
        const QString selected = themeCombo_->currentData().toString().trimmed();
        previewCfg.theme = selected.isEmpty() ? themeCombo_->currentText().trimmed() : selected;
        const QString iconTheme = iconThemeCombo_ ? iconThemeCombo_->currentText().trimmed().toLower() : QString();
        if (iconTheme == "breeze" || iconTheme == "breeze-dark") {
            iconThemeCombo_->setCurrentText(ThemeEngine::isDarkTheme(previewCfg) ? "breeze-dark" : "breeze");
        }
        updateWallpaperPreview();
        markDirty();
    });
    themeForm->addRow("Color Scheme:", themeCombo_);

    qtStyleCombo_ = new QComboBox(themeBox);
    qtStyleCombo_->setEditable(true);
    qtStyleCombo_->addItems(QStyleFactory::keys());
    connect(qtStyleCombo_, &QComboBox::currentTextChanged, this, &SetupWindow::markDirty);
    themeForm->addRow("Qt Widget Style:", qtStyleCombo_);

    auto *accLay = new QHBoxLayout();
    accLay->setSpacing(6);
    accentSwatch_ = new QPushButton(themeBox);
    accentSwatch_->setFixedSize(28, 28);
    accentSwatch_->setCursor(Qt::PointingHandCursor);
    accentSwatch_->setToolTip("Click to pick accent color");

    accentEdit_ = new QLineEdit(themeBox);
    accentEdit_->setPlaceholderText("#3daee9");
    accentEdit_->setMaximumWidth(120);

    auto *pickBtn = new QPushButton("Pick Color...", themeBox);
    auto openColorPicker = [this]() {
        const QColor seed(accentEdit_->text().trimmed());
        const QColor c = QColorDialog::getColor(seed.isValid() ? seed : cfg_.accentColor,
                                                this, "Pick Accent Color");
        if (c.isValid()) accentEdit_->setText(c.name());
    };
        connect(accentSwatch_, &QPushButton::clicked, this, openColorPicker);
        connect(pickBtn, &QPushButton::clicked, this, openColorPicker);
        connect(accentEdit_, &QLineEdit::textChanged, this, [this]() {
            updateAccentSwatch();
            updateAvatarPreview();
            markDirty();
        });

        accLay->addWidget(accentSwatch_);
        accLay->addWidget(accentEdit_);
        accLay->addWidget(pickBtn);
        accLay->addStretch(1);
        themeForm->addRow("Accent Color:", accLay);

        auto *presetLay = new QHBoxLayout();
        presetLay->setSpacing(6);
        const QList<QPair<QString, QString>> presets = {
            {"Azusa Purple", "#935cd8"},
            {"Breeze Blue",  "#3daee9"},
            {"Soft Violet",  "#b875dc"},
            {"Emerald",      "#27ae60"},
            {"Amber",        "#f39c12"},
            {"Rose",         "#e74c6f"}
        };
        for (const auto &p : presets) {
            auto *sw = new QPushButton(themeBox);
            sw->setFixedSize(22, 22);
            sw->setCursor(Qt::PointingHandCursor);
            sw->setToolTip(QString("%1 (%2)").arg(p.first, p.second));
            sw->setStyleSheet(QString("QPushButton { background: %1; border: 1px solid #555; border-radius: 11px; padding: 0; }").arg(p.second));
            connect(sw, &QPushButton::clicked, this, [this, hex = p.second]() {
                accentEdit_->setText(hex);
            });
            presetLay->addWidget(sw);
        }
        presetLay->addStretch(1);
        themeForm->addRow("Quick Presets:", presetLay);
        lay->addWidget(themeBox);

        auto *styleBox = new QGroupBox("Icons, Fonts && Cursors", page);
        auto *styleForm = new QFormLayout(styleBox);
        styleForm->setSpacing(10);

        iconThemeCombo_ = new QComboBox(styleBox);
        iconThemeCombo_->setEditable(true);
        connect(iconThemeCombo_, &QComboBox::currentTextChanged, this, &SetupWindow::markDirty);
        styleForm->addRow("Icon Theme:", iconThemeCombo_);

        auto *fontLay = new QHBoxLayout();
        fontCombo_ = new QFontComboBox(styleBox);
        fontSizeSpin_ = new QSpinBox(styleBox);
        fontSizeSpin_->setRange(7, 24);
        fontSizeSpin_->setSuffix(" pt");
        connect(fontCombo_, &QFontComboBox::currentFontChanged, this, &SetupWindow::markDirty);
        connect(fontSizeSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, &SetupWindow::markDirty);
        fontLay->addWidget(fontCombo_, 1);
        fontLay->addWidget(fontSizeSpin_);
        styleForm->addRow("Interface Font:", fontLay);

        auto *curLay = new QHBoxLayout();
        cursorThemeCombo_ = new QComboBox(styleBox);
        cursorThemeCombo_->setEditable(true);
        cursorSizeSpin_ = new QSpinBox(styleBox);
        cursorSizeSpin_->setRange(16, 64);
        cursorSizeSpin_->setSuffix(" px");
        connect(cursorThemeCombo_, &QComboBox::currentTextChanged, this, &SetupWindow::markDirty);
        connect(cursorSizeSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, &SetupWindow::markDirty);
        curLay->addWidget(cursorThemeCombo_, 1);
        curLay->addWidget(cursorSizeSpin_);
        styleForm->addRow("Cursor Theme:", curLay);
        lay->addWidget(styleBox);

        auto *kdeBox = new QGroupBox("Desktop Sync (KDE / Qt6 / X11 / GTK3)", page);
        auto *kdeLay = new QVBoxLayout(kdeBox);
        kdeLay->setSpacing(6);

        syncKdeChk_ = new QCheckBox("Sync palette, accent, icons, fonts, cursor && GTK3 (kdeglobals, kcminputrc, Xresources, gtk-3.0)", kdeBox);
        connect(syncKdeChk_, &QCheckBox::toggled, this, &SetupWindow::markDirty);
        kdeLay->addWidget(syncKdeChk_);

        QString noteText = "One-time backups (*.pre-xowm.bak) are saved in ~/.cache/xowm/ before first sync. "
        "Note: monospace fixed font in kdeglobals is preserved.";
        if (qEnvironmentVariableIsSet("KDE_FULL_SESSION")) {
            noteText += " Running inside a live KDE session—uncheck this if you do not want to alter host Plasma settings.";
        }
        auto *kdeNote = new QLabel(noteText, kdeBox);
        kdeNote->setObjectName("SubNote");
        kdeNote->setWordWrap(true);
        kdeLay->addWidget(kdeNote);
        lay->addWidget(kdeBox);

        lay->addStretch(1);
        return page;
}

QWidget *SetupWindow::buildUserProfilePage() {
    auto *page = new QWidget(this);
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(20, 16, 20, 16);
    lay->setSpacing(14);

    auto *card = new QGroupBox("Start Menu Identity", page);
    auto *cardLay = new QHBoxLayout(card);
    cardLay->setSpacing(18);

    avatarPreview_ = new QLabel(card);
    avatarPreview_->setFixedSize(80, 80);
    avatarPreview_->setAlignment(Qt::AlignCenter);
    cardLay->addWidget(avatarPreview_);

    auto *form = new QFormLayout();
    form->setSpacing(10);

    userNameEdit_ = new QLineEdit(card);
    connect(userNameEdit_, &QLineEdit::textChanged, this, [this]() {
        updateAvatarPreview();
        markDirty();
    });
    form->addRow("Display Name:", userNameEdit_);

    auto *icoLay = new QHBoxLayout();
    userIconEdit_ = new QLineEdit(card);
    userIconEdit_->setPlaceholderText("Path to avatar image (optional)");
    connect(userIconEdit_, &QLineEdit::textChanged, this, [this]() {
        updateAvatarPreview();
        markDirty();
    });
    auto *browseBtn = new QPushButton("Browse...", card);
    auto *clearBtn = new QPushButton("Clear", card);
    connect(browseBtn, &QPushButton::clicked, this, [this]() {
        const QString f = QFileDialog::getOpenFileName(
            this, "Select Avatar Image", QDir::homePath(),
                                                       "Images (*.png *.jpg *.jpeg *.webp *.bmp)");
        if (!f.isEmpty()) userIconEdit_->setText(f);
    });
        connect(clearBtn, &QPushButton::clicked, this, [this]() {
            userIconEdit_->clear();
        });
        icoLay->addWidget(userIconEdit_, 1);
        icoLay->addWidget(browseBtn);
        icoLay->addWidget(clearBtn);
        form->addRow("Avatar Image:", icoLay);

        cardLay->addLayout(form, 1);
        lay->addWidget(card);
        lay->addStretch(1);
        return page;
}

QWidget *SetupWindow::buildMenuPage() {
    auto *page = new QWidget(this);
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(20, 16, 20, 16);
    lay->setSpacing(14);

    auto *optsBox = new QGroupBox("Menu Behavior", page);
    auto *optsLay = new QVBoxLayout(optsBox);
    optsLay->setSpacing(8);

    auto *hdrLay = new QHBoxLayout();
    hdrLay->addWidget(new QLabel("Menu Header:", optsBox));
    menuHeaderEdit_ = new QLineEdit(optsBox);
    connect(menuHeaderEdit_, &QLineEdit::textChanged, this, &SetupWindow::markDirty);
    hdrLay->addWidget(menuHeaderEdit_, 1);
    optsLay->addLayout(hdrLay);

    showSearchChk_ = new QCheckBox("Show search bar in menu", optsBox);
    showAppsChk_ = new QCheckBox("Show detected applications (.desktop)", optsBox);
    showCategoriesChk_ = new QCheckBox("Show app categories in tooltips", optsBox);
    showRecentChk_ = new QCheckBox("Show recently launched applications", optsBox);
    connect(showSearchChk_, &QCheckBox::toggled, this, &SetupWindow::markDirty);
    connect(showAppsChk_, &QCheckBox::toggled, this, &SetupWindow::markDirty);
    connect(showCategoriesChk_, &QCheckBox::toggled, this, &SetupWindow::markDirty);
    connect(showRecentChk_, &QCheckBox::toggled, this, &SetupWindow::markDirty);
    optsLay->addWidget(showSearchChk_);
    optsLay->addWidget(showAppsChk_);
    optsLay->addWidget(showCategoriesChk_);
    optsLay->addWidget(showRecentChk_);

    auto *recLay = new QHBoxLayout();
    recLay->addWidget(new QLabel("Recent apps limit:", optsBox));
    recentLimitSpin_ = new QSpinBox(optsBox);
    recentLimitSpin_->setRange(0, 20);
    connect(recentLimitSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, &SetupWindow::markDirty);
    recLay->addWidget(recentLimitSpin_);

    recentCountLbl_ = new QLabel(optsBox);
    recentCountLbl_->setObjectName("SubNote");
    recLay->addWidget(recentCountLbl_, 1);

    auto *clearRecBtn = new QPushButton("Clear Recent", optsBox);
    connect(clearRecBtn, &QPushButton::clicked, this, [this]() {
        cfg_.recentApps.clear();
        updateRecentCountLabel();
        markDirty();
    });
    recLay->addWidget(clearRecBtn);
    optsLay->addLayout(recLay);
    lay->addWidget(optsBox);

    auto *pinBox = new QGroupBox("Pinned Apps", page);
    auto *pinLay = new QVBoxLayout(pinBox);
    pinLay->setSpacing(8);

    auto *addInstalledBtn = new QPushButton("Add Installed Application...", pinBox);
    pinLay->addWidget(addInstalledBtn);

    pinnedList_ = new QListWidget(pinBox);
    pinnedList_->setMinimumHeight(150);
    pinnedList_->setIconSize(QSize(18, 18));
    pinLay->addWidget(pinnedList_);

    auto *editLay = new QHBoxLayout();
    entryLabelEdit_ = new QLineEdit(pinBox);
    entryLabelEdit_->setPlaceholderText("Label (e.g. Konsole)");
    entryIconEdit_ = new QLineEdit(pinBox);
    entryIconEdit_->setPlaceholderText("Icon name or path");
    entryActionEdit_ = new QLineEdit(pinBox);
    entryActionEdit_->setPlaceholderText("exec:konsole / setup");
    editLay->addWidget(entryLabelEdit_, 2);
    editLay->addWidget(entryIconEdit_, 2);
    editLay->addWidget(entryActionEdit_, 3);
    pinLay->addLayout(editLay);

    auto *btnLay = new QHBoxLayout();
    auto *addBtn = new QPushButton("Add", pinBox);
    auto *updBtn = new QPushButton("Update", pinBox);
    auto *delBtn = new QPushButton("Remove", pinBox);
    auto *upBtn = new QPushButton("Up", pinBox);
    auto *downBtn = new QPushButton("Down", pinBox);

    connect(addInstalledBtn, &QPushButton::clicked, this, [this, addBtn]() {
        AppCatalog catalog;
        catalog.load();

        QDialog dialog(this);
        dialog.setWindowTitle("Add Installed Application");
        dialog.resize(460, 520);
        auto *dialogLayout = new QVBoxLayout(&dialog);
        auto *filter = new QLineEdit(&dialog);
        filter->setPlaceholderText("Filter installed applications...");
        auto *apps = new QListWidget(&dialog);
        apps->setIconSize(QSize(24, 24));
        dialogLayout->addWidget(filter);
        dialogLayout->addWidget(apps, 1);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        buttons->button(QDialogButtonBox::Ok)->setText("Add");
        dialogLayout->addWidget(buttons);

        for (const auto &app : catalog.entries()) {
            auto *item = new QListWidgetItem(resolveEntryIcon(app.icon), app.name, apps);
            item->setToolTip(app.comment);
            item->setData(Qt::UserRole, app.name);
            item->setData(Qt::UserRole + 1, app.icon);
            item->setData(Qt::UserRole + 2, app.execCmd);
        }
        connect(filter, &QLineEdit::textChanged, apps, [apps](const QString &text) {
            const QString needle = text.trimmed();
            for (int i = 0; i < apps->count(); ++i) {
                apps->item(i)->setHidden(!apps->item(i)->text().contains(needle, Qt::CaseInsensitive));
            }
        });
        connect(apps, &QListWidget::itemDoubleClicked, &dialog, [&dialog]() {
            dialog.accept();
        });
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

        if (dialog.exec() != QDialog::Accepted || !apps->currentItem()) return;
        QListWidgetItem *selected = apps->currentItem();
        const QString label = selected->data(Qt::UserRole).toString();
        const QString icon = selected->data(Qt::UserRole + 1).toString();
        const QString command = selected->data(Qt::UserRole + 2).toString();
        if (label.isEmpty() || command.isEmpty()) return;

        for (int i = 0; i < pinnedList_->count(); ++i) {
            if (pinnedList_->item(i)->data(Qt::UserRole + 2).toString() == "exec:" + command) {
                pinnedList_->setCurrentRow(i);
                return;
            }
        }
        entryLabelEdit_->setText(label);
        entryIconEdit_->setText(icon);
        entryActionEdit_->setText("exec:" + command);
        addBtn->click();
    });

    connect(pinnedList_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0) return;
        QListWidgetItem *it = pinnedList_->item(row);
        if (!it) return;
        entryLabelEdit_->setText(it->data(Qt::UserRole).toString());
        entryIconEdit_->setText(it->data(Qt::UserRole + 1).toString());
        entryActionEdit_->setText(it->data(Qt::UserRole + 2).toString());
    });

    connect(addBtn, &QPushButton::clicked, this, [this]() {
        const QString lbl = entryLabelEdit_->text().trimmed();
        const QString ico = entryIconEdit_->text().trimmed();
        const QString act = entryActionEdit_->text().trimmed();
        if (lbl.isEmpty() || act.isEmpty()) return;
        auto *item = new QListWidgetItem(resolveEntryIcon(ico),
                                         QString("%1  (%2)").arg(lbl, act), pinnedList_);
        item->setData(Qt::UserRole, lbl);
        item->setData(Qt::UserRole + 1, ico);
        item->setData(Qt::UserRole + 2, act);
        pinnedList_->setCurrentItem(item);
        entryLabelEdit_->clear();
        entryIconEdit_->clear();
        entryActionEdit_->clear();
        markDirty();
    });
    connect(updBtn, &QPushButton::clicked, this, [this]() {
        QListWidgetItem *item = pinnedList_->currentItem();
        const QString lbl = entryLabelEdit_->text().trimmed();
        const QString ico = entryIconEdit_->text().trimmed();
        const QString act = entryActionEdit_->text().trimmed();
        if (!item || lbl.isEmpty() || act.isEmpty()) return;
        item->setIcon(resolveEntryIcon(ico));
        item->setText(QString("%1  (%2)").arg(lbl, act));
        item->setData(Qt::UserRole, lbl);
        item->setData(Qt::UserRole + 1, ico);
        item->setData(Qt::UserRole + 2, act);
        markDirty();
    });
    connect(delBtn, &QPushButton::clicked, this, [this]() {
        const int r = pinnedList_->currentRow();
        if (r < 0) return;
        delete pinnedList_->takeItem(r);
        markDirty();
    });
    connect(upBtn, &QPushButton::clicked, this, [this]() {
        const int r = pinnedList_->currentRow();
        if (r > 0) {
            QListWidgetItem *it = pinnedList_->takeItem(r);
            pinnedList_->insertItem(r - 1, it);
            pinnedList_->setCurrentRow(r - 1);
            markDirty();
        }
    });
    connect(downBtn, &QPushButton::clicked, this, [this]() {
        const int r = pinnedList_->currentRow();
        if (r >= 0 && r < pinnedList_->count() - 1) {
            QListWidgetItem *it = pinnedList_->takeItem(r);
            pinnedList_->insertItem(r + 1, it);
            pinnedList_->setCurrentRow(r + 1);
            markDirty();
        }
    });

    btnLay->addWidget(addBtn);
    btnLay->addWidget(updBtn);
    btnLay->addWidget(delBtn);
    btnLay->addWidget(upBtn);
    btnLay->addWidget(downBtn);
    btnLay->addStretch(1);
    pinLay->addLayout(btnLay);
    lay->addWidget(pinBox);

    auto *placesBox = new QGroupBox("Start Menu Quick Links", page);
    auto *placesLay = new QVBoxLayout(placesBox);
    menuPlacesList_ = new QListWidget(placesBox);
    menuPlacesList_->setMinimumHeight(130);
    menuPlacesList_->setIconSize(QSize(18, 18));
    placesLay->addWidget(menuPlacesList_);

    auto *placeForm = new QHBoxLayout();
    placeLabelEdit_ = new QLineEdit(placesBox);
    placeLabelEdit_->setPlaceholderText("Label");
    placeIconEdit_ = new QLineEdit(placesBox);
    placeIconEdit_->setPlaceholderText("Icon name or path");
    placeActionEdit_ = new QLineEdit(placesBox);
    placeActionEdit_->setPlaceholderText("exec:xdg-open ~/Folder, terminal, or setup");
    placeForm->addWidget(placeLabelEdit_, 2);
    placeForm->addWidget(placeIconEdit_, 2);
    placeForm->addWidget(placeActionEdit_, 3);
    placesLay->addLayout(placeForm);

    auto *placeButtons = new QHBoxLayout();
    auto *addPlaceBtn = new QPushButton("Add Link", placesBox);
    auto *updatePlaceBtn = new QPushButton("Update", placesBox);
    auto *removePlaceBtn = new QPushButton("Remove", placesBox);
    auto *addSeparatorBtn = new QPushButton("Add Separator", placesBox);
    auto *upPlaceBtn = new QPushButton("Up", placesBox);
    auto *downPlaceBtn = new QPushButton("Down", placesBox);
    for (QPushButton *button : {addPlaceBtn, updatePlaceBtn, removePlaceBtn,
                                 addSeparatorBtn, upPlaceBtn, downPlaceBtn}) {
        placeButtons->addWidget(button);
    }
    placeButtons->addStretch(1);
    placesLay->addLayout(placeButtons);

    connect(menuPlacesList_, &QListWidget::currentRowChanged, this, [this](int row) {
        QListWidgetItem *item = menuPlacesList_->item(row);
        const bool separator = item && item->data(Qt::UserRole + 2).toString() == "separator";
        placeLabelEdit_->setText(item ? item->data(Qt::UserRole).toString() : QString());
        placeIconEdit_->setText(item ? item->data(Qt::UserRole + 1).toString() : QString());
        placeActionEdit_->setText(separator ? QString() :
            (item ? item->data(Qt::UserRole + 2).toString() : QString()));
    });
    connect(addPlaceBtn, &QPushButton::clicked, this, [this]() {
        const QString label = placeLabelEdit_->text().trimmed();
        const QString icon = placeIconEdit_->text().trimmed();
        const QString action = placeActionEdit_->text().trimmed();
        if (label.isEmpty() || action.isEmpty()) return;
        auto *item = new QListWidgetItem(resolveEntryIcon(icon), QString("%1  (%2)").arg(label, action),
                                         menuPlacesList_);
        item->setData(Qt::UserRole, label);
        item->setData(Qt::UserRole + 1, icon);
        item->setData(Qt::UserRole + 2, action);
        menuPlacesList_->setCurrentItem(item);
        markDirty();
    });
    connect(updatePlaceBtn, &QPushButton::clicked, this, [this]() {
        QListWidgetItem *item = menuPlacesList_->currentItem();
        const QString label = placeLabelEdit_->text().trimmed();
        const QString icon = placeIconEdit_->text().trimmed();
        const QString action = placeActionEdit_->text().trimmed();
        if (!item || label.isEmpty() || action.isEmpty()) return;
        item->setIcon(resolveEntryIcon(icon));
        item->setText(QString("%1  (%2)").arg(label, action));
        item->setData(Qt::UserRole, label);
        item->setData(Qt::UserRole + 1, icon);
        item->setData(Qt::UserRole + 2, action);
        markDirty();
    });
    connect(removePlaceBtn, &QPushButton::clicked, this, [this]() {
        const int row = menuPlacesList_->currentRow();
        if (row < 0) return;
        delete menuPlacesList_->takeItem(row);
        markDirty();
    });
    connect(addSeparatorBtn, &QPushButton::clicked, this, [this]() {
        auto *item = new QListWidgetItem("---- Separator ----", menuPlacesList_);
        item->setData(Qt::UserRole + 2, "separator");
        menuPlacesList_->setCurrentItem(item);
        markDirty();
    });
    connect(upPlaceBtn, &QPushButton::clicked, this, [this]() {
        const int row = menuPlacesList_->currentRow();
        if (row <= 0) return;
        QListWidgetItem *item = menuPlacesList_->takeItem(row);
        menuPlacesList_->insertItem(row - 1, item);
        menuPlacesList_->setCurrentRow(row - 1);
        markDirty();
    });
    connect(downPlaceBtn, &QPushButton::clicked, this, [this]() {
        const int row = menuPlacesList_->currentRow();
        if (row < 0 || row >= menuPlacesList_->count() - 1) return;
        QListWidgetItem *item = menuPlacesList_->takeItem(row);
        menuPlacesList_->insertItem(row + 1, item);
        menuPlacesList_->setCurrentRow(row + 1);
        markDirty();
    });
    lay->addWidget(placesBox);

    lay->addStretch(1);
    return page;
}

QWidget *SetupWindow::buildWallpaperPage() {
    auto *page = new QWidget(this);
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(20, 16, 20, 16);
    lay->setSpacing(14);

    auto *box = new QGroupBox("Background Image", page);
    auto *boxLay = new QVBoxLayout(box);
    boxLay->setSpacing(12);

    wallpaperPreview_ = new QLabel(box);
    wallpaperPreview_->setFixedHeight(200);
    wallpaperPreview_->setAlignment(Qt::AlignCenter);
    wallpaperPreview_->setObjectName("PreviewFrame");
    boxLay->addWidget(wallpaperPreview_);

    auto *form = new QFormLayout();
    form->setSpacing(10);

    auto *wpLay = new QHBoxLayout();
    wallpaperEdit_ = new QLineEdit(box);
    wallpaperEdit_->setPlaceholderText("Leave empty for solid theme background");
    connect(wallpaperEdit_, &QLineEdit::textChanged, this, [this]() {
        updateWallpaperPreview();
        markDirty();
    });
    auto *browseBtn = new QPushButton("Browse...", box);
    auto *clearBtn = new QPushButton("Clear", box);
    connect(browseBtn, &QPushButton::clicked, this, [this]() {
        const QString f = QFileDialog::getOpenFileName(
            this, "Select Wallpaper", QDir::homePath(),
                                                       "Images (*.png *.jpg *.jpeg *.webp *.bmp)");
        if (!f.isEmpty()) wallpaperEdit_->setText(f);
    });
        connect(clearBtn, &QPushButton::clicked, this, [this]() {
            wallpaperEdit_->clear();
        });
        wpLay->addWidget(wallpaperEdit_, 1);
        wpLay->addWidget(browseBtn);
        wpLay->addWidget(clearBtn);
        form->addRow("Wallpaper File:", wpLay);

        wallpaperModeCombo_ = new QComboBox(box);
        wallpaperModeCombo_->addItems({"fill", "fit", "stretch", "center"});
        connect(wallpaperModeCombo_, &QComboBox::currentTextChanged, this, [this]() {
            updateWallpaperPreview();
            markDirty();
        });
        form->addRow("Scaling Mode:", wallpaperModeCombo_);

        auto *outputBox = new QGroupBox("Per-Monitor Wallpaper", box);
        auto *outputForm = new QFormLayout(outputBox);
        wallpaperOutputCombo_ = new QComboBox(outputBox);
        wallpaperOutputCombo_->addItem("All displays (global fallback)", QString());

        QProcess xrandr;
        xrandr.start("xrandr", {"--query"});
        if (xrandr.waitForStarted(1000) && xrandr.waitForFinished(2000) &&
            xrandr.exitStatus() == QProcess::NormalExit && xrandr.exitCode() == 0) {
            const QString outputText = QString::fromLocal8Bit(xrandr.readAllStandardOutput());
            static const QRegularExpression connectedOutput(
                QStringLiteral("^([^\\s]+)\\s+connected\\b"), QRegularExpression::MultilineOption);
            QSet<QString> outputs;
            auto it = connectedOutput.globalMatch(outputText);
            while (it.hasNext()) outputs.insert(it.next().captured(1));
            QStringList outputNames = outputs.values();
            std::sort(outputNames.begin(), outputNames.end());
            for (const QString &name : outputNames) {
                wallpaperOutputCombo_->addItem(name, name);
            }
        }
        for (auto it = cfg_.wallpaperPathsByOutput.cbegin();
             it != cfg_.wallpaperPathsByOutput.cend(); ++it) {
            if (wallpaperOutputCombo_->findData(it.key()) < 0) {
                wallpaperOutputCombo_->addItem(it.key() + " (disconnected)", it.key());
            }
        }

        wallpaperOutputEdit_ = new QLineEdit(outputBox);
        wallpaperOutputEdit_->setPlaceholderText("Leave empty to use the global wallpaper");
        auto *outputBrowse = new QPushButton("Browse...", outputBox);
        auto *outputClear = new QPushButton("Clear Override", outputBox);
        auto *outputPath = new QHBoxLayout();
        outputPath->addWidget(wallpaperOutputEdit_, 1);
        outputPath->addWidget(outputBrowse);
        outputPath->addWidget(outputClear);
        outputForm->addRow("Display:", wallpaperOutputCombo_);
        outputForm->addRow("Wallpaper:", outputPath);
        auto *outputNote = new QLabel(
            "The primary display owns the panel. A disconnected display uses the global wallpaper until it returns.",
            outputBox);
        outputNote->setObjectName("SubNote");
        outputNote->setWordWrap(true);
        outputForm->addRow("", outputNote);
        wallpaperOutputCurrentKey_.clear();
        connect(wallpaperOutputCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int index) {
                if (loading_) return;
                if (!wallpaperOutputCurrentKey_.isEmpty()) {
                    const QString value = wallpaperOutputEdit_->text().trimmed();
                    if (value.isEmpty()) cfg_.wallpaperPathsByOutput.remove(wallpaperOutputCurrentKey_);
                    else cfg_.wallpaperPathsByOutput.insert(wallpaperOutputCurrentKey_, value);
                }
                wallpaperOutputCurrentKey_ = index < 0
                    ? QString() : wallpaperOutputCombo_->itemData(index).toString();
                loading_ = true;
                wallpaperOutputEdit_->setText(cfg_.wallpaperPathsByOutput.value(wallpaperOutputCurrentKey_));
                loading_ = false;
                markDirty();
            });
        connect(wallpaperOutputEdit_, &QLineEdit::textChanged, this, [this]() {
            if (loading_ || wallpaperOutputCurrentKey_.isEmpty()) return;
            const QString value = wallpaperOutputEdit_->text().trimmed();
            if (value.isEmpty()) cfg_.wallpaperPathsByOutput.remove(wallpaperOutputCurrentKey_);
            else cfg_.wallpaperPathsByOutput.insert(wallpaperOutputCurrentKey_, value);
            markDirty();
        });
        connect(outputBrowse, &QPushButton::clicked, this, [this]() {
            const QString file = QFileDialog::getOpenFileName(
                this, "Select Monitor Wallpaper", QDir::homePath(),
                "Images (*.png *.jpg *.jpeg *.webp *.bmp)");
            if (!file.isEmpty()) wallpaperOutputEdit_->setText(file);
        });
        connect(outputClear, &QPushButton::clicked, this, [this]() {
            wallpaperOutputEdit_->clear();
        });
        boxLay->addWidget(outputBox);

        boxLay->addLayout(form);
        lay->addWidget(box);
        lay->addStretch(1);
        return page;
}

QWidget *SetupWindow::buildPanelPage() {
    auto *page = new QWidget(this);
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(20, 16, 20, 16);
    lay->setSpacing(14);

    auto *barBox = new QGroupBox("Panel && Taskbar", page);
    auto *form = new QFormLayout(barBox);
    form->setSpacing(10);

    panelPosCombo_ = new QComboBox(barBox);
    panelPosCombo_->addItem("Bottom", "bottom");
    panelPosCombo_->addItem("Top", "top");
    connect(panelPosCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &SetupWindow::markDirty);
    form->addRow("Panel Position:", panelPosCombo_);

    panelHeightSpin_ = new QSpinBox(barBox);
    panelHeightSpin_->setRange(24, 64);
    panelHeightSpin_->setSuffix(" px");
    panelHeightSpin_->setValue(38);
    connect(panelHeightSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, &SetupWindow::markDirty);
    form->addRow("Panel Height:", panelHeightSpin_);

    taskListModeCombo_ = new QComboBox(barBox);
    taskListModeCombo_->addItem("Show all (default)", "all");
    taskListModeCombo_->addItem("Show grouped", "grouped");
    taskListModeCombo_->addItem("Show all (icon only)", "all-icons");
    taskListModeCombo_->addItem("Show grouped (icon only)", "grouped-icons");
    connect(taskListModeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &SetupWindow::markDirty);
    form->addRow("Task List Mode:", taskListModeCombo_);

    showAllWsTaskbarChk_ = new QCheckBox("Show windows from all workspaces on taskbar", barBox);
    connect(showAllWsTaskbarChk_, &QCheckBox::toggled, this, &SetupWindow::markDirty);
    form->addRow("", showAllWsTaskbarChk_);

    panelAutoHideChk_ = new QCheckBox("Auto-hide panel (saved to config)", barBox);
    connect(panelAutoHideChk_, &QCheckBox::toggled, this, &SetupWindow::markDirty);
    form->addRow("", panelAutoHideChk_);
    panelSpacingSpin_ = new QSpinBox(barBox);
    panelSpacingSpin_->setRange(0, 32);
    panelSpacingSpin_->setSuffix(" px");
    connect(panelSpacingSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, &SetupWindow::markDirty);
    form->addRow("Spacing between items:", panelSpacingSpin_);
    panelSeparatorsChk_ = new QCheckBox("Show separators between panel items", barBox);
    connect(panelSeparatorsChk_, &QCheckBox::toggled, this, &SetupWindow::markDirty);
    form->addRow("", panelSeparatorsChk_);
    panelSeparatorWidthSpin_ = new QSpinBox(barBox);
    panelSeparatorWidthSpin_->setRange(1, 12);
    panelSeparatorWidthSpin_->setSuffix(" px");
    connect(panelSeparatorWidthSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, &SetupWindow::markDirty);
    form->addRow("Separator thickness:", panelSeparatorWidthSpin_);
    lay->addWidget(barBox);

    auto *orderBox = new QGroupBox("Panel Item Order", page);
    auto *orderLay = new QVBoxLayout(orderBox);
    auto *orderNote = new QLabel(
        "Choose the left-to-right order. The application tray stays immediately before system controls. "
        "The window list expands to fill available panel space.",
        orderBox);
    orderNote->setObjectName("SubNote");
    orderNote->setWordWrap(true);
    orderLay->addWidget(orderNote);
    panelOrderList_ = new QListWidget(orderBox);
    panelOrderList_->setMaximumHeight(150);
    orderLay->addWidget(panelOrderList_);
    auto *orderButtons = new QHBoxLayout();
    auto *orderUp = new QPushButton("Move Up", orderBox);
    auto *orderDown = new QPushButton("Move Down", orderBox);
    orderButtons->addWidget(orderUp);
    orderButtons->addWidget(orderDown);
    orderButtons->addStretch(1);
    orderLay->addLayout(orderButtons);
    auto movePanelOrder = [this](int direction) {
        const int row = panelOrderList_->currentRow();
        const int target = row + direction;
        if (row < 0 || target < 0 || target >= panelOrderList_->count()) return;
        QListWidgetItem *item = panelOrderList_->takeItem(row);
        panelOrderList_->insertItem(target, item);
        panelOrderList_->setCurrentRow(target);
        markDirty();
    };
    connect(orderUp, &QPushButton::clicked, this, [movePanelOrder]() { movePanelOrder(-1); });
    connect(orderDown, &QPushButton::clicked, this, [movePanelOrder]() { movePanelOrder(1); });
    lay->addWidget(orderBox);

    auto *clockBox = new QGroupBox("Clock && Calendar", page);
    auto *clockForm = new QFormLayout(clockBox);
    clockTimeFormatEdit_ = new QLineEdit(clockBox);
    clockTimeFormatEdit_->setPlaceholderText("HH:mm or h:mm AP");
    connect(clockTimeFormatEdit_, &QLineEdit::textChanged, this, &SetupWindow::markDirty);
    clockForm->addRow("Time Format:", clockTimeFormatEdit_);
    clockDateFormatEdit_ = new QLineEdit(clockBox);
    clockDateFormatEdit_->setPlaceholderText("ddd, d MMM");
    connect(clockDateFormatEdit_, &QLineEdit::textChanged, this, &SetupWindow::markDirty);
    clockForm->addRow("Date Format:", clockDateFormatEdit_);
    clockLayoutCombo_ = new QComboBox(clockBox);
    clockLayoutCombo_->addItem("Time above date (two lines)", "stacked");
    clockLayoutCombo_->addItem("Time and date on one line", "inline");
    connect(clockLayoutCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &SetupWindow::markDirty);
    clockForm->addRow("Clock Layout:", clockLayoutCombo_);
    clockShowDateChk_ = new QCheckBox("Show date beside the time", clockBox);
    clockShowSecondsChk_ = new QCheckBox("Show seconds", clockBox);
    clockAccentChk_ = new QCheckBox("Use accent color for the clock", clockBox);
    connect(clockShowDateChk_, &QCheckBox::toggled, this, &SetupWindow::markDirty);
    connect(clockShowSecondsChk_, &QCheckBox::toggled, this, &SetupWindow::markDirty);
    connect(clockAccentChk_, &QCheckBox::toggled, this, &SetupWindow::markDirty);
    clockForm->addRow("", clockShowDateChk_);
    clockForm->addRow("", clockShowSecondsChk_);
    clockForm->addRow("", clockAccentChk_);
    clockFontSizeSpin_ = new QSpinBox(clockBox);
    clockFontSizeSpin_->setRange(7, 24);
    clockFontSizeSpin_->setSuffix(" pt");
    connect(clockFontSizeSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, &SetupWindow::markDirty);
    clockForm->addRow("Clock Text Size:", clockFontSizeSpin_);
    clockDateFontSizeSpin_ = new QSpinBox(clockBox);
    clockDateFontSizeSpin_->setRange(6, 18);
    clockDateFontSizeSpin_->setSuffix(" pt");
    connect(clockDateFontSizeSpin_, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &SetupWindow::markDirty);
    clockForm->addRow("Date Text Size:", clockDateFontSizeSpin_);
    calendarWeekNumbersChk_ = new QCheckBox("Show week numbers", clockBox);
    connect(calendarWeekNumbersChk_, &QCheckBox::toggled, this, &SetupWindow::markDirty);
    clockForm->addRow("", calendarWeekNumbersChk_);
    calendarFirstDayCombo_ = new QComboBox(clockBox);
    for (int day = 1; day <= 7; ++day) {
        calendarFirstDayCombo_->addItem(QLocale().dayName(day, QLocale::LongFormat), day);
    }
    connect(calendarFirstDayCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &SetupWindow::markDirty);
    clockForm->addRow("First Day of Week:", calendarFirstDayCombo_);
    lay->addWidget(clockBox);

    auto *trayBox = new QGroupBox("Pinned System Tray IDs", page);
    auto *trayLay = new QVBoxLayout(trayBox);
    trayLay->setSpacing(8);

    auto *trayNote = new QLabel("Optional tray identifiers (SNI / XEmbed names) saved in ~/.xowmrc for tray ordering or pinning.", trayBox);
    trayNote->setObjectName("SubNote");
    trayNote->setWordWrap(true);
    trayLay->addWidget(trayNote);

    pinnedTrayList_ = new QListWidget(trayBox);
    pinnedTrayList_->setMinimumHeight(110);
    trayLay->addWidget(pinnedTrayList_);

    auto *addTrayLay = new QHBoxLayout();
    trayIdEdit_ = new QLineEdit(trayBox);
    trayIdEdit_->setPlaceholderText("Tray ID (e.g. nm-applet, fcitx, StereOZ)");
    auto *addBtn = new QPushButton("Add", trayBox);
    auto *delBtn = new QPushButton("Remove", trayBox);
    auto *upBtn = new QPushButton("Up", trayBox);
    auto *downBtn = new QPushButton("Down", trayBox);

    connect(addBtn, &QPushButton::clicked, this, [this]() {
        const QString id = trayIdEdit_->text().trimmed();
        if (id.isEmpty()) return;
        for (int i = 0; i < pinnedTrayList_->count(); ++i) {
            if (pinnedTrayList_->item(i)->text() == id) return;
        }
        pinnedTrayList_->addItem(id);
        trayIdEdit_->clear();
        markDirty();
    });
    connect(delBtn, &QPushButton::clicked, this, [this]() {
        const int r = pinnedTrayList_->currentRow();
        if (r < 0) return;
        delete pinnedTrayList_->takeItem(r);
        markDirty();
    });
    connect(upBtn, &QPushButton::clicked, this, [this]() {
        const int r = pinnedTrayList_->currentRow();
        if (r > 0) {
            QListWidgetItem *it = pinnedTrayList_->takeItem(r);
            pinnedTrayList_->insertItem(r - 1, it);
            pinnedTrayList_->setCurrentRow(r - 1);
            markDirty();
        }
    });
    connect(downBtn, &QPushButton::clicked, this, [this]() {
        const int r = pinnedTrayList_->currentRow();
        if (r >= 0 && r < pinnedTrayList_->count() - 1) {
            QListWidgetItem *it = pinnedTrayList_->takeItem(r);
            pinnedTrayList_->insertItem(r + 1, it);
            pinnedTrayList_->setCurrentRow(r + 1);
            markDirty();
        }
    });

    addTrayLay->addWidget(trayIdEdit_, 1);
    addTrayLay->addWidget(addBtn);
    addTrayLay->addWidget(delBtn);
    addTrayLay->addWidget(upBtn);
    addTrayLay->addWidget(downBtn);
    trayLay->addLayout(addTrayLay);
    lay->addWidget(trayBox);

    lay->addStretch(1);
    return page;
}

QWidget *SetupWindow::buildWindowMgmtPage() {
    auto *page = new QWidget(this);
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(20, 16, 20, 16);
    lay->setSpacing(14);

    auto *box = new QGroupBox("Workspaces && Behavior", page);
    auto *form = new QFormLayout(box);
    form->setSpacing(10);

    workspacesSpin_ = new QSpinBox(box);
    workspacesSpin_->setRange(1, 9);
    connect(workspacesSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, &SetupWindow::markDirty);
    form->addRow("Virtual Workspaces:", workspacesSpin_);

    focusPolicyCombo_ = new QComboBox(box);
    focusPolicyCombo_->addItem("Click to Focus", "click");
    focusPolicyCombo_->addItem("Focus Follows Mouse (Sloppy)", "sloppy");
    connect(focusPolicyCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &SetupWindow::markDirty);
    form->addRow("Focus Policy:", focusPolicyCombo_);

    edgeSnapChk_ = new QCheckBox("Snap dragged windows to screen edges and panel", box);
    connect(edgeSnapChk_, &QCheckBox::toggled, this, &SetupWindow::markDirty);
    form->addRow("", edgeSnapChk_);

    motifHintsChk_ = new QCheckBox("Respect Motif borderless hints (games, video players, splash screens)", box);
    connect(motifHintsChk_, &QCheckBox::toggled, this, &SetupWindow::markDirty);
    form->addRow("", motifHintsChk_);

    lay->addWidget(box);
    lay->addStretch(1);
    return page;
}

QWidget *SetupWindow::buildNotificationsPage() {
    auto *page = new QWidget(this);
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(20, 16, 20, 16);
    lay->setSpacing(14);

    auto *box = new QGroupBox("In-Process Notification Daemon", page);
    auto *form = new QFormLayout(box);
    form->setSpacing(10);

    notifEnabledChk_ = new QCheckBox("Enable built-in org.freedesktop.Notifications daemon", box);
    connect(notifEnabledChk_, &QCheckBox::toggled, this, &SetupWindow::markDirty);
    form->addRow("", notifEnabledChk_);

    notifDndChk_ = new QCheckBox("Do Not Disturb (silence toast popups)", box);
    connect(notifDndChk_, &QCheckBox::toggled, this, &SetupWindow::markDirty);
    form->addRow("", notifDndChk_);

    notifPosCombo_ = new QComboBox(box);
    notifPosCombo_->addItem("Top Right", "top-right");
    notifPosCombo_->addItem("Top Left", "top-left");
    notifPosCombo_->addItem("Bottom Right", "bottom-right");
    notifPosCombo_->addItem("Bottom Left", "bottom-left");
    connect(notifPosCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &SetupWindow::markDirty);
    form->addRow("Popup Corner:", notifPosCombo_);

    notifTimeoutSpin_ = new QSpinBox(box);
    notifTimeoutSpin_->setRange(1000, 30000);
    notifTimeoutSpin_->setSingleStep(500);
    notifTimeoutSpin_->setSuffix(" ms");
    connect(notifTimeoutSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, &SetupWindow::markDirty);
    form->addRow("Default Timeout:", notifTimeoutSpin_);

    notifMaxVisibleSpin_ = new QSpinBox(box);
    notifMaxVisibleSpin_->setRange(1, 10);
    connect(notifMaxVisibleSpin_, QOverload<int>::of(&QSpinBox::valueChanged), this, &SetupWindow::markDirty);
    form->addRow("Max Visible Popups:", notifMaxVisibleSpin_);

    auto *testLay = new QHBoxLayout();
    auto *testBtn = new QPushButton("Send Test Notification", box);
    notifTestStatusLbl_ = new QLabel(box);
    notifTestStatusLbl_->setObjectName("SubNote");
    connect(testBtn, &QPushButton::clicked, this, [this]() {
        const QString exe = QStandardPaths::findExecutable("notify-send");
        if (exe.isEmpty()) {
            notifTestStatusLbl_->setText("notify-send not found (install libnotify-bin).");
            return;
        }
        const bool ok = QProcess::startDetached(exe, {
            "-a", "X.OWM Setup",
            "X.OWM Notification Test",
            "Built-in D-Bus notification service is active."
        });
        notifTestStatusLbl_->setText(ok ? "Test notification sent." : "Failed to launch notify-send.");
    });
    testLay->addWidget(testBtn);
    testLay->addWidget(notifTestStatusLbl_, 1);
    form->addRow("", testLay);

    lay->addWidget(box);
    lay->addStretch(1);
    return page;
}

QWidget *SetupWindow::buildShortcutsPage() {
    auto *page = new QWidget(this);
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(20, 16, 20, 16);
    lay->setSpacing(12);

    auto *info = new QLabel("Built-in core bindings always active: Alt+F11 (toggle fullscreen), Alt+Tab / Alt+Shift+Tab (window switcher).", page);
    info->setObjectName("SubNote");
    info->setWordWrap(true);
    lay->addWidget(info);

    keybindTable_ = new QTableWidget(0, 3, page);
    keybindTable_->setHorizontalHeaderLabels({"Modifiers", "Key", "Action"});
    keybindTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    keybindTable_->setSelectionMode(QAbstractItemView::SingleSelection);
    keybindTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    keybindTable_->verticalHeader()->setVisible(false);
    keybindTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    keybindTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    keybindTable_->horizontalHeader()->setStretchLastSection(true);
    keybindTable_->setMinimumHeight(210);
    lay->addWidget(keybindTable_, 1);

    auto *edBox = new QGroupBox("Edit Shortcut", page);
    auto *edLay = new QVBoxLayout(edBox);
    edLay->setSpacing(8);

    auto *modLay = new QHBoxLayout();
    modLay->addWidget(new QLabel("Modifiers:", edBox));
    kbAltChk_ = new QCheckBox("Alt", edBox);
    kbCtrlChk_ = new QCheckBox("Ctrl", edBox);
    kbShiftChk_ = new QCheckBox("Shift", edBox);
    kbSuperChk_ = new QCheckBox("Super", edBox);
    modLay->addWidget(kbAltChk_);
    modLay->addWidget(kbCtrlChk_);
    modLay->addWidget(kbShiftChk_);
    modLay->addWidget(kbSuperChk_);
    modLay->addStretch(1);
    edLay->addLayout(modLay);

    auto *fieldLay = new QHBoxLayout();
    kbKeyEdit_ = new QLineEdit(edBox);
    kbKeyEdit_->setPlaceholderText("Key (e.g. Return, d, F4, Print)");
    kbKeyEdit_->setMaximumWidth(210);

    kbActionCombo_ = new QComboBox(edBox);
    kbActionCombo_->setEditable(true);
    kbActionCombo_->addItems({
        "exec:konsole", "exec:dolphin", "exec:kate", "exec:chromium",
        "close", "maximize", "minimize", "fullscreen", "menu",
        "alttab", "alttab_prev", "ws_next", "ws_prev",
        "ws:1", "ws:2", "ws:3", "ws:4",
        "movetows:1", "movetows:2", "movetows:3", "movetows:4",
        "dnd_toggle", "setup", "exit"
    });
    fieldLay->addWidget(new QLabel("Key:", edBox));
    fieldLay->addWidget(kbKeyEdit_);
    fieldLay->addWidget(new QLabel("Action:", edBox));
    fieldLay->addWidget(kbActionCombo_, 1);
    edLay->addLayout(fieldLay);

    auto buildMask = [this]() -> QString {
        QString m;
        if (kbCtrlChk_->isChecked())  m += 'C';
        if (kbAltChk_->isChecked())   m += 'A';
        if (kbShiftChk_->isChecked()) m += 'S';
        if (kbSuperChk_->isChecked()) m += '4';
        return m;
    };

    auto setRowData = [](QTableWidget *tbl, int row, const QString &mask,
                         const QString &key, const QString &action) {
        auto *mItem = new QTableWidgetItem(formatMaskHuman(mask));
        mItem->setData(Qt::UserRole, mask);
        tbl->setItem(row, 0, mItem);
        tbl->setItem(row, 1, new QTableWidgetItem(key));
        tbl->setItem(row, 2, new QTableWidgetItem(action));
                         };

                         auto *btnLay = new QHBoxLayout();
                         auto *addBtn = new QPushButton("Add", edBox);
                         auto *updBtn = new QPushButton("Update", edBox);
                         auto *delBtn = new QPushButton("Remove", edBox);
                         auto *rstBtn = new QPushButton("Reset Shortcuts", edBox);

                         connect(keybindTable_, &QTableWidget::currentCellChanged, this,
                                 [this](int row, int, int, int) { loadKeybindRowToEditor(row); });

                         connect(addBtn, &QPushButton::clicked, this, [this, buildMask, setRowData]() {
                             const QString key = kbKeyEdit_->text().trimmed();
                             const QString act = kbActionCombo_->currentText().trimmed();
                             if (key.isEmpty() || act.isEmpty()) return;
                             const int r = keybindTable_->rowCount();
                             keybindTable_->insertRow(r);
                             setRowData(keybindTable_, r, buildMask(), key, act);
                             keybindTable_->selectRow(r);
                             markDirty();
                         });
                         connect(updBtn, &QPushButton::clicked, this, [this, buildMask, setRowData]() {
                             const int r = keybindTable_->currentRow();
                             const QString key = kbKeyEdit_->text().trimmed();
                             const QString act = kbActionCombo_->currentText().trimmed();
                             if (r < 0 || key.isEmpty() || act.isEmpty()) return;
                             setRowData(keybindTable_, r, buildMask(), key, act);
                             markDirty();
                         });
                         connect(delBtn, &QPushButton::clicked, this, [this]() {
                             const int r = keybindTable_->currentRow();
                             if (r < 0) return;
                             keybindTable_->removeRow(r);
                             markDirty();
                         });
                         connect(rstBtn, &QPushButton::clicked, this, [this]() {
                             populateKeybindTable(defaultKeybinds());
                             markDirty();
                         });

                         btnLay->addWidget(addBtn);
                         btnLay->addWidget(updBtn);
                         btnLay->addWidget(delBtn);
                         btnLay->addStretch(1);
                         btnLay->addWidget(rstBtn);
                         edLay->addLayout(btnLay);

                         lay->addWidget(edBox);
                         return page;
}

QWidget *SetupWindow::buildDisplayPage() {
    auto *page = new QWidget(this);
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(20, 16, 20, 16);
    lay->setSpacing(14);

    auto *powerBox = new QGroupBox("Screen Saver and Display Power", page);
    auto *powerLay = new QVBoxLayout(powerBox);
    auto *powerForm = new QFormLayout();
    displayPowerModeCombo_ = new QComboBox(powerBox);
    displayPowerModeCombo_->addItem("Use current system settings", "system");
    displayPowerModeCombo_->addItem("Set custom timeouts", "timeouts");
    displayPowerModeCombo_->addItem("Keep display awake", "awake");
    powerForm->addRow("Display behavior:", displayPowerModeCombo_);

    auto makeTimeoutSpin = [powerBox]() {
        auto *spin = new QSpinBox(powerBox);
        spin->setRange(0, 86400);
        spin->setSuffix(" seconds");
        spin->setSpecialValueText("Disabled");
        return spin;
    };
    screenSaverTimeoutSpin_ = makeTimeoutSpin();
    dpmsStandbySpin_ = makeTimeoutSpin();
    dpmsSuspendSpin_ = makeTimeoutSpin();
    dpmsOffSpin_ = makeTimeoutSpin();
    powerForm->addRow("Screen saver after:", screenSaverTimeoutSpin_);
    powerForm->addRow("Monitor standby after:", dpmsStandbySpin_);
    powerForm->addRow("Monitor suspend after:", dpmsSuspendSpin_);
    powerForm->addRow("Monitor power-off after:", dpmsOffSpin_);
    powerLay->addLayout(powerForm);

    auto *powerNote = new QLabel(
        "Custom timeouts are measured from inactivity. Set a timeout to 0 to disable that timer. "
        "Keep display awake disables X11 screen blanking and DPMS while X.OWM runs. "
        "This does not prevent system suspend, lid-close actions, or hardware power management.",
        powerBox);
    powerNote->setObjectName("SubNote");
    powerNote->setWordWrap(true);
    powerLay->addWidget(powerNote);
    auto updatePowerControls = [this]() {
        const bool custom = displayPowerModeCombo_->currentData().toString() == "timeouts";
        screenSaverTimeoutSpin_->setEnabled(custom);
        dpmsStandbySpin_->setEnabled(custom);
        dpmsSuspendSpin_->setEnabled(custom);
        dpmsOffSpin_->setEnabled(custom);
    };
    connect(displayPowerModeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this, updatePowerControls]() {
                updatePowerControls();
                markDirty();
            });
    connect(screenSaverTimeoutSpin_, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &SetupWindow::markDirty);
    connect(dpmsStandbySpin_, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &SetupWindow::markDirty);
    connect(dpmsSuspendSpin_, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &SetupWindow::markDirty);
    connect(dpmsOffSpin_, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &SetupWindow::markDirty);
    updatePowerControls();
    lay->addWidget(powerBox);

    auto *bootBox = new QGroupBox("Startup Display Script", page);
    auto *bootLay = new QVBoxLayout(bootBox);
    applyDisplayScriptChk_ = new QCheckBox("Run ~/.xowm-display.sh (or xrandr --auto) when X.OWM starts", bootBox);
    connect(applyDisplayScriptChk_, &QCheckBox::toggled, this, &SetupWindow::markDirty);
    bootLay->addWidget(applyDisplayScriptChk_);
    lay->addWidget(bootBox);

    auto *dispBox = new QGroupBox("Active Outputs (xrandr)", page);
    auto *dispLay = new QVBoxLayout(dispBox);
    dispLay->setSpacing(10);

    auto *form = new QFormLayout();
    form->setSpacing(10);
    auto *outCombo = new QComboBox(dispBox);
    auto *resCombo = new QComboBox(dispBox);
    form->addRow("Monitor Output:", outCombo);
    form->addRow("Resolution:", resCombo);

    const QString existingScript = readDisplayScript();
    auto *primaryChk = new QCheckBox("Set as primary output (--primary)", dispBox);
    primaryChk->setChecked(existingScript.isEmpty() || existingScript.contains("--primary"));
    form->addRow("", primaryChk);

    auto *offOthersChk = new QCheckBox("Turn off other connected outputs (--off)", dispBox);
    offOthersChk->setChecked(existingScript.contains("--off"));
    form->addRow("", offOthersChk);

    dispLay->addLayout(form);

    auto *statusLbl = new QLabel("Press Refresh if a monitor was just connected.", dispBox);
    statusLbl->setObjectName("SubNote");
    statusLbl->setWordWrap(true);
    dispLay->addWidget(statusLbl);

    auto *btnLay = new QHBoxLayout();
    auto *refreshBtn = new QPushButton("Refresh", dispBox);
    auto *applyDispBtn = new QPushButton("Apply Display Now", dispBox);
    applyDispBtn->setObjectName("PrimaryBtn");
    btnLay->addWidget(refreshBtn);
    btnLay->addWidget(applyDispBtn);
    btnLay->addStretch(1);
    dispLay->addLayout(btnLay);
    lay->addWidget(dispBox);

    auto modesMap = std::make_shared<QHash<QString, QStringList>>();

    auto populateResolutions = [resCombo, modesMap](const QString &output) {
        resCombo->clear();
        const QStringList list = modesMap->value(output);
        if (list.isEmpty()) {
            resCombo->addItems({"1366x768", "1280x720", "1024x768"});
        } else {
            resCombo->addItems(list);
        }
    };

    auto scanXrandr = [outCombo, statusLbl, modesMap, populateResolutions]() {
        modesMap->clear();
        outCombo->clear();

        auto *p = new QProcess(outCombo);
        QObject::connect(p, &QProcess::errorOccurred, outCombo, [p, outCombo, statusLbl, populateResolutions](QProcess::ProcessError) {
            p->deleteLater();
            if (outCombo->count() == 0) {
                outCombo->addItem("HDMI-1");
                populateResolutions("HDMI-1");
            }
            statusLbl->setText("xrandr command not found or failed to launch.");
        });
        QObject::connect(p, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                         outCombo, [p, outCombo, statusLbl, modesMap, populateResolutions](int, QProcess::ExitStatus) {
                             const QString out = QString::fromUtf8(p->readAllStandardOutput());
                             p->deleteLater();

                             QString currentOutput;
                             const QRegularExpression connRe("^([A-Za-z0-9\\-_]+)\\s+connected");
                             const QRegularExpression modeRe("^\\s+(\\d+x\\d+)\\s+");

                             for (const QString &line : out.split('\n')) {
                                 const auto cm = connRe.match(line);
                                 if (cm.hasMatch()) {
                                     currentOutput = cm.captured(1);
                                     outCombo->addItem(currentOutput);
                                     continue;
                                 }
                                 if (!currentOutput.isEmpty()) {
                                     if (!line.startsWith(' ')) {
                                         currentOutput.clear();
                                         continue;
                                     }
                                     const auto mm = modeRe.match(line);
                                     if (mm.hasMatch()) {
                                         const QString mode = mm.captured(1);
                                         if (!(*modesMap)[currentOutput].contains(mode)) {
                                             (*modesMap)[currentOutput].append(mode);
                                         }
                                     }
                                 }
                             }

                             if (outCombo->count() > 0) {
                                 populateResolutions(outCombo->currentText());
                                 statusLbl->setText(QString("Detected %1 active output(s).").arg(outCombo->count()));
                             } else {
                                 outCombo->addItem("HDMI-1");
                                 populateResolutions("HDMI-1");
                                 statusLbl->setText("No connected output reported (manual fallback).");
                             }
                         });
        statusLbl->setText("Scanning displays via xrandr...");
        p->start("xrandr", {"--query"});
    };

    connect(outCombo, &QComboBox::currentTextChanged, page, populateResolutions);
    connect(refreshBtn, &QPushButton::clicked, page, scanXrandr);
    connect(applyDispBtn, &QPushButton::clicked, page, [outCombo, resCombo, primaryChk, offOthersChk, statusLbl]() {
        const QString output = outCombo->currentText().trimmed();
        const QString mode = resCombo->currentText().trimmed();
        if (output.isEmpty() || mode.isEmpty()) return;

        QStringList args = {"--output", output, "--mode", mode};
        if (primaryChk->isChecked()) args.append("--primary");
        if (offOthersChk->isChecked()) {
            for (int i = 0; i < outCombo->count(); ++i) {
                const QString other = outCombo->itemText(i).trimmed();
                if (!other.isEmpty() && other != output) {
                    args << "--output" << other << "--off";
                }
            }
        }

        const QString cmdLine = "xrandr " + args.join(' ');
        auto *p = new QProcess(statusLbl);
        QObject::connect(p, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                         statusLbl, [p, cmdLine, statusLbl](int exitCode, QProcess::ExitStatus) {
                             p->deleteLater();
                             if (exitCode != 0) {
                                 statusLbl->setText("Failed: " + cmdLine);
                                 return;
                             }
                             const QString scriptPath = QDir::homePath() + "/.xowm-display.sh";
                             QFile f(scriptPath);
                             if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
                                 QTextStream ts(&f);
                                 ts << "#!/bin/sh\n" << cmdLine << "\n";
                                 f.close();
                                 f.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner |
                                 QFile::ReadGroup | QFile::ExeGroup |
                                 QFile::ReadOther | QFile::ExeOther);
                                 statusLbl->setText("Applied & saved ~/.xowm-display.sh: " + cmdLine);
                             } else {
                                 statusLbl->setText("Applied, but failed to write ~/.xowm-display.sh.");
                             }
                         });
        p->start("xrandr", args);
    });

    scanXrandr();
    lay->addStretch(1);
    return page;
}

QWidget *SetupWindow::buildSessionPage() {
    auto *page = new QWidget(this);
    auto *lay = new QVBoxLayout(page);
    lay->setContentsMargins(20, 16, 20, 16);
    lay->setSpacing(14);

    auto *autoBox = new QGroupBox("Autostart Commands", page);
    auto *autoLay = new QVBoxLayout(autoBox);
    autoLay->setSpacing(8);

    auto *note = new QLabel("Shell commands executed via /bin/sh -c after X.OWM, notifications, and the system tray are ready.", autoBox);
    note->setObjectName("SubNote");
    note->setWordWrap(true);
    autoLay->addWidget(note);

    startupList_ = new QListWidget(autoBox);
    startupList_->setMinimumHeight(150);
    autoLay->addWidget(startupList_);

    startupEdit_ = new QLineEdit(autoBox);
    startupEdit_->setPlaceholderText("Command (e.g. picom -b, fcitx5 -d, xset s off)");
    autoLay->addWidget(startupEdit_);

    auto *btnLay = new QHBoxLayout();
    auto *addBtn = new QPushButton("Add", autoBox);
    auto *updBtn = new QPushButton("Update", autoBox);
    auto *delBtn = new QPushButton("Remove", autoBox);
    auto *upBtn = new QPushButton("Up", autoBox);
    auto *downBtn = new QPushButton("Down", autoBox);

    connect(startupList_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0) return;
        if (QListWidgetItem *it = startupList_->item(row)) {
            startupEdit_->setText(it->text());
        }
    });
    connect(addBtn, &QPushButton::clicked, this, [this]() {
        const QString cmd = startupEdit_->text().trimmed();
        if (cmd.isEmpty()) return;
        startupList_->addItem(cmd);
        startupEdit_->clear();
        markDirty();
    });
    connect(updBtn, &QPushButton::clicked, this, [this]() {
        QListWidgetItem *it = startupList_->currentItem();
        const QString cmd = startupEdit_->text().trimmed();
        if (!it || cmd.isEmpty()) return;
        it->setText(cmd);
        markDirty();
    });
    connect(delBtn, &QPushButton::clicked, this, [this]() {
        const int r = startupList_->currentRow();
        if (r < 0) return;
        delete startupList_->takeItem(r);
        markDirty();
    });
    connect(upBtn, &QPushButton::clicked, this, [this]() {
        const int r = startupList_->currentRow();
        if (r > 0) {
            QListWidgetItem *it = startupList_->takeItem(r);
            startupList_->insertItem(r - 1, it);
            startupList_->setCurrentRow(r - 1);
            markDirty();
        }
    });
    connect(downBtn, &QPushButton::clicked, this, [this]() {
        const int r = startupList_->currentRow();
        if (r >= 0 && r < startupList_->count() - 1) {
            QListWidgetItem *it = startupList_->takeItem(r);
            startupList_->insertItem(r + 1, it);
            startupList_->setCurrentRow(r + 1);
            markDirty();
        }
    });

    btnLay->addWidget(addBtn);
    btnLay->addWidget(updBtn);
    btnLay->addWidget(delBtn);
    btnLay->addWidget(upBtn);
    btnLay->addWidget(downBtn);
    btnLay->addStretch(1);
    autoLay->addLayout(btnLay);
    lay->addWidget(autoBox);

    auto *cfgBox = new QGroupBox("Configuration File", page);
    auto *cfgLay = new QVBoxLayout(cfgBox);
    cfgLay->setSpacing(8);

    auto *pathLbl = new QLabel(QString("Active config: %1").arg(XowmConfig::defaultPath()), cfgBox);
    pathLbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
    cfgLay->addWidget(pathLbl);

    auto *liveNote = new QLabel("Running X.OWM instances watch ~/.xowmrc and live-reload automatically when you click Apply & Save. Backup files are stored in ~/.cache/xowm/.", cfgBox);
    liveNote->setObjectName("SubNote");
    liveNote->setWordWrap(true);
    cfgLay->addWidget(liveNote);

    auto *cfgBtnLay = new QHBoxLayout();
    auto *openDirBtn = new QPushButton("Open Home Folder", cfgBox);
    connect(openDirBtn, &QPushButton::clicked, this, []() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(XowmConfig::configDir()));
    });
    auto *openCacheBtn = new QPushButton("Open Cache Folder", cfgBox);
    connect(openCacheBtn, &QPushButton::clicked, this, []() {
        const QString cacheDir = ThemeEngine::cacheDir();
        QDir().mkpath(cacheDir);
        QDesktopServices::openUrl(QUrl::fromLocalFile(cacheDir));
    });
    cfgBtnLay->addWidget(openDirBtn);
    cfgBtnLay->addWidget(openCacheBtn);
    cfgBtnLay->addStretch(1);
    cfgLay->addLayout(cfgBtnLay);

    auto *backupBox = new QGroupBox("Settings Backup && Restore", cfgBox);
    auto *backupLay = new QVBoxLayout(backupBox);
    auto *backupNote = new QLabel(
        "Bundles include .xowmrc and the user-level KDE/GTK/Xresources files synchronized by X.OWM. "
        "Restoring first saves a safety bundle in ~/.cache/xowm/restore-backups/.",
        backupBox);
    backupNote->setObjectName("SubNote");
    backupNote->setWordWrap(true);
    backupLay->addWidget(backupNote);
    auto *backupButtons = new QHBoxLayout();
    auto *exportBtn = new QPushButton("Export Settings...", backupBox);
    auto *importBtn = new QPushButton("Import Settings...", backupBox);
    backupButtons->addWidget(exportBtn);
    backupButtons->addWidget(importBtn);
    backupButtons->addStretch(1);
    backupLay->addLayout(backupButtons);
    cfgLay->addWidget(backupBox);

    connect(exportBtn, &QPushButton::clicked, this, [this]() {
        const QString defaultName = QDir::homePath() +
            "/xowm-settings-" + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss") +
            ".xowmbackup";
        QString path = QFileDialog::getSaveFileName(
            this, "Export X.OWM Settings", defaultName,
            "X.OWM settings backup (*.xowmbackup)");
        if (path.isEmpty()) return;
        if (!path.endsWith(".xowmbackup", Qt::CaseInsensitive)) path += ".xowmbackup";
        QString error;
        if (!SettingsBackup::exportBundle(path, QString(), &error)) {
            QMessageBox::warning(this, "Settings Backup",
                "Could not export settings:\n" + error);
            return;
        }
        QMessageBox::information(this, "Settings Backup",
            "Settings exported to:\n" + path);
    });
    connect(importBtn, &QPushButton::clicked, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(
            this, "Import X.OWM Settings", QDir::homePath(),
            "X.OWM settings backup (*.xowmbackup);;All files (*)");
        if (path.isEmpty()) return;
        QStringList paths;
        QString error;
        if (!SettingsBackup::inspectBundle(path, &paths, &error)) {
            QMessageBox::warning(this, "Settings Restore",
                "This settings bundle cannot be restored:\n" + error);
            return;
        }
        QString message = QString(
            "Restore these user settings?\n\n%1\n\n"
            "This replaces only the listed X.OWM/KDE/GTK/Xresources files. "
            "A safety snapshot will be created before changes are applied.")
            .arg(paths.join('\n'));
        if (dirty_) message += "\n\nUnsaved Setup edits will be discarded if restoration succeeds.";
        if (QMessageBox::question(this, "Confirm Settings Restore", message,
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) {
            return;
        }
        QString snapshot;
        if (!SettingsBackup::restoreBundle(path, QString(), QString(), &snapshot, &error)) {
            QMessageBox::warning(this, "Settings Restore",
                "Restore did not complete:\n" + error +
                (snapshot.isEmpty() ? QString() : "\n\nSafety snapshot: " + snapshot));
            return;
        }
        if (!cfg_.load()) {
            QMessageBox::warning(this, "Settings Restore",
                "The settings were restored and backed up, but the live configuration could not be reloaded.");
            return;
        }
        loadValuesIntoUi();
        applyTheme();
        dirty_ = false;
        setStatus("Settings restored. Safety snapshot: " + snapshot);
        QMessageBox::information(this, "Settings Restore",
            "Settings restored. Restart X.OWM and affected desktop applications for every external setting to take effect.\n\n"
            "Safety snapshot: " + snapshot);
    });

    auto *mimeNote = new QLabel(
        "Refreshes the per-user list of applications available to open files in Dolphin and other desktop apps. Existing default-app choices are preserved.",
        cfgBox);
    mimeNote->setObjectName("SubNote");
    mimeNote->setWordWrap(true);
    cfgLay->addWidget(mimeNote);
    auto *refreshMimeBtn = new QPushButton("Refresh File-Opening Applications", cfgBox);
    connect(refreshMimeBtn, &QPushButton::clicked, this, [this]() {
        QString error;
        if (!MimeDatabase::rebuildUserCache(QString(), AppCatalog::xdgApplicationDirs(), &error)) {
            QMessageBox::warning(this, "File Associations", "Could not refresh the application registry:\n" + error);
            return;
        }

        const QString cacheBuilder = QStandardPaths::findExecutable("kbuildsycoca6");
        if (!cacheBuilder.isEmpty()) {
            QProcess process;
            process.start(cacheBuilder, {"--noincremental"});
            if (!process.waitForStarted(2000) || !process.waitForFinished(30000) ||
                process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
                QMessageBox::warning(this, "File Associations",
                    "The per-user MIME application list was refreshed, but KDE's service cache could not be rebuilt.");
                return;
            }
        }
        QMessageBox::information(this, "File Associations",
            "Installed applications have been re-registered for file opening. Restart Dolphin if its Open With menu is already open.");
    });
    cfgLay->addWidget(refreshMimeBtn);

    auto *manageMimeBtn = new QPushButton("Manage Default Applications...", cfgBox);
    connect(manageMimeBtn, &QPushButton::clicked, this, [this]() {
        const auto handlers = MimeDatabase::applicationsByMimeType(AppCatalog::xdgApplicationDirs());
        if (handlers.isEmpty()) {
            QMessageBox::information(this, "Default Applications",
                "No installed applications declare file types they can open.");
            return;
        }

        QDialog dialog(this);
        dialog.setWindowTitle("Default Applications");
        dialog.resize(760, 520);
        auto *dialogLayout = new QVBoxLayout(&dialog);
        auto *description = new QLabel(
            "Choose a file type, then select an installed application to make it the default. "
            "Other file-type defaults are left unchanged.", &dialog);
        description->setWordWrap(true);
        dialogLayout->addWidget(description);

        auto *filter = new QLineEdit(&dialog);
        filter->setPlaceholderText("Search file types...");
        dialogLayout->addWidget(filter);

        auto *body = new QHBoxLayout();
        auto *mimeList = new QListWidget(&dialog);
        auto *details = new QWidget(&dialog);
        auto *detailsLayout = new QVBoxLayout(details);
        auto *currentLabel = new QLabel(details);
        currentLabel->setWordWrap(true);
        auto *handlerBox = new QComboBox(details);
        auto *setDefaultBtn = new QPushButton("Set as Default", details);
        setDefaultBtn->setEnabled(false);
        detailsLayout->addWidget(new QLabel("Current default:", details));
        detailsLayout->addWidget(currentLabel);
        detailsLayout->addSpacing(12);
        detailsLayout->addWidget(new QLabel("Available applications:", details));
        detailsLayout->addWidget(handlerBox);
        detailsLayout->addWidget(setDefaultBtn);
        detailsLayout->addStretch(1);
        body->addWidget(mimeList, 1);
        body->addWidget(details, 2);
        dialogLayout->addLayout(body, 1);

        for (auto it = handlers.cbegin(); it != handlers.cend(); ++it) {
            auto *item = new QListWidgetItem(it.key(), mimeList);
            item->setData(Qt::UserRole, it.key());
        }

        auto updateSelection = [mimeList, handlerBox, currentLabel, setDefaultBtn, &handlers]() {
            const auto *item = mimeList->currentItem();
            handlerBox->clear();
            if (!item) {
                currentLabel->setText("No file type selected.");
                setDefaultBtn->setEnabled(false);
                return;
            }
            const QString mime = item->data(Qt::UserRole).toString();
            const QString currentId = MimeDatabase::defaultApplication(mime);
            QString currentName = currentId.isEmpty() ? "No default application is set." : currentId;
            for (const MimeApplication &application : handlers.value(mime)) {
                handlerBox->addItem(application.name, application.desktopId);
                if (application.desktopId == currentId) currentName = application.name;
            }
            if (!currentId.isEmpty() && handlerBox->findData(currentId) < 0) {
                currentName += " (not currently installed)";
            }
            currentLabel->setText(currentName);
            setDefaultBtn->setEnabled(handlerBox->count() > 0);
        };
        QObject::connect(mimeList, &QListWidget::currentItemChanged, &dialog,
            [updateSelection](QListWidgetItem *, QListWidgetItem *) { updateSelection(); });
        QObject::connect(filter, &QLineEdit::textChanged, &dialog, [mimeList](const QString &query) {
            const QString needle = query.trimmed();
            for (int i = 0; i < mimeList->count(); ++i) {
                QListWidgetItem *item = mimeList->item(i);
                item->setHidden(!item->text().contains(needle, Qt::CaseInsensitive));
            }
        });
        QObject::connect(handlerBox, QOverload<int>::of(&QComboBox::currentIndexChanged),
            &dialog, [setDefaultBtn](int index) { setDefaultBtn->setEnabled(index >= 0); });
        QObject::connect(setDefaultBtn, &QPushButton::clicked, &dialog,
            [this, mimeList, handlerBox, currentLabel, &handlers]() {
                const auto *item = mimeList->currentItem();
                if (!item || handlerBox->currentIndex() < 0) return;
                const QString mime = item->data(Qt::UserRole).toString();
                const QString desktopId = handlerBox->currentData().toString();
                QString error;
                if (!MimeDatabase::setDefaultApplication(mime, desktopId, QString(), &error)) {
                    QMessageBox::warning(this, "Default Applications",
                        "Could not set the default application:\n" + error);
                    return;
                }
                QString selectedName = desktopId;
                for (const MimeApplication &application : handlers.value(mime)) {
                    if (application.desktopId == desktopId) {
                        selectedName = application.name;
                        break;
                    }
                }
                currentLabel->setText(selectedName);
                const QString cacheBuilder = QStandardPaths::findExecutable("kbuildsycoca6");
                if (!cacheBuilder.isEmpty()) {
                    QProcess process;
                    process.start(cacheBuilder, {"--noincremental"});
                    if (!process.waitForStarted(2000) || !process.waitForFinished(30000) ||
                        process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
                        QMessageBox::warning(this, "Default Applications",
                            "The default was saved, but KDE's service cache could not be rebuilt.");
                    }
                }
            });
        if (mimeList->count() > 0) mimeList->setCurrentRow(0);

        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        dialogLayout->addWidget(buttons);
        dialog.exec();
    });
    cfgLay->addWidget(manageMimeBtn);

    lay->addWidget(cfgBox);

    lay->addStretch(1);
    return page;
}

void SetupWindow::loadValuesIntoUi() {
    loading_ = true;

    themeCombo_->clear();
    themeCombo_->addItem("Breeze Light", "BreezeLight");
    themeCombo_->addItem("Breeze Dark", "BreezeDark");
    const auto resolvedScheme = ThemeEngine::resolveColorScheme(cfg_.theme);
    const QString selectedThemeId = resolvedScheme.isDark ? "BreezeDark" : "BreezeLight";
    themeCombo_->setCurrentIndex(themeCombo_->findData(selectedThemeId));

    const QString styleName = cfg_.qtStyle.isEmpty() ? "Breeze" : cfg_.qtStyle;
    if (qtStyleCombo_->findText(styleName, Qt::MatchFixedString) == -1) {
        qtStyleCombo_->addItem(styleName);
    }
    qtStyleCombo_->setCurrentText(styleName);

    accentEdit_->setText(cfg_.accentColor.isValid() ? cfg_.accentColor.name() : "#3daee9");
    updateAccentSwatch();

    iconThemeCombo_->clear();
    iconThemeCombo_->addItems(scanIconThemes(cfg_.iconTheme));
    QString selectedIconTheme = cfg_.iconTheme;
    if (selectedIconTheme.compare("breeze", Qt::CaseInsensitive) == 0 ||
        selectedIconTheme.compare("breeze-dark", Qt::CaseInsensitive) == 0) {
        selectedIconTheme = resolvedScheme.isDark ? "breeze-dark" : "breeze";
    }
    iconThemeCombo_->setCurrentText(selectedIconTheme);

    fontCombo_->setCurrentFont(QFont(cfg_.fontFamily.isEmpty() ? "Sans Serif" : cfg_.fontFamily));
    fontSizeSpin_->setValue(qBound(7, cfg_.fontSize, 24));

    cursorThemeCombo_->clear();
    cursorThemeCombo_->addItems(scanCursorThemes(cfg_.cursorTheme));
    cursorThemeCombo_->setCurrentText(cfg_.cursorTheme);
    cursorSizeSpin_->setValue(qBound(16, cfg_.cursorSize, 64));

    syncKdeChk_->setChecked(cfg_.syncKdeGlobals);

    userNameEdit_->setText(cfg_.userName);
    userIconEdit_->setText(cfg_.userIcon);
    updateAvatarPreview();

    menuHeaderEdit_->setText(cfg_.menuHeader);
    showSearchChk_->setChecked(cfg_.showMenuSearch);
    showAppsChk_->setChecked(cfg_.showDetectedApps);
    showCategoriesChk_->setChecked(cfg_.menuShowCategories);
    showRecentChk_->setChecked(cfg_.menuShowRecent);
    recentLimitSpin_->setValue(qBound(0, cfg_.menuRecentLimit, 20));
    updateRecentCountLabel();

    pinnedList_->clear();
    for (const auto &me : cfg_.menuEntries) {
        auto *item = new QListWidgetItem(resolveEntryIcon(me.icon),
                                         QString("%1  (%2)").arg(me.label, me.action),
                                         pinnedList_);
        item->setData(Qt::UserRole, me.label);
        item->setData(Qt::UserRole + 1, me.icon);
        item->setData(Qt::UserRole + 2, me.action);
    }
    menuPlacesList_->clear();
    for (const auto &place : cfg_.menuPlaces) {
        const bool separator = place.action == "separator";
        auto *item = new QListWidgetItem(
            separator ? "---- Separator ----" : QString("%1  (%2)").arg(place.label, place.action),
            menuPlacesList_);
        if (!separator) item->setIcon(resolveEntryIcon(place.icon));
        item->setData(Qt::UserRole, place.label);
        item->setData(Qt::UserRole + 1, place.icon);
        item->setData(Qt::UserRole + 2, place.action);
    }

    wallpaperEdit_->setText(cfg_.wallpaperPath);
    wallpaperModeCombo_->setCurrentText(cfg_.wallpaperMode.isEmpty() ? "fill" : cfg_.wallpaperMode);
    if (wallpaperOutputCombo_) {
        wallpaperOutputCurrentKey_.clear();
        const int globalRow = wallpaperOutputCombo_->findData(QString());
        wallpaperOutputCombo_->setCurrentIndex(qMax(0, globalRow));
        if (wallpaperOutputEdit_) wallpaperOutputEdit_->clear();
    }
    updateWallpaperPreview();

    const int posIdx = panelPosCombo_->findData(cfg_.panelPosition);
    panelPosCombo_->setCurrentIndex(posIdx >= 0 ? posIdx : 0);
    panelHeightSpin_->setValue(qBound(24, cfg_.panelHeight, 64));
    panelSpacingSpin_->setValue(qBound(0, cfg_.panelItemSpacing, 32));
    panelSeparatorsChk_->setChecked(cfg_.panelShowSeparators);
    panelSeparatorWidthSpin_->setValue(qBound(1, cfg_.panelSeparatorWidth, 12));
    panelOrderList_->clear();
    const QMap<QString, QString> panelOrderNames = {
        {"menu", "Start button"}, {"workspaces", "Workspaces"},
        {"tasks", "Open windows"}, {"tray-controls", "Application tray + system controls"},
        {"clock", "Clock and date"}
    };
    bool trayControlsAdded = false;
    for (const QString &id : cfg_.panelWidgetOrder) {
        if (id == "tray" || id == "controlpanel") {
            if (trayControlsAdded) continue;
            trayControlsAdded = true;
            auto *item = new QListWidgetItem(panelOrderNames.value("tray-controls"), panelOrderList_);
            item->setData(Qt::UserRole, "tray-controls");
        } else {
            auto *item = new QListWidgetItem(panelOrderNames.value(id), panelOrderList_);
            item->setData(Qt::UserRole, id);
        }
    }
    const int tlmIdx = taskListModeCombo_->findData(cfg_.taskListMode);
    taskListModeCombo_->setCurrentIndex(tlmIdx >= 0 ? tlmIdx : 0);
    showAllWsTaskbarChk_->setChecked(cfg_.showAllWorkspacesOnTaskbar);
    panelAutoHideChk_->setChecked(cfg_.panelAutoHide);
    clockTimeFormatEdit_->setText(cfg_.clockTimeFormat);
    clockDateFormatEdit_->setText(cfg_.clockDateFormat);
    clockLayoutCombo_->setCurrentIndex(qMax(0, clockLayoutCombo_->findData(cfg_.clockLayout)));
    clockShowDateChk_->setChecked(cfg_.clockShowDate);
    clockShowSecondsChk_->setChecked(cfg_.clockShowSeconds);
    clockAccentChk_->setChecked(cfg_.clockUseAccentColor);
    clockFontSizeSpin_->setValue(qBound(7, cfg_.clockFontSize, 24));
    clockDateFontSizeSpin_->setValue(qBound(6, cfg_.clockDateFontSize, 18));
    calendarWeekNumbersChk_->setChecked(cfg_.calendarShowWeekNumbers);
    const int firstDayIndex = calendarFirstDayCombo_->findData(cfg_.calendarFirstDayOfWeek);
    calendarFirstDayCombo_->setCurrentIndex(firstDayIndex >= 0 ? firstDayIndex : 0);

    pinnedTrayList_->clear();
    pinnedTrayList_->addItems(cfg_.pinnedTrayIds);

    workspacesSpin_->setValue(qBound(1, cfg_.workspaces, 9));
    const int fpIdx = focusPolicyCombo_->findData(cfg_.focusPolicy);
    focusPolicyCombo_->setCurrentIndex(fpIdx >= 0 ? fpIdx : 0);
    edgeSnapChk_->setChecked(cfg_.edgeSnap);
    motifHintsChk_->setChecked(cfg_.respectMotifHints);

    notifEnabledChk_->setChecked(cfg_.notifEnabled);
    notifDndChk_->setChecked(cfg_.notifDnd);
    const int npIdx = notifPosCombo_->findData(cfg_.notifPosition);
    notifPosCombo_->setCurrentIndex(npIdx >= 0 ? npIdx : 0);
    notifTimeoutSpin_->setValue(qBound(1000, cfg_.notifTimeoutMs, 30000));
    notifMaxVisibleSpin_->setValue(qBound(1, cfg_.notifMaxVisible, 10));

    populateKeybindTable(cfg_.keybinds);
    applyDisplayScriptChk_->setChecked(cfg_.applyDisplayScript);
    displayPowerModeCombo_->setCurrentIndex(
        qMax(0, displayPowerModeCombo_->findData(cfg_.displayPowerMode)));
    screenSaverTimeoutSpin_->setValue(qBound(0, cfg_.screenSaverTimeoutSeconds, 86400));
    dpmsStandbySpin_->setValue(qBound(0, cfg_.dpmsStandbySeconds, 86400));
    dpmsSuspendSpin_->setValue(qBound(0, cfg_.dpmsSuspendSeconds, 86400));
    dpmsOffSpin_->setValue(qBound(0, cfg_.dpmsOffSeconds, 86400));

    startupList_->clear();
    startupList_->addItems(cfg_.startupCommands);

    loading_ = false;
}

void SetupWindow::populateKeybindTable(const QList<KeyBind> &binds) {
    keybindTable_->setRowCount(0);
    for (int i = 0; i < binds.size(); ++i) {
        keybindTable_->insertRow(i);
        auto *mItem = new QTableWidgetItem(formatMaskHuman(binds[i].mask));
        mItem->setData(Qt::UserRole, binds[i].mask);
        keybindTable_->setItem(i, 0, mItem);
        keybindTable_->setItem(i, 1, new QTableWidgetItem(binds[i].key));
        keybindTable_->setItem(i, 2, new QTableWidgetItem(binds[i].action));
    }
    if (keybindTable_->rowCount() > 0) {
        keybindTable_->selectRow(0);
        loadKeybindRowToEditor(0);
    }
}

void SetupWindow::loadKeybindRowToEditor(int row) {
    if (row < 0 || row >= keybindTable_->rowCount()) return;
    QTableWidgetItem *mIt = keybindTable_->item(row, 0);
    QTableWidgetItem *kIt = keybindTable_->item(row, 1);
    QTableWidgetItem *aIt = keybindTable_->item(row, 2);
    if (!mIt || !kIt || !aIt) return;

    const QString mask = mIt->data(Qt::UserRole).toString().toUpper();
    kbCtrlChk_->setChecked(mask.contains('C'));
    kbAltChk_->setChecked(mask.contains('A'));
    kbShiftChk_->setChecked(mask.contains('S'));
    kbSuperChk_->setChecked(mask.contains('4') || mask.contains('M'));
    kbKeyEdit_->setText(kIt->text());
    kbActionCombo_->setCurrentText(aIt->text());
}

void SetupWindow::updateAccentSwatch() {
    if (!accentSwatch_ || !accentEdit_) return;
    const QColor c(accentEdit_->text().trimmed());
    const QString hex = c.isValid() ? c.name() : cfg_.accentColor.name();
    accentSwatch_->setStyleSheet(QString(
        "QPushButton { background: %1; border: 1px solid #666; border-radius: 4px; padding: 0; }"
    ).arg(hex));
}

void SetupWindow::updateAvatarPreview() {
    if (!avatarPreview_) return;
    const int sz = 80;
    QPixmap out(sz, sz);
    out.fill(Qt::transparent);

    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);

    QPainterPath clip;
    clip.addEllipse(2, 2, sz - 4, sz - 4);
    p.setClipPath(clip);

    const QString path = userIconEdit_->text().trimmed();
    QPixmap src;
    if (!path.isEmpty() && QFileInfo::exists(path)) {
        src.load(path);
    }

    const QColor typed(accentEdit_ ? accentEdit_->text().trimmed() : QString());
    const QColor acc = typed.isValid() ? typed
    : (cfg_.accentColor.isValid() ? cfg_.accentColor : QColor("#3daee9"));
    if (!src.isNull()) {
        const QPixmap scaled = src.scaled(sz, sz, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        p.drawPixmap((sz - scaled.width()) / 2, (sz - scaled.height()) / 2, scaled);
    } else {
        p.fillRect(0, 0, sz, sz, acc);
        p.setPen(ThemeEngine::contrastForeground(acc));
        QFont f = p.font();
        f.setPointSize(26);
        f.setBold(true);
        p.setFont(f);
        const QString name = userNameEdit_->text().trimmed();
        const QString initial = name.isEmpty() ? "U" : name.left(1).toUpper();
        p.drawText(QRect(0, 0, sz, sz), Qt::AlignCenter, initial);
    }

    p.setClipping(false);
    p.setPen(QPen(acc, 2));
    p.drawEllipse(2, 2, sz - 4, sz - 4);
    p.end();

    avatarPreview_->setPixmap(out);
}

void SetupWindow::updateWallpaperPreview() {
    if (!wallpaperPreview_) return;
    const int w = 380;
    const int h = 190;
    const QString path = wallpaperEdit_->text().trimmed();
    const QString mode = wallpaperModeCombo_->currentText();

    XowmConfig previewCfg = cfg_;
    const QString selTheme = themeCombo_->currentData().toString().trimmed();
    previewCfg.theme = selTheme.isEmpty() ? themeCombo_->currentText().trimmed() : selTheme;
    const auto pal = ThemeEngine::resolvePalette(previewCfg);

    QPixmap src;
    if (!path.isEmpty() && QFileInfo::exists(path)) {
        src.load(path);
    }
    if (src.isNull()) {
        wallpaperPreview_->setPixmap(QPixmap());
        wallpaperPreview_->setText(path.isEmpty()
        ? "No wallpaper selected (solid theme background)"
        : "Image file not found or unreadable");
        return;
    }

    QPixmap canvas(w, h);
    canvas.fill(pal.wallpaperBg);
    QPainter p(&canvas);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);

    if (mode == "stretch") {
        p.drawPixmap(canvas.rect(), src);
    } else if (mode == "fit") {
        const QPixmap s = src.scaled(w, h, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        p.drawPixmap((w - s.width()) / 2, (h - s.height()) / 2, s);
    } else if (mode == "center") {
        const QPixmap s = src.scaled(w, h, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        const int cw = qMin(s.width(), w - 24);
        const int ch = qMin(s.height(), h - 24);
        const QPixmap c = src.scaled(cw, ch, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        p.drawPixmap((w - c.width()) / 2, (h - c.height()) / 2, c);
    } else { // fill
        const QPixmap s = src.scaled(w, h, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        p.drawPixmap((w - s.width()) / 2, (h - s.height()) / 2, s);
    }
    p.end();

    wallpaperPreview_->setText(QString());
    wallpaperPreview_->setPixmap(canvas);
}

void SetupWindow::updateRecentCountLabel() {
    if (!recentCountLbl_) return;
    recentCountLbl_->setText(QString("(%1 stored)").arg(cfg_.recentApps.size()));
}

void SetupWindow::reloadFromDisk() {
    if (dirty_) {
        const auto ans = QMessageBox::question(
            this, "Reload Configuration",
            "Discard unsaved changes and reload ~/.xowmrc?",
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (ans != QMessageBox::Yes) return;
    }
    cfg_.load();
    loadValuesIntoUi();
    applyTheme();
    dirty_ = false;
    setStatus("Reloaded settings from ~/.xowmrc.");
}

void SetupWindow::resetToDefaults() {
    const auto ans = QMessageBox::question(
        this, "Load Defaults",
        "Load default X.OWM values into the editor? Nothing is written until you click Apply & Save.",
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (ans != QMessageBox::Yes) return;

    cfg_.setDefaults();
    loadValuesIntoUi();
    markDirty();
    setStatus("Defaults loaded into editor — click Apply & Save to commit.");
}

void SetupWindow::saveAll() {
    const QString selId = themeCombo_->currentData().toString().trimmed();
    cfg_.theme = selId.isEmpty() ? themeCombo_->currentText().trimmed() : selId;
    cfg_.qtStyle = qtStyleCombo_->currentText().trimmed();
    const QColor c(accentEdit_->text().trimmed());
    if (c.isValid()) cfg_.accentColor = c;
    cfg_.iconTheme = iconThemeCombo_->currentText().trimmed();
    cfg_.fontFamily = fontCombo_->currentFont().family();
    cfg_.fontSize = fontSizeSpin_->value();
    cfg_.cursorTheme = cursorThemeCombo_->currentText().trimmed();
    cfg_.cursorSize = cursorSizeSpin_->value();
    cfg_.syncKdeGlobals = syncKdeChk_->isChecked();

    cfg_.userName = userNameEdit_->text().trimmed();
    cfg_.userIcon = userIconEdit_->text().trimmed();

    cfg_.menuHeader = menuHeaderEdit_->text().trimmed();
    cfg_.showMenuSearch = showSearchChk_->isChecked();
    cfg_.showDetectedApps = showAppsChk_->isChecked();
    cfg_.menuShowCategories = showCategoriesChk_->isChecked();
    cfg_.menuShowRecent = showRecentChk_->isChecked();
    cfg_.menuRecentLimit = recentLimitSpin_->value();

    cfg_.menuEntries.clear();
    for (int i = 0; i < pinnedList_->count(); ++i) {
        QListWidgetItem *it = pinnedList_->item(i);
        cfg_.menuEntries.append({
            it->data(Qt::UserRole).toString(),
                                it->data(Qt::UserRole + 1).toString(),
                                it->data(Qt::UserRole + 2).toString()
        });
    }
    cfg_.menuPlaces.clear();
    for (int i = 0; i < menuPlacesList_->count(); ++i) {
        QListWidgetItem *it = menuPlacesList_->item(i);
        cfg_.menuPlaces.append({
            it->data(Qt::UserRole).toString(),
            it->data(Qt::UserRole + 1).toString(),
            it->data(Qt::UserRole + 2).toString()
        });
    }

    cfg_.wallpaperPath = wallpaperEdit_->text().trimmed();
    cfg_.wallpaperMode = wallpaperModeCombo_->currentText();
    if (!wallpaperOutputCurrentKey_.isEmpty() && wallpaperOutputEdit_) {
        const QString path = wallpaperOutputEdit_->text().trimmed();
        if (path.isEmpty()) cfg_.wallpaperPathsByOutput.remove(wallpaperOutputCurrentKey_);
        else cfg_.wallpaperPathsByOutput.insert(wallpaperOutputCurrentKey_, path);
    }

    cfg_.panelPosition = panelPosCombo_->currentData().toString();
    cfg_.panelHeight = panelHeightSpin_->value();
    cfg_.panelItemSpacing = panelSpacingSpin_->value();
    cfg_.panelShowSeparators = panelSeparatorsChk_->isChecked();
    cfg_.panelSeparatorWidth = panelSeparatorWidthSpin_->value();
    cfg_.panelWidgetOrder.clear();
    for (int i = 0; i < panelOrderList_->count(); ++i) {
        const QString id = panelOrderList_->item(i)->data(Qt::UserRole).toString();
        if (id == "tray-controls") {
            cfg_.panelWidgetOrder.append("tray");
            cfg_.panelWidgetOrder.append("controlpanel");
        } else {
            cfg_.panelWidgetOrder.append(id);
        }
    }
    cfg_.taskListMode = taskListModeCombo_->currentData().toString();
    cfg_.showAllWorkspacesOnTaskbar = showAllWsTaskbarChk_->isChecked();
    cfg_.panelAutoHide = panelAutoHideChk_->isChecked();
    cfg_.clockTimeFormat = clockTimeFormatEdit_->text().trimmed();
    if (cfg_.clockTimeFormat.isEmpty()) cfg_.clockTimeFormat = "HH:mm";
    cfg_.clockDateFormat = clockDateFormatEdit_->text().trimmed();
    cfg_.clockLayout = clockLayoutCombo_->currentData().toString();
    cfg_.clockShowDate = clockShowDateChk_->isChecked();
    cfg_.clockShowSeconds = clockShowSecondsChk_->isChecked();
    cfg_.clockUseAccentColor = clockAccentChk_->isChecked();
    cfg_.clockFontSize = clockFontSizeSpin_->value();
    cfg_.clockDateFontSize = clockDateFontSizeSpin_->value();
    cfg_.calendarShowWeekNumbers = calendarWeekNumbersChk_->isChecked();
    cfg_.calendarFirstDayOfWeek = calendarFirstDayCombo_->currentData().toInt();

    cfg_.pinnedTrayIds.clear();
    for (int i = 0; i < pinnedTrayList_->count(); ++i) {
        const QString id = pinnedTrayList_->item(i)->text().trimmed();
        if (!id.isEmpty()) cfg_.pinnedTrayIds.append(id);
    }

    cfg_.workspaces = workspacesSpin_->value();
    cfg_.focusPolicy = focusPolicyCombo_->currentData().toString();
    cfg_.edgeSnap = edgeSnapChk_->isChecked();
    cfg_.respectMotifHints = motifHintsChk_->isChecked();

    cfg_.notifEnabled = notifEnabledChk_->isChecked();
    cfg_.notifDnd = notifDndChk_->isChecked();
    cfg_.notifPosition = notifPosCombo_->currentData().toString();
    cfg_.notifTimeoutMs = notifTimeoutSpin_->value();
    cfg_.notifMaxVisible = notifMaxVisibleSpin_->value();

    cfg_.keybinds.clear();
    for (int i = 0; i < keybindTable_->rowCount(); ++i) {
        QTableWidgetItem *mIt = keybindTable_->item(i, 0);
        QTableWidgetItem *kIt = keybindTable_->item(i, 1);
        QTableWidgetItem *aIt = keybindTable_->item(i, 2);
        if (!mIt || !kIt || !aIt) continue;
        const QString key = kIt->text().trimmed();
        const QString act = aIt->text().trimmed();
        if (!key.isEmpty() && !act.isEmpty()) {
            cfg_.keybinds.append({mIt->data(Qt::UserRole).toString(), key, act});
        }
    }

    cfg_.applyDisplayScript = applyDisplayScriptChk_->isChecked();
    cfg_.displayPowerMode = displayPowerModeCombo_->currentData().toString();
    cfg_.screenSaverTimeoutSeconds = screenSaverTimeoutSpin_->value();
    cfg_.dpmsStandbySeconds = dpmsStandbySpin_->value();
    cfg_.dpmsSuspendSeconds = dpmsSuspendSpin_->value();
    cfg_.dpmsOffSeconds = dpmsOffSpin_->value();

    cfg_.startupCommands.clear();
    for (int i = 0; i < startupList_->count(); ++i) {
        const QString cmd = startupList_->item(i)->text().trimmed();
        if (!cmd.isEmpty()) cfg_.startupCommands.append(cmd);
    }

    if (!cfg_.save()) {
        QMessageBox::warning(this, "X.OWM Setup", "Failed to save ~/.xowmrc.");
        setStatus("Error: failed to save ~/.xowmrc.");
        return;
    }

    QString msg = "Saved ~/.xowmrc";
    if (cfg_.syncKdeGlobals) {
        QString syncNote;
        ThemeEngine::syncDesktopSettings(cfg_, &syncNote);
        if (!syncNote.isEmpty()) msg += "  ·  " + syncNote;
    }

    applyTheme();
    updateAvatarPreview();
    updateWallpaperPreview();
    dirty_ = false;
    setStatus(msg);
}

void SetupWindow::applyTheme() {
    ThemeEngine::applyQtRuntime(cfg_);
    const auto pal = ThemeEngine::resolvePalette(cfg_);

    const QString bg      = pal.bg.name();
    const QString sidebar = pal.viewBg.name();
    const QString surface = pal.bgAlt.name();
    const QString subtle  = pal.border.name();
    const QString fg      = pal.fg.name();
    const QString muted   = pal.fgInactive.name();
    const QString acc     = pal.accent.name();
    const QString accFg   = pal.accentFg.name();
    const QString fam     = cfg_.fontFamily.isEmpty() ? "Sans Serif" : cfg_.fontFamily;
    const int fsz         = qBound(7, cfg_.fontSize, 24);

    setStyleSheet(QString(
        "SetupWindow, QWidget#ContentShell { background: %1; color: %5; font-family: \"%9\"; font-size: %10pt; }"
        "SetupWindow QFrame#Sidebar { background: %2; border-right: 1px solid %4; }"
        "SetupWindow QFrame#Sidebar QLabel, SetupWindow QFrame#Sidebar QLineEdit { background: transparent; }"
        "SetupWindow QLabel#BrandTitle { font-size: 13pt; font-weight: bold; color: %5; padding-left: 4px; }"
        "SetupWindow QLabel#BrandSub { font-size: 8.5pt; color: %6; padding-left: 4px; margin-bottom: 4px; }"
        "SetupWindow QLineEdit#NavFilter { background: %3; border: 1px solid %4; border-radius: 5px; padding: 5px 8px; }"
        "SetupWindow QLineEdit#NavFilter:focus { border: 1px solid %7; }"
        "SetupWindow QListWidget#NavList { background: transparent; border: none; outline: none; }"
        "SetupWindow QListWidget#NavList::item { border-radius: 5px; padding: 5px 8px; margin: 1px 0; color: %5; }"
        "SetupWindow QListWidget#NavList::item:hover { background: %3; }"
        "SetupWindow QListWidget#NavList::item:selected { background: %7; color: %8; font-weight: bold; }"
        "SetupWindow QFrame#PageHeader { background: %1; border-bottom: 1px solid %4; }"
        "SetupWindow QLabel#PageTitle { font-size: 14pt; font-weight: bold; color: %5; }"
        "SetupWindow QLabel#PageSubtitle { font-size: 9pt; color: %6; }"
        "SetupWindow QFrame#FooterBar { background: %2; border-top: 1px solid %4; }"
        "SetupWindow QLabel#StatusText { background: transparent; font-size: 9pt; color: %6; }"
        "SetupWindow QScrollArea, SetupWindow QScrollArea > QWidget > QWidget { background: %1; border: none; }"
        "SetupWindow QGroupBox { border: 1px solid %4; border-radius: 6px; margin-top: 10px; padding: 12px 10px 10px 10px; background: %3; font-weight: bold; color: %5; }"
        "SetupWindow QGroupBox::title { subcontrol-origin: margin; left: 10px; padding: 0 5px; color: %6; background: transparent; }"
        "SetupWindow QGroupBox QLabel, SetupWindow QGroupBox QCheckBox { background: transparent; font-weight: normal; color: %5; }"
        "SetupWindow QLabel#SubNote { color: %6; font-size: 8.5pt; }"
        "SetupWindow QLabel#PreviewFrame { background: %1; border: 1px solid %4; border-radius: 6px; color: %6; }"
        "SetupWindow QLineEdit, SetupWindow QComboBox, SetupWindow QSpinBox, SetupWindow QListWidget, SetupWindow QTableWidget { background: %1; color: %5; border: 1px solid %4; border-radius: 4px; padding: 4px 6px; font-weight: normal; }"
        "SetupWindow QLineEdit:focus, SetupWindow QComboBox:focus, SetupWindow QSpinBox:focus { border: 1px solid %7; }"
        "SetupWindow QHeaderView::section { background: %2; color: %6; border: none; border-bottom: 1px solid %4; border-right: 1px solid %4; padding: 5px; font-weight: bold; }"
        "SetupWindow QTableWidget::item:selected, SetupWindow QListWidget::item:selected { background: %7; color: %8; }"
        "SetupWindow QPushButton { background: %1; color: %5; border: 1px solid %4; border-radius: 4px; padding: 5px 12px; font-weight: normal; }"
        "SetupWindow QPushButton:hover { border: 1px solid %7; }"
        "SetupWindow QPushButton#PrimaryBtn { background: %7; color: %8; border: 1px solid transparent; font-weight: bold; padding: 6px 16px; }"
        "SetupWindow QPushButton#PrimaryBtn:hover { border: 1px solid %5; }"
    ).arg(bg, sidebar, surface, subtle, fg, muted, acc, accFg, fam).arg(fsz));

    updateAccentSwatch();
}
