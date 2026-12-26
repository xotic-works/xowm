#include <QApplication>
#include <QCoreApplication>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QStandardPaths>
#include <QTextStream>
#include <QVBoxLayout>
#include <QWidget>

namespace {

class ControlPanel final : public QWidget {
public:
    ControlPanel() {
        setWindowTitle("X.OWM Control Panel");
        setWindowIcon(QIcon::fromTheme("preferences-system"));
        resize(520, 360);

        auto *layout = new QVBoxLayout(this);
        auto *heading = new QLabel("X.OWM Control Panel", this);
        QFont headingFont = heading->font();
        headingFont.setBold(true);
        headingFont.setPointSize(headingFont.pointSize() + 4);
        heading->setFont(headingFont);
        layout->addWidget(heading);

        auto *note = new QLabel(
            "Network, audio, and display power settings for your X.OWM session.", this);
        note->setWordWrap(true);
        layout->addWidget(note);

        addControl(layout, "Network", "network-wireless",
                   "Wi-Fi networks and NetworkManager connection controls.",
                   "xowm-nm");
        addControl(layout, "Audio", "audio-volume-high",
                   "Output and input devices, volume, and mute controls.",
                   "xowm-pa");
        addControl(layout, "Power & Display", "preferences-system-power-management",
                   "Power profiles, screen-saver timers, and monitor DPMS settings.",
                   "xowm-powerset");
        layout->addStretch(1);
    }

private:
    void addControl(QVBoxLayout *layout, const QString &title, const QString &icon,
                    const QString &description, const QString &programName) {
        auto *row = new QWidget(this);
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(8, 7, 8, 7);
        auto *iconLabel = new QLabel(row);
        iconLabel->setPixmap(QIcon::fromTheme(icon).pixmap(32, 32));
        rowLayout->addWidget(iconLabel);

        auto *textColumn = new QVBoxLayout();
        auto *titleLabel = new QLabel(title, row);
        QFont titleFont = titleLabel->font();
        titleFont.setBold(true);
        titleLabel->setFont(titleFont);
        auto *descriptionLabel = new QLabel(description, row);
        descriptionLabel->setWordWrap(true);
        textColumn->addWidget(titleLabel);
        textColumn->addWidget(descriptionLabel);
        rowLayout->addLayout(textColumn, 1);

        auto *openButton = new QPushButton("Open", row);
        rowLayout->addWidget(openButton);
        layout->addWidget(row);
        connect(openButton, &QPushButton::clicked, this, [this, programName]() {
            QString program = QCoreApplication::applicationDirPath() + '/' + programName;
            if (!QFileInfo::exists(program)) {
                program = QStandardPaths::findExecutable(programName);
            }
            if (program.isEmpty() ||
                !QProcess::startDetached(program, QStringList{},
                                         QCoreApplication::applicationDirPath())) {
                QMessageBox::warning(this, "Cannot open control",
                    QString("Could not start %1. Confirm that X.OWM is installed correctly.")
                        .arg(programName));
            }
        });
    }
};

} // namespace

int main(int argc, char **argv) {
    if (argc > 1) {
        const QString argument = QString::fromLocal8Bit(argv[1]);
        if (argument == "--help" || argument == "-h") {
            QTextStream(stdout) << "Usage: xowm-controlpanel\n"
                                << "Open the X.OWM network, audio, and power controls.\n";
            return 0;
        }
        if (argument == "--version" || argument == "-v") {
            QTextStream(stdout) << "xowm-controlpanel 1.0.0\n";
            return 0;
        }
    }

    QApplication app(argc, argv);
    app.setApplicationName("X.OWM Control Panel");
    ControlPanel panel;
    panel.show();
    return app.exec();
}
