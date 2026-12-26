#include "core/display_power.hpp"

#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>

namespace {

bool parseYes(const QRegularExpression &pattern, const QString &text, bool fallback) {
    const auto match = pattern.match(text);
    if (!match.hasMatch()) return fallback;
    return match.captured(1).compare("yes", Qt::CaseInsensitive) == 0 ||
        match.captured(1).compare("enabled", Qt::CaseInsensitive) == 0;
}

QString describeFailure(const QStringList &arguments, int exitCode, const QByteArray &output) {
    return QString("xset %1 failed (exit %2): %3")
        .arg(arguments.join(' ')).arg(exitCode)
        .arg(QString::fromLocal8Bit(output).trimmed());
}

} // namespace

bool DisplayPowerController::runXset(const QStringList &arguments, QString *output,
                                     QString *error) const {
    const QString executable = QStandardPaths::findExecutable("xset");
    if (executable.isEmpty()) {
        if (error) *error = "The xset utility is not installed.";
        return false;
    }

    QProcess process;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert("LC_ALL", "C");
    process.setProcessEnvironment(environment);
    process.start(executable, arguments);
    if (!process.waitForStarted(2000)) {
        if (error) *error = "Could not start xset: " + process.errorString();
        return false;
    }
    if (!process.waitForFinished(3000)) {
        process.kill();
        process.waitForFinished();
        if (error) *error = "xset did not finish within the allowed time.";
        return false;
    }
    const QByteArray standardOutput = process.readAllStandardOutput();
    const QByteArray standardError = process.readAllStandardError();
    if (output) *output = QString::fromLocal8Bit(standardOutput);
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        if (error) {
            const QByteArray details = standardError.isEmpty() ? standardOutput : standardError;
            *error = describeFailure(arguments, process.exitCode(), details);
        }
        return false;
    }
    return true;
}

bool DisplayPowerController::captureSnapshot(QString *error) {
    QString output;
    if (!runXset({"q"}, &output, error)) return false;

    static const QRegularExpression saverPattern(
        QStringLiteral("timeout:\\s*(\\d+)\\s+cycle:\\s*(\\d+)"));
    static const QRegularExpression blankPattern(
        QStringLiteral("prefer blanking:\\s*(yes|no)\\s+allow exposures:\\s*(yes|no)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression dpmsTimeoutPattern(
        QStringLiteral("Standby:\\s*(\\d+)\\s+Suspend:\\s*(\\d+)\\s+Off:\\s*(\\d+)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression dpmsEnabledPattern(
        QStringLiteral("DPMS is (Enabled|Disabled)"), QRegularExpression::CaseInsensitiveOption);

    const auto saver = saverPattern.match(output);
    if (!saver.hasMatch()) {
        if (error) *error = "xset did not report screen-saver timeout settings.";
        return false;
    }
    Snapshot captured;
    captured.screenSaverTimeout = saver.captured(1).toInt();
    captured.screenSaverCycle = saver.captured(2).toInt();

    const auto blank = blankPattern.match(output);
    if (blank.hasMatch()) {
        captured.preferBlanking = blank.captured(1).compare("yes", Qt::CaseInsensitive) == 0;
        captured.allowExposures = blank.captured(2).compare("yes", Qt::CaseInsensitive) == 0;
    }
    const auto dpmsTimeouts = dpmsTimeoutPattern.match(output);
    const auto dpmsEnabled = dpmsEnabledPattern.match(output);
    captured.dpmsSupported = dpmsTimeouts.hasMatch() && dpmsEnabled.hasMatch();
    if (captured.dpmsSupported) {
        captured.dpmsStandby = dpmsTimeouts.captured(1).toInt();
        captured.dpmsSuspend = dpmsTimeouts.captured(2).toInt();
        captured.dpmsOff = dpmsTimeouts.captured(3).toInt();
        captured.dpmsEnabled = parseYes(dpmsEnabledPattern, output, false);
    }

    snapshot_ = captured;
    snapshotCaptured_ = true;
    return true;
}

bool DisplayPowerController::apply(const XowmConfig &config, QString *error) {
    if (config.displayPowerMode == "system") return restore(error);
    if (config.displayPowerMode != "timeouts" && config.displayPowerMode != "awake") {
        if (error) *error = "The configured display power mode is invalid.";
        return false;
    }
    if (!snapshotCaptured_ && !captureSnapshot(error)) return false;

    const bool keepAwake = config.displayPowerMode == "awake";
    const int saverTimeout = keepAwake ? 0 : qBound(0, config.screenSaverTimeoutSeconds, 86400);
    if (!runXset({"s", QString::number(saverTimeout),
                  QString::number(snapshot_.screenSaverCycle)}, nullptr, error)) {
        return false;
    }
    if (keepAwake) {
        if (snapshot_.dpmsSupported && !runXset({"-dpms"}, nullptr, error)) return false;
        return true;
    }

    if (!snapshot_.dpmsSupported) {
        if (error) *error = "Screen-saver timeout applied, but this X server does not report DPMS support.";
        return false;
    }
    if (!runXset({"+dpms"}, nullptr, error)) return false;
    return runXset({"dpms", QString::number(qBound(0, config.dpmsStandbySeconds, 86400)),
                    QString::number(qBound(0, config.dpmsSuspendSeconds, 86400)),
                    QString::number(qBound(0, config.dpmsOffSeconds, 86400))}, nullptr, error);
}

bool DisplayPowerController::restore(QString *error) {
    if (!snapshotCaptured_) return true;

    QStringList saverArguments{
        "s",
        QString::number(snapshot_.screenSaverTimeout),
        QString::number(snapshot_.screenSaverCycle),
        snapshot_.preferBlanking ? "blank" : "noblank",
        snapshot_.allowExposures ? "expose" : "noexpose"
    };
    bool restored = runXset(saverArguments, nullptr, error);
    if (snapshot_.dpmsSupported) {
        const QStringList timeoutArguments{
            "dpms", QString::number(snapshot_.dpmsStandby),
            QString::number(snapshot_.dpmsSuspend), QString::number(snapshot_.dpmsOff)
        };
        QString dpmsError;
        const bool timeoutsRestored = runXset(timeoutArguments, nullptr, &dpmsError);
        const bool stateRestored = runXset(
            {snapshot_.dpmsEnabled ? "+dpms" : "-dpms"}, nullptr, &dpmsError);
        restored = restored && timeoutsRestored && stateRestored;
        if (!restored && error && error->isEmpty()) *error = dpmsError;
    }
    if (restored) snapshotCaptured_ = false;
    return restored;
}
