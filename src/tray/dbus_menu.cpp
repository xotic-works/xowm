#include "tray/dbus_menu.hpp"

#include <QAction>
#include <QByteArray>
#include <QDateTime>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusVariant>
#include <QGuiApplication>
#include <QIcon>
#include <QList>
#include <QMenu>
#include <QPixmap>
#include <QScreen>
#include <QVariantMap>
#include <functional>

namespace {

    constexpr const char *kDBusMenuIface = "com.canonical.dbusmenu";
    constexpr int kMaxMenuDepth = 6;
    constexpr int kCallTimeoutMs = 2000;

    QVariant unwrapVariant(const QVariant &v) {
        if (v.metaType() == QMetaType::fromType<QDBusVariant>()) {
            return v.value<QDBusVariant>().variant();
        }
        return v;
    }

    QString formatMenuLabel(QString raw) {
        raw.replace('&', "&&");
        raw.replace("__", "\x01");
        raw.remove('_');
        raw.replace('\x01', '_');
        return raw;
    }

    struct MenuNode {
        int id = 0;
        QString label;
        bool visible = true;
        bool enabled = true;
        bool isSeparator = false;
        bool hasSubmenu = false;
        QString toggleType;   // "checkmark" | "radio" | ""
        int toggleState = -1; // 0 = off, 1 = on
        QString iconName;
        QByteArray iconData;
        QList<MenuNode> children;
    };

    bool parseMenuNode(const QVariant &rawVar, MenuNode &out, int depth) {
        if (depth > kMaxMenuDepth) return false;
        const QVariant unwrapped = unwrapVariant(rawVar);
        if (unwrapped.metaType() != QMetaType::fromType<QDBusArgument>()) return false;

        const auto arg = unwrapped.value<QDBusArgument>();
        if (arg.currentType() != QDBusArgument::StructureType) return false;

        qint32 id = 0;
        QVariantMap props;
        QList<QVariant> childVars;

        arg.beginStructure();
        arg >> id >> props >> childVars;
        arg.endStructure();

        out.id = id;
        if (props.contains("label")) {
            out.label = formatMenuLabel(unwrapVariant(props.value("label")).toString());
        }
        if (props.contains("visible")) {
            out.visible = unwrapVariant(props.value("visible")).toBool();
        }
        if (props.contains("enabled")) {
            out.enabled = unwrapVariant(props.value("enabled")).toBool();
        }
        if (props.contains("type")) {
            out.isSeparator = (unwrapVariant(props.value("type")).toString() == "separator");
        }
        if (props.contains("children-display")) {
            out.hasSubmenu = (unwrapVariant(props.value("children-display")).toString() == "submenu");
        }
        if (props.contains("toggle-type")) {
            out.toggleType = unwrapVariant(props.value("toggle-type")).toString();
        }
        if (props.contains("toggle-state")) {
            out.toggleState = unwrapVariant(props.value("toggle-state")).toInt();
        }
        if (props.contains("icon-name")) {
            out.iconName = unwrapVariant(props.value("icon-name")).toString();
        }
        if (props.contains("icon-data")) {
            out.iconData = unwrapVariant(props.value("icon-data")).toByteArray();
        }

        for (const QVariant &cv : childVars) {
            MenuNode child;
            if (parseMenuNode(cv, child, depth + 1)) {
                out.children.append(std::move(child));
            }
        }
        return true;
    }

    QIcon resolveMenuIcon(const MenuNode &node) {
        if (!node.iconData.isEmpty()) {
            QPixmap px;
            if (px.loadFromData(node.iconData)) {
                return QIcon(px);
            }
        }
        if (!node.iconName.isEmpty()) {
            return QIcon::fromTheme(node.iconName);
        }
        return {};
    }

    void populateQMenu(QMenu *target, const QList<MenuNode> &nodes,
                       const std::function<void(int)> &onClick) {
        bool lastWasSep = true;
        for (const MenuNode &node : nodes) {
            if (!node.visible) continue;
            if (node.isSeparator) {
                if (!lastWasSep) {
                    target->addSeparator();
                    lastWasSep = true;
                }
                continue;
            }

            if (!node.children.isEmpty() || node.hasSubmenu) {
                QMenu *sub = target->addMenu(resolveMenuIcon(node), node.label);
                sub->setEnabled(node.enabled);
                populateQMenu(sub, node.children, onClick);
                lastWasSep = false;
                continue;
            }

            QAction *act = target->addAction(resolveMenuIcon(node), node.label);
            act->setEnabled(node.enabled);
            if (node.toggleType == "checkmark" || node.toggleType == "radio") {
                act->setCheckable(true);
                act->setChecked(node.toggleState == 1);
            }
            const int itemId = node.id;
            QObject::connect(act, &QAction::triggered, target, [onClick, itemId]() {
                onClick(itemId);
            });
            lastWasSep = false;
        }
                       }

} // namespace

DBusMenuClient::DBusMenuClient(QObject *parent) : QObject(parent) {}

void DBusMenuClient::openMenu(const QString &service, const QString &menuPath,
                              const QPoint &globalPos, const QString &styleSheet,
                              int panelY, bool panelOnTop) {
    if (service.isEmpty() || menuPath.isEmpty()) return;

    QDBusMessage aboutMsg = QDBusMessage::createMethodCall(
        service, menuPath, kDBusMenuIface, "AboutToShow");
    aboutMsg << qint32(0);

    auto *watcher = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(aboutMsg, kCallTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, service, menuPath, globalPos, styleSheet, panelY, panelOnTop](QDBusPendingCallWatcher *w) {
                w->deleteLater();
                fetchLayout(service, menuPath, globalPos, styleSheet, panelY, panelOnTop);
            });
                              }

                              void DBusMenuClient::fetchLayout(const QString &service, const QString &menuPath,
                                                               const QPoint &globalPos, const QString &styleSheet,
                                                               int panelY, bool panelOnTop) {
                                  QDBusMessage layoutMsg = QDBusMessage::createMethodCall(
                                      service, menuPath, kDBusMenuIface, "GetLayout");
                                  layoutMsg << qint32(0) << qint32(-1) << QStringList();

                                  auto *watcher = new QDBusPendingCallWatcher(
                                      QDBusConnection::sessionBus().asyncCall(layoutMsg, kCallTimeoutMs), this);
                                  connect(watcher, &QDBusPendingCallWatcher::finished, this,
                                          [this, service, menuPath, globalPos, styleSheet, panelY, panelOnTop](QDBusPendingCallWatcher *w) {
                                              w->deleteLater();
                                              const QDBusMessage reply = w->reply();
                                              if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().size() < 2) {
                                                  return;
                                              }

                                              MenuNode root;
                                              if (!parseMenuNode(reply.arguments().at(1), root, 0) || root.children.isEmpty()) {
                                                  return;
                                              }

                                              auto *menu = new QMenu();
                                              menu->setAttribute(Qt::WA_DeleteOnClose, true);
                                              menu->setStyleSheet(styleSheet);
                                              populateQMenu(menu, root.children, [this, service, menuPath](int itemId) {
                                                  sendClickEvent(service, menuPath, itemId);
                                              });
                                              if (menu->actions().isEmpty()) {
                                                  delete menu;
                                                  return;
                                              }

                                              menu->adjustSize();
                                              QScreen *scrObj = QGuiApplication::screenAt(globalPos);
                                              if (!scrObj) scrObj = QGuiApplication::primaryScreen();
                                              const QRect scr = scrObj ? scrObj->geometry() : QRect(0, 0, 1366, 768);

                                              int x = qBound(scr.left() + 2, globalPos.x() - menu->width() + 20,
                                                             qMax(scr.left() + 2, scr.right() - menu->width() - 2));
                                              int y = panelOnTop ? (panelY + 2) : (panelY - menu->height() - 2);
                                              y = qBound(scr.top() + 2, y, qMax(scr.top() + 2, scr.bottom() - menu->height() - 2));

                                              menu->popup(QPoint(x, y));
                                          });
                                                               }

                                                               void DBusMenuClient::sendClickEvent(const QString &service, const QString &menuPath, int itemId) {
                                                                   QDBusMessage ev = QDBusMessage::createMethodCall(
                                                                       service, menuPath, kDBusMenuIface, "Event");
                                                                   ev << qint32(itemId)
                                                                   << QString("clicked")
                                                                   << QVariant::fromValue(QDBusVariant(QString()))
                                                                   << static_cast<quint32>(QDateTime::currentSecsSinceEpoch());
                                                                   QDBusConnection::sessionBus().asyncCall(ev, kCallTimeoutMs);
                                                               }
