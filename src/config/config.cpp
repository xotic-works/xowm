#include "config/config.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

static QString xowmCacheDir() {
    QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    if (base.isEmpty()) {
        base = QDir::homePath() + "/.cache";
    }
    return base + "/xowm";
}

static QString shellQuoteConfig(const QString &value) {
    QString escaped = value;
    escaped.replace("'", "'\\''");
    return "'" + escaped + "'";
}

QString XowmConfig::configDir() {
    return QDir::homePath();
}

QString XowmConfig::defaultPath() {
    return QDir::homePath() + "/.xowmrc";
}

QString XowmConfig::legacyPath() {
    return QDir::homePath() + "/xowmrc";
}

void XowmConfig::setDefaults() {
    schemaVersion = kCurrentSchemaVersion;

    theme = "Breeze Dark";
    qtStyle = "Breeze";
    accentColor = QColor("#935cd8");
    syncKdeGlobals = true;
    iconTheme = "breeze-dark";
    fontFamily = "Sans Serif";
    fontSize = 10;
    cursorTheme = "breeze_cursors";
    cursorSize = 24;

    const QString envUser = qEnvironmentVariable("USER");
    userName = envUser.isEmpty() ? "User" : envUser;
    userIcon.clear();

    menuHeader = "X.OWM Applications";
    showMenuSearch = true;
    showDetectedApps = true;
    menuShowCategories = true;
    menuShowRecent = true;
    menuRecentLimit = 6;
    recentApps.clear();
    clockTimeFormat = "HH:mm";
    clockDateFormat = "ddd, d MMM";
    clockLayout = "stacked";
    clockShowDate = true;
    clockShowSeconds = false;
    clockUseAccentColor = false;
    clockFontSize = 10;
    clockDateFontSize = 9;
    calendarShowWeekNumbers = false;
    calendarFirstDayOfWeek = 1;

    wallpaperPath.clear();
    wallpaperMode = "fill";
    wallpaperPathsByOutput.clear();
    applyDisplayScript = true;
    displayPowerMode = "system";
    screenSaverTimeoutSeconds = 600;
    dpmsStandbySeconds = 600;
    dpmsSuspendSeconds = 900;
    dpmsOffSeconds = 1200;

    panelHeight = 38;
    panelPosition = "bottom";
    panelAutoHide = false;
    panelWidgetOrder = {"menu", "workspaces", "tasks", "tray", "controlpanel", "clock"};
    panelItemSpacing = 6;
    panelShowSeparators = false;
    panelSeparatorWidth = 1;
    showAllWorkspacesOnTaskbar = false;
    taskListMode = "all";
    pinnedTrayIds.clear();

    workspaces = 4;
    focusPolicy = "click";
    edgeSnap = true;
    respectMotifHints = true;

    notifEnabled = true;
    notifDnd = false;
    notifPosition = "top-right";
    notifTimeoutMs = 5000;
    notifMaxVisible = 4;

    keybinds = {
        {"A", "Return", "exec:konsole"},
        {"A", "d", "exec:kate"},
        {"A", "e", "exec:dolphin"},
        {"A", "q", "close"},
        {"A", "Escape", "exit"}
    };

    menuEntries = {
        {"Konsole", "utilities-terminal", "exec:konsole"},
        {"Dolphin", "system-file-manager", "exec:dolphin"},
        {"Kate", "kate", "exec:kate"},
        {"X.OWM Setup", "preferences-system", "setup"}
    };
    auto placePath = [](QStandardPaths::StandardLocation location) {
        const QString path = QStandardPaths::writableLocation(location);
        return !path.isEmpty() && QFileInfo::exists(path) ? path : QDir::homePath();
    };
    menuPlaces = {
        {"Home", "user-home", "exec:xdg-open " + shellQuoteConfig(QDir::homePath())},
        {"Documents", "folder-documents", "exec:xdg-open " + shellQuoteConfig(placePath(QStandardPaths::DocumentsLocation))},
        {"Downloads", "folder-download", "exec:xdg-open " + shellQuoteConfig(placePath(QStandardPaths::DownloadLocation))},
        {"Music", "folder-music", "exec:xdg-open " + shellQuoteConfig(placePath(QStandardPaths::MusicLocation))},
        {"Pictures", "folder-pictures", "exec:xdg-open " + shellQuoteConfig(placePath(QStandardPaths::PicturesLocation))},
        {"Videos", "folder-videos", "exec:xdg-open " + shellQuoteConfig(placePath(QStandardPaths::MoviesLocation))},
        {"", "", "separator"},
        {"Terminal", "utilities-terminal", "terminal"},
        {"X.OWM Setup", "preferences-system", "setup"}
    };

    startupCommands.clear();
}

static bool parseBool(const QString &s, bool fallback) {
    const QString v = s.trimmed().toLower();
    if (v == "true" || v == "1" || v == "yes") return true;
    if (v == "false" || v == "0" || v == "no") return false;
    return fallback;
}

bool XowmConfig::load(const QString &explicitPath) {
    const QString targetPath = explicitPath.isEmpty() ? defaultPath() : explicitPath;
    QString readPath = targetPath;
    bool migratingFromLegacy = false;

    if (explicitPath.isEmpty() && !QFileInfo::exists(targetPath)) {
        const QString oldLegacyPath = legacyPath();
        if (QFileInfo::exists(oldLegacyPath)) {
            readPath = oldLegacyPath;
            migratingFromLegacy = true;

            const QString cacheDir = xowmCacheDir();
            const QString backupPath = cacheDir + "/xowmrc.pre-rebuild.bak";
            if (!QFileInfo::exists(backupPath)) {
                QDir().mkpath(cacheDir);
                QFile::copy(oldLegacyPath, backupPath);
            }
        }
    }

    QFile file(readPath);
    if (!file.exists()) {
        setDefaults();
        return save(targetPath);
    }
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        setDefaults();
        return false;
    }

    setDefaults();

    // Track whether sections appeared so missing sections keep defaults
    bool sawKeybinds = false;
    bool sawMenuItems = false;
    bool sawMenuPlaces = false;
    QList<KeyBind> parsedKeys;
    QList<MenuEntry> parsedMenu;
    QList<MenuEntry> parsedMenuPlaces;
    QStringList parsedStartup;
    QStringList parsedRecent;
    QStringList parsedPinnedTray;
    QStringList parsedPanelWidgetOrder;
    QMap<QString, QString> parsedWallpaperOutputs;
    int loadedSchemaVersion = 1;

    QXmlStreamReader xml(&file);
    while (!xml.atEnd() && !xml.hasError()) {
        xml.readNext();
        if (!xml.isStartElement()) continue;

        const auto name = xml.name();
        const auto attrs = xml.attributes();

        if (name == QLatin1String("XOWM")) {
            bool ok = false;
            const int ver = attrs.value("version").toInt(&ok);
            loadedSchemaVersion = ok ? ver : 1;
            schemaVersion = loadedSchemaVersion;
        } else if (name == QLatin1String("Theme")) {
            const QString t = xml.readElementText().trimmed();
            if (!t.isEmpty()) theme = t;
        } else if (name == QLatin1String("QtStyle")) {
            const QString s = xml.readElementText().trimmed();
            if (!s.isEmpty()) qtStyle = s;
        } else if (name == QLatin1String("AccentColor")) {
            const QColor c(xml.readElementText().trimmed());
            if (c.isValid()) accentColor = c;
        } else if (name == QLatin1String("SyncKdeGlobals")) {
            syncKdeGlobals = parseBool(xml.readElementText(), true);
        } else if (name == QLatin1String("IconTheme")) {
            const QString v = xml.readElementText().trimmed();
            if (!v.isEmpty()) iconTheme = v;
        } else if (name == QLatin1String("Font")) {
            const QString fam = attrs.value("family").toString().trimmed();
            bool ok = false;
            const int sz = attrs.value("size").toInt(&ok);
            if (!fam.isEmpty()) fontFamily = fam;
            if (ok) fontSize = qBound(7, sz, 24);
            xml.readElementText();
        } else if (name == QLatin1String("Cursor")) {
            const QString th = attrs.value("theme").toString().trimmed();
            bool ok = false;
            const int sz = attrs.value("size").toInt(&ok);
            if (!th.isEmpty()) cursorTheme = th;
            if (ok) cursorSize = qBound(16, sz, 64);
            xml.readElementText();
        } else if (name == QLatin1String("UserProfile")) {
            const QString n = attrs.value("name").toString().trimmed();
            const QString i = attrs.value("icon").toString().trimmed();
            if (!n.isEmpty()) userName = n;
            userIcon = i;
            xml.readElementText();
        } else if (name == QLatin1String("MenuHeader")) {
            const QString h = xml.readElementText().trimmed();
            if (!h.isEmpty()) menuHeader = h;
        } else if (name == QLatin1String("ShowMenuSearch")) {
            showMenuSearch = parseBool(xml.readElementText(), true);
        } else if (name == QLatin1String("ShowDetectedApps")) {
            showDetectedApps = parseBool(xml.readElementText(), true);
        } else if (name == QLatin1String("MenuShowCategories")) {
            menuShowCategories = parseBool(xml.readElementText(), true);
        } else if (name == QLatin1String("MenuShowRecent")) {
            menuShowRecent = parseBool(xml.readElementText(), true);
        } else if (name == QLatin1String("MenuRecentLimit")) {
            menuRecentLimit = qBound(0, xml.readElementText().toInt(), 20);
        } else if (name == QLatin1String("ClockTimeFormat")) {
            const QString value = xml.readElementText().trimmed();
            if (!value.isEmpty()) clockTimeFormat = value;
        } else if (name == QLatin1String("ClockDateFormat")) {
            clockDateFormat = xml.readElementText().trimmed();
        } else if (name == QLatin1String("ClockLayout")) {
            const QString layout = xml.readElementText().trimmed().toLower();
            if (layout == "stacked" || layout == "inline") clockLayout = layout;
        } else if (name == QLatin1String("ClockShowDate")) {
            clockShowDate = parseBool(xml.readElementText(), true);
        } else if (name == QLatin1String("ClockShowSeconds")) {
            clockShowSeconds = parseBool(xml.readElementText(), false);
        } else if (name == QLatin1String("ClockUseAccentColor")) {
            clockUseAccentColor = parseBool(xml.readElementText(), false);
        } else if (name == QLatin1String("ClockFontSize")) {
            clockFontSize = qBound(7, xml.readElementText().toInt(), 24);
        } else if (name == QLatin1String("ClockDateFontSize")) {
            clockDateFontSize = qBound(6, xml.readElementText().toInt(), 18);
        } else if (name == QLatin1String("CalendarShowWeekNumbers")) {
            calendarShowWeekNumbers = parseBool(xml.readElementText(), false);
        } else if (name == QLatin1String("CalendarFirstDayOfWeek")) {
            calendarFirstDayOfWeek = qBound(1, xml.readElementText().toInt(), 7);
        } else if (name == QLatin1String("RecentApp")) {
            const QString app = xml.readElementText().trimmed();
            if (!app.isEmpty() && !parsedRecent.contains(app)) {
                parsedRecent.append(app);
            }
        } else if (name == QLatin1String("Wallpaper")) {
            const QString m = attrs.value("mode").toString().trimmed().toLower();
            if (m == "fill" || m == "fit" || m == "stretch" || m == "center") {
                wallpaperMode = m;
            }
            wallpaperPath = xml.readElementText().trimmed();
        } else if (name == QLatin1String("WallpaperOutput")) {
            const QString output = attrs.value("name").toString().trimmed();
            const QString path = xml.readElementText().trimmed();
            if (!output.isEmpty() && !path.isEmpty()) {
                parsedWallpaperOutputs.insert(output, path);
            }
        } else if (name == QLatin1String("ApplyDisplayScript")) {
            applyDisplayScript = parseBool(xml.readElementText(), true);
        } else if (name == QLatin1String("DisplayPowerMode")) {
            const QString mode = xml.readElementText().trimmed().toLower();
            if (mode == "system" || mode == "timeouts" || mode == "awake") {
                displayPowerMode = mode;
            }
        } else if (name == QLatin1String("ScreenSaverTimeoutSeconds")) {
            screenSaverTimeoutSeconds = qBound(0, xml.readElementText().toInt(), 86400);
        } else if (name == QLatin1String("DpmsStandbySeconds")) {
            dpmsStandbySeconds = qBound(0, xml.readElementText().toInt(), 86400);
        } else if (name == QLatin1String("DpmsSuspendSeconds")) {
            dpmsSuspendSeconds = qBound(0, xml.readElementText().toInt(), 86400);
        } else if (name == QLatin1String("DpmsOffSeconds")) {
            dpmsOffSeconds = qBound(0, xml.readElementText().toInt(), 86400);
        } else if (name == QLatin1String("PanelHeight")) {
            panelHeight = qBound(24, xml.readElementText().toInt(), 64);
            if (loadedSchemaVersion < 5 && panelHeight == 32) panelHeight = 38;
        } else if (name == QLatin1String("PanelPosition")) {
            const QString p = xml.readElementText().trimmed().toLower();
            if (p == "top" || p == "bottom") panelPosition = p;
        } else if (name == QLatin1String("PanelAutoHide")) {
            panelAutoHide = parseBool(xml.readElementText(), false);
        } else if (name == QLatin1String("ShowAllWorkspacesOnTaskbar")) {
            showAllWorkspacesOnTaskbar = parseBool(xml.readElementText(), false);
        } else if (name == QLatin1String("TaskListMode")) {
            const QString m = xml.readElementText().trimmed().toLower();
            if (m == "all" || m == "grouped" || m == "all-icons" || m == "grouped-icons") {
                taskListMode = m;
            }
        } else if (name == QLatin1String("PanelWidget")) {
            parsedPanelWidgetOrder.append(xml.readElementText().trimmed().toLower());
        } else if (name == QLatin1String("PanelItemSpacing")) {
            panelItemSpacing = qBound(0, xml.readElementText().toInt(), 32);
        } else if (name == QLatin1String("PanelShowSeparators")) {
            panelShowSeparators = parseBool(xml.readElementText(), false);
        } else if (name == QLatin1String("PanelSeparatorWidth")) {
            panelSeparatorWidth = qBound(1, xml.readElementText().toInt(), 12);
        } else if (name == QLatin1String("PinnedTray")) {
            const QString id = xml.readElementText().trimmed();
            if (!id.isEmpty() && !parsedPinnedTray.contains(id)) {
                parsedPinnedTray.append(id);
            }
        } else if (name == QLatin1String("Workspaces")) {
            workspaces = qBound(1, xml.readElementText().toInt(), 9);
        } else if (name == QLatin1String("FocusPolicy")) {
            const QString fp = xml.readElementText().trimmed().toLower();
            if (fp == "click" || fp == "sloppy") focusPolicy = fp;
        } else if (name == QLatin1String("EdgeSnap")) {
            edgeSnap = parseBool(xml.readElementText(), true);
        } else if (name == QLatin1String("RespectMotifHints")) {
            respectMotifHints = parseBool(xml.readElementText(), true);
        } else if (name == QLatin1String("Notifications")) {
            if (attrs.hasAttribute("enabled")) {
                notifEnabled = parseBool(attrs.value("enabled").toString(), true);
            }
            if (attrs.hasAttribute("dnd")) {
                notifDnd = parseBool(attrs.value("dnd").toString(), false);
            }
            if (attrs.hasAttribute("position")) {
                const QString pos = attrs.value("position").toString().trimmed().toLower();
                if (pos == "top-right" || pos == "top-left" ||
                    pos == "bottom-right" || pos == "bottom-left") {
                    notifPosition = pos;
                    }
            }
            if (attrs.hasAttribute("timeout")) {
                notifTimeoutMs = qBound(1000, attrs.value("timeout").toInt(), 30000);
            }
            if (attrs.hasAttribute("maxVisible")) {
                notifMaxVisible = qBound(1, attrs.value("maxVisible").toInt(), 10);
            }
            xml.readElementText();
        } else if (name == QLatin1String("RootMenu")) {
            sawMenuItems = true;
        } else if (name == QLatin1String("MenuItem")) {
            sawMenuItems = true;
            MenuEntry me;
            me.label = attrs.value("label").toString();
            me.icon = attrs.value("icon").toString();
            me.action = xml.readElementText().trimmed();
            if (!me.label.isEmpty() && !me.action.isEmpty()) {
                parsedMenu.append(me);
            }
        } else if (name == QLatin1String("MenuPlaces")) {
            sawMenuPlaces = true;
        } else if (name == QLatin1String("Place")) {
            sawMenuPlaces = true;
            MenuEntry place;
            place.label = attrs.value("label").toString().trimmed();
            place.icon = attrs.value("icon").toString().trimmed();
            place.action = xml.readElementText().trimmed();
            if (place.action == "separator" ||
                (!place.label.isEmpty() && !place.action.isEmpty())) {
                parsedMenuPlaces.append(place);
            }
        } else if (name == QLatin1String("Key")) {
            sawKeybinds = true;
            KeyBind kb;
            kb.mask = attrs.value("mask").toString();
            kb.key = attrs.value("key").toString();
            kb.action = xml.readElementText().trimmed();
            if (!kb.key.isEmpty() && !kb.action.isEmpty()) {
                parsedKeys.append(kb);
            }
        } else if (name == QLatin1String("StartupCommand")) {
            const QString cmd = xml.readElementText().trimmed();
            if (!cmd.isEmpty()) parsedStartup.append(cmd);
        }
    }

    if (xml.hasError()) {
        return false;
    }

    if (sawKeybinds) keybinds = parsedKeys;
    if (sawMenuItems) menuEntries = parsedMenu;
    if (sawMenuPlaces) menuPlaces = parsedMenuPlaces;
    startupCommands = parsedStartup;
    recentApps = parsedRecent;
    pinnedTrayIds = parsedPinnedTray;
    wallpaperPathsByOutput = parsedWallpaperOutputs;
    if (!parsedPanelWidgetOrder.isEmpty()) {
        const QStringList validOrder = {"menu", "workspaces", "tasks", "tray", "controlpanel", "clock"};
        QStringList normalized;
        for (const QString &id : parsedPanelWidgetOrder) {
            if (validOrder.contains(id) && !normalized.contains(id)) normalized.append(id);
        }
        for (const QString &id : validOrder) {
            if (!normalized.contains(id)) normalized.append(id);
        }
        panelWidgetOrder = normalized;
    }

    if (menuEntries.isEmpty() && !showDetectedApps) {
        menuEntries = {
            {"Konsole", "utilities-terminal", "exec:konsole"},
            {"X.OWM Setup", "preferences-system", "setup"}
        };
    }

    schemaVersion = kCurrentSchemaVersion;

    if (migratingFromLegacy) {
        save(targetPath);
    }

    return true;
}

bool XowmConfig::save(const QString &explicitPath) const {
    const QString targetPath = explicitPath.isEmpty() ? defaultPath() : explicitPath;
    const QFileInfo fi(targetPath);
    QDir().mkpath(fi.absolutePath());

    QSaveFile file(targetPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return false;
    }

    QXmlStreamWriter xml(&file);
    xml.setAutoFormatting(true);
    xml.setAutoFormattingIndent(4);
    xml.writeStartDocument();

    xml.writeStartElement("XOWM");
    xml.writeAttribute("version", QString::number(kCurrentSchemaVersion));

    xml.writeTextElement("Theme", theme);
    xml.writeTextElement("QtStyle", qtStyle);
    xml.writeTextElement("AccentColor", accentColor.name());
    xml.writeTextElement("SyncKdeGlobals", syncKdeGlobals ? "true" : "false");
    xml.writeTextElement("IconTheme", iconTheme);

    xml.writeStartElement("Font");
    xml.writeAttribute("family", fontFamily);
    xml.writeAttribute("size", QString::number(fontSize));
    xml.writeEndElement();

    xml.writeStartElement("Cursor");
    xml.writeAttribute("theme", cursorTheme);
    xml.writeAttribute("size", QString::number(cursorSize));
    xml.writeEndElement();

    xml.writeStartElement("UserProfile");
    xml.writeAttribute("name", userName);
    xml.writeAttribute("icon", userIcon);
    xml.writeEndElement();

    xml.writeTextElement("MenuHeader", menuHeader);
    xml.writeTextElement("ShowMenuSearch", showMenuSearch ? "true" : "false");
    xml.writeTextElement("ShowDetectedApps", showDetectedApps ? "true" : "false");
    xml.writeTextElement("MenuShowCategories", menuShowCategories ? "true" : "false");
    xml.writeTextElement("MenuShowRecent", menuShowRecent ? "true" : "false");
    xml.writeTextElement("MenuRecentLimit", QString::number(menuRecentLimit));
    xml.writeTextElement("ClockTimeFormat", clockTimeFormat);
    xml.writeTextElement("ClockDateFormat", clockDateFormat);
    xml.writeTextElement("ClockLayout", clockLayout);
    xml.writeTextElement("ClockShowDate", clockShowDate ? "true" : "false");
    xml.writeTextElement("ClockShowSeconds", clockShowSeconds ? "true" : "false");
    xml.writeTextElement("ClockUseAccentColor", clockUseAccentColor ? "true" : "false");
    xml.writeTextElement("ClockFontSize", QString::number(clockFontSize));
    xml.writeTextElement("ClockDateFontSize", QString::number(clockDateFontSize));
    xml.writeTextElement("CalendarShowWeekNumbers", calendarShowWeekNumbers ? "true" : "false");
    xml.writeTextElement("CalendarFirstDayOfWeek", QString::number(calendarFirstDayOfWeek));

    for (const QString &app : recentApps) {
        xml.writeTextElement("RecentApp", app);
    }

    xml.writeStartElement("Wallpaper");
    xml.writeAttribute("mode", wallpaperMode);
    xml.writeCharacters(wallpaperPath);
    xml.writeEndElement();
    for (auto it = wallpaperPathsByOutput.cbegin(); it != wallpaperPathsByOutput.cend(); ++it) {
        if (it.key().trimmed().isEmpty() || it.value().trimmed().isEmpty()) continue;
        xml.writeStartElement("WallpaperOutput");
        xml.writeAttribute("name", it.key());
        xml.writeCharacters(it.value());
        xml.writeEndElement();
    }

    xml.writeTextElement("ApplyDisplayScript", applyDisplayScript ? "true" : "false");
    xml.writeTextElement("DisplayPowerMode", displayPowerMode);
    xml.writeTextElement("ScreenSaverTimeoutSeconds", QString::number(screenSaverTimeoutSeconds));
    xml.writeTextElement("DpmsStandbySeconds", QString::number(dpmsStandbySeconds));
    xml.writeTextElement("DpmsSuspendSeconds", QString::number(dpmsSuspendSeconds));
    xml.writeTextElement("DpmsOffSeconds", QString::number(dpmsOffSeconds));

    xml.writeTextElement("PanelHeight", QString::number(panelHeight));
    xml.writeTextElement("PanelPosition", panelPosition);
    xml.writeTextElement("PanelAutoHide", panelAutoHide ? "true" : "false");
    for (const QString &id : panelWidgetOrder) {
        xml.writeTextElement("PanelWidget", id);
    }
    xml.writeTextElement("PanelItemSpacing", QString::number(panelItemSpacing));
    xml.writeTextElement("PanelShowSeparators", panelShowSeparators ? "true" : "false");
    xml.writeTextElement("PanelSeparatorWidth", QString::number(panelSeparatorWidth));
    xml.writeTextElement("ShowAllWorkspacesOnTaskbar", showAllWorkspacesOnTaskbar ? "true" : "false");
    xml.writeTextElement("TaskListMode", taskListMode);

    for (const QString &id : pinnedTrayIds) {
        xml.writeTextElement("PinnedTray", id);
    }

    xml.writeTextElement("Workspaces", QString::number(workspaces));
    xml.writeTextElement("FocusPolicy", focusPolicy);
    xml.writeTextElement("EdgeSnap", edgeSnap ? "true" : "false");
    xml.writeTextElement("RespectMotifHints", respectMotifHints ? "true" : "false");

    xml.writeStartElement("Notifications");
    xml.writeAttribute("enabled", notifEnabled ? "true" : "false");
    xml.writeAttribute("dnd", notifDnd ? "true" : "false");
    xml.writeAttribute("position", notifPosition);
    xml.writeAttribute("timeout", QString::number(notifTimeoutMs));
    xml.writeAttribute("maxVisible", QString::number(notifMaxVisible));
    xml.writeEndElement();

    for (const QString &cmd : startupCommands) {
        xml.writeTextElement("StartupCommand", cmd);
    }

    xml.writeStartElement("RootMenu");
    for (const auto &me : menuEntries) {
        xml.writeStartElement("MenuItem");
        xml.writeAttribute("label", me.label);
        if (!me.icon.isEmpty()) xml.writeAttribute("icon", me.icon);
        xml.writeCharacters(me.action);
        xml.writeEndElement();
    }
    xml.writeEndElement();

    xml.writeStartElement("MenuPlaces");
    for (const auto &place : menuPlaces) {
        xml.writeStartElement("Place");
        if (!place.label.isEmpty()) xml.writeAttribute("label", place.label);
        if (!place.icon.isEmpty()) xml.writeAttribute("icon", place.icon);
        xml.writeCharacters(place.action);
        xml.writeEndElement();
    }
    xml.writeEndElement();

    for (const auto &kb : keybinds) {
        xml.writeStartElement("Key");
        xml.writeAttribute("mask", kb.mask);
        xml.writeAttribute("key", kb.key);
        xml.writeCharacters(kb.action);
        xml.writeEndElement();
    }

    xml.writeEndElement();
    xml.writeEndDocument();

    return file.commit();
}
