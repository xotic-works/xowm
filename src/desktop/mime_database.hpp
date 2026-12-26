#pragma once

#include <QString>
#include <QStringList>
#include <QMap>

struct MimeApplication {
    QString desktopId;
    QString name;
};

namespace MimeDatabase {

bool rebuildUserCache(const QString &dataHome = QString(),
                      const QStringList &applicationDirs = QStringList(),
                      QString *error = nullptr);
QMap<QString, QList<MimeApplication>> applicationsByMimeType(
    const QStringList &applicationDirs = QStringList());
QString defaultApplication(const QString &mimeType, const QString &configHome = QString());
bool setDefaultApplication(const QString &mimeType, const QString &desktopId,
                           const QString &configHome = QString(), QString *error = nullptr);

} // namespace MimeDatabase
