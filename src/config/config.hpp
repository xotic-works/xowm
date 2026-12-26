#pragma once

#include <QColor>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

struct KeyBind {
    QString mask;
    QString key;
    QString action;
};

struct MenuEntry {
    QString label;
    QString icon;
    QString action;
};

struct XowmConfig {
    static constexpr int kCurrentSchemaVersion = 5;

    int schemaVersion = kCurrentSchemaVersion;

    // Appearance & Qt6/KDE integration
    QString theme = "Breeze Dark";
    QString qtStyle = "Breeze";
    QColor accentColor = QColor("#935cd8");
    bool syncKdeGlobals = true;
    QString iconTheme = "breeze-dark";
    QString fontFamily = "Sans Serif";
    int fontSize = 10;
    QString cursorTheme = "breeze_cursors";
    int cursorSize = 24;

    // User profile
    QString userName = "User";
    QString userIcon;

    // Start menu
    QString menuHeader = "X.OWM Applications";
    bool showMenuSearch = true;
    bool showDetectedApps = true;
    bool menuShowCategories = true;
    bool menuShowRecent = true;
    int menuRecentLimit = 6;
    QStringList recentApps;
    QList<MenuEntry> menuEntries;
    QList<MenuEntry> menuPlaces;

    // Panel clock and calendar
    QString clockTimeFormat = "HH:mm";
    QString clockDateFormat = "ddd, d MMM";
    QString clockLayout = "stacked"; // "stacked", "inline"
    bool clockShowDate = true;
    bool clockShowSeconds = false;
    bool clockUseAccentColor = false;
    int clockFontSize = 10;
    int clockDateFontSize = 9;
    bool calendarShowWeekNumbers = false;
    int calendarFirstDayOfWeek = 1;

    // Desktop & wallpaper
    QString wallpaperPath;
    QString wallpaperMode = "fill"; // "fill", "fit", "stretch", "center"
    QMap<QString, QString> wallpaperPathsByOutput;
    bool applyDisplayScript = true;
    QString displayPowerMode = "system"; // "system", "timeouts", "awake"
    int screenSaverTimeoutSeconds = 600;
    int dpmsStandbySeconds = 600;
    int dpmsSuspendSeconds = 900;
    int dpmsOffSeconds = 1200;

    // Panel & tray
    int panelHeight = 38;
    QString panelPosition = "bottom"; // "bottom", "top"
    bool panelAutoHide = false;
    QStringList panelWidgetOrder = {"menu", "workspaces", "tasks", "tray", "controlpanel", "clock"};
    int panelItemSpacing = 6;
    bool panelShowSeparators = false;
    int panelSeparatorWidth = 1;
    bool showAllWorkspacesOnTaskbar = false;
    QString taskListMode = "all"; // "all", "grouped", "all-icons", "grouped-icons"
    QStringList pinnedTrayIds;

    // Window management
    int workspaces = 4;
    QString focusPolicy = "click"; // "click", "sloppy"
    bool edgeSnap = true;
    bool respectMotifHints = true;

    // Notifications
    bool notifEnabled = true;
    bool notifDnd = false;
    QString notifPosition = "top-right"; // "top-right", "top-left", "bottom-right", "bottom-left"
    int notifTimeoutMs = 5000;
    int notifMaxVisible = 4;

    // Shortcuts & session
    QList<KeyBind> keybinds;
    QStringList startupCommands;

    static QString defaultPath();
    static QString legacyPath();
    static QString configDir();

    bool load(const QString &path = QString());
    bool save(const QString &path = QString()) const;
    void setDefaults();
};
