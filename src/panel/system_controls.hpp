#pragma once

#include <QList>
#include <QPoint>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QWidget>
#include <xcb/xcb.h>

#include <functional>

#include "config/config.hpp"

class QComboBox;
class QFrame;
class QLabel;
class QListWidget;
class QPushButton;
class QSlider;
class QSpinBox;
class QToolButton;
class QVBoxLayout;
class QEvent;

class SystemControls final : public QWidget {
    Q_OBJECT
public:
    explicit SystemControls(const XowmConfig &config, QWidget *parent = nullptr);
    ~SystemControls() override;

    void applyTheme(const XowmConfig &config);
    bool ownsWindow(xcb_window_t window) const;
    bool anyPopupVisible() const;
    bool isPointInsidePopups(const QPoint &globalPos) const;
    void hidePopups();

signals:
    void openControlPanelRequested();

protected:
    bool eventFilter(QObject *object, QEvent *event) override;

private:
    using CommandCallback =
        std::function<void(bool success, const QString &output, const QString &error)>;

    void runCommand(const QString &program, const QStringList &arguments,
                    CommandCallback callback, int timeoutMs = 8000);
    void togglePopup(QFrame *popup, QToolButton *anchor);
    void positionPopup(QFrame *popup, QToolButton *anchor);
    QPushButton *addControlPanelLink(QVBoxLayout *layout, QWidget *parent);

    void refreshNetwork();
    void toggleWifi();
    void connectSelectedNetwork();
    void disconnectWifi();
    void setNetworkStatus(const QString &text, bool isError = false);

    void refreshAudio();
    void setAudioVolume(const QString &kind, int value);
    void setAudioDevice(const QString &kind, const QString &device);

    void refreshPowerProfiles();
    void setPowerProfile(const QString &profile);
    void saveDisplaySettings();
    void openDisplaySettings();

    XowmConfig config_;
    int panelHeight_ = 38;
    QList<QToolButton *> buttons_;
    QFrame *networkPopup_ = nullptr;
    QFrame *audioPopup_ = nullptr;
    QFrame *powerPopup_ = nullptr;

    QLabel *networkStatus_ = nullptr;
    QPushButton *wifiToggle_ = nullptr;
    QListWidget *networkList_ = nullptr;
    QPushButton *networkConnect_ = nullptr;
    bool networkRefreshing_ = false;
    bool networkConnecting_ = false;

    QLabel *audioStatus_ = nullptr;
    QComboBox *audioOutput_ = nullptr;
    QComboBox *audioInput_ = nullptr;
    QSlider *audioOutputVolume_ = nullptr;
    QSlider *audioInputVolume_ = nullptr;
    QPushButton *audioOutputMute_ = nullptr;
    QPushButton *audioInputMute_ = nullptr;
    bool audioRefreshing_ = false;

    QLabel *powerStatus_ = nullptr;
    QComboBox *powerProfile_ = nullptr;
    QComboBox *displayMode_ = nullptr;
    QSpinBox *screenSaver_ = nullptr;
    QSpinBox *dpmsStandby_ = nullptr;
    QSpinBox *dpmsSuspend_ = nullptr;
    QSpinBox *dpmsOff_ = nullptr;
};
