#pragma once

#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

struct DesktopAppEntry {
    QString id;           // XDG desktop ID (without .desktop suffix)
    QString name;
    QString genericName;
    QString comment;
    QString icon;
    QString execCmd;      // sanitized Exec= without field codes
    QString category;     // canonical menu category
    QString searchIndex;  // pre-lowercased searchable text
    bool isTerminal = false;
    QString desktopPath;
};

class AppCatalog {
public:
    AppCatalog() = default;

    // Loads from ~/.cache/xowm/apps.cache when valid; otherwise scans XDG dirs.
    void load(bool forceRefresh = false, const QStringList &applicationDirs = QStringList());

    bool isLoaded() const { return loaded_; }
    const QList<DesktopAppEntry> &entries() const { return entries_; }
    const QMap<QString, QList<DesktopAppEntry>> &grouped() const { return grouped_; }
    const QStringList &categoryOrder() const { return orderedCategories_; }

    static QString cacheFilePath();
    static QStringList xdgApplicationDirs();
    static QString mapCategory(const QStringList &rawCategories);

private:
    bool loadCache(const QStringList &dirs, const QList<qint64> &signature, quint32 fileCount);
    void saveCache(const QStringList &dirs, const QList<qint64> &signature, quint32 fileCount) const;
    void scanDirectories(const QStringList &dirs);
    void rebuildGroups();

    bool loaded_ = false;
    QList<DesktopAppEntry> entries_;
    QMap<QString, QList<DesktopAppEntry>> grouped_;
    QStringList orderedCategories_;
};
