#include "panel/system_controls.hpp"

#include <QComboBox>
#include <QCoreApplication>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGuiApplication>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QProcess>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QSlider>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTimer>
#include <QToolButton>
#include <QPainterPath>
#include <QVBoxLayout>
#include <algorithm>
#include <cstdlib>
#include <memory>

#include "theme/theme_engine.hpp"

namespace {

QStringList splitNmcliFields(const QString &line) {
    QStringList fields;
    QString field;
    bool escaped = false;
    for (const QChar ch : line) {
        if (escaped) {
            field += ch;
            escaped = false;
        } else if (ch == '\\') {
            escaped = true;
        } else if (ch == ':') {
            fields.append(field);
            field.clear();
        } else {
            field += ch;
        }
    }
    if (escaped) field += '\\';
    fields.append(field);
    return fields;
}

QIcon makeSystemIcon(int kind, int size, const QColor &color) {
    QPixmap pixmap(24, 24);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(color, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    if (kind == 0) {
        QPainterPath path;
        path.moveTo(3, 8);
        path.quadTo(12, 0, 21, 8);
        path.moveTo(6, 12);
        path.quadTo(12, 6, 18, 12);
        path.moveTo(9, 16);
        path.quadTo(12, 13, 15, 16);
        painter.drawPath(path);
        painter.setBrush(color);
        painter.drawEllipse(QPointF(12, 20), 1.2, 1.2);
    } else if (kind == 1) {
        QPainterPath speaker;
        speaker.moveTo(4, 9);
        speaker.lineTo(8, 9);
        speaker.lineTo(14, 5);
        speaker.lineTo(14, 19);
        speaker.lineTo(8, 15);
        speaker.lineTo(4, 15);
        speaker.closeSubpath();
        painter.setBrush(color);
        painter.drawPath(speaker);
        painter.setBrush(Qt::NoBrush);
        QPainterPath sound;
        sound.moveTo(17, 9);
        sound.quadTo(21, 12, 17, 15);
        sound.moveTo(18, 6);
        sound.quadTo(24, 12, 18, 18);
        painter.drawPath(sound);
    } else {
        painter.drawEllipse(QRectF(5, 5, 14, 14));
        painter.drawLine(QPointF(12, 2), QPointF(12, 12));
    }
    painter.end();
    return QIcon(pixmap.scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation));
}

QString firstUsefulError(const QString &error, const QString &output) {
    return error.trimmed().isEmpty() ? output.trimmed() : error.trimmed();
}

} // namespace

SystemControls::SystemControls(const XowmConfig &config, QWidget *parent)
    : QWidget(parent), config_(config) {
    setObjectName("SystemControls");
    auto *buttonLayout = new QHBoxLayout(this);
    buttonLayout->setContentsMargins(4, 1, 4, 1);
    buttonLayout->setSpacing(2);
    buttonLayout->setAlignment(Qt::AlignCenter);

    const auto makeButton = [this, buttonLayout](const QString &name, const QString &tooltip) {
        auto *button = new QToolButton(this);
        button->setObjectName(name);
        button->setAccessibleName(tooltip);
        button->setToolTip(tooltip);
        button->setAutoRaise(false);
        button->setCursor(Qt::PointingHandCursor);
        button->setCheckable(true);
        buttons_.append(button);
        buttonLayout->addWidget(button);
        return button;
    };

    auto *networkButton = makeButton("NetworkControlButton", "Network and Wi-Fi");
    auto *audioButton = makeButton("AudioControlButton", "Audio and volume");
    auto *powerButton = makeButton("PowerControlButton", "Power and display");

    networkPopup_ = new QFrame(nullptr, Qt::Popup | Qt::FramelessWindowHint);
    networkPopup_->setObjectName("NetworkControlPopup");
    networkPopup_->setAttribute(Qt::WA_StyledBackground, true);
    auto *networkLayout = new QVBoxLayout(networkPopup_);
    networkLayout->setContentsMargins(14, 12, 14, 12);
    networkLayout->setSpacing(8);
    auto *networkHeading = new QLabel("Network", networkPopup_);
    networkHeading->setObjectName("ControlPopupHeading");
    networkLayout->addWidget(networkHeading);
    networkStatus_ = new QLabel("Checking NetworkManager…", networkPopup_);
    networkStatus_->setObjectName("ControlPopupStatus");
    networkStatus_->setWordWrap(true);
    networkLayout->addWidget(networkStatus_);
    wifiToggle_ = new QPushButton("Turn Wi-Fi off", networkPopup_);
    networkLayout->addWidget(wifiToggle_);
    networkList_ = new QListWidget(networkPopup_);
    networkList_->setObjectName("AvailableWifiNetworks");
    networkList_->setMinimumHeight(130);
    networkList_->setMaximumHeight(190);
    networkLayout->addWidget(networkList_);
    auto *networkActions = new QHBoxLayout();
    auto *networkRefresh = new QPushButton("Refresh", networkPopup_);
    networkConnect_ = new QPushButton("Connect", networkPopup_);
    auto *networkSettings = new QPushButton("Network Settings", networkPopup_);
    networkActions->addWidget(networkRefresh);
    networkActions->addWidget(networkConnect_);
    networkLayout->addLayout(networkActions);
    networkLayout->addWidget(networkSettings);
    addControlPanelLink(networkLayout, networkPopup_);

    audioPopup_ = new QFrame(nullptr, Qt::Popup | Qt::FramelessWindowHint);
    audioPopup_->setObjectName("AudioControlPopup");
    audioPopup_->setAttribute(Qt::WA_StyledBackground, true);
    auto *audioLayout = new QVBoxLayout(audioPopup_);
    audioLayout->setContentsMargins(14, 12, 14, 12);
    audioLayout->setSpacing(8);
    auto *audioHeading = new QLabel("Audio", audioPopup_);
    audioHeading->setObjectName("ControlPopupHeading");
    audioLayout->addWidget(audioHeading);
    audioStatus_ = new QLabel("Checking audio service…", audioPopup_);
    audioStatus_->setObjectName("ControlPopupStatus");
    audioLayout->addWidget(audioStatus_);
    auto *audioForm = new QFormLayout();
    audioForm->setSpacing(7);
    audioOutput_ = new QComboBox(audioPopup_);
    audioOutput_->setObjectName("AudioOutputDevice");
    audioForm->addRow("Output", audioOutput_);
    audioOutputVolume_ = new QSlider(Qt::Horizontal, audioPopup_);
    audioOutputVolume_->setRange(0, 150);
    audioOutputVolume_->setObjectName("AudioOutputVolume");
    audioForm->addRow("Volume", audioOutputVolume_);
    audioOutputMute_ = new QPushButton("Mute output", audioPopup_);
    audioForm->addRow("", audioOutputMute_);
    audioInput_ = new QComboBox(audioPopup_);
    audioInput_->setObjectName("AudioInputDevice");
    audioForm->addRow("Input", audioInput_);
    audioInputVolume_ = new QSlider(Qt::Horizontal, audioPopup_);
    audioInputVolume_->setRange(0, 150);
    audioInputVolume_->setObjectName("AudioInputVolume");
    audioForm->addRow("Input level", audioInputVolume_);
    audioInputMute_ = new QPushButton("Mute input", audioPopup_);
    audioForm->addRow("", audioInputMute_);
    audioLayout->addLayout(audioForm);
    addControlPanelLink(audioLayout, audioPopup_);

    powerPopup_ = new QFrame(nullptr, Qt::Popup | Qt::FramelessWindowHint);
    powerPopup_->setObjectName("PowerControlPopup");
    powerPopup_->setAttribute(Qt::WA_StyledBackground, true);
    auto *powerLayout = new QVBoxLayout(powerPopup_);
    powerLayout->setContentsMargins(14, 12, 14, 12);
    powerLayout->setSpacing(8);
    auto *powerHeading = new QLabel("Power & Display", powerPopup_);
    powerHeading->setObjectName("ControlPopupHeading");
    powerLayout->addWidget(powerHeading);
    powerStatus_ = new QLabel("Reading power profiles…", powerPopup_);
    powerStatus_->setObjectName("ControlPopupStatus");
    powerStatus_->setWordWrap(true);
    powerLayout->addWidget(powerStatus_);
    auto *powerForm = new QFormLayout();
    powerForm->setSpacing(7);
    powerProfile_ = new QComboBox(powerPopup_);
    powerProfile_->setObjectName("PowerProfile");
    powerProfile_->setMinimumWidth(150);
    powerForm->addRow("Power profile", powerProfile_);
    displayMode_ = new QComboBox(powerPopup_);
    displayMode_->addItem("Use system settings", "system");
    displayMode_->addItem("Custom timeouts", "timeouts");
    displayMode_->addItem("Keep display awake", "awake");
    displayMode_->setObjectName("DisplayPowerMode");
    displayMode_->setMinimumWidth(180);
    powerForm->addRow("Display behavior", displayMode_);
    const auto makeTimeout = [this]() {
        auto *spin = new QSpinBox(powerPopup_);
        spin->setRange(0, 86400);
        spin->setSuffix(" sec");
        spin->setSpecialValueText("Disabled");
        return spin;
    };
    screenSaver_ = makeTimeout();
    dpmsStandby_ = makeTimeout();
    dpmsSuspend_ = makeTimeout();
    dpmsOff_ = makeTimeout();
    powerForm->addRow("Screen saver", screenSaver_);
    powerForm->addRow("Monitor standby", dpmsStandby_);
    powerForm->addRow("Monitor suspend", dpmsSuspend_);
    powerForm->addRow("Monitor power off", dpmsOff_);
    powerLayout->addLayout(powerForm);
    auto *powerActions = new QHBoxLayout();
    auto *savePower = new QPushButton("Save", powerPopup_);
    auto *displaySettings = new QPushButton("Display settings", powerPopup_);
    powerActions->addWidget(savePower);
    powerActions->addWidget(displaySettings);
    powerLayout->addLayout(powerActions);
    auto *powerNote = new QLabel("Timeouts count inactivity. Keep-awake affects X11 only.", powerPopup_);
    powerNote->setObjectName("ControlPopupNote");
    powerNote->setWordWrap(true);
    powerLayout->addWidget(powerNote);
    addControlPanelLink(powerLayout, powerPopup_);

    connect(networkButton, &QToolButton::clicked, this,
        [this, networkButton]() { togglePopup(networkPopup_, networkButton); });
    connect(audioButton, &QToolButton::clicked, this,
        [this, audioButton]() { togglePopup(audioPopup_, audioButton); });
    connect(powerButton, &QToolButton::clicked, this,
        [this, powerButton]() { togglePopup(powerPopup_, powerButton); });
    connect(networkRefresh, &QPushButton::clicked, this, &SystemControls::refreshNetwork);
    connect(wifiToggle_, &QPushButton::clicked, this, &SystemControls::toggleWifi);
    connect(networkConnect_, &QPushButton::clicked, this, &SystemControls::connectSelectedNetwork);
    connect(networkList_, &QListWidget::itemSelectionChanged, this, [this]() {
        const auto *item = networkList_->currentItem();
        networkConnect_->setText(item && item->data(Qt::UserRole + 2).toBool()
            ? "Disconnect" : "Connect");
    });
    connect(networkList_, &QListWidget::itemDoubleClicked, this,
        [this]() { connectSelectedNetwork(); });
    connect(networkSettings, &QPushButton::clicked, this, [this]() {
        const QString program = QStandardPaths::findExecutable("nm-connection-editor");
        if (program.isEmpty()) {
            setNetworkStatus("Install nm-connection-editor to manage saved connections.", true);
            return;
        }
        QProcess::startDetached(program);
    });

    connect(audioOutput_, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        if (index >= 0) setAudioDevice("sink", audioOutput_->itemData(index).toString());
    });
    connect(audioInput_, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        if (index >= 0) setAudioDevice("source", audioInput_->itemData(index).toString());
    });
    connect(audioOutputVolume_, &QSlider::sliderReleased, this,
        [this]() { setAudioVolume("sink", audioOutputVolume_->value()); });
    connect(audioInputVolume_, &QSlider::sliderReleased, this,
        [this]() { setAudioVolume("source", audioInputVolume_->value()); });
    connect(audioOutputMute_, &QPushButton::clicked, this, [this]() {
        runCommand("pactl", {"set-sink-mute", "@DEFAULT_SINK@", "toggle"},
            [this](bool ok, const QString &, const QString &error) {
                if (!ok) audioStatus_->setText("Could not toggle output mute: " + error);
                refreshAudio();
            });
    });
    connect(audioInputMute_, &QPushButton::clicked, this, [this]() {
        runCommand("pactl", {"set-source-mute", "@DEFAULT_SOURCE@", "toggle"},
            [this](bool ok, const QString &, const QString &error) {
                if (!ok) audioStatus_->setText("Could not toggle input mute: " + error);
                refreshAudio();
            });
    });
    connect(powerProfile_, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        if (index >= 0) setPowerProfile(powerProfile_->itemData(index).toString());
    });
    connect(displayMode_, QOverload<int>::of(&QComboBox::currentIndexChanged),
        this, [this]() {
            const bool custom = displayMode_->currentData().toString() == "timeouts";
            screenSaver_->setEnabled(custom);
            dpmsStandby_->setEnabled(custom);
            dpmsSuspend_->setEnabled(custom);
            dpmsOff_->setEnabled(custom);
        });
    connect(savePower, &QPushButton::clicked, this, &SystemControls::saveDisplaySettings);
    connect(displaySettings, &QPushButton::clicked, this, &SystemControls::openDisplaySettings);

    networkPopup_->installEventFilter(this);
    audioPopup_->installEventFilter(this);
    powerPopup_->installEventFilter(this);

    applyTheme(config_);
}

SystemControls::~SystemControls() {
    const auto processes = findChildren<QProcess *>();
    for (QProcess *process : processes) {
        disconnect(process, nullptr, this, nullptr);
        if (process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished(1000);
        }
    }
    delete networkPopup_;
    delete audioPopup_;
    delete powerPopup_;
}

QPushButton *SystemControls::addControlPanelLink(QVBoxLayout *layout, QWidget *parent) {
    auto *button = new QPushButton("Open full Control Panel", parent);
    button->setObjectName("FullControlPanelLink");
    connect(button, &QPushButton::clicked, this, [this]() {
        hidePopups();
        emit openControlPanelRequested();
    });
    layout->addWidget(button);
    return button;
}

void SystemControls::applyTheme(const XowmConfig &config) {
    config_ = config;
    const auto palette = ThemeEngine::resolvePalette(config_);
    const QString background = palette.bg.name();
    const QString surface = palette.bgAlt.name();
    const QString border = palette.border.name();
    const QString foreground = palette.fg.name();
    const QString muted = palette.fgInactive.name();
    const QString accent = palette.accent.name();
    const QString accentFg = palette.accentFg.name();
    panelHeight_ = qBound(24, config_.panelHeight, 64);
    const int buttonSize = qMax(20, panelHeight_ - 10);
    setFixedHeight(qMax(22, panelHeight_ - 8));
    for (QToolButton *button : buttons_) {
        button->setFixedSize(buttonSize, buttonSize);
        button->setIconSize(QSize(qBound(16, buttonSize - 10, 22),
                                  qBound(16, buttonSize - 10, 22)));
        button->setIcon(makeSystemIcon(buttons_.indexOf(button),
                                       qBound(16, buttonSize - 10, 22), palette.fg));
    }
    const QString style = QString(
        "QWidget#SystemControls { background: %1; border: 1px solid %2; border-radius: 7px; }"
        "QToolButton { background: transparent; color: %4; border: 0; border-radius: 5px; padding: 2px; }"
        "QToolButton:hover, QToolButton:checked { background: %3; color: %5; }"
        "QFrame#NetworkControlPopup, QFrame#AudioControlPopup, QFrame#PowerControlPopup {"
        " background: %1; color: %4; border: 1px solid %2; border-radius: 8px; }"
        "QLabel#ControlPopupHeading { color: %4; font-size: 14px; font-weight: bold; background: transparent; }"
        "QLabel#ControlPopupStatus, QLabel#ControlPopupNote { color: %6; background: transparent; }"
        "QLabel { color: %4; background: transparent; }"
        "QPushButton, QComboBox, QSpinBox { background: %7; color: %4; border: 1px solid %2;"
        " border-radius: 5px; padding: 5px 8px; }"
        "QPushButton:hover { border-color: %3; }"
        "QComboBox QAbstractItemView, QListWidget { background: %7; color: %4; border: 1px solid %2; }"
        "QListWidget::item { padding: 5px; border-radius: 3px; }"
        "QListWidget::item:selected, QListWidget::item:hover { background: %3; color: %5; }"
        "QSlider::groove:horizontal { height: 4px; background: %2; border-radius: 2px; }"
        "QSlider::sub-page:horizontal { background: %3; border-radius: 2px; }"
        "QSlider::handle:horizontal { width: 12px; margin: -5px 0; background: %3;"
        " border: 1px solid %2; border-radius: 6px; }"
    ).arg(background, border, accent, foreground, accentFg, muted, surface);
    setStyleSheet(style);
    networkPopup_->setStyleSheet(style);
    audioPopup_->setStyleSheet(style);
    powerPopup_->setStyleSheet(style);
}

bool SystemControls::ownsWindow(xcb_window_t window) const {
    if (window == XCB_NONE) return false;
    for (QFrame *popup : {networkPopup_, audioPopup_, powerPopup_}) {
        if (popup && popup->isVisible() &&
            static_cast<xcb_window_t>(popup->winId()) == window) {
            return true;
        }
    }
    return false;
}

bool SystemControls::anyPopupVisible() const {
    return (networkPopup_ && networkPopup_->isVisible()) ||
        (audioPopup_ && audioPopup_->isVisible()) ||
        (powerPopup_ && powerPopup_->isVisible());
}

bool SystemControls::isPointInsidePopups(const QPoint &globalPos) const {
    for (QFrame *popup : {networkPopup_, audioPopup_, powerPopup_}) {
        if (popup && popup->isVisible() && popup->frameGeometry().contains(globalPos)) return true;
    }
    return geometry().translated(mapToGlobal(QPoint(0, 0))).contains(globalPos);
}

void SystemControls::hidePopups() {
    for (QFrame *popup : {networkPopup_, audioPopup_, powerPopup_}) {
        if (popup) popup->hide();
    }
}

bool SystemControls::eventFilter(QObject *object, QEvent *event) {
    if (event->type() == QEvent::Hide) {
        if (object == networkPopup_) buttons_.at(0)->setChecked(false);
        else if (object == audioPopup_) buttons_.at(1)->setChecked(false);
        else if (object == powerPopup_) buttons_.at(2)->setChecked(false);
    }
    return QWidget::eventFilter(object, event);
}

void SystemControls::togglePopup(QFrame *popup, QToolButton *anchor) {
    if (!popup || !anchor) return;
    const bool alreadyOpen = popup->isVisible();
    hidePopups();
    if (alreadyOpen) return;
    anchor->setChecked(true);
    if (popup == networkPopup_) refreshNetwork();
    else if (popup == audioPopup_) refreshAudio();
    else if (popup == powerPopup_) refreshPowerProfiles();
    positionPopup(popup, anchor);
    popup->show();
    popup->raise();
    popup->activateWindow();
}

void SystemControls::positionPopup(QFrame *popup, QToolButton *anchor) {
    popup->adjustSize();
    const QRect anchorRect(anchor->mapToGlobal(QPoint(0, 0)), anchor->size());
    QScreen *screen = QGuiApplication::screenAt(anchorRect.center());
    if (!screen) screen = QGuiApplication::primaryScreen();
    const QRect available = screen ? screen->availableGeometry() : QRect(0, 0, 1024, 768);
    int x = anchorRect.right() - popup->width() + 1;
    int y = config_.panelPosition == "top"
        ? anchorRect.bottom() + 1 : anchorRect.top() - popup->height();
    x = qBound(available.left(), x, available.right() - popup->width() + 1);
    y = qBound(available.top(), y, available.bottom() - popup->height() + 1);
    popup->move(x, y);
}

void SystemControls::runCommand(const QString &program, const QStringList &arguments,
                                CommandCallback callback, int timeoutMs) {
    const QString executable = QStandardPaths::findExecutable(program);
    if (executable.isEmpty()) {
        QTimer::singleShot(0, this, [callback = std::move(callback), program]() {
            callback(false, {}, program + " is not installed.");
        });
        return;
    }
    auto *process = new QProcess(this);
    auto *timeout = new QTimer(process);
    auto completed = std::make_shared<bool>(false);
    auto callbackState = std::make_shared<CommandCallback>(std::move(callback));
    timeout->setSingleShot(true);
    timeout->setInterval(timeoutMs);
    connect(timeout, &QTimer::timeout, process, [process]() {
        process->setProperty("xowmTimedOut", true);
        process->kill();
    });
    connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
        this, [process, timeout, callbackState, completed]
        (int exitCode, QProcess::ExitStatus exitStatus) mutable {
            if (*completed) return;
            *completed = true;
            timeout->stop();
            const QString output = QString::fromLocal8Bit(process->readAllStandardOutput()).trimmed();
            const QString error = QString::fromLocal8Bit(process->readAllStandardError()).trimmed();
            const bool timedOut = process->property("xowmTimedOut").toBool();
            const bool ok = !timedOut && exitStatus == QProcess::NormalExit && exitCode == 0;
            process->deleteLater();
            (*callbackState)(ok, output, timedOut ? "The command timed out." : error);
        });
    connect(process, &QProcess::errorOccurred, this,
        [process, timeout, callbackState, completed]
        (QProcess::ProcessError error) mutable {
            if (error != QProcess::FailedToStart || *completed) return;
            *completed = true;
            timeout->stop();
            const QString message = process->errorString();
            process->deleteLater();
            (*callbackState)(false, {}, message);
        });
    process->start(executable, arguments);
    timeout->start();
}

void SystemControls::refreshNetwork() {
    if (networkRefreshing_) return;
    networkRefreshing_ = true;
    wifiToggle_->setEnabled(false);
    networkConnect_->setEnabled(false);
    networkStatus_->setText("Checking connection…");
    runCommand("nmcli", {"-t", "-e", "yes", "-f", "STATE", "general"},
        [this](bool ok, const QString &state, const QString &error) {
            if (!ok) {
                networkRefreshing_ = false;
                wifiToggle_->setEnabled(false);
                networkList_->clear();
                setNetworkStatus("NetworkManager is unavailable: " +
                    firstUsefulError(error, state), true);
                return;
            }
            const QString description = state.isEmpty() ? "Connection status unavailable" : state;
            runCommand("nmcli", {"radio", "wifi"},
                [this, description](bool radioOk, const QString &radio, const QString &radioError) {
                    wifiToggle_->setEnabled(radioOk);
                    wifiToggle_->setText(radioOk && radio.trimmed() == "enabled"
                        ? "Turn Wi-Fi off" : "Turn Wi-Fi on");
                    if (!radioOk) {
                        networkRefreshing_ = false;
                        networkList_->clear();
                        setNetworkStatus(description + "\nWi-Fi status unavailable: " +
                            firstUsefulError(radioError, radio), true);
                        return;
                    }
                    if (radio.trimmed() != "enabled") {
                        networkRefreshing_ = false;
                        networkList_->clear();
                        networkConnect_->setEnabled(false);
                        setNetworkStatus(description + "\nWi-Fi is disabled.");
                        return;
                    }
                    networkStatus_->setText(description + "\nScanning for Wi-Fi networks…");
                    runCommand("nmcli", {"-t", "-e", "yes", "-f",
                        "IN-USE,SSID,SECURITY,SIGNAL", "device", "wifi", "list", "--rescan", "yes"},
                        [this, description](bool listOk, const QString &output, const QString &listError) {
                            networkRefreshing_ = false;
                            networkConnect_->setEnabled(listOk);
                            networkList_->clear();
                            if (!listOk) {
                                setNetworkStatus(description + "\nCould not scan: " +
                                    firstUsefulError(listError, output), true);
                                return;
                            }
                            for (const QString &line : output.split('\n', Qt::SkipEmptyParts)) {
                                const QStringList fields = splitNmcliFields(line);
                                if (fields.size() < 4 || fields.at(1).isEmpty()) continue;
                                const bool connected = fields.at(0) == "*";
                                const QString security = fields.at(2).isEmpty()
                                    ? "Open network" : fields.at(2);
                                const QString label = QString("%1%2  ·  %3  ·  %4%")
                                    .arg(connected ? "Connected  ·  " : QString(),
                                         fields.at(1), security, fields.at(3));
                                auto *item = new QListWidgetItem(label, networkList_);
                                item->setData(Qt::UserRole, fields.at(1));
                                item->setData(Qt::UserRole + 1, fields.at(2));
                                item->setData(Qt::UserRole + 2, connected);
                            }
                            QString activeNetwork;
                            for (int index = 0; index < networkList_->count(); ++index) {
                                QListWidgetItem *network = networkList_->item(index);
                                if (network->data(Qt::UserRole + 2).toBool()) {
                                    activeNetwork = network->data(Qt::UserRole).toString();
                                    break;
                                }
                            }
                            if (networkList_->count() > 0) networkList_->setCurrentRow(0);
                            QString statusText = description;
                            if (!activeNetwork.isEmpty()) {
                                statusText += "\nConnected to " + activeNetwork + ".";
                            } else if (networkList_->count() == 0) {
                                statusText += "\nNo Wi-Fi networks found.";
                            } else {
                                statusText += "\nSelect a network to connect.";
                            }
                            setNetworkStatus(statusText);
                        }, 18000);
                });
        });
}

void SystemControls::toggleWifi() {
    wifiToggle_->setEnabled(false);
    runCommand("nmcli", {"radio", "wifi"},
        [this](bool ok, const QString &output, const QString &error) {
            if (!ok) {
                setNetworkStatus("Could not read Wi-Fi state: " +
                    firstUsefulError(error, output), true);
                wifiToggle_->setEnabled(true);
                return;
            }
            const QString state = output.trimmed() == "enabled" ? "off" : "on";
            runCommand("nmcli", {"radio", "wifi", state},
                [this](bool changed, const QString &result, const QString &changeError) {
                    if (!changed) {
                        setNetworkStatus("Could not change Wi-Fi state: " +
                            firstUsefulError(changeError, result), true);
                    }
                    refreshNetwork();
                });
        });
}

void SystemControls::connectSelectedNetwork() {
    QListWidgetItem *item = networkList_->currentItem();
    if (!item || networkConnecting_) return;
    if (item->data(Qt::UserRole + 2).toBool()) {
        disconnectWifi();
        return;
    }
    const QString ssid = item->data(Qt::UserRole).toString();
    auto *process = new QProcess(this);
    auto *timeout = new QTimer(process);
    auto promptShown = std::make_shared<bool>(false);
    auto cancelled = std::make_shared<bool>(false);
    auto outputBuffer = std::make_shared<QString>();
    timeout->setSingleShot(true);
    timeout->setInterval(60000);
    process->setProcessChannelMode(QProcess::MergedChannels);
    networkConnecting_ = true;
    networkConnect_->setEnabled(false);
    setNetworkStatus(QString("Connecting to %1…").arg(ssid));
    connect(timeout, &QTimer::timeout, process, [process]() {
        process->setProperty("xowmTimedOut", true);
        process->kill();
    });
    connect(process, &QProcess::readyReadStandardOutput, this,
        [this, process, timeout, ssid, promptShown, cancelled, outputBuffer]() {
            const QString output = QString::fromLocal8Bit(process->readAllStandardOutput());
            *outputBuffer += output;
            const QString lowered = outputBuffer->toLower();
            if (*promptShown || (!lowered.contains("password") && !lowered.contains("secret"))) return;
            *promptShown = true;
            bool accepted = false;
            QString password = QInputDialog::getText(networkPopup_, "Connect to Wi-Fi",
                QString("Password for %1:").arg(ssid), QLineEdit::Password, {}, &accepted);
            if (!accepted) {
                *cancelled = true;
                process->kill();
                return;
            }
            process->write(password.toUtf8() + '\n');
            password.fill(QChar('\0'));
            timeout->start();
        });
    connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
        [this, process, timeout, ssid, cancelled, outputBuffer](int exitCode, QProcess::ExitStatus status) {
            timeout->stop();
            networkConnecting_ = false;
            networkConnect_->setEnabled(true);
            *outputBuffer += QString::fromLocal8Bit(process->readAllStandardOutput());
            const QString output = outputBuffer->trimmed();
            const QString error = QString::fromLocal8Bit(process->readAllStandardError()).trimmed();
            const bool timedOut = process->property("xowmTimedOut").toBool();
            const bool connected = !timedOut && status == QProcess::NormalExit && exitCode == 0;
            process->deleteLater();
            if (!*cancelled) {
                setNetworkStatus(connected ? QString("Connected to %1").arg(ssid)
                    : "Could not connect: " +
                        (timedOut ? QString("The operation timed out.")
                                  : firstUsefulError(error, output)), !connected);
            }
            refreshNetwork();
        });
    connect(process, &QProcess::errorOccurred, this, [this, process, timeout](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        timeout->stop();
        networkConnecting_ = false;
        networkConnect_->setEnabled(true);
        setNetworkStatus("Could not start nmcli: " + process->errorString(), true);
        process->deleteLater();
    });
    process->start(QStandardPaths::findExecutable("nmcli"),
                   {"--ask", "device", "wifi", "connect", ssid});
    timeout->start();
}

void SystemControls::disconnectWifi() {
    networkConnect_->setEnabled(false);
    setNetworkStatus("Disconnecting Wi-Fi…");
    runCommand("nmcli", {"-t", "-e", "yes", "-f", "DEVICE,TYPE,STATE", "device", "status"},
        [this](bool ok, const QString &output, const QString &error) {
            if (!ok) {
                networkConnect_->setEnabled(true);
                setNetworkStatus("Could not find the active Wi-Fi device: " +
                    firstUsefulError(error, output), true);
                return;
            }
            QString device;
            for (const QString &line : output.split('\n', Qt::SkipEmptyParts)) {
                const QStringList fields = splitNmcliFields(line);
                if (fields.size() >= 3 && fields.at(1) == "wifi" &&
                    fields.at(2).startsWith("connected")) {
                    device = fields.at(0);
                    break;
                }
            }
            if (device.isEmpty()) {
                networkConnect_->setEnabled(true);
                setNetworkStatus("No active Wi-Fi connection to disconnect.");
                return;
            }
            runCommand("nmcli", {"device", "disconnect", device},
                [this](bool disconnected, const QString &result, const QString &disconnectError) {
                    networkConnect_->setEnabled(true);
                    if (!disconnected) {
                        setNetworkStatus("Could not disconnect: " +
                            firstUsefulError(disconnectError, result), true);
                    }
                    refreshNetwork();
                });
        });
}

void SystemControls::setNetworkStatus(const QString &text, bool isError) {
    if (!networkStatus_) return;
    networkStatus_->setText(text);
    const auto palette = ThemeEngine::resolvePalette(config_);
    networkStatus_->setStyleSheet(isError
        ? QString("color: %1;").arg(palette.accent.name()) : QString());
}

void SystemControls::refreshAudio() {
    if (audioRefreshing_) return;
    audioRefreshing_ = true;
    audioStatus_->setText("Refreshing audio devices…");
    auto remaining = std::make_shared<int>(6);
    auto errors = std::make_shared<QStringList>();
    const auto completed = [this, remaining, errors](bool ok, const QString &output,
                                                      const QString &error) {
        if (!ok) errors->append(firstUsefulError(error, output));
        --*remaining;
        if (*remaining == 0) {
            audioRefreshing_ = false;
            audioStatus_->setText(errors->isEmpty() ? "Audio controls are ready."
                : "Some audio controls are unavailable: " + errors->first());
        }
    };
    runCommand("pactl", {"-f", "json", "list", "sinks"},
        [this, completed](bool ok, const QString &output, const QString &error) {
            if (ok) {
                const QJsonDocument doc = QJsonDocument::fromJson(output.toUtf8());
                audioOutput_->clear();
                if (doc.isArray()) {
                    for (const auto &value : doc.array()) {
                        if (!value.isObject()) continue;
                        const auto object = value.toObject();
                        const QString name = object.value("name").toString();
                        if (!name.isEmpty()) {
                            audioOutput_->addItem(object.value("description").toString(name), name);
                        }
                    }
                }
            }
            completed(ok, output, error);
        });
    runCommand("pactl", {"-f", "json", "list", "sources"},
        [this, completed](bool ok, const QString &output, const QString &error) {
            if (ok) {
                const QJsonDocument doc = QJsonDocument::fromJson(output.toUtf8());
                audioInput_->clear();
                if (doc.isArray()) {
                    for (const auto &value : doc.array()) {
                        if (!value.isObject()) continue;
                        const auto object = value.toObject();
                        const QString name = object.value("name").toString();
                        if (!name.isEmpty() && !name.endsWith(".monitor")) {
                            audioInput_->addItem(object.value("description").toString(name), name);
                        }
                    }
                }
            }
            completed(ok, output, error);
        });
    runCommand("pactl", {"get-default-sink"}, [this, completed]
        (bool ok, const QString &output, const QString &error) {
            if (ok) {
                const int index = audioOutput_->findData(output.trimmed());
                if (index >= 0) audioOutput_->setCurrentIndex(index);
            }
            completed(ok, output, error);
        });
    runCommand("pactl", {"get-default-source"}, [this, completed]
        (bool ok, const QString &output, const QString &error) {
            if (ok) {
                const int index = audioInput_->findData(output.trimmed());
                if (index >= 0) audioInput_->setCurrentIndex(index);
            }
            completed(ok, output, error);
        });
    runCommand("pactl", {"get-sink-volume", "@DEFAULT_SINK@"}, [this, completed]
        (bool ok, const QString &output, const QString &error) {
            static const QRegularExpression volumePattern("(\\d+)%");
            const auto match = volumePattern.match(output);
            if (ok && match.hasMatch()) audioOutputVolume_->setValue(qBound(0, match.captured(1).toInt(), 150));
            completed(ok && match.hasMatch(), output, error);
        });
    runCommand("pactl", {"get-source-volume", "@DEFAULT_SOURCE@"}, [this, completed]
        (bool ok, const QString &output, const QString &error) {
            static const QRegularExpression volumePattern("(\\d+)%");
            const auto match = volumePattern.match(output);
            if (ok && match.hasMatch()) audioInputVolume_->setValue(qBound(0, match.captured(1).toInt(), 150));
            completed(ok && match.hasMatch(), output, error);
        });
    runCommand("pactl", {"get-sink-mute", "@DEFAULT_SINK@"}, [this](bool ok, const QString &output, const QString &) {
        audioOutputMute_->setText(ok && output.endsWith("yes") ? "Unmute output" : "Mute output");
    });
    runCommand("pactl", {"get-source-mute", "@DEFAULT_SOURCE@"}, [this](bool ok, const QString &output, const QString &) {
        audioInputMute_->setText(ok && output.endsWith("yes") ? "Unmute input" : "Mute input");
    });
}

void SystemControls::setAudioVolume(const QString &kind, int value) {
    const QString target = kind == "sink" ? "@DEFAULT_SINK@" : "@DEFAULT_SOURCE@";
    const QString command = "set-" + kind + "-volume";
    runCommand("pactl", {command, target, QString::number(value) + "%"},
        [this](bool ok, const QString &output, const QString &error) {
            if (!ok) audioStatus_->setText("Could not adjust volume: " +
                firstUsefulError(error, output));
        });
}

void SystemControls::setAudioDevice(const QString &kind, const QString &device) {
    const QString command = kind == "sink" ? "set-default-sink" : "set-default-source";
    runCommand("pactl", {command, device}, [this](bool ok, const QString &output, const QString &error) {
        if (!ok) audioStatus_->setText("Could not select audio device: " +
            firstUsefulError(error, output));
        refreshAudio();
    });
}

void SystemControls::refreshPowerProfiles() {
    config_.load();
    displayMode_->setCurrentIndex(qMax(0, displayMode_->findData(config_.displayPowerMode)));
    const bool customTimeouts = config_.displayPowerMode == "timeouts";
    screenSaver_->setEnabled(customTimeouts);
    dpmsStandby_->setEnabled(customTimeouts);
    dpmsSuspend_->setEnabled(customTimeouts);
    dpmsOff_->setEnabled(customTimeouts);
    screenSaver_->setValue(qBound(0, config_.screenSaverTimeoutSeconds, 86400));
    dpmsStandby_->setValue(qBound(0, config_.dpmsStandbySeconds, 86400));
    dpmsSuspend_->setValue(qBound(0, config_.dpmsSuspendSeconds, 86400));
    dpmsOff_->setValue(qBound(0, config_.dpmsOffSeconds, 86400));
    runCommand("powerprofilesctl", {"list"},
        [this](bool ok, const QString &output, const QString &error) {
            powerProfile_->clear();
            if (!ok) {
                powerProfile_->setEnabled(false);
                powerStatus_->setText("Power profiles unavailable: " +
                    firstUsefulError(error, output));
                return;
            }
            static const QRegularExpression profileLine(
                QStringLiteral("^\\s*(\\*)?\\s*([a-zA-Z0-9_-]+):"));
            QString active;
            for (const QString &line : output.split('\n')) {
                const auto match = profileLine.match(line);
                if (!match.hasMatch()) continue;
                const QString profile = match.captured(2);
                if (match.captured(1) == "*") active = profile;
                QString label = profile;
                label.replace('-', ' ');
                powerProfile_->addItem(label, profile);
            }
            const int activeIndex = powerProfile_->findData(active);
            if (activeIndex >= 0) powerProfile_->setCurrentIndex(activeIndex);
            powerProfile_->setEnabled(powerProfile_->count() > 0);
            powerStatus_->setText(active.isEmpty()
                ? "Display settings are saved to ~/.xowmrc."
                : QString("Active profile: %1").arg(active));
        });
}

void SystemControls::setPowerProfile(const QString &profile) {
    powerProfile_->setEnabled(false);
    powerStatus_->setText("Changing power profile…");
    runCommand("powerprofilesctl", {"set", profile},
        [this, profile](bool ok, const QString &output, const QString &error) {
            powerProfile_->setEnabled(true);
            if (!ok) {
                powerStatus_->setText("Could not change power profile: " +
                    firstUsefulError(error, output));
                refreshPowerProfiles();
                return;
            }
            powerStatus_->setText("Active profile: " + profile);
        });
}

void SystemControls::saveDisplaySettings() {
    config_.displayPowerMode = displayMode_->currentData().toString();
    config_.screenSaverTimeoutSeconds = screenSaver_->value();
    config_.dpmsStandbySeconds = dpmsStandby_->value();
    config_.dpmsSuspendSeconds = dpmsSuspend_->value();
    config_.dpmsOffSeconds = dpmsOff_->value();
    if (!config_.save()) {
        powerStatus_->setText("Could not save ~/.xowmrc.");
        return;
    }
    powerStatus_->setText("Saved. The running X.OWM session applies these settings.");
}

void SystemControls::openDisplaySettings() {
    const QList<QPair<QString, QStringList>> candidates = {
        {"arandr", {}},
        {"lxrandr", {}},
        {"xfce4-display-settings", {}},
        {"systemsettings", {"kcm_kscreen"}},
        {"gnome-control-center", {"display"}}
    };
    for (const auto &candidate : candidates) {
        const QString program = QStandardPaths::findExecutable(candidate.first);
        if (!program.isEmpty()) {
            if (!QProcess::startDetached(program, candidate.second)) {
                powerStatus_->setText("Could not start " + candidate.first + ".");
            }
            return;
        }
    }
    powerStatus_->setText("No graphical display settings tool was found.");
}
