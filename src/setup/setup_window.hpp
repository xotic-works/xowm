#pragma once

#include <QList>
#include <QString>
#include <QWidget>
#include "config/config.hpp"

class QCheckBox;
class QComboBox;
class QFontComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QTableWidget;

// Phase 5/6: KDE System Settings-style sidebar configuration UI for X.OWM
class SetupWindow : public QWidget {
    Q_OBJECT
public:
    explicit SetupWindow(QWidget *parent = nullptr);

private:
    struct PageMeta {
        QString title;
        QString subtitle;
        QString iconName;
        QString keywords;
    };

    QWidget *wrapScrollPage(QWidget *content);
    void addPage(const PageMeta &meta, QWidget *content);

    QWidget *buildAppearancePage();
    QWidget *buildUserProfilePage();
    QWidget *buildMenuPage();
    QWidget *buildWallpaperPage();
    QWidget *buildPanelPage();
    QWidget *buildWindowMgmtPage();
    QWidget *buildNotificationsPage();
    QWidget *buildShortcutsPage();
    QWidget *buildDisplayPage();
    QWidget *buildSessionPage();

    void loadValuesIntoUi();
    void updatePageHeader(int index);
    void filterSidebar(const QString &query);
    void updateAccentSwatch();
    void updateAvatarPreview();
    void updateWallpaperPreview();
    void updateRecentCountLabel();
    void populateKeybindTable(const QList<KeyBind> &binds);
    void loadKeybindRowToEditor(int row);
    void markDirty();
    void setStatus(const QString &text);

    void reloadFromDisk();
    void resetToDefaults();
    void saveAll();
    void applyTheme();

    XowmConfig cfg_;
    QList<PageMeta> pageMeta_;
    bool loading_ = false;
    bool dirty_ = false;

    // Navigation & shell
    QLineEdit *navFilter_ = nullptr;
    QListWidget *navList_ = nullptr;
    QStackedWidget *pages_ = nullptr;
    QLabel *pageTitleLbl_ = nullptr;
    QLabel *pageSubtitleLbl_ = nullptr;
    QLabel *statusLbl_ = nullptr;
    QPushButton *saveBtn_ = nullptr;

    // Appearance & Qt6/KDE integration
    QComboBox *themeCombo_ = nullptr;
    QComboBox *qtStyleCombo_ = nullptr;
    QLineEdit *accentEdit_ = nullptr;
    QPushButton *accentSwatch_ = nullptr;
    QComboBox *iconThemeCombo_ = nullptr;
    QFontComboBox *fontCombo_ = nullptr;
    QSpinBox *fontSizeSpin_ = nullptr;
    QComboBox *cursorThemeCombo_ = nullptr;
    QSpinBox *cursorSizeSpin_ = nullptr;
    QCheckBox *syncKdeChk_ = nullptr;

    // User profile
    QLabel *avatarPreview_ = nullptr;
    QLineEdit *userNameEdit_ = nullptr;
    QLineEdit *userIconEdit_ = nullptr;

    // Start menu
    QLineEdit *menuHeaderEdit_ = nullptr;
    QCheckBox *showSearchChk_ = nullptr;
    QCheckBox *showAppsChk_ = nullptr;
    QCheckBox *showCategoriesChk_ = nullptr;
    QCheckBox *showRecentChk_ = nullptr;
    QSpinBox *recentLimitSpin_ = nullptr;
    QLabel *recentCountLbl_ = nullptr;
    QListWidget *pinnedList_ = nullptr;
    QLineEdit *entryLabelEdit_ = nullptr;
    QLineEdit *entryIconEdit_ = nullptr;
    QLineEdit *entryActionEdit_ = nullptr;
    QListWidget *menuPlacesList_ = nullptr;
    QLineEdit *placeLabelEdit_ = nullptr;
    QLineEdit *placeIconEdit_ = nullptr;
    QLineEdit *placeActionEdit_ = nullptr;

    // Desktop & wallpaper
    QLabel *wallpaperPreview_ = nullptr;
    QLineEdit *wallpaperEdit_ = nullptr;
    QComboBox *wallpaperModeCombo_ = nullptr;
    QComboBox *wallpaperOutputCombo_ = nullptr;
    QLineEdit *wallpaperOutputEdit_ = nullptr;
    QString wallpaperOutputCurrentKey_;

    // Panel & tray
    QComboBox *panelPosCombo_ = nullptr;
    QSpinBox *panelHeightSpin_ = nullptr;
    QCheckBox *panelAutoHideChk_ = nullptr;
    QCheckBox *showAllWsTaskbarChk_ = nullptr;
    QComboBox *taskListModeCombo_ = nullptr;
    QLineEdit *clockTimeFormatEdit_ = nullptr;
    QLineEdit *clockDateFormatEdit_ = nullptr;
    QComboBox *clockLayoutCombo_ = nullptr;
    QCheckBox *clockShowDateChk_ = nullptr;
    QCheckBox *clockShowSecondsChk_ = nullptr;
    QCheckBox *clockAccentChk_ = nullptr;
    QSpinBox *clockFontSizeSpin_ = nullptr;
    QSpinBox *clockDateFontSizeSpin_ = nullptr;
    QCheckBox *calendarWeekNumbersChk_ = nullptr;
    QComboBox *calendarFirstDayCombo_ = nullptr;
    QListWidget *pinnedTrayList_ = nullptr;
    QListWidget *panelOrderList_ = nullptr;
    QLineEdit *trayIdEdit_ = nullptr;
    QSpinBox *panelSpacingSpin_ = nullptr;
    QCheckBox *panelSeparatorsChk_ = nullptr;
    QSpinBox *panelSeparatorWidthSpin_ = nullptr;

    // Window management
    QSpinBox *workspacesSpin_ = nullptr;
    QComboBox *focusPolicyCombo_ = nullptr;
    QCheckBox *edgeSnapChk_ = nullptr;
    QCheckBox *motifHintsChk_ = nullptr;

    // Notifications
    QCheckBox *notifEnabledChk_ = nullptr;
    QCheckBox *notifDndChk_ = nullptr;
    QComboBox *notifPosCombo_ = nullptr;
    QSpinBox *notifTimeoutSpin_ = nullptr;
    QSpinBox *notifMaxVisibleSpin_ = nullptr;
    QLabel *notifTestStatusLbl_ = nullptr;

    // Shortcuts
    QTableWidget *keybindTable_ = nullptr;
    QCheckBox *kbAltChk_ = nullptr;
    QCheckBox *kbCtrlChk_ = nullptr;
    QCheckBox *kbShiftChk_ = nullptr;
    QCheckBox *kbSuperChk_ = nullptr;
    QLineEdit *kbKeyEdit_ = nullptr;
    QComboBox *kbActionCombo_ = nullptr;

    // Display
    QCheckBox *applyDisplayScriptChk_ = nullptr;
    QComboBox *displayPowerModeCombo_ = nullptr;
    QSpinBox *screenSaverTimeoutSpin_ = nullptr;
    QSpinBox *dpmsStandbySpin_ = nullptr;
    QSpinBox *dpmsSuspendSpin_ = nullptr;
    QSpinBox *dpmsOffSpin_ = nullptr;

    // Session & autostart
    QListWidget *startupList_ = nullptr;
    QLineEdit *startupEdit_ = nullptr;
};
