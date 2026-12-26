#include "config/settings_backup.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QXmlStreamReader>
#include <QUuid>
#include <QSet>

namespace SettingsBackup {

namespace {

constexpr int kBundleVersion = 1;
constexpr qint64 kMaxFileBytes = 8 * 1024 * 1024;
constexpr qint64 kMaxBundleBytes = 64 * 1024 * 1024;

const QStringList &allowedPaths() {
    static const QStringList paths{
        ".xowmrc",
        ".config/mimeapps.list",
        ".config/kde-mimeapps.list",
        ".config/kdeglobals",
        ".config/kcminputrc",
        ".icons/default/index.theme",
        ".Xresources",
        ".config/gtk-3.0/settings.ini"
    };
    return paths;
}

QString resolvedHome(const QString &home) {
    const QString path = home.isEmpty() ? QDir::homePath() : home;
    const QString canonical = QFileInfo(path).canonicalFilePath();
    return canonical.isEmpty() ? QDir::cleanPath(QFileInfo(path).absoluteFilePath()) : canonical;
}

QString cacheDirectory(const QString &root) {
    if (!root.isEmpty()) return QDir(root).filePath("xowm/restore-backups");
    QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    if (base.isEmpty()) base = QDir::homePath() + "/.cache";
    return base + "/xowm/restore-backups";
}

bool pathIsWithin(const QString &root, const QString &path) {
    const QString prefix = root.endsWith('/') ? root : root + '/';
    return path == root || path.startsWith(prefix);
}

bool safeTarget(const QString &root, const QString &relative, QString *target, QString *error) {
    if (!allowedPaths().contains(relative)) {
        if (error) *error = "The bundle contains a path outside the X.OWM settings allowlist.";
        return false;
    }

    const QString absolute = QDir::cleanPath(QDir(root).filePath(relative));
    if (!pathIsWithin(root, absolute)) {
        if (error) *error = "The settings path resolves outside the user's home directory.";
        return false;
    }

    QString current = root;
    const QStringList components = relative.split('/');
    for (int i = 0; i < components.size() - 1; ++i) {
        current = QDir(current).filePath(components.at(i));
        const QFileInfo dirInfo(current);
        if (!dirInfo.exists()) continue;
        const QString canonical = dirInfo.canonicalFilePath();
        if (canonical.isEmpty() || !pathIsWithin(root, canonical)) {
            if (error) *error = "A settings directory resolves outside the user's home directory.";
            return false;
        }
    }

    const QFileInfo fileInfo(absolute);
    if (fileInfo.isSymLink()) {
        if (error) *error = "Refusing to overwrite a symbolic link at " + relative;
        return false;
    }
    if (target) *target = absolute;
    return true;
}

QJsonObject captureFile(const QString &relative, const QString &home, QString *error) {
    QString target;
    if (!safeTarget(home, relative, &target, error)) return {};

    const QFileInfo info(target);
    QJsonObject entry;
    entry.insert("path", relative);
    entry.insert("present", info.exists());
    if (!info.exists()) {
        entry.insert("data", QString());
        entry.insert("sha256", QString());
        return entry;
    }
    if (!info.isFile() || info.size() > kMaxFileBytes) {
        if (error) *error = "Cannot back up non-regular or oversized settings file: " + relative;
        return {};
    }

    QFile file(target);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = "Cannot read " + relative + ": " + file.errorString();
        return {};
    }
    const QByteArray contents = file.readAll();
    entry.insert("data", QString::fromLatin1(contents.toBase64()));
    entry.insert("sha256", QString::fromLatin1(
        QCryptographicHash::hash(contents, QCryptographicHash::Sha256).toHex()));
    return entry;
}

bool writeBundle(const QString &bundlePath, const QString &home, QString *error) {
    QJsonArray entries;
    for (const QString &relative : allowedPaths()) {
        const QJsonObject entry = captureFile(relative, home, error);
        if (entry.isEmpty()) return false;
        entries.append(entry);
    }

    QJsonObject root;
    root.insert("format", "xowm-settings-backup");
    root.insert("version", kBundleVersion);
    root.insert("files", entries);
    const QByteArray data = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (data.size() > kMaxBundleBytes) {
        if (error) *error = "The settings files exceed the supported bundle size.";
        return false;
    }

    QSaveFile file(bundlePath);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) *error = file.errorString();
        return false;
    }
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    if (file.write(data) != data.size()) {
        if (error) *error = file.errorString();
        return false;
    }
    if (!file.commit()) {
        if (error) *error = file.errorString();
        return false;
    }
    return true;
}

bool readBundle(const QString &bundlePath, QJsonArray *entries, QString *error) {
    QFile file(bundlePath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = file.errorString();
        return false;
    }
    if (file.size() > kMaxBundleBytes) {
        if (error) *error = "The settings bundle is larger than the supported size limit.";
        return false;
    }
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error) *error = "The settings bundle is not valid JSON.";
        return false;
    }
    const QJsonObject root = document.object();
    if (root.value("format").toString() != "xowm-settings-backup" ||
        root.value("version").toInt() != kBundleVersion ||
        !root.value("files").isArray()) {
        if (error) *error = "The settings bundle format or version is unsupported.";
        return false;
    }

    const QJsonArray bundleEntries = root.value("files").toArray();
    QSet<QString> seen;
    QSet<QString> expected;
    for (const QString &path : allowedPaths()) expected.insert(path);
    qint64 totalBytes = 0;
    for (const QJsonValue &value : bundleEntries) {
        if (!value.isObject()) {
            if (error) *error = "The settings bundle contains a malformed file entry.";
            return false;
        }
        const QJsonObject entry = value.toObject();
        const QString relative = entry.value("path").toString();
        if (!expected.contains(relative) || seen.contains(relative)) {
            if (error) *error = "The settings bundle contains an unknown or duplicate path.";
            return false;
        }
        seen.insert(relative);
        if (!entry.value("present").isBool() || !entry.value("data").isString() ||
            !entry.value("sha256").isString()) {
            if (error) *error = "The settings bundle contains invalid file metadata.";
            return false;
        }
        const QByteArray encoded = entry.value("data").toString().toLatin1();
        const QByteArray contents = QByteArray::fromBase64(encoded);
        if (contents.toBase64() != encoded || contents.size() > kMaxFileBytes) {
            if (error) *error = "The settings bundle contains invalid or oversized file data.";
            return false;
        }
        if (entry.value("present").toBool()) {
            totalBytes += contents.size();
            if (totalBytes > kMaxBundleBytes) {
                if (error) *error = "The settings bundle exceeds the supported total data size.";
                return false;
            }
            const QString digest = QString::fromLatin1(
                QCryptographicHash::hash(contents, QCryptographicHash::Sha256).toHex());
            if (entry.value("sha256").toString() != digest) {
                if (error) *error = "The settings bundle failed its integrity check.";
                return false;
            }
            if (relative == ".xowmrc") {
                QXmlStreamReader xml(contents);
                bool sawRoot = false;
                while (!xml.atEnd()) {
                    xml.readNext();
                    if (xml.isStartElement() && !sawRoot) {
                        sawRoot = true;
                        if (xml.name() != QLatin1String("XOWM")) {
                            if (error) *error = "The bundle's .xowmrc has an unexpected document root.";
                            return false;
                        }
                    }
                }
                if (xml.hasError() || !sawRoot) {
                    if (error) *error = "The bundle's .xowmrc is not valid XML.";
                    return false;
                }
            }
        } else if (!contents.isEmpty() || !entry.value("sha256").toString().isEmpty()) {
            if (error) *error = "An absent settings file must not contain data.";
            return false;
        }
    }
    if (seen.size() != expected.size()) {
        if (error) *error = "The settings bundle is incomplete.";
        return false;
    }
    if (entries) *entries = bundleEntries;
    return true;
}

bool applyEntries(const QJsonArray &entries, const QString &home, QString *error) {
    const QString root = resolvedHome(home);
    for (const QJsonValue &value : entries) {
        const QJsonObject entry = value.toObject();
        const QString relative = entry.value("path").toString();
        QString target;
        if (!safeTarget(root, relative, &target, error)) return false;
        if (!entry.value("present").toBool()) {
            if (QFileInfo::exists(target) && !QFile::remove(target)) {
                if (error) *error = "Cannot remove " + relative + " while restoring its backed-up absent state.";
                return false;
            }
            continue;
        }
        if (!QDir().mkpath(QFileInfo(target).absolutePath())) {
            if (error) *error = "Cannot create the directory for " + relative;
            return false;
        }

        const QByteArray contents = QByteArray::fromBase64(entry.value("data").toString().toLatin1());
        QSaveFile output(target);
        if (!output.open(QIODevice::WriteOnly)) {
            if (error) *error = "Cannot write " + relative + ": " + output.errorString();
            return false;
        }
        const QFileInfo oldInfo(target);
        const QFileDevice::Permissions permissions = oldInfo.exists()
            ? oldInfo.permissions()
            : (QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        output.setPermissions(permissions);
        if (output.write(contents) != contents.size() || !output.commit()) {
            if (error) *error = "Cannot restore " + relative + ": " + output.errorString();
            return false;
        }
    }
    return true;
}

} // namespace

bool exportBundle(const QString &bundlePath, const QString &home, QString *error) {
    const QString root = resolvedHome(home);
    const QString destination = QDir::cleanPath(QFileInfo(bundlePath).absoluteFilePath());
    for (const QString &relative : allowedPaths()) {
        if (destination == QDir::cleanPath(QDir(root).filePath(relative))) {
            if (error) *error = "Choose a separate file for the backup bundle, not a settings file.";
            return false;
        }
    }
    return writeBundle(bundlePath, root, error);
}

bool inspectBundle(const QString &bundlePath, QStringList *paths, QString *error) {
    QJsonArray entries;
    if (!readBundle(bundlePath, &entries, error)) return false;
    if (paths) {
        paths->clear();
        for (const QJsonValue &value : entries) {
            const QJsonObject entry = value.toObject();
            paths->append(QString("%1%2")
                .arg(entry.value("present").toBool() ? "" : "(will remain absent) ")
                .arg(entry.value("path").toString()));
        }
    }
    return true;
}

bool restoreBundle(const QString &bundlePath, const QString &home,
                   const QString &cacheRoot, QString *snapshotPath, QString *error) {
    QJsonArray entries;
    if (!readBundle(bundlePath, &entries, error)) return false;
    const QString root = resolvedHome(home);

    for (const QJsonValue &value : entries) {
        QString ignored;
        if (!safeTarget(root, value.toObject().value("path").toString(), nullptr, &ignored)) {
            if (error) *error = ignored;
            return false;
        }
    }

    const QString snapshotDir = cacheDirectory(cacheRoot);
    if (!QDir().mkpath(snapshotDir)) {
        if (error) *error = "Cannot create a safety snapshot directory at " + snapshotDir;
        return false;
    }
    const QString snapshot = QDir(snapshotDir).filePath(
        "xowm-before-restore-" +
        QDateTime::currentDateTimeUtc().toString("yyyyMMddTHHmmsszzzZ") + "-" +
        QUuid::createUuid().toString(QUuid::WithoutBraces) + ".xowmbackup");
    if (!writeBundle(snapshot, root, error)) return false;
    if (snapshotPath) *snapshotPath = snapshot;

    if (!applyEntries(entries, root, error)) {
        if (error) *error += "\nA pre-restore safety bundle was saved at " + snapshot;
        return false;
    }
    return true;
}

} // namespace SettingsBackup
