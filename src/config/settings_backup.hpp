#pragma once

#include <QString>
#include <QStringList>

namespace SettingsBackup {

bool exportBundle(const QString &bundlePath, const QString &home = QString(),
                  QString *error = nullptr);
bool inspectBundle(const QString &bundlePath, QStringList *paths,
                   QString *error = nullptr);
bool restoreBundle(const QString &bundlePath, const QString &home = QString(),
                   const QString &cacheRoot = QString(), QString *snapshotPath = nullptr,
                   QString *error = nullptr);

} // namespace SettingsBackup
