#include "desktop/app_catalog.hpp"

#include <QDataStream>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QLocale>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QTextStream>
#include <algorithm>

namespace {

    constexpr quint32 kCacheMagic = 0x584F574Du; // "XOWM"
    constexpr quint32 kCacheVersion = 1;

    const QStringList kCategoryPriority = {
        "Accessories",
        "Development",
        "Games",
        "Graphics",
        "Internet",
        "Multimedia",
        "Office",
        "Settings",
        "System",
        "Other"
    };

    void computeDirSignature(const QStringList &dirs, QList<qint64> &mtimes, quint32 &fileCount) {
        mtimes.clear();
        fileCount = 0;

        for (const QString &dirPath : dirs) {
            const QFileInfo rootInfo(dirPath);
            mtimes.append(rootInfo.exists() ? rootInfo.lastModified().toMSecsSinceEpoch() : 0);
            if (!rootInfo.exists()) continue;

            QDirIterator dit(dirPath, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
            while (dit.hasNext()) {
                dit.next();
                mtimes.append(dit.fileInfo().lastModified().toMSecsSinceEpoch());
            }

            QDirIterator fit(dirPath, {"*.desktop"}, QDir::Files, QDirIterator::Subdirectories);
            while (fit.hasNext()) {
                fit.next();
                ++fileCount;
                mtimes.append(fit.fileInfo().lastModified().toMSecsSinceEpoch());
            }
        }
    }

    QString sanitizeExec(QString execCmd) {
        static const QRegularExpression reFieldCode("\\s+%[fFuUdDnNickvm]");
        static const QRegularExpression reLeadCode("%[fFuUdDnNickvm]\\s*");
        execCmd.remove(reFieldCode);
        execCmd.remove(reLeadCode);
        execCmd.replace("%%", "%");
        return execCmd.trimmed();
    }

    QString unescapeDesktopValue(const QString &value) {
        QString result;
        result.reserve(value.size());
        for (qsizetype i = 0; i < value.size(); ++i) {
            if (value.at(i) != '\\' || i + 1 >= value.size()) {
                result.append(value.at(i));
                continue;
            }
            const QChar escaped = value.at(++i);
            if (escaped == 's') result.append(' ');
            else if (escaped == 'n') result.append('\n');
            else if (escaped == 't') result.append('\t');
            else if (escaped == '\\') result.append('\\');
            else {
                result.append('\\');
                result.append(escaped);
            }
        }
        return result;
    }

    QString shellQuote(const QString &value) {
        QString escaped = value;
        escaped.replace('\'', "'\\''");
        return "'" + escaped + "'";
    }

    QString desktopIdFromPath(const QString &baseDir, const QString &filePath) {
        QString rel = QDir(baseDir).relativeFilePath(filePath);
        if (rel.startsWith("./")) rel.remove(0, 2);
        if (rel.endsWith(".desktop")) rel.chop(8);
        rel.replace('/', '-');
        return rel;
    }

    bool tryExecPasses(const QString &tryExec) {
        const QString trimmed = tryExec.trimmed();
        if (trimmed.isEmpty()) return true;
        if (trimmed.contains('/')) {
            const QFileInfo fi(trimmed);
            return fi.exists() && fi.isExecutable();
        }
        return !QStandardPaths::findExecutable(trimmed).isEmpty();
    }

} // namespace

QString AppCatalog::cacheFilePath() {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    return (base.isEmpty() ? (QDir::homePath() + "/.cache") : base) + "/xowm/apps.cache";
}

QStringList AppCatalog::xdgApplicationDirs() {
    QStringList rawDirs;

    const QString dataHome = qEnvironmentVariable("XDG_DATA_HOME");
    rawDirs.append((dataHome.isEmpty() ? (QDir::homePath() + "/.local/share") : dataHome) + "/applications");

    QString dataDirs = qEnvironmentVariable("XDG_DATA_DIRS");
    if (dataDirs.isEmpty()) {
        dataDirs = "/usr/local/share:/usr/share";
    }
    for (const QString &d : dataDirs.split(':', Qt::SkipEmptyParts)) {
        rawDirs.append(QDir::cleanPath(d) + "/applications");
    }
    rawDirs.append(QDir::homePath() + "/.local/share/flatpak/exports/share/applications");
    rawDirs.append("/var/lib/flatpak/exports/share/applications");
    rawDirs.append("/var/lib/snapd/desktop/applications");

    QStringList result;
    QSet<QString> seen;
    for (const QString &d : rawDirs) {
        const QString clean = QDir::cleanPath(d);
        if (seen.contains(clean)) continue;
        if (!QFileInfo(clean).isDir()) continue;
        seen.insert(clean);
        result.append(clean);
    }
    return result;
}

QString AppCatalog::mapCategory(const QStringList &rawCategories) {
    QSet<QString> cats;
    for (const QString &c : rawCategories) {
        const QString trimmed = c.trimmed();
        if (!trimmed.isEmpty()) cats.insert(trimmed);
    }

    auto hasAny = [&](std::initializer_list<const char *> list) {
        for (const char *item : list) {
            if (cats.contains(QLatin1String(item))) return true;
        }
        return false;
    };

    if (hasAny({"Development", "IDE", "Debugger", "RevisionControl", "WebDevelopment", "Building"})) {
        return "Development";
    }
    if (hasAny({"Game", "ActionGame", "AdventureGame", "ArcadeGame", "BoardGame", "CardGame",
                "Emulator", "RolePlaying", "Shooter", "Simulation", "SportsGame", "StrategyGame"})) {
        return "Games";
    }
    if (hasAny({"Network", "WebBrowser", "Email", "InstantMessaging", "Chat", "IRCClient",
                "FileTransfer", "P2P", "RemoteAccess"})) {
        return "Internet";
    }
    if (hasAny({"AudioVideo", "Audio", "Video", "Music", "Player", "Recorder",
                "AudioVideoEditing", "Mixer", "TV"})) {
        return "Multimedia";
    }
    if (hasAny({"Graphics", "2DGraphics", "3DGraphics", "RasterGraphics", "VectorGraphics",
                "Photography", "Viewer", "Scanning"})) {
        return "Graphics";
    }
    if (hasAny({"Office", "WordProcessor", "Spreadsheet", "Presentation", "Calendar",
                "ContactManagement", "Publishing", "Finance"})) {
        return "Office";
    }
    if (hasAny({"Settings", "DesktopSettings", "HardwareSettings", "Preferences"})) {
        return "Settings";
    }
    if (hasAny({"System", "TerminalEmulator", "FileManager", "Monitor", "Filesystem",
                "PackageManager", "Security"})) {
        return "System";
    }
    if (hasAny({"Utility", "Accessory", "TextEditor", "Archiving", "Compression",
                "Calculator", "Clock", "Accessibility"})) {
        return "Accessories";
    }
    return "Other";
}

void AppCatalog::load(bool forceRefresh, const QStringList &applicationDirs) {
    const QStringList dirs = applicationDirs.isEmpty() ? xdgApplicationDirs() : applicationDirs;
    if (!applicationDirs.isEmpty()) {
        scanDirectories(dirs);
        rebuildGroups();
        loaded_ = true;
        return;
    }
    QList<qint64> signature;
    quint32 fileCount = 0;
    computeDirSignature(dirs, signature, fileCount);

    if (!forceRefresh && loadCache(dirs, signature, fileCount)) {
        rebuildGroups();
        loaded_ = true;
        return;
    }

    scanDirectories(dirs);
    rebuildGroups();
    saveCache(dirs, signature, fileCount);
    loaded_ = true;
}

bool AppCatalog::loadCache(const QStringList &dirs, const QList<qint64> &signature, quint32 fileCount) {
    QFile f(cacheFilePath());
    if (!f.open(QIODevice::ReadOnly)) return false;

    QDataStream in(&f);
    in.setVersion(QDataStream::Qt_6_0);

    quint32 magic = 0;
    quint32 version = 0;
    QStringList cachedDirs;
    QList<qint64> cachedSig;
    quint32 cachedFileCount = 0;
    quint32 entryCount = 0;

    in >> magic >> version >> cachedDirs >> cachedSig >> cachedFileCount >> entryCount;
    if (in.status() != QDataStream::Ok) return false;
    if (magic != kCacheMagic || version != kCacheVersion) return false;
    if (cachedDirs != dirs || cachedSig != signature || cachedFileCount != fileCount) return false;
    if (entryCount > 5000) return false;

    QList<DesktopAppEntry> loaded;
    loaded.reserve(static_cast<qsizetype>(entryCount));
    for (quint32 i = 0; i < entryCount; ++i) {
        DesktopAppEntry e;
        in >> e.id >> e.name >> e.genericName >> e.comment >> e.icon
        >> e.execCmd >> e.category >> e.searchIndex >> e.isTerminal >> e.desktopPath;
        if (in.status() != QDataStream::Ok) return false;
        loaded.append(e);
    }

    entries_ = std::move(loaded);
    return true;
}

void AppCatalog::saveCache(const QStringList &dirs, const QList<qint64> &signature, quint32 fileCount) const {
    const QString path = cacheFilePath();
    QDir().mkpath(QFileInfo(path).absolutePath());

    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return;

    QDataStream out(&f);
    out.setVersion(QDataStream::Qt_6_0);

    out << kCacheMagic << kCacheVersion << dirs << signature << fileCount
    << static_cast<quint32>(entries_.size());

    for (const auto &e : entries_) {
        out << e.id << e.name << e.genericName << e.comment << e.icon
        << e.execCmd << e.category << e.searchIndex << e.isTerminal << e.desktopPath;
    }
    f.commit();
}

void AppCatalog::scanDirectories(const QStringList &dirs) {
    const QString fullLocale = QLocale::system().name();          // e.g. en_US
    const QString langOnly = fullLocale.section('_', 0, 0);       // e.g. en
    const QString keyNameFull = QString("Name[%1]=").arg(fullLocale);
    const QString keyNameLang = QString("Name[%1]=").arg(langOnly);

    QHash<QString, DesktopAppEntry> byId;

    // Iterate lowest-priority to highest-priority so ~/.local overrides /usr/share
    for (int i = dirs.size() - 1; i >= 0; --i) {
        const QString &dirPath = dirs[i];
        QDirIterator it(dirPath, {"*.desktop"}, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString filePath = it.next();
            const QString id = desktopIdFromPath(dirPath, filePath);

            QFile f(filePath);
            if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) continue;

            QString type, name, nameLang, nameFull, nameFallback, genericName, comment, keywords;
            QString iconName, execRaw, tryExec, categoriesRaw;
            bool inEntry = false;
            bool noDisplay = false;
            bool isTerminal = false;
            bool dbusActivatable = false;

            QTextStream ts(&f);
            while (!ts.atEnd()) {
                QString line = ts.readLine().trimmed();
                if (line.startsWith(QChar(0xfeff))) line.remove(0, 1);
                if (line.isEmpty() || line.startsWith('#')) continue;
                if (line.startsWith('[')) {
                    inEntry = (line == "[Desktop Entry]");
                    continue;
                }
                if (!inEntry) continue;

                if (line.startsWith("Type=")) {
                    type = line.mid(5).trimmed();
                } else if (line.startsWith("NoDisplay=", Qt::CaseInsensitive) ||
                           line.startsWith("Hidden=", Qt::CaseInsensitive)) {
                    const QString value = line.section('=', 1).trimmed();
                    if (value.compare("true", Qt::CaseInsensitive) == 0) noDisplay = true;
                } else if (line.startsWith("DBusActivatable=", Qt::CaseInsensitive)) {
                    dbusActivatable = line.section('=', 1).trimmed().compare(
                        "true", Qt::CaseInsensitive) == 0;
                } else if (line == "Terminal=true") {
                    isTerminal = true;
                } else if (line.startsWith("Name=")) {
                    name = unescapeDesktopValue(line.mid(5).trimmed());
                } else if (!fullLocale.isEmpty() && line.startsWith(keyNameFull)) {
                    nameFull = unescapeDesktopValue(line.mid(keyNameFull.size()).trimmed());
                } else if (!langOnly.isEmpty() && line.startsWith(keyNameLang)) {
                    nameLang = unescapeDesktopValue(line.mid(keyNameLang.size()).trimmed());
                } else if (line.startsWith("Name[") && nameFallback.isEmpty()) {
                    nameFallback = unescapeDesktopValue(line.section('=', 1).trimmed());
                } else if (line.startsWith("GenericName=") && genericName.isEmpty()) {
                    genericName = unescapeDesktopValue(line.mid(12).trimmed());
                } else if (line.startsWith("Comment=") && comment.isEmpty()) {
                    comment = unescapeDesktopValue(line.mid(8).trimmed());
                } else if (line.startsWith("Keywords=") && keywords.isEmpty()) {
                    keywords = unescapeDesktopValue(line.mid(9).trimmed());
                } else if (line.startsWith("Icon=") && iconName.isEmpty()) {
                    iconName = unescapeDesktopValue(line.mid(5).trimmed());
                } else if (line.startsWith("Exec=") && execRaw.isEmpty()) {
                    execRaw = unescapeDesktopValue(line.mid(5).trimmed());
                } else if (line.startsWith("TryExec=") && tryExec.isEmpty()) {
                    tryExec = unescapeDesktopValue(line.mid(8).trimmed());
                } else if (line.startsWith("Categories=") && categoriesRaw.isEmpty()) {
                    categoriesRaw = unescapeDesktopValue(line.mid(11).trimmed());
                }
            }

            if (noDisplay) {
                byId.remove(id);
                continue;
            }
            if (!type.isEmpty() && type != "Application") continue;

            const QString displayName = !nameFull.isEmpty() ? nameFull
            : (!nameLang.isEmpty() ? nameLang : (!name.isEmpty() ? name : nameFallback));
            QString cleanExec = sanitizeExec(execRaw);
            if (cleanExec.isEmpty() && dbusActivatable &&
                !QStandardPaths::findExecutable("gio").isEmpty()) {
                cleanExec = "gio launch " + shellQuote(filePath);
            }
            if (displayName.isEmpty() || cleanExec.isEmpty()) continue;
            if (!tryExecPasses(tryExec)) continue;

            DesktopAppEntry entry;
            entry.id = id;
            entry.name = displayName;
            entry.genericName = genericName;
            entry.comment = comment;
            entry.icon = iconName;
            entry.execCmd = cleanExec;
            entry.category = mapCategory(categoriesRaw.split(';', Qt::SkipEmptyParts));
            entry.searchIndex = QString("%1 %2 %3 %4 %5")
            .arg(displayName, genericName, comment, keywords, id)
            .toLower();
            entry.isTerminal = isTerminal;
            entry.desktopPath = filePath;

            byId.insert(id, entry);
        }
    }

    // Deduplicate identical display name + exec pairs while keeping sorted order
    entries_.clear();
    entries_.reserve(byId.size());
    QSet<QString> seenPairs;
    for (auto it = byId.constBegin(); it != byId.constEnd(); ++it) {
        const QString pairKey = it->name.toLower() + '\n' + it->execCmd;
        if (seenPairs.contains(pairKey)) continue;
        seenPairs.insert(pairKey);
        entries_.append(it.value());
    }

    std::sort(entries_.begin(), entries_.end(), [](const DesktopAppEntry &a, const DesktopAppEntry &b) {
        const int nameOrder = QString::localeAwareCompare(a.name, b.name);
        return nameOrder == 0 ? a.id < b.id : nameOrder < 0;
    });
}

void AppCatalog::rebuildGroups() {
    grouped_.clear();
    orderedCategories_.clear();

    for (const auto &e : entries_) {
        grouped_[e.category].append(e);
    }
    for (const QString &cat : kCategoryPriority) {
        if (grouped_.contains(cat) && !grouped_.value(cat).isEmpty()) {
            orderedCategories_.append(cat);
        }
    }
    for (auto it = grouped_.constBegin(); it != grouped_.constEnd(); ++it) {
        if (!orderedCategories_.contains(it.key()) && !it.value().isEmpty()) {
            orderedCategories_.append(it.key());
        }
    }
}
