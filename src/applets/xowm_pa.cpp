#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSlider>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QTextStream>
#include <QVBoxLayout>

namespace {

struct CommandResult {
    bool ok = false;
    QString output;
    QString error;
};

CommandResult runPactl(const QStringList &arguments, int timeoutMs = 5000) {
    QProcess process;
    process.start("pactl", arguments);
    if (!process.waitForStarted(2000) || !process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished();
        return {false, {}, "pactl did not finish in time"};
    }
    return {process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0,
            QString::fromLocal8Bit(process.readAllStandardOutput()).trimmed(),
            QString::fromLocal8Bit(process.readAllStandardError()).trimmed()};
}

QList<QPair<QString, QString>> devices(const QString &kind) {
    const auto result = runPactl({"-f", "json", "list", kind});
    QList<QPair<QString, QString>> found;
    if (!result.ok) return found;
    const QJsonDocument document = QJsonDocument::fromJson(result.output.toUtf8());
    if (!document.isArray()) return found;
    for (const QJsonValue &value : document.array()) {
        if (!value.isObject()) continue;
        const QJsonObject object = value.toObject();
        const QString name = object.value("name").toString();
        if (name.isEmpty() || (kind == "sources" && name.endsWith(".monitor"))) continue;
        const QString description = object.value("description").toString(name);
        found.append({name, description});
    }
    return found;
}

int currentVolume(const QString &kind) {
    const auto result = runPactl({"get-" + kind + "-volume", "@DEFAULT_" + kind.toUpper() + "@"});
    if (!result.ok) return 0;
    static const QRegularExpression volumePattern("(\\d+)%");
    const auto match = volumePattern.match(result.output);
    return match.hasMatch() ? qBound(0, match.captured(1).toInt(), 150) : 0;
}

bool isMuted(const QString &kind) {
    const auto result = runPactl({"get-" + kind + "-mute", "@DEFAULT_" + kind.toUpper() + "@"});
    return result.ok && result.output.endsWith("yes");
}

class AudioWindow final : public QDialog {
public:
    explicit AudioWindow(QWidget *parent = nullptr) : QDialog(parent) {
        setWindowTitle("X.OWM Audio");
        resize(420, 230);
        auto *layout = new QVBoxLayout(this);
        auto *outputForm = new QFormLayout();
        outputDevice_ = new QComboBox(this);
        outputForm->addRow("Output Device:", outputDevice_);
        outputVolume_ = new QSlider(Qt::Horizontal, this);
        outputVolume_->setRange(0, 150);
        outputForm->addRow("Output Volume:", outputVolume_);
        outputMute_ = new QPushButton("Mute Output", this);
        outputForm->addRow("", outputMute_);
        layout->addLayout(outputForm);

        auto *inputForm = new QFormLayout();
        inputDevice_ = new QComboBox(this);
        inputForm->addRow("Input Device:", inputDevice_);
        inputVolume_ = new QSlider(Qt::Horizontal, this);
        inputVolume_->setRange(0, 150);
        inputForm->addRow("Input Level:", inputVolume_);
        inputMute_ = new QPushButton("Mute Input", this);
        inputForm->addRow("", inputMute_);
        layout->addLayout(inputForm);

        QObject::connect(outputDevice_, &QComboBox::currentIndexChanged, this, [this](int index) {
            if (populating_ || index < 0) return;
            const auto result = runPactl({"set-default-sink", outputDevice_->itemData(index).toString()});
            if (!result.ok) setStatus(result.error);
            refresh();
        });
        QObject::connect(inputDevice_, &QComboBox::currentIndexChanged, this, [this](int index) {
            if (populating_ || index < 0) return;
            const auto result = runPactl({"set-default-source", inputDevice_->itemData(index).toString()});
            if (!result.ok) setStatus(result.error);
            refresh();
        });
        QObject::connect(outputVolume_, &QSlider::sliderReleased, this, [this]() {
            setVolume("sink", outputVolume_->value());
        });
        QObject::connect(inputVolume_, &QSlider::sliderReleased, this, [this]() {
            setVolume("source", inputVolume_->value());
        });
        QObject::connect(outputMute_, &QPushButton::clicked, this, [this]() {
            runPactl({"set-sink-mute", "@DEFAULT_SINK@", "toggle"});
            refresh();
        });
        QObject::connect(inputMute_, &QPushButton::clicked, this, [this]() {
            runPactl({"set-source-mute", "@DEFAULT_SOURCE@", "toggle"});
            refresh();
        });
        refresh();
    }

    void refresh() {
        populating_ = true;
        fillDevices(outputDevice_, devices("sinks"), "get-default-sink");
        fillDevices(inputDevice_, devices("sources"), "get-default-source");
        outputVolume_->setValue(currentVolume("sink"));
        inputVolume_->setValue(currentVolume("source"));
        outputMute_->setText(isMuted("sink") ? "Unmute Output" : "Mute Output");
        inputMute_->setText(isMuted("source") ? "Unmute Input" : "Mute Input");
        populating_ = false;
    }

    void setVolume(const QString &kind, int value) {
        const QString target = kind == "sink" ? "@DEFAULT_SINK@" : "@DEFAULT_SOURCE@";
        const auto result = runPactl({"set-" + kind + "-volume", target, QString::number(value) + "%"});
        if (!result.ok) setStatus(result.error);
    }

private:
    void fillDevices(QComboBox *combo, const QList<QPair<QString, QString>> &items,
                     const QString &defaultCommand) {
        const auto current = runPactl({defaultCommand});
        combo->clear();
        for (const auto &item : items) combo->addItem(item.second, item.first);
        const int index = combo->findData(current.output);
        if (index >= 0) combo->setCurrentIndex(index);
    }

    void setStatus(const QString &text) {
        setWindowTitle(text.isEmpty() ? "X.OWM Audio" : "X.OWM Audio — " + text);
    }

    bool populating_ = false;
    QComboBox *outputDevice_ = nullptr;
    QComboBox *inputDevice_ = nullptr;
    QSlider *outputVolume_ = nullptr;
    QSlider *inputVolume_ = nullptr;
    QPushButton *outputMute_ = nullptr;
    QPushButton *inputMute_ = nullptr;
};

} // namespace

int main(int argc, char **argv) {
    if (argc > 1) {
        const QString argument = QString::fromLocal8Bit(argv[1]);
        if (argument == "--help" || argument == "-h") {
            QTextStream(stdout) << "Usage: xowm-pa\nPulseAudio-compatible tray controls and audio device window.\n";
            return 0;
        }
        if (argument == "--version" || argument == "-v") {
            QTextStream(stdout) << "xowm-pa 1.0.0\n";
            return 0;
        }
    }
    QApplication app(argc, argv);
    app.setApplicationName("X.OWM Audio");
    app.setQuitOnLastWindowClosed(false);

    if (QProcess::execute("pactl", {"info"}) != 0) {
        QMessageBox::critical(nullptr, "X.OWM Audio",
                              "A PulseAudio-compatible server and pactl command are required.");
        return 1;
    }

    AudioWindow window;
    QMenu menu;
    QSystemTrayIcon tray(QIcon::fromTheme("audio-volume-high"), &app);
    tray.setToolTip("X.OWM Audio Controls");
    auto *open = menu.addAction("Open Audio Controls");
    auto *mute = menu.addAction("Toggle Output Mute");
    auto *quieter = menu.addAction("Decrease Volume");
    auto *louder = menu.addAction("Increase Volume");
    menu.addSeparator();
    auto *quit = menu.addAction("Quit X.OWM Audio");
    QObject::connect(open, &QAction::triggered, &window, [&window]() {
        window.show();
        window.raise();
        window.activateWindow();
        window.refresh();
    });
    QObject::connect(mute, &QAction::triggered, &window, [&window]() {
        runPactl({"set-sink-mute", "@DEFAULT_SINK@", "toggle"});
        window.refresh();
    });
    QObject::connect(quieter, &QAction::triggered, &window, [&window]() {
        window.setVolume("sink", qMax(0, currentVolume("sink") - 5));
        window.refresh();
    });
    QObject::connect(louder, &QAction::triggered, &window, [&window]() {
        window.setVolume("sink", qMin(150, currentVolume("sink") + 5));
        window.refresh();
    });
    QObject::connect(quit, &QAction::triggered, &app, &QApplication::quit);
    tray.setContextMenu(&menu);
    QObject::connect(&tray, &QSystemTrayIcon::activated, &window,
                     [&window](QSystemTrayIcon::ActivationReason reason) {
        if (reason != QSystemTrayIcon::Trigger) return;
        window.show();
        window.raise();
        window.activateWindow();
        window.refresh();
    });
    tray.show();
    QTimer refreshTimer;
    auto refreshStatus = [&window, &tray]() {
        const bool muted = isMuted("sink");
        const int volume = currentVolume("sink");
        tray.setIcon(QIcon::fromTheme(muted ? "audio-volume-muted"
            : volume < 35 ? "audio-volume-low" : volume < 70 ? "audio-volume-medium" : "audio-volume-high"));
        tray.setToolTip(QString("X.OWM Audio — %1%2")
            .arg(muted ? "Muted" : QString::number(volume), muted ? QString() : "%"));
        window.refresh();
    };
    QObject::connect(&refreshTimer, &QTimer::timeout, &window, refreshStatus);
    refreshTimer.start(5000);
    window.show();
    return app.exec();
}
