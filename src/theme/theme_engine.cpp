#include "theme/theme_engine.hpp"

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QIcon>
#include <QPalette>
#include <QProcess>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QStyle>
#include <QStyleFactory>
#include <QTextStream>
#include <algorithm>

namespace {

    QString configBaseDir() {
        QString base = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
        if (base.isEmpty()) base = QDir::homePath() + "/.config";
        return base;
    }

    QStringList iconSearchRoots() {
        return {
            QDir::homePath() + "/.local/share/icons",
            QDir::homePath() + "/.icons",
            "/usr/local/share/icons",
            "/usr/share/icons"
        };
    }

    QStringList gtkThemeSearchRoots() {
        return {
            QDir::homePath() + "/.local/share/themes",
            QDir::homePath() + "/.themes",
            "/usr/local/share/themes",
            "/usr/share/themes"
        };
    }

    QStringList colorSchemeSearchRoots() {
        QString dataBase = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
        if (dataBase.isEmpty()) dataBase = QDir::homePath() + "/.local/share";
        return {
            dataBase + "/color-schemes",
            "/usr/local/share/color-schemes",
            "/usr/share/color-schemes"
        };
    }

    QString normalizeKey(const QString &s) {
        QString out;
        out.reserve(s.size());
        for (const QChar ch : s) {
            if (ch.isLetterOrNumber()) out.append(ch.toLower());
        }
        return out;
    }

    QColor parseColorValue(const QString &raw, const QColor &fallback) {
        const QString s = raw.trimmed();
        if (s.isEmpty()) return fallback;
        if (s.startsWith('#')) {
            const QColor c(s);
            return c.isValid() ? c : fallback;
        }
        const QStringList parts = s.split(',');
        if (parts.size() >= 3) {
            bool okR = false, okG = false, okB = false;
            const int r = parts[0].trimmed().toInt(&okR);
            const int g = parts[1].trimmed().toInt(&okG);
            const int b = parts[2].trimmed().toInt(&okB);
            if (okR && okG && okB &&
                r >= 0 && r <= 255 && g >= 0 && g <= 255 && b >= 0 && b <= 255) {
                return QColor(r, g, b);
                }
        }
        const QColor named(s);
        return named.isValid() ? named : fallback;
    }

    QString colorToCsv(const QColor &c) {
        return QString("%1,%2,%3").arg(c.red()).arg(c.green()).arg(c.blue());
    }

    void ensureBackup(const QString &srcPath, const QString &backupName) {
        if (backupName.isEmpty() || !QFileInfo::exists(srcPath)) return;
        const QString dir = ThemeEngine::cacheDir();
        const QString dst = dir + "/" + backupName;
        if (QFileInfo::exists(dst)) return;
        QDir().mkpath(dir);
        QFile::copy(srcPath, dst);
    }

    // Surgical INI document preserving comments, blank lines, ordering, and
    // raw comma-separated KDE values (no QSettings escaping).
    struct IniDoc {
        QStringList lines;

        bool load(const QString &path) {
            lines.clear();
            QFile f(path);
            if (!f.exists()) return true;
            if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
            QTextStream ts(&f);
            while (!ts.atEnd()) lines.append(ts.readLine());
            return true;
        }

        bool findGroup(const QString &group, int &startIdx, int &endIdx) const {
            const QString header = QString("[%1]").arg(group);
            startIdx = -1;
            endIdx = lines.size();
            for (int i = 0; i < lines.size(); ++i) {
                const QString t = lines[i].trimmed();
                if (t.startsWith('[') && t.endsWith(']')) {
                    if (startIdx != -1) {
                        endIdx = i;
                        return true;
                    }
                    if (t == header) startIdx = i;
                }
            }
            return startIdx != -1;
        }

        bool hasGroup(const QString &group) const {
            int s = -1, e = 0;
            return findGroup(group, s, e);
        }

        QString get(const QString &group, const QString &key, const QString &fallback = {}) const {
            int s = -1, e = 0;
            if (!findGroup(group, s, e)) return fallback;
            const QString prefix = key + '=';
            for (int i = s + 1; i < e; ++i) {
                if (lines[i].startsWith(prefix)) {
                    return lines[i].mid(prefix.size());
                }
            }
            return fallback;
        }

        QList<QPair<QString, QString>> entries(const QString &group) const {
            QList<QPair<QString, QString>> out;
            int s = -1, e = 0;
            if (!findGroup(group, s, e)) return out;
            for (int i = s + 1; i < e; ++i) {
                const QString &line = lines[i];
                const QString t = line.trimmed();
                if (t.isEmpty() || t.startsWith('#') || t.startsWith(';')) continue;
                const qsizetype eq = line.indexOf('=');
                if (eq > 0) {
                    out.append({line.left(eq), line.mid(eq + 1)});
                }
            }
            return out;
        }

        void set(const QString &group, const QString &key, const QString &value,
                 bool preserveFontTail = false) {
            int s = -1, e = lines.size();
            const QString prefix = key + '=';
            if (!findGroup(group, s, e)) {
                if (!lines.isEmpty() && !lines.last().trimmed().isEmpty()) {
                    lines.append(QString());
                }
                lines.append(QString("[%1]").arg(group));
                lines.append(prefix + value);
                return;
            }

            for (int i = s + 1; i < e; ++i) {
                if (lines[i].startsWith(prefix)) {
                    if (preserveFontTail) {
                        QStringList oldParts = lines[i].mid(prefix.size()).split(',');
                        const QStringList newParts = value.split(',');
                        if (oldParts.size() >= 2 && newParts.size() >= 2) {
                            oldParts[0] = newParts[0];
                            oldParts[1] = newParts[1];
                            lines[i] = prefix + oldParts.join(',');
                            return;
                        }
                    }
                    lines[i] = prefix + value;
                    return;
                }
            }

            int insertAt = e;
            while (insertAt > s + 1 && lines[insertAt - 1].trimmed().isEmpty()) {
                --insertAt;
            }
            lines.insert(insertAt, prefix + value);
                 }

                 void remove(const QString &group, const QString &key) {
                     int s = -1, e = 0;
                     if (!findGroup(group, s, e)) return;
                     const QString prefix = key + '=';
                     for (int i = e - 1; i > s; --i) {
                         if (lines[i].startsWith(prefix)) {
                             lines.removeAt(i);
                         }
                     }
                 }

                 bool saveAtomic(const QString &path, const QString &backupName = {}) const {
                     ensureBackup(path, backupName);
                     QDir().mkpath(QFileInfo(path).absolutePath());
                     QSaveFile out(path);
                     if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
                     QTextStream ts(&out);
                     for (const QString &line : lines) ts << line << '\n';
                     return out.commit();
                 }
    };

    bool updateXresourcesFile(const QString &path, const QString &cursorId, int cursorSize) {
        QStringList lines;
        if (QFileInfo::exists(path)) {
            QFile in(path);
            if (!in.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
            QTextStream ts(&in);
            while (!ts.atEnd()) lines.append(ts.readLine());
        }

        auto setRes = [&lines](const QString &key, const QString &val) {
            const QString prefix = key + ':';
            for (int i = 0; i < lines.size(); ++i) {
                if (lines[i].trimmed().startsWith(prefix)) {
                    lines[i] = QString("%1:\t%2").arg(key, val);
                    return;
                }
            }
            lines.append(QString("%1:\t%2").arg(key, val));
        };

        setRes("Xcursor.theme", cursorId);
        setRes("Xcursor.size", QString::number(cursorSize));

        ensureBackup(path, "Xresources.pre-xowm.bak");
        QDir().mkpath(QFileInfo(path).absolutePath());
        QSaveFile out(path);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
        QTextStream ts(&out);
        for (const QString &line : lines) ts << line << '\n';
        return out.commit();
    }

    bool gtkThemeExists(const QString &name) {
        if (name.isEmpty()) return false;
        for (const QString &root : gtkThemeSearchRoots()) {
            if (QDir(root + "/" + name).exists()) return true;
        }
        return false;
    }

    QString pickGtkThemeName(const QString &current, bool isDark) {
        if (isDark) {
            if (gtkThemeExists("Breeze-Dark")) return "Breeze-Dark";
            if (current.endsWith("-Light") && gtkThemeExists(current.left(current.size() - 6) + "-Dark")) {
                return current.left(current.size() - 6) + "-Dark";
            }
            if (gtkThemeExists(current)) return current;
            for (const QString &root : gtkThemeSearchRoots()) {
                const auto entries = QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
                for (const QString &e : entries) {
                    if (e.contains("Dark", Qt::CaseInsensitive)) return e;
                }
            }
        } else {
            if (gtkThemeExists("Breeze")) return "Breeze";
            if (current.endsWith("-Dark") && gtkThemeExists(current.left(current.size() - 5) + "-Light")) {
                return current.left(current.size() - 5) + "-Light";
            }
            if (gtkThemeExists(current)) return current;
        }
        return gtkThemeExists(current) ? current : QString();
    }

    bool syncKdeGlobalsFile(const XowmConfig &cfg, const ThemeEngine::ResolvedPalette &pal) {
        const QString path = configBaseDir() + "/kdeglobals";
        IniDoc doc;
        if (!doc.load(path)) return false;

        const auto schemeInfo = ThemeEngine::resolveColorScheme(cfg.theme);
        IniDoc baseScheme;
        if (!schemeInfo.filePath.isEmpty()) {
            baseScheme.load(schemeInfo.filePath);
        }

        const QStringList colorGroups = {
            "Colors:Button",
            "Colors:Complementary",
            "Colors:Header",
            "Colors:Header][Inactive",
            "Colors:Selection",
            "Colors:Tooltip",
            "Colors:View",
            "Colors:Window"
        };

        // Copy base scheme sections verbatim to purge stale RGB overrides.
        if (!schemeInfo.filePath.isEmpty()) {
            for (const QString &grp : colorGroups) {
                for (const auto &kv : baseScheme.entries(grp)) {
                    doc.set(grp, kv.first, kv.second);
                }
            }
            for (const auto &kv : baseScheme.entries("WM")) {
                doc.set("WM", kv.first, kv.second);
            }
            for (const auto &kv : baseScheme.entries("KDE")) {
                doc.set("KDE", kv.first, kv.second);
            }
        } else {
            // Fallback when no .colors file exists on disk
            doc.set("Colors:Window", "BackgroundNormal", colorToCsv(pal.bg));
            doc.set("Colors:Window", "BackgroundAlternate", colorToCsv(pal.bgAlt));
            doc.set("Colors:Window", "ForegroundNormal", colorToCsv(pal.fg));
            doc.set("Colors:Window", "ForegroundInactive", colorToCsv(pal.fgInactive));
            doc.set("Colors:View", "BackgroundNormal", colorToCsv(pal.viewBg));
            doc.set("Colors:View", "BackgroundAlternate", colorToCsv(pal.viewAlt));
            doc.set("Colors:View", "ForegroundNormal", colorToCsv(pal.fg));
            doc.set("Colors:Button", "BackgroundNormal", colorToCsv(pal.buttonBg));
            doc.set("Colors:Button", "ForegroundNormal", colorToCsv(pal.fg));
            doc.set("Colors:Header", "BackgroundNormal", colorToCsv(pal.headerBg));
            doc.set("Colors:Header", "ForegroundNormal", colorToCsv(pal.fg));
            doc.set("Colors:Header][Inactive", "BackgroundNormal", colorToCsv(pal.headerInactive));
            doc.set("Colors:Tooltip", "BackgroundNormal", colorToCsv(pal.tooltipBg));
            doc.set("Colors:Tooltip", "ForegroundNormal", colorToCsv(pal.fg));
            doc.set("WM", "activeBackground", colorToCsv(pal.wmActiveBg));
            doc.set("WM", "activeForeground", colorToCsv(pal.wmActiveFg));
            doc.set("WM", "inactiveBackground", colorToCsv(pal.wmInactiveBg));
            doc.set("WM", "inactiveForeground", colorToCsv(pal.wmInactiveFg));
        }

        // Apply unified accent across all active/focus/hover/selection slots.
        const QString accCsv = colorToCsv(pal.accent);
        const QString accAltCsv = colorToCsv(pal.accentAlt);
        const QString accFgCsv = colorToCsv(pal.accentFg);

        for (const QString &grp : colorGroups) {
            doc.set(grp, "DecorationFocus", accCsv);
            doc.set(grp, "DecorationHover", accCsv);
            if (grp == "Colors:Selection") {
                doc.set(grp, "BackgroundNormal", accCsv);
                doc.set(grp, "BackgroundAlternate", accAltCsv);
                doc.set(grp, "ForegroundNormal", accFgCsv);
                doc.set(grp, "ForegroundActive", accFgCsv);
            } else {
                doc.set(grp, "ForegroundActive", accCsv);
            }
        }

        // General metadata & fonts (preserve existing fixed monospace font).
        const QString fam = cfg.fontFamily.trimmed().isEmpty() ? "Sans Serif" : cfg.fontFamily.trimmed();
        const int fsz = qBound(7, cfg.fontSize, 24);
        const QString fontStr = QString("%1,%2,-1,5,400,0,0,0,0,0").arg(fam).arg(fsz);
        const QString smallFontStr = QString("%1,%2,-1,5,400,0,0,0,0,0").arg(fam).arg(qMax(7, fsz - 2));

        doc.set("General", "ColorScheme", pal.schemeId);
        doc.set("General", "AccentColor", accCsv);
        doc.set("General", "LastUsedCustomAccentColor", accCsv);
        doc.remove("General", "ColorSchemeHash");
        doc.set("General", "font", fontStr, true);
        doc.set("General", "menuFont", fontStr, true);
        doc.set("General", "toolBarFont", fontStr, true);
        doc.set("General", "smallestReadableFont", smallFontStr, true);
        doc.set("WM", "activeFont", fontStr, true);

        if (!cfg.iconTheme.trimmed().isEmpty()) {
            doc.set("Icons", "Theme", cfg.iconTheme.trimmed());
        }
        if (!cfg.qtStyle.trimmed().isEmpty()) {
            doc.set("KDE", "widgetStyle", cfg.qtStyle.trimmed());
        }

        return doc.saveAtomic(path, "kdeglobals.pre-xowm.bak");
    }

    bool syncCursorConfigs(const QString &cursorId, int cursorSize) {
        bool ok = true;

        // 1) ~/.config/kcminputrc
        {
            const QString path = configBaseDir() + "/kcminputrc";
            IniDoc doc;
            if (doc.load(path)) {
                doc.set("Mouse", "cursorTheme", cursorId);
                doc.set("Mouse", "cursorSize", QString::number(cursorSize));
                ok &= doc.saveAtomic(path, "kcminputrc.pre-xowm.bak");
            } else {
                ok = false;
            }
        }

        // 2) ~/.icons/default/index.theme
        {
            const QString path = QDir::homePath() + "/.icons/default/index.theme";
            IniDoc doc;
            if (doc.load(path)) {
                doc.set("Icon Theme", "Inherits", cursorId);
                ok &= doc.saveAtomic(path, "icons-default-index.theme.pre-xowm.bak");
            } else {
                ok = false;
            }
        }

        // 3) ~/.Xresources
        ok &= updateXresourcesFile(QDir::homePath() + "/.Xresources", cursorId, cursorSize);

        return ok;
    }

    bool syncGtk3Settings(const XowmConfig &cfg, const ThemeEngine::ResolvedPalette &pal,
                          const QString &cursorId, int cursorSize) {
        const QString path = configBaseDir() + "/gtk-3.0/settings.ini";
        IniDoc doc;
        if (!doc.load(path)) return false;

        const QString fam = cfg.fontFamily.trimmed().isEmpty() ? "Sans Serif" : cfg.fontFamily.trimmed();
        const int fsz = qBound(7, cfg.fontSize, 24);

        doc.set("Settings", "gtk-cursor-theme-name", cursorId);
        doc.set("Settings", "gtk-cursor-theme-size", QString::number(cursorSize));
        if (!cfg.iconTheme.trimmed().isEmpty()) {
            doc.set("Settings", "gtk-icon-theme-name", cfg.iconTheme.trimmed());
        }
        doc.set("Settings", "gtk-font-name", QString("%1 %2").arg(fam).arg(fsz));
        doc.set("Settings", "gtk-application-prefer-dark-theme", pal.isDark ? "1" : "0");

        const QString currentGtk = doc.get("Settings", "gtk-theme-name").trimmed();
        const QString nextGtk = pickGtkThemeName(currentGtk, pal.isDark);
        if (!nextGtk.isEmpty()) {
            doc.set("Settings", "gtk-theme-name", nextGtk);
        }

        return doc.saveAtomic(path, "gtk-3.0-settings.ini.pre-xowm.bak");
                          }

} // namespace

namespace ThemeEngine {

    QString cacheDir() {
        QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
        if (base.isEmpty()) base = QDir::homePath() + "/.cache";
        return base + "/xowm";
    }

    QColor contrastForeground(const QColor &bg) {
        const double lum = 0.299 * bg.redF() + 0.587 * bg.greenF() + 0.114 * bg.blueF();
        return (lum > 0.62) ? QColor("#232629") : QColor("#fcfcfc");
    }

    QColor blendColors(const QColor &a, const QColor &b, double ratioA) {
        const double t = qBound(0.0, ratioA, 1.0);
        const double u = 1.0 - t;
        return QColor(
            qRound(a.red() * t + b.red() * u),
                      qRound(a.green() * t + b.green() * u),
                      qRound(a.blue() * t + b.blue() * u)
        );
    }

    QList<ColorSchemeInfo> listColorSchemes() {
        QList<ColorSchemeInfo> out;
        QSet<QString> seenIds;

        for (const QString &rootPath : colorSchemeSearchRoots()) {
            QDir dir(rootPath);
            if (!dir.exists()) continue;
            const auto files = dir.entryInfoList({"*.colors"}, QDir::Files, QDir::Name);
            for (const QFileInfo &fi : files) {
                const QString id = fi.completeBaseName();
                if (seenIds.contains(id)) continue;
                seenIds.insert(id);

                IniDoc doc;
                if (!doc.load(fi.absoluteFilePath())) continue;

                ColorSchemeInfo info;
                info.id = id;
                info.name = doc.get("General", "Name", id).trimmed();
                if (info.name.isEmpty()) info.name = id;
                info.filePath = fi.absoluteFilePath();
                const QColor winBg = parseColorValue(
                    doc.get("Colors:Window", "BackgroundNormal"), QColor(32, 35, 38));
                info.isDark = (winBg.lightnessF() < 0.5f);
                out.append(info);
            }
        }

        std::sort(out.begin(), out.end(), [](const ColorSchemeInfo &a, const ColorSchemeInfo &b) {
            return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
        });
        return out;
    }

    ColorSchemeInfo resolveColorScheme(const QString &themeNameOrId) {
        const auto schemes = listColorSchemes();
        const QString raw = themeNameOrId.trimmed();
        const QString norm = normalizeKey(raw);

        if (!raw.isEmpty()) {
            for (const auto &sc : schemes) {
                if (sc.id.compare(raw, Qt::CaseInsensitive) == 0) return sc;
            }
            for (const auto &sc : schemes) {
                if (sc.name.compare(raw, Qt::CaseInsensitive) == 0) return sc;
            }
            for (const auto &sc : schemes) {
                if (normalizeKey(sc.id) == norm || normalizeKey(sc.name) == norm) return sc;
            }
        }

        if (norm == "breezelight") {
            return {"BreezeLight", "Breeze Light", QString(), false};
        }
        if (norm == "breezedark") {
            return {"BreezeDark", "Breeze Dark", QString(), true};
        }
        for (const auto &sc : schemes) {
            if (sc.id.compare("BreezeDark", Qt::CaseInsensitive) == 0) return sc;
        }
        for (const auto &sc : schemes) {
            if (sc.isDark) return sc;
        }
        if (!schemes.isEmpty()) return schemes.first();

        return {"BreezeDark", "Breeze Dark", QString(), true};
    }

    bool isDarkTheme(const XowmConfig &cfg) {
        return resolveColorScheme(cfg.theme).isDark;
    }

    QString resolveCursorThemeId(const QString &nameOrId) {
        const QString target = nameOrId.trimmed();
        if (target.isEmpty()) return "breeze_cursors";

        // Exact folder name match first
        for (const QString &root : iconSearchRoots()) {
            if (QDir(root + "/" + target + "/cursors").exists()) {
                return target;
            }
        }

        // Fallback: match display Name= inside index.theme
        for (const QString &root : iconSearchRoots()) {
            QDir dir(root);
            if (!dir.exists()) continue;
            const auto entries = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
            for (const QFileInfo &fi : entries) {
                if (!QDir(fi.absoluteFilePath() + "/cursors").exists()) continue;
                IniDoc doc;
                if (!doc.load(fi.absoluteFilePath() + "/index.theme")) continue;
                const QString display = doc.get("Icon Theme", "Name").trimmed();
                if (!display.isEmpty() && display.compare(target, Qt::CaseInsensitive) == 0) {
                    return fi.fileName();
                }
            }
        }
        return target;
    }

    ResolvedPalette resolvePalette(const XowmConfig &cfg) {
        const ColorSchemeInfo info = resolveColorScheme(cfg.theme);
        const bool dark = info.isDark;

        ResolvedPalette p;
        p.schemeId = info.id;
        p.schemeName = info.name;
        p.isDark = dark;

        // Exact BreezeDark / BreezeLight fallbacks
        if (dark) {
            p.bg             = QColor(32, 35, 38);
            p.bgAlt          = QColor(41, 44, 48);
            p.viewBg         = QColor(20, 22, 24);
            p.viewAlt        = QColor(29, 31, 34);
            p.headerBg       = QColor(41, 44, 48);
            p.headerInactive = QColor(32, 35, 38);
            p.buttonBg       = QColor(41, 44, 48);
            p.tooltipBg      = QColor(41, 44, 48);
            p.wmActiveBg     = QColor(39, 44, 49);
            p.wmInactiveBg   = QColor(32, 36, 40);
            p.fg             = QColor(252, 252, 252);
            p.fgInactive     = QColor(161, 169, 177);
            p.wmActiveFg     = QColor(252, 252, 252);
            p.wmInactiveFg   = QColor(161, 169, 177);
        } else {
            p.bg             = QColor(239, 240, 241);
            p.bgAlt          = QColor(227, 229, 231);
            p.viewBg         = QColor(252, 252, 252);
            p.viewAlt        = QColor(247, 247, 247);
            p.headerBg       = QColor(222, 224, 226);
            p.headerInactive = QColor(239, 240, 241);
            p.buttonBg       = QColor(252, 252, 252);
            p.tooltipBg      = QColor(247, 247, 247);
            p.wmActiveBg     = QColor(222, 224, 226);
            p.wmInactiveBg   = QColor(239, 240, 241);
            p.fg             = QColor(35, 38, 41);
            p.fgInactive     = QColor(112, 125, 138);
            p.wmActiveFg     = QColor(35, 38, 41);
            p.wmInactiveFg   = QColor(112, 125, 138);
        }
        p.negative = QColor(218, 68, 83);
        p.neutral  = QColor(246, 116, 0);
        p.positive = QColor(39, 174, 96);
        QColor schemeAccent(61, 174, 233);

        if (!info.filePath.isEmpty()) {
            IniDoc doc;
            if (doc.load(info.filePath)) {
                p.bg             = parseColorValue(doc.get("Colors:Window", "BackgroundNormal"), p.bg);
                p.bgAlt          = parseColorValue(doc.get("Colors:Window", "BackgroundAlternate"), p.bgAlt);
                p.fg             = parseColorValue(doc.get("Colors:Window", "ForegroundNormal"), p.fg);
                p.fgInactive     = parseColorValue(doc.get("Colors:Window", "ForegroundInactive"), p.fgInactive);
                p.negative       = parseColorValue(doc.get("Colors:Window", "ForegroundNegative"), p.negative);
                p.neutral        = parseColorValue(doc.get("Colors:Window", "ForegroundNeutral"), p.neutral);
                p.positive       = parseColorValue(doc.get("Colors:Window", "ForegroundPositive"), p.positive);

                p.viewBg         = parseColorValue(doc.get("Colors:View", "BackgroundNormal"), p.viewBg);
                p.viewAlt        = parseColorValue(doc.get("Colors:View", "BackgroundAlternate"), p.viewAlt);
                p.headerBg       = parseColorValue(doc.get("Colors:Header", "BackgroundNormal"), p.headerBg);
                p.headerInactive = parseColorValue(doc.get("Colors:Header][Inactive", "BackgroundNormal"), p.headerInactive);
                p.buttonBg       = parseColorValue(doc.get("Colors:Button", "BackgroundNormal"), p.buttonBg);
                p.tooltipBg      = parseColorValue(doc.get("Colors:Tooltip", "BackgroundNormal"), p.tooltipBg);

                p.wmActiveBg     = parseColorValue(doc.get("WM", "activeBackground"), p.wmActiveBg);
                p.wmActiveFg     = parseColorValue(doc.get("WM", "activeForeground"), p.wmActiveFg);
                p.wmInactiveBg   = parseColorValue(doc.get("WM", "inactiveBackground"), p.wmInactiveBg);
                p.wmInactiveFg   = parseColorValue(doc.get("WM", "inactiveForeground"), p.wmInactiveFg);

                schemeAccent = parseColorValue(doc.get("Colors:Selection", "BackgroundNormal"), schemeAccent);
            }
        }

        p.isDark = (p.bg.lightnessF() < 0.5f);
        p.accent = cfg.accentColor.isValid() ? cfg.accentColor : schemeAccent;
        p.accentAlt = blendColors(p.accent, p.bg, p.isDark ? 0.42 : 0.30);
        p.accentFg = contrastForeground(p.accent);
        p.border = blendColors(p.fg, p.bg, p.isDark ? 0.16 : 0.18);
        p.wallpaperBg = p.isDark ? blendColors(p.viewBg, Qt::black, 0.70)
        : blendColors(p.bgAlt, p.bg, 0.50);
        return p;
    }

    void applyQtRuntime(const XowmConfig &cfg, bool applyStyle) {
        QString iconTheme = cfg.iconTheme.trimmed();
        if (iconTheme.compare("breeze", Qt::CaseInsensitive) == 0 ||
            iconTheme.compare("breeze-dark", Qt::CaseInsensitive) == 0) {
            iconTheme = resolveColorScheme(cfg.theme).isDark ? "breeze-dark" : "breeze";
        }
        if (!iconTheme.isEmpty()) {
            QIcon::setThemeName(iconTheme);
        }

        auto *app = qobject_cast<QApplication *>(QCoreApplication::instance());
        if (!app) return;

        if (applyStyle && !cfg.qtStyle.trimmed().isEmpty()) {
            const QString desired = cfg.qtStyle.trimmed();
            const QString current = QApplication::style() ? QApplication::style()->objectName() : QString();
            if (current.compare(desired, Qt::CaseInsensitive) != 0) {
                for (const QString &k : QStyleFactory::keys()) {
                    if (k.compare(desired, Qt::CaseInsensitive) == 0) {
                        if (QStyle *st = QStyleFactory::create(k)) {
                            QApplication::setStyle(st);
                        }
                        break;
                    }
                }
            }
        }

        const QString fam = cfg.fontFamily.trimmed().isEmpty() ? "Sans Serif" : cfg.fontFamily.trimmed();
        QFont f(fam, qBound(7, cfg.fontSize, 24));
        QApplication::setFont(f);

        const ResolvedPalette pal = resolvePalette(cfg);
        QPalette qpal;
        qpal.setColor(QPalette::Window, pal.bg);
        qpal.setColor(QPalette::WindowText, pal.fg);
        qpal.setColor(QPalette::Base, pal.viewBg);
        qpal.setColor(QPalette::AlternateBase, pal.viewAlt);
        qpal.setColor(QPalette::ToolTipBase, pal.tooltipBg);
        qpal.setColor(QPalette::ToolTipText, pal.fg);
        qpal.setColor(QPalette::Text, pal.fg);
        qpal.setColor(QPalette::Button, pal.buttonBg);
        qpal.setColor(QPalette::ButtonText, pal.fg);
        qpal.setColor(QPalette::BrightText, pal.fg);
        qpal.setColor(QPalette::Link, pal.accent);
        qpal.setColor(QPalette::Highlight, pal.accent);
        qpal.setColor(QPalette::HighlightedText, pal.accentFg);
        qpal.setColor(QPalette::PlaceholderText, pal.fgInactive);

        qpal.setColor(QPalette::Disabled, QPalette::WindowText, pal.fgInactive);
        qpal.setColor(QPalette::Disabled, QPalette::Text, pal.fgInactive);
        qpal.setColor(QPalette::Disabled, QPalette::ButtonText, pal.fgInactive);
        QApplication::setPalette(qpal);
    }

    bool applyXcursorEnvAndXrdb(const XowmConfig &cfg, QString *outNote) {
        const QString cursorId = resolveCursorThemeId(cfg.cursorTheme);
        const int cursorSize = qBound(16, cfg.cursorSize, 64);

        // Ensure ~/.local/share/icons is always visible to libxcb-cursor / libXcursor.
        const QString existingPath = qEnvironmentVariable("XCURSOR_PATH");
        const QString defaultPath = QString("%1/.local/share/icons:%1/.icons:/usr/local/share/icons:/usr/share/icons:/usr/share/pixmaps")
        .arg(QDir::homePath());
        if (existingPath.isEmpty()) {
            qputenv("XCURSOR_PATH", defaultPath.toUtf8());
        } else if (!existingPath.contains(".local/share/icons")) {
            qputenv("XCURSOR_PATH", (QDir::homePath() + "/.local/share/icons:" + existingPath).toUtf8());
        }

        qputenv("XCURSOR_THEME", cursorId.toUtf8());
        qputenv("XCURSOR_SIZE", QByteArray::number(cursorSize));

        const QString xrdb = QStandardPaths::findExecutable("xrdb");
        if (xrdb.isEmpty()) {
            if (outNote) *outNote = "xrdb not found";
            return false;
        }

        QProcess proc;
        proc.start(xrdb, {"-merge"});
        if (!proc.waitForStarted(1000)) {
            if (outNote) *outNote = "failed to launch xrdb";
            return false;
        }
        const QByteArray payload = QString("Xcursor.theme: %1\nXcursor.size: %2\n")
        .arg(cursorId)
        .arg(cursorSize)
        .toUtf8();
        proc.write(payload);
        proc.closeWriteChannel();
        const bool finished = proc.waitForFinished(1500) && proc.exitCode() == 0;
        if (outNote) *outNote = finished ? "xrdb merged" : "xrdb merge failed";
        return finished;
    }

    void broadcastKGlobalSettingsChange() {
        const QString dbusSend = QStandardPaths::findExecutable("dbus-send");
        if (dbusSend.isEmpty()) return;

        // KGlobalSettings::ChangeType:
        // 0=PaletteChanged, 1=FontChanged, 2=StyleChanged, 4=IconChanged, 5=CursorChanged
        for (int t : {0, 1, 2, 4, 5}) {
            QProcess::startDetached(dbusSend, {
                "--session",
                "--type=signal",
                "/KGlobalSettings",
                "org.kde.KGlobalSettings.notifyChange",
                QString("int32:%1").arg(t),
                                    "int32:0"
            });
        }
    }

    bool syncDesktopSettings(const XowmConfig &cfg, QString *outNote) {
        const ResolvedPalette pal = resolvePalette(cfg);
        const QString cursorId = resolveCursorThemeId(cfg.cursorTheme);
        const int cursorSize = qBound(16, cfg.cursorSize, 64);

        QStringList okParts;
        QStringList failParts;

        if (syncKdeGlobalsFile(cfg, pal)) okParts.append("kdeglobals");
        else failParts.append("kdeglobals");

        if (syncCursorConfigs(cursorId, cursorSize)) okParts.append("cursor configs");
        else failParts.append("cursor configs");

        if (syncGtk3Settings(cfg, pal, cursorId, cursorSize)) okParts.append("gtk-3.0");
        else failParts.append("gtk-3.0");

        QString xrdbNote;
        if (applyXcursorEnvAndXrdb(cfg, &xrdbNote)) okParts.append("xrdb");
        else if (!xrdbNote.isEmpty()) failParts.append(xrdbNote);

        broadcastKGlobalSettingsChange();

        if (outNote) {
            QString msg;
            if (!okParts.isEmpty()) msg += "synced " + okParts.join(", ");
            if (!failParts.isEmpty()) {
                if (!msg.isEmpty()) msg += " | ";
                msg += "failed: " + failParts.join(", ");
            }
            *outNote = msg;
        }
        return failParts.isEmpty();
    }

} // namespace ThemeEngine
