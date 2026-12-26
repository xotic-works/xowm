#include <QApplication>
#include <QDialog>
#include <QInputDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QTextStream>
#include <QVBoxLayout>
#include <memory>

namespace {

struct CommandResult {
    bool ok = false;
    QString output;
    QString error;
};

struct ConnectPromptState {
    bool passwordRequested = false;
    bool cancelled = false;
    QString output;
};

CommandResult runNmcli(const QStringList &arguments, int timeoutMs = 8000) {
    QProcess process;
    process.start("nmcli", arguments);
    if (!process.waitForStarted(2000) || !process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished();
        return {false, {}, "nmcli did not finish in time"};
    }
    return {process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0,
            QString::fromLocal8Bit(process.readAllStandardOutput()).trimmed(),
            QString::fromLocal8Bit(process.readAllStandardError()).trimmed()};
}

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

class NetworkWindow final : public QDialog {
public:
    explicit NetworkWindow(QWidget *parent = nullptr) : QDialog(parent) {
        setWindowTitle("X.OWM Network");
        resize(480, 520);
        auto *layout = new QVBoxLayout(this);
        status_ = new QLabel(this);
        layout->addWidget(status_);
        auto *controls = new QHBoxLayout();
        wifiButton_ = new QPushButton(this);
        auto *refresh = new QPushButton("Refresh Networks", this);
        auto *settings = new QPushButton("Network Settings", this);
        controls->addWidget(wifiButton_);
        controls->addWidget(refresh);
        controls->addWidget(settings);
        layout->addLayout(controls);
        networks_ = new QListWidget(this);
        layout->addWidget(networks_, 1);
        auto *connect = new QPushButton("Connect", this);
        layout->addWidget(connect);

        QObject::connect(refresh, &QPushButton::clicked, this, [this]() { refreshNetworks(); });
        QObject::connect(connect, &QPushButton::clicked, this, [this]() { connectSelected(); });
        QObject::connect(networks_, &QListWidget::itemDoubleClicked, this,
                         [this]() { connectSelected(); });
        QObject::connect(settings, &QPushButton::clicked, this, [this]() { openSettings(); });
        QObject::connect(wifiButton_, &QPushButton::clicked, this, [this]() {
            const auto state = runNmcli({"radio", "wifi"});
            const bool enabled = state.output.trimmed() == "enabled";
            const auto result = runNmcli({"radio", "wifi", enabled ? "off" : "on"});
            if (!result.ok) showError("Could not change Wi-Fi state", result.error);
            refreshNetworks();
        });
        refreshNetworks();
    }

    void refreshNetworks() {
        const auto state = runNmcli({"-t", "-f", "STATE", "general"});
        const auto radio = runNmcli({"radio", "wifi"});
        const bool wifiEnabled = radio.ok && radio.output == "enabled";
        wifiButton_->setText(wifiEnabled ? "Turn Wi-Fi Off" : "Turn Wi-Fi On");
        status_->setText(state.ok ? QString("Network status: %1").arg(state.output)
                                  : "NetworkManager is unavailable");
        networks_->clear();
        if (!wifiEnabled) return;

        const auto result = runNmcli({"-t", "-e", "yes", "-f", "IN-USE,SSID,SECURITY,SIGNAL",
                                      "device", "wifi", "list", "--rescan", "yes"});
        if (!result.ok) {
            status_->setText("Could not scan for Wi-Fi networks: " + result.error);
            return;
        }
        for (const QString &line : result.output.split('\n', Qt::SkipEmptyParts)) {
            const QStringList fields = splitNmcliFields(line);
            if (fields.size() < 4 || fields.at(1).isEmpty()) continue;
            const QString active = fields.at(0) == "*"
                ? QStringLiteral("Connected · ")
                : QString();
            const QString security = fields.at(2).isEmpty()
                ? QStringLiteral("Open")
                : fields.at(2);
            auto *item = new QListWidgetItem(
                QString("%1%2  —  %3  —  %4%")
                    .arg(active, fields.at(1), security, fields.at(3)), networks_);
            item->setData(Qt::UserRole, fields.at(1));
            item->setData(Qt::UserRole + 1, fields.at(2));
            item->setData(Qt::UserRole + 2, fields.at(0) == "*");
        }
        if (networks_->count() > 0) networks_->setCurrentRow(0);
    }

private:
    void connectWithPasswordPrompt(const QString &ssid) {
        if (activeConnect_) return;
        auto *process = new QProcess(this);
        auto *timeout = new QTimer(process);
        const auto promptState = std::make_shared<ConnectPromptState>();
        timeout->setSingleShot(true);
        timeout->setInterval(60000);
        process->setProcessChannelMode(QProcess::MergedChannels);
        activeConnect_ = process;

        QObject::connect(timeout, &QTimer::timeout, process, [process]() {
            process->kill();
        });
        QObject::connect(process, &QProcess::readyReadStandardOutput, this,
                         [this, process, timeout, ssid, promptState]() {
            promptState->output += QString::fromLocal8Bit(process->readAllStandardOutput());
            const QString lowered = promptState->output.toLower();
            if (promptState->passwordRequested ||
                (!lowered.contains("password") && !lowered.contains("secret"))) {
                return;
            }
            promptState->passwordRequested = true;
            bool accepted = false;
            QString password = QInputDialog::getText(this, "Connect to Wi-Fi",
                QString("Password for %1:").arg(ssid), QLineEdit::Password, {}, &accepted);
            if (!accepted) {
                promptState->cancelled = true;
                process->kill();
                return;
            }
            process->write(password.toUtf8() + '\n');
            password.fill(QChar('\0'));
            timeout->start();
        });
        QObject::connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
                         this, [this, process, timeout, ssid, promptState](int exitCode, QProcess::ExitStatus status) {
            timeout->stop();
            const QString result = QString::fromLocal8Bit(process->readAllStandardOutput()).trimmed();
            if (activeConnect_ == process) activeConnect_ = nullptr;
            if (!promptState->cancelled && (status != QProcess::NormalExit || exitCode != 0)) {
                showError("Could not connect", result);
            } else if (!promptState->cancelled) {
                status_->setText(QString("Connected to %1").arg(ssid));
            }
            process->deleteLater();
            refreshNetworks();
        });
        QObject::connect(process, &QProcess::errorOccurred, this,
                         [this, process, timeout](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart) return;
            timeout->stop();
            if (activeConnect_ == process) activeConnect_ = nullptr;
            showError("Could not start nmcli", process->errorString());
            process->deleteLater();
        });
        process->start("nmcli", {"--ask", "device", "wifi", "connect", ssid});
        timeout->start();
    }

    void connectSelected() {
        QListWidgetItem *item = networks_->currentItem();
        if (!item) return;
        const QString ssid = item->data(Qt::UserRole).toString();
        const QString security = item->data(Qt::UserRole + 1).toString();
        if (item->data(Qt::UserRole + 2).toBool()) return;

        if (!security.isEmpty()) {
            const auto saved = runNmcli({"connection", "show", "id", ssid});
            if (!saved.ok) {
                connectWithPasswordPrompt(ssid);
                return;
            }
            const auto activated = runNmcli({"connection", "up", "id", ssid}, 30000);
            if (!activated.ok) showError("Could not connect", activated.error);
            refreshNetworks();
            return;
        }

        const auto activated = runNmcli({"device", "wifi", "connect", ssid}, 30000);
        if (!activated.ok) showError("Could not connect", activated.error);
        refreshNetworks();
    }

    void openSettings() {
        if (!QProcess::startDetached("nm-connection-editor")) {
            QMessageBox::information(this, "Network Settings",
                "Install NetworkManager's nm-connection-editor to create or edit saved connections.");
        }
    }

    void showError(const QString &title, const QString &details) {
        QMessageBox::warning(this, title, details.isEmpty() ? "NetworkManager reported an error." : details);
    }

    QLabel *status_ = nullptr;
    QPushButton *wifiButton_ = nullptr;
    QListWidget *networks_ = nullptr;
    QProcess *activeConnect_ = nullptr;
};

} // namespace

int main(int argc, char **argv) {
    if (argc > 1) {
        const QString argument = QString::fromLocal8Bit(argv[1]);
        if (argument == "--help" || argument == "-h") {
            QTextStream(stdout) << "Usage: xowm-nm\nNetworkManager tray controls and Wi-Fi connection window.\n";
            return 0;
        }
        if (argument == "--version" || argument == "-v") {
            QTextStream(stdout) << "xowm-nm 1.0.0\n";
            return 0;
        }
    }
    QApplication app(argc, argv);
    app.setApplicationName("X.OWM Network");
    app.setQuitOnLastWindowClosed(false);

    if (QProcess::execute("nmcli", {"--version"}) != 0) {
        QMessageBox::critical(nullptr, "X.OWM Network",
                              "NetworkManager's nmcli command is required.");
        return 1;
    }

    NetworkWindow window;
    QMenu menu;
    QSystemTrayIcon tray(QIcon::fromTheme("network-wireless"), &app);
    tray.setToolTip("X.OWM Network");
    auto *open = menu.addAction("Open Network Controls");
    auto *refresh = menu.addAction("Refresh");
    menu.addSeparator();
    auto *quit = menu.addAction("Quit X.OWM Network");
    QObject::connect(open, &QAction::triggered, &window, [&window]() {
        window.show();
        window.raise();
        window.activateWindow();
        window.refreshNetworks();
    });
    QObject::connect(refresh, &QAction::triggered, &window, [&window]() { window.refreshNetworks(); });
    QObject::connect(quit, &QAction::triggered, &app, &QApplication::quit);
    tray.setContextMenu(&menu);
    QObject::connect(&tray, &QSystemTrayIcon::activated, &window,
                     [&window](QSystemTrayIcon::ActivationReason reason) {
        if (reason != QSystemTrayIcon::Trigger) return;
        window.show();
        window.raise();
        window.activateWindow();
        window.refreshNetworks();
    });
    tray.show();
    QTimer refreshTimer;
    auto refreshStatus = [&window, &tray]() {
        const auto state = runNmcli({"-t", "-f", "STATE", "general"});
        const auto radio = runNmcli({"radio", "wifi"});
        const bool wifiEnabled = radio.ok && radio.output == "enabled";
        const bool connected = state.ok && state.output.startsWith("connected");
        tray.setIcon(QIcon::fromTheme(!wifiEnabled ? "network-wireless-off"
            : connected ? "network-wireless-connected" : "network-wireless"));
        tray.setToolTip(connected ? "X.OWM Network — connected"
            : wifiEnabled ? "X.OWM Network — Wi-Fi enabled" : "X.OWM Network — Wi-Fi disabled");
        window.refreshNetworks();
    };
    QObject::connect(&refreshTimer, &QTimer::timeout, &window, refreshStatus);
    refreshTimer.start(30000);
    window.show();
    return app.exec();
}
