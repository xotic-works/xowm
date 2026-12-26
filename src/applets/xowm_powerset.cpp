#include "config/config.hpp"

#include <QApplication>
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTextStream>
#include <QVBoxLayout>
#include <QWidget>

namespace {

class PowerSettings final : public QWidget {
public:
    PowerSettings() {
        setWindowTitle("X.OWM Power & Display");
        resize(520, 420);
        config_.load();

        auto *layout = new QVBoxLayout(this);
        auto *profilesForm = new QFormLayout();
        profileCombo_ = new QComboBox(this);
        profilesForm->addRow("Power profile:", profileCombo_);
        layout->addLayout(profilesForm);

        status_ = new QLabel(this);
        status_->setWordWrap(true);
        layout->addWidget(status_);

        auto *displayForm = new QFormLayout();
        displayMode_ = new QComboBox(this);
        displayMode_->addItem("Use current system settings", "system");
        displayMode_->addItem("Set custom timeouts", "timeouts");
        displayMode_->addItem("Keep display awake", "awake");
        displayForm->addRow("Display behavior:", displayMode_);
        screenSaver_ = makeTimeout();
        standby_ = makeTimeout();
        suspend_ = makeTimeout();
        powerOff_ = makeTimeout();
        displayForm->addRow("Screen saver after:", screenSaver_);
        displayForm->addRow("Monitor standby after:", standby_);
        displayForm->addRow("Monitor suspend after:", suspend_);
        displayForm->addRow("Monitor power-off after:", powerOff_);
        auto *displayNote = new QLabel("Display timers count inactivity; 0 disables a timer. "
            "Keep display awake disables X11 screen blanking and DPMS while X.OWM is running. "
            "It cannot prevent operating-system suspend or lid-close actions.", this);
        displayNote->setWordWrap(true);
        layout->addWidget(displayNote);
        layout->addLayout(displayForm);

        auto *saveButton = new QPushButton("Save Display Settings", this);
        layout->addWidget(saveButton);
        layout->addStretch(1);

        connect(profileCombo_, QOverload<int>::of(&QComboBox::activated),
                this, [this](int index) { setPowerProfile(index); });
        connect(displayMode_, QOverload<int>::of(&QComboBox::currentIndexChanged),
                this, [this]() { updateTimeoutControls(); });
        connect(saveButton, &QPushButton::clicked, this, [this]() { saveDisplaySettings(); });

        loadDisplaySettings();
        loadPowerProfiles();
    }

private:
    QSpinBox *makeTimeout() {
        auto *spin = new QSpinBox(this);
        spin->setRange(0, 86400);
        spin->setSuffix(" seconds");
        spin->setSpecialValueText("Disabled");
        return spin;
    }

    void loadDisplaySettings() {
        displayMode_->setCurrentIndex(qMax(0, displayMode_->findData(config_.displayPowerMode)));
        screenSaver_->setValue(qBound(0, config_.screenSaverTimeoutSeconds, 86400));
        standby_->setValue(qBound(0, config_.dpmsStandbySeconds, 86400));
        suspend_->setValue(qBound(0, config_.dpmsSuspendSeconds, 86400));
        powerOff_->setValue(qBound(0, config_.dpmsOffSeconds, 86400));
        updateTimeoutControls();
    }

    void updateTimeoutControls() {
        const bool custom = displayMode_->currentData().toString() == "timeouts";
        screenSaver_->setEnabled(custom);
        standby_->setEnabled(custom);
        suspend_->setEnabled(custom);
        powerOff_->setEnabled(custom);
    }

    void loadPowerProfiles() {
        const QString program = QStandardPaths::findExecutable("powerprofilesctl");
        if (program.isEmpty()) {
            profileCombo_->setEnabled(false);
            status_->setText("Power profiles are unavailable: powerprofilesctl is not installed.");
            return;
        }
        profileCombo_->setEnabled(false);
        status_->setText("Reading available power profiles...");
        auto *process = new QProcess(this);
        profileProcess_ = process;
        connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
                this, [this, process](int exitCode, QProcess::ExitStatus exitStatus) {
            const QString output = QString::fromLocal8Bit(process->readAllStandardOutput()).trimmed();
            const QString error = QString::fromLocal8Bit(process->readAllStandardError()).trimmed();
            if (profileProcess_ == process) profileProcess_ = nullptr;
            process->deleteLater();
            if (exitStatus != QProcess::NormalExit || exitCode != 0) {
                profileCombo_->setEnabled(false);
                status_->setText("Power profiles are unavailable: " +
                    (error.isEmpty() ? output : error));
                return;
            }

            static const QRegularExpression profileLine(
                QStringLiteral("^\\s*(\\*)?\\s*([a-zA-Z0-9_-]+):"));
            QString active;
            profileCombo_->clear();
            for (const QString &line : output.split('\n')) {
                const auto match = profileLine.match(line);
                if (!match.hasMatch()) continue;
                const QString profile = match.captured(2);
                if (match.captured(1) == "*") active = profile;
                if (profileCombo_->findData(profile) < 0) {
                    QString displayName = profile;
                    displayName.replace('-', ' ');
                    profileCombo_->addItem(displayName, profile);
                }
            }
            const int activeIndex = profileCombo_->findData(active);
            if (activeIndex >= 0) profileCombo_->setCurrentIndex(activeIndex);
            profileCombo_->setEnabled(profileCombo_->count() > 0);
            status_->setText(active.isEmpty()
                ? "Power profiles are listed, but no active profile was reported."
                : QString("Active power profile: %1").arg(active));
        });
        connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart) return;
            if (profileProcess_ == process) profileProcess_ = nullptr;
            profileCombo_->setEnabled(false);
            status_->setText("Could not start powerprofilesctl: " + process->errorString());
            process->deleteLater();
        });
        process->start(program, {"list"});
    }

    void setPowerProfile(int index) {
        if (index < 0) return;
        const QString profile = profileCombo_->itemData(index).toString();
        const QString program = QStandardPaths::findExecutable("powerprofilesctl");
        if (program.isEmpty()) {
            status_->setText("Could not change profile: powerprofilesctl is not installed.");
            return;
        }
        profileCombo_->setEnabled(false);
        status_->setText("Changing power profile...");
        auto *process = new QProcess(this);
        connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
                this, [this, process, profile](int exitCode, QProcess::ExitStatus exitStatus) {
            const QString output = QString::fromLocal8Bit(process->readAllStandardOutput()).trimmed();
            const QString error = QString::fromLocal8Bit(process->readAllStandardError()).trimmed();
            process->deleteLater();
            if (exitStatus != QProcess::NormalExit || exitCode != 0) {
                status_->setText("Could not change power profile: " +
                    (error.isEmpty() ? output : error));
                loadPowerProfiles();
                return;
            }
            status_->setText("Active power profile: " + profile);
            profileCombo_->setEnabled(true);
        });
        connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart) return;
            status_->setText("Could not start powerprofilesctl: " + process->errorString());
            process->deleteLater();
            loadPowerProfiles();
        });
        process->start(program, {"set", profile});
    }

    void saveDisplaySettings() {
        config_.displayPowerMode = displayMode_->currentData().toString();
        config_.screenSaverTimeoutSeconds = screenSaver_->value();
        config_.dpmsStandbySeconds = standby_->value();
        config_.dpmsSuspendSeconds = suspend_->value();
        config_.dpmsOffSeconds = powerOff_->value();
        if (!config_.save()) {
            status_->setText("Could not save ~/.xowmrc.");
            return;
        }
        status_->setText("Display settings saved. A running X.OWM session will apply them shortly.");
    }

    XowmConfig config_;
    QComboBox *profileCombo_ = nullptr;
    QComboBox *displayMode_ = nullptr;
    QSpinBox *screenSaver_ = nullptr;
    QSpinBox *standby_ = nullptr;
    QSpinBox *suspend_ = nullptr;
    QSpinBox *powerOff_ = nullptr;
    QLabel *status_ = nullptr;
    QProcess *profileProcess_ = nullptr;
};

} // namespace

int main(int argc, char **argv) {
    if (argc > 1) {
        const QString argument = QString::fromLocal8Bit(argv[1]);
        if (argument == "--help" || argument == "-h") {
            QTextStream(stdout) << "Usage: xowm-powerset\n"
                                << "Manage power-profiles-daemon and X11 display power settings.\n";
            return 0;
        }
        if (argument == "--version" || argument == "-v") {
            QTextStream(stdout) << "xowm-powerset 1.0.0\n";
            return 0;
        }
    }

    QApplication app(argc, argv);
    app.setApplicationName("X.OWM Power & Display");
    PowerSettings window;
    window.show();
    return app.exec();
}
