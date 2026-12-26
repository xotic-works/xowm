#pragma once

#include <QObject>
#include <QPoint>
#include <QString>

class DBusMenuClient : public QObject {
    Q_OBJECT
public:
    explicit DBusMenuClient(QObject *parent = nullptr);

    void openMenu(const QString &service, const QString &menuPath,
                  const QPoint &globalPos, const QString &styleSheet,
                  int panelY, bool panelOnTop);

private:
    void fetchLayout(const QString &service, const QString &menuPath,
                     const QPoint &globalPos, const QString &styleSheet,
                     int panelY, bool panelOnTop);
    void sendClickEvent(const QString &service, const QString &menuPath, int itemId);
};
