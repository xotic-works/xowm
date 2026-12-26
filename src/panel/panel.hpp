#pragma once

#include <QHash>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QListWidget>
#include <QObject>
#include <QPoint>
#include <QPushButton>
#include <QRect>
#include <QStackedWidget>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <xcb/xcb.h>

#include "config/config.hpp"
#include "desktop/app_catalog.hpp"

class QMenu;
class QCalendarWidget;
class QFrame;
class QResizeEvent;
class SystemControls;

struct TaskItem {
    xcb_window_t window = XCB_NONE;
    QString title;
    QIcon icon;
    bool active = false;
    bool minimized = false;
    bool urgent = false;
    int desktop = 0;
    QString wmClass;
};

class XowmPanel : public QWidget {
    Q_OBJECT
public:
    explicit XowmPanel(const XowmConfig &cfg, QWidget *parent = nullptr);
    ~XowmPanel() override;

    bool ownsWindow(xcb_window_t win) const;
    bool anyPopupVisible() const;
    bool isPointInsidePopups(const QPoint &globalPos) const;
    void hideMenuPopups();
    void toggleStartMenu();

    void rebuildStartMenu(const XowmConfig &cfg);
    void updateWorkspaceState(int current, int count);
    void updateTaskList(const QList<TaskItem> &tasks);
    void updateGeometryForScreen(int screenWidth, int screenHeight,
                                 const QRect &primaryOutput = QRect());
    void updateAutoHideForPointer(int rootX, int rootY);
    void reorderTrayWidgets(const QStringList &pinnedIds);
    void applyTheme(const XowmConfig &cfg);

    QWidget *trayContainer() const { return trayContainer_; }
    int trayIconSize() const;
    void addTrayWidget(QWidget *widget);
    void removeTrayWidget(QWidget *widget);
    void syncTrayVisibility();
    QString popupStyleSheet() const { return currentQss_; }

signals:
    void menuActionTriggered(const QString &action);
    void sessionActionRequested(const QString &mode);
    void workspaceSwitchRequested(int desktop);
    void menuOpened(xcb_window_t popupWin);
    void menuClosed();
    void taskClicked(xcb_window_t win);
    void taskActionRequested(xcb_window_t win, const QString &action);

protected:
    bool eventFilter(QObject *obj, QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    struct QuickSearchEntry {
        QString label;
        QString subtitle;
        QString iconName;
        QString action;
        QString searchIndex;
    };

    struct TaskGroup {
        QString key;
        QString displayClass;
        QString title;
        QIcon icon;
        bool active = false;
        bool minimized = false;
        bool urgent = false;
        QList<TaskItem> windows;
    };

    void togglePowerPopup();
    void showNonBlockingConfirm(const QString &mode);
    void positionPopupNearWidget(QWidget *popup, QWidget *anchor, bool alignRight);
    void positionMenuForWidget(QMenu *menu, QWidget *anchor);
    void updateUserProfile(const XowmConfig &cfg);

    void rebuildTaskGroups();
    void relayoutTasks();
    void showTaskContextMenu(xcb_window_t win, const QPoint &globalPos);
    void showGroupPopupMenu(const TaskGroup &group, QWidget *anchor);
    void showGroupContextMenu(const TaskGroup &group, const QPoint &globalPos);
    void showOverflowMenu();

    void rebuildPinnedList();
    void rebuildPlacesList();
    void resetAllProgramsView();
    void ensureAllProgramsBuilt(bool forceRescan = false);
    void updateSearchResults(const QString &query);
    void launchAction(const QString &action);
    void launchListItem(QListWidgetItem *item);
    void recordRecentApp(const QString &name);
    QIcon resolveIcon(const QString &iconName);
    void applyAutoHideGeometry();
    void updateClockDisplay();
    void applyPanelWidgetOrder();
    void toggleCalendarPopup();

    static QString shellQuote(const QString &arg);
    static QString wrapInTerminal(const QString &execCmd);
    static QString detectTerminal();

    XowmConfig cfg_;
    AppCatalog appCatalog_;
    QHash<QString, QIcon> iconCache_;
    QList<QuickSearchEntry> pinnedAndPlaces_;
    QString currentQss_;
    bool allProgramsDirty_ = true;

    int panelHeight_ = 38;
    int screenWidth_ = 1024;
    int screenHeight_ = 768;
    QRect primaryOutputGeometry_{0, 0, 1024, 768};
    bool panelHidden_ = false;
    int currentWorkspace_ = 0;
    int workspaceCount_ = 4;

    // Panel widgets
    QPushButton *menuBtn_ = nullptr;
    QHBoxLayout *mainLayout_ = nullptr;
    QList<QFrame *> panelSeparators_;
    QWidget *wsContainer_ = nullptr;
    QHBoxLayout *wsLayout_ = nullptr;
    QList<QPushButton *> wsButtons_;
    QWidget *taskArea_ = nullptr;
    QHBoxLayout *taskLayout_ = nullptr;
    QPushButton *taskOverflowBtn_ = nullptr;
    QHash<QString, QPushButton *> taskButtons_;
    QList<TaskItem> lastTasks_;
    QHash<QString, TaskGroup> currentGroups_;
    QStringList orderedGroupKeys_;
    QStringList hiddenGroupKeys_;
    bool relayouting_ = false;
    QWidget *trayContainer_ = nullptr;
    QHBoxLayout *trayLayout_ = nullptr;
    QLabel *clockLabel_ = nullptr;
    SystemControls *systemControls_ = nullptr;
    QWidget *calendarPopup_ = nullptr;
    QCalendarWidget *calendarWidget_ = nullptr;
    QTimer *timer_ = nullptr;
    QTimer *autoHideTimer_ = nullptr;

    // Windows 7-style two-column Start Menu popup
    QWidget *menuPopup_ = nullptr;
    QStackedWidget *leftStack_ = nullptr;

    // Left page 0: Pinned
    QLabel *menuHeaderLabel_ = nullptr;
    QVBoxLayout *pinnedLayout_ = nullptr;
    QPushButton *allProgramsBtn_ = nullptr;

    // Left page 1: Flat All Programs list
    QPushButton *backToPinnedBtn_ = nullptr;
    QLabel *allProgramsTitleLabel_ = nullptr;
    QPushButton *refreshAppsBtn_ = nullptr;
    QLabel *allProgramsEmptyLabel_ = nullptr;
    QPushButton *allProgramsSetupBtn_ = nullptr;
    QListWidget *allProgramsList_ = nullptr;

    // Left page 2: Search results
    QLabel *searchCountLabel_ = nullptr;
    QListWidget *searchList_ = nullptr;

    // Right column: User portrait + Quick Places
    QLabel *userAvatarLabel_ = nullptr;
    QLabel *userNameLabel_ = nullptr;
    QVBoxLayout *placesLayout_ = nullptr;

    // Footer: Search + split Power button
    QLineEdit *searchBox_ = nullptr;
    QPushButton *powerMainBtn_ = nullptr;
    QPushButton *powerArrowBtn_ = nullptr;

    // Power & confirmation popups
    QWidget *powerPopup_ = nullptr;
    QWidget *confirmPopup_ = nullptr;
    QLabel *confirmTitle_ = nullptr;
    QLabel *confirmBody_ = nullptr;
    QPushButton *confirmOkBtn_ = nullptr;
    QString pendingConfirmMode_;
};
