#include "desktop/mime_database.hpp"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QMap>
#include <QSaveFile>
#include <QTextStream>
#include <QSet>
#include <algorithm>

namespace MimeDatabase {

namespace {

QString desktopId(const QString &baseDir, const QString &path) {
    QString relative = QDir(baseDir).relativeFilePath(path);
    if (relative.endsWith(".desktop")) relative.chop(8);
    relative.replace('/', '-');
    return relative + ".desktop";
}

bool readDesktopEntry(const QString &path, QStringList *mimeTypes, QString *name = nullptr) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return false;

    QTextStream stream(&file);
    bool inEntry = false;
    bool application = true;
    bool hidden = false;
    bool noDisplay = false;
    QString displayName;
    QString mimeValue;
    while (!stream.atEnd()) {
        const QString line = stream.readLine().trimmed();
        if (line.startsWith('[')) {
            inEntry = line == "[Desktop Entry]";
            continue;
        }
        if (!inEntry || line.isEmpty() || line.startsWith('#')) continue;
        const int equals = line.indexOf('=');
        if (equals < 0) continue;
        const QString key = line.left(equals);
        const QString value = line.mid(equals + 1);
        if (key == "Type") application = value == "Application";
        else if (key == "Hidden") hidden = value.compare("true", Qt::CaseInsensitive) == 0;
        else if (key == "NoDisplay") noDisplay = value.compare("true", Qt::CaseInsensitive) == 0;
        else if (key == "MimeType") mimeValue = value;
        else if (key == "Name" && displayName.isEmpty()) displayName = value;
    }

    if (!application || hidden || noDisplay) return false;
    *mimeTypes = mimeValue.split(';', Qt::SkipEmptyParts);
    if (name) *name = displayName;
    return true;
}

QString configHomePath(const QString &configHome) {
    if (!configHome.isEmpty()) return configHome;
    const QString configured = qEnvironmentVariable("XDG_CONFIG_HOME");
    return configured.isEmpty() ? QDir::homePath() + "/.config" : configured;
}

QMap<QString, QStringList> readMimeApps(const QString &path) {
    QMap<QString, QStringList> defaults;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return defaults;

    QTextStream in(&file);
    bool inDefaults = false;
    while (!in.atEnd()) {
        const QString line = in.readLine().trimmed();
        if (line.startsWith('[')) {
            inDefaults = line == "[Default Applications]";
            continue;
        }
        if (!inDefaults || line.isEmpty() || line.startsWith('#')) continue;
        const int equals = line.indexOf('=');
        if (equals <= 0) continue;
        defaults.insert(line.left(equals).trimmed(),
                        line.mid(equals + 1).split(';', Qt::SkipEmptyParts));
    }
    return defaults;
}

bool validMimeType(const QString &mimeType) {
    static const QRegularExpression mimePattern(
        QStringLiteral("^[A-Za-z0-9!#$&^_.+-]+/[A-Za-z0-9!#$&^_.+-]+$"));
    return mimePattern.match(mimeType).hasMatch();
}

} // namespace

bool rebuildUserCache(const QString &dataHome, const QStringList &applicationDirs, QString *error) {
    const QString resolvedDataHome = dataHome.isEmpty()
        ? (qEnvironmentVariable("XDG_DATA_HOME").isEmpty()
            ? QDir::homePath() + "/.local/share"
            : qEnvironmentVariable("XDG_DATA_HOME"))
        : dataHome;
    QStringList dirs = applicationDirs;
    if (dirs.isEmpty()) {
        dirs.append(resolvedDataHome + "/applications");
        QString systemDirs = qEnvironmentVariable("XDG_DATA_DIRS");
        if (systemDirs.isEmpty()) systemDirs = "/usr/local/share:/usr/share";
        for (const QString &dir : systemDirs.split(':', Qt::SkipEmptyParts)) {
            dirs.append(QDir::cleanPath(dir) + "/applications");
        }
    }

    QMap<QString, QStringList> associations;
    const QString cachePath = resolvedDataHome + "/applications/mimeinfo.cache";
    if (QFileInfo::exists(cachePath)) {
        QFile oldCache(cachePath);
        if (oldCache.open(QIODevice::ReadOnly | QIODevice::Text)) {
            QTextStream in(&oldCache);
            bool inMimeCache = false;
            while (!in.atEnd()) {
                const QString line = in.readLine().trimmed();
                if (line.startsWith('[')) {
                    inMimeCache = line == "[MIME Cache]";
                    continue;
                }
                if (!inMimeCache || line.isEmpty() || line.startsWith('#')) continue;
                const int equals = line.indexOf('=');
                if (equals <= 0) continue;
                const QString mime = line.left(equals);
                const QStringList values = line.mid(equals + 1).split(';', Qt::SkipEmptyParts);
                for (const QString &value : values) {
                    if (!associations[mime].contains(value)) associations[mime].append(value);
                }
            }
        }
    }

    QSet<QString> seenDesktopIds;
    for (const QString &dirPath : dirs) {
        QDir root(dirPath);
        if (!root.exists()) continue;
        QDirIterator entries(dirPath, {"*.desktop"}, QDir::Files, QDirIterator::Subdirectories);
        while (entries.hasNext()) {
            const QString path = entries.next();
            const QString id = desktopId(dirPath, path);
            if (seenDesktopIds.contains(id)) continue;
            seenDesktopIds.insert(id);

            QStringList mimeTypes;
            if (!readDesktopEntry(path, &mimeTypes)) continue;
            for (const QString &mime : mimeTypes) {
                if (!associations[mime].contains(id)) associations[mime].append(id);
            }
        }
    }

    if (!QDir().mkpath(QFileInfo(cachePath).absolutePath())) {
        if (error) *error = QString("Cannot create %1").arg(QFileInfo(cachePath).absolutePath());
        return false;
    }
    QSaveFile file(cachePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error) *error = file.errorString();
        return false;
    }
    QTextStream out(&file);
    out << "[MIME Cache]\n";
    for (auto it = associations.begin(); it != associations.end(); ++it) {
        it.value().removeDuplicates();
        out << it.key() << '=';
        for (const QString &desktop : it.value()) out << desktop << ';';
        out << '\n';
    }
    if (!file.commit()) {
        if (error) *error = file.errorString();
        return false;
    }
    return true;
}

QMap<QString, QList<MimeApplication>> applicationsByMimeType(const QStringList &applicationDirs) {
    QStringList dirs = applicationDirs;
    if (dirs.isEmpty()) {
        dirs.append(qEnvironmentVariable("XDG_DATA_HOME").isEmpty()
            ? QDir::homePath() + "/.local/share/applications"
            : qEnvironmentVariable("XDG_DATA_HOME") + "/applications");
        QString systemDirs = qEnvironmentVariable("XDG_DATA_DIRS");
        if (systemDirs.isEmpty()) systemDirs = "/usr/local/share:/usr/share";
        for (const QString &dir : systemDirs.split(':', Qt::SkipEmptyParts)) {
            dirs.append(QDir::cleanPath(dir) + "/applications");
        }
    }

    QMap<QString, QList<MimeApplication>> result;
    QSet<QString> seenDesktopIds;
    for (const QString &dirPath : dirs) {
        if (!QDir(dirPath).exists()) continue;
        QDirIterator entries(dirPath, {"*.desktop"}, QDir::Files, QDirIterator::Subdirectories);
        while (entries.hasNext()) {
            const QString path = entries.next();
            const QString id = desktopId(dirPath, path);
            if (seenDesktopIds.contains(id)) continue;
            seenDesktopIds.insert(id);

            QStringList mimeTypes;
            QString name;
            if (!readDesktopEntry(path, &mimeTypes, &name)) continue;
            const MimeApplication app{id, name.isEmpty() ? id : name};
            for (const QString &mime : mimeTypes) {
                if (!validMimeType(mime)) continue;
                auto &apps = result[mime];
                if (std::none_of(apps.cbegin(), apps.cend(), [&id](const MimeApplication &item) {
                    return item.desktopId == id;
                })) {
                    apps.append(app);
                }
            }
        }
    }
    return result;
}

QString defaultApplication(const QString &mimeType, const QString &configHome) {
    if (!validMimeType(mimeType)) return {};

    const QString configRoot = configHomePath(configHome);
    const QString dataHome = qEnvironmentVariable("XDG_DATA_HOME").isEmpty()
        ? QDir::homePath() + "/.local/share"
        : qEnvironmentVariable("XDG_DATA_HOME");
    QStringList paths{
        configRoot + "/kde-mimeapps.list",
        configRoot + "/mimeapps.list",
        dataHome + "/applications/kde-mimeapps.list",
        dataHome + "/applications/mimeapps.list"
    };
    QString dataDirs = qEnvironmentVariable("XDG_DATA_DIRS");
    if (dataDirs.isEmpty()) dataDirs = "/usr/local/share:/usr/share";
    for (const QString &dir : dataDirs.split(':', Qt::SkipEmptyParts)) {
        paths.append(QDir::cleanPath(dir) + "/applications/kde-mimeapps.list");
        paths.append(QDir::cleanPath(dir) + "/applications/mimeapps.list");
    }

    for (const QString &path : paths) {
        const QStringList candidates = readMimeApps(path).value(mimeType);
        for (const QString &candidate : candidates) {
            if (!candidate.isEmpty()) return candidate;
        }
    }
    return {};
}

bool setDefaultApplication(const QString &mimeType, const QString &desktopId,
                           const QString &configHome, QString *error) {
    if (!validMimeType(mimeType) || desktopId.trimmed().isEmpty() ||
        desktopId.contains('/') || desktopId.contains('\\') ||
        desktopId.contains(';') || desktopId.contains('=') ||
        desktopId.contains('\n') || desktopId.contains('\r') ||
        !desktopId.endsWith(".desktop")) {
        if (error) *error = "Invalid MIME type or desktop application ID.";
        return false;
    }

    const QString configRoot = configHomePath(configHome);
    const QString kdePath = configRoot + "/kde-mimeapps.list";
    const QString path = QFileInfo::exists(kdePath) ? kdePath : configRoot + "/mimeapps.list";
    QStringList lines;
    QFile existing(path);
    if (existing.exists()) {
        if (!existing.open(QIODevice::ReadOnly | QIODevice::Text)) {
            if (error) *error = existing.errorString();
            return false;
        }
        QTextStream in(&existing);
        while (!in.atEnd()) lines.append(in.readLine());
    }

    static const QRegularExpression keyPattern(
        QStringLiteral("^\\s*([^=]+?)\\s*=.*$"));
    bool inDefaults = false;
    bool foundSection = false;
    bool inserted = false;
    QStringList updated;
    updated.reserve(lines.size() + 2);
    for (const QString &line : lines) {
        const QString trimmed = line.trimmed();
        if (trimmed.startsWith('[')) {
            if (inDefaults && !inserted) {
                updated.append(mimeType + "=" + desktopId + ";");
                inserted = true;
            }
            inDefaults = trimmed == "[Default Applications]";
            foundSection |= inDefaults;
            updated.append(line);
            continue;
        }
        if (inDefaults) {
            const auto match = keyPattern.match(line);
            if (match.hasMatch() && match.captured(1).trimmed() == mimeType) {
                if (!inserted) {
                    updated.append(mimeType + "=" + desktopId + ";");
                    inserted = true;
                }
                continue;
            }
        }
        updated.append(line);
    }

    if (!foundSection) {
        if (!updated.isEmpty() && !updated.constLast().trimmed().isEmpty()) updated.append(QString());
        updated.append("[Default Applications]");
        updated.append(mimeType + "=" + desktopId + ";");
    } else if (!inserted) {
        updated.append(mimeType + "=" + desktopId + ";");
    }

    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        if (error) *error = "Cannot create " + QFileInfo(path).absolutePath();
        return false;
    }
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error) *error = output.errorString();
        return false;
    }
    QTextStream out(&output);
    for (const QString &line : updated) out << line << '\n';
    if (!output.commit()) {
        if (error) *error = output.errorString();
        return false;
    }
    return true;
}

} // namespace MimeDatabase
