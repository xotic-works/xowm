#pragma once

#include <QColor>
#include <QList>
#include <QString>
#include <QStringList>

#include "config/config.hpp"

namespace ThemeEngine {

    struct ColorSchemeInfo {
        QString id;        // File basename without .colors (e.g. "BreezeDark")
        QString name;      // [General] Name= (e.g. "Breeze Dark")
        QString filePath;  // Full path to .colors file
        bool isDark = true;
    };

    struct ResolvedPalette {
        QString schemeId;
        QString schemeName;
        bool isDark = true;

        // Neutral surfaces from base .colors scheme
        QColor bg;             // [Colors:Window] BackgroundNormal
        QColor bgAlt;          // [Colors:Window] BackgroundAlternate
        QColor viewBg;         // [Colors:View] BackgroundNormal
        QColor viewAlt;        // [Colors:View] BackgroundAlternate
        QColor headerBg;       // [Colors:Header] BackgroundNormal
        QColor headerInactive; // [Colors:Header][Inactive] BackgroundNormal
        QColor buttonBg;       // [Colors:Button] BackgroundNormal
        QColor tooltipBg;      // [Colors:Tooltip] BackgroundNormal
        QColor wmActiveBg;     // [WM] activeBackground
        QColor wmInactiveBg;   // [WM] inactiveBackground
        QColor border;         // Subtle derived neutral border

        // Foregrounds
        QColor fg;             // [Colors:Window] ForegroundNormal
        QColor fgInactive;     // [Colors:Window] ForegroundInactive
        QColor wmActiveFg;     // [WM] activeForeground
        QColor wmInactiveFg;   // [WM] inactiveForeground
        QColor negative;       // [Colors:Window] ForegroundNegative
        QColor neutral;        // [Colors:Window] ForegroundNeutral
        QColor positive;       // [Colors:Window] ForegroundPositive

        // Single source-of-truth accent
        QColor accent;         // cfg.accentColor (or scheme default if invalid)
        QColor accentAlt;      // Blended selection/hover surface
        QColor accentFg;       // Readable foreground on top of accent
        QColor wallpaperBg;    // Solid fallback desktop background
    };

    QString cacheDir();
    QColor contrastForeground(const QColor &bg);
    QColor blendColors(const QColor &a, const QColor &b, double ratioA);

    QList<ColorSchemeInfo> listColorSchemes();
    ColorSchemeInfo resolveColorScheme(const QString &themeNameOrId);
    bool isDarkTheme(const XowmConfig &cfg);
    QString resolveCursorThemeId(const QString &nameOrId);
    ResolvedPalette resolvePalette(const XowmConfig &cfg);

    // Apply font, icon theme, widget style, and QPalette to the running Qt app.
    void applyQtRuntime(const XowmConfig &cfg, bool applyStyle = true);

    // Sync ~/.config/kdeglobals (full [Colors:*]/[WM] + fonts + LastUsedCustomAccentColor,
    // removing stale ColorSchemeHash), ~/.config/kcminputrc, ~/.icons/default/index.theme,
    // ~/.Xresources (+ xrdb -merge), and ~/.config/gtk-3.0/settings.ini, then broadcast
    // org.kde.KGlobalSettings.notifyChange signals via dbus-send.
    bool syncDesktopSettings(const XowmConfig &cfg, QString *outNote = nullptr);

    // Push XCURSOR_THEME, XCURSOR_SIZE, and XCURSOR_PATH into process env and merge
    // Xcursor.theme / Xcursor.size into the live X11 RESOURCE_MANAGER via xrdb.
    bool applyXcursorEnvAndXrdb(const XowmConfig &cfg, QString *outNote = nullptr);

    // Broadcast org.kde.KGlobalSettings.notifyChange signals via dbus-send if present.
    void broadcastKGlobalSettingsChange();

} // namespace ThemeEngine
