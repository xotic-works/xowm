#include "config/config.hpp"
#include "core/wm_core.hpp"
#include "desktop/mime_database.hpp"
#include "setup/setup_window.hpp"
#include "theme/theme_engine.hpp"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QLibraryInfo>
#include <QProcess>
#include <QSocketNotifier>
#include <QStandardPaths>
#include <QTextStream>
#include <QVector>
#include <csignal>
#include <cstring>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

    constexpr const char *kVersion = "1.0.0";
    int g_sigFd[2] = {-1, -1};

    void posixSignalHandler(int sig) {
        const unsigned char b = static_cast<unsigned char>(sig);
        if (g_sigFd[0] >= 0) {
            const ssize_t ignored = ::write(g_sigFd[0], &b, 1);
            (void)ignored;
        }
    }

    void installSignalHandlers() {
        if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, g_sigFd) != 0) {
            return;
        }
        struct sigaction sa{};
        sa.sa_handler = posixSignalHandler;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = SA_RESTART;

        ::sigaction(SIGINT, &sa, nullptr);
        ::sigaction(SIGTERM, &sa, nullptr);
        ::sigaction(SIGHUP, &sa, nullptr);
        ::sigaction(SIGUSR1, &sa, nullptr);
    }

    void printUsage() {
        QTextStream out(stdout);
        out << "X.Otic Window Manager (xowm) " << kVersion << "\n"
        << "Usage: xowm [options]\n"
        << "  --setup       Launch the XOWM Settings GUI\n"
        << "  --refresh-file-associations  Refresh the user MIME application cache\n"
        << "  --no-notifs   Disable the built-in notification daemon\n"
        << "  --version     Show version information\n"
        << "  --help        Show this help text\n";
    }

    void ensureRuntimeDir() {
        if (!qEnvironmentVariableIsEmpty("XDG_RUNTIME_DIR")) {
            return;
        }
        const QString candidate = QString("/run/user/%1").arg(::geteuid());
        struct stat st{};
        if (::stat(candidate.toLocal8Bit().constData(), &st) == 0 &&
            S_ISDIR(st.st_mode) && st.st_uid == ::geteuid()) {
            qputenv("XDG_RUNTIME_DIR", candidate.toUtf8());
            }
    }

    void ensureDbusSession(int argc, char *argv[]) {
        if (!qEnvironmentVariableIsEmpty("DBUS_SESSION_BUS_ADDRESS")) {
            return;
        }

        // Prefer systemd user bus socket when available (e.g. Debian 13 pam_systemd).
        const QString runtimeDir = qEnvironmentVariable("XDG_RUNTIME_DIR");
        if (!runtimeDir.isEmpty()) {
            const QString busPath = runtimeDir + "/bus";
            struct stat st{};
            if (::stat(busPath.toLocal8Bit().constData(), &st) == 0 &&
                S_ISSOCK(st.st_mode) && st.st_uid == ::geteuid()) {
                const QString addr = "unix:path=" + busPath;
                qputenv("DBUS_SESSION_BUS_ADDRESS", addr.toUtf8());
                return;
                }
        }

        // Non-systemd / minimal fallback: re-exec once inside dbus-run-session.
        if (!qEnvironmentVariableIsEmpty("XOWM_DBUS_BOOTSTRAPPED")) {
            return;
        }
        if (QStandardPaths::findExecutable("dbus-run-session").isEmpty()) {
            return;
        }

        qputenv("XOWM_DBUS_BOOTSTRAPPED", "1");

        QVector<char *> newArgv;
        newArgv.reserve(argc + 3);
        newArgv.append(const_cast<char *>("dbus-run-session"));
        newArgv.append(const_cast<char *>("--"));
        for (int i = 0; i < argc; ++i) {
            newArgv.append(argv[i]);
        }
        newArgv.append(nullptr);

        ::execvp("dbus-run-session", newArgv.data());
    }

    QString detectPlatformTheme() {
        const QString pluginsDir = QLibraryInfo::path(QLibraryInfo::PluginsPath) + "/platformthemes";
        const QStringList entries = QDir(pluginsDir).entryList(QDir::Files);
        for (const QString &f : entries) {
            if (f.contains("KDE", Qt::CaseInsensitive)) return "kde";
        }
        for (const QString &f : entries) {
            if (f.contains("qt6ct", Qt::CaseInsensitive)) return "qt6ct";
        }
        return "kde";
    }

    QString detectGtkTheme(bool isDark) {
        const QStringList candidates = isDark
        ? QStringList{"Breeze-Dark", "Breeze"}
        : QStringList{"Breeze"};
        const QStringList roots = {
            QDir::homePath() + "/.local/share/themes",
            QDir::homePath() + "/.themes",
            "/usr/local/share/themes",
            "/usr/share/themes"
        };
        for (const QString &cand : candidates) {
            for (const QString &root : roots) {
                if (QDir(root + "/" + cand).exists()) {
                    return cand;
                }
            }
        }
        return {};
    }

    void exportSessionEnvironment(const XowmConfig &cfg, bool setupMode) {
        qputenv("QT_QPA_PLATFORM", "xcb");
        if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORMTHEME")) {
            qputenv("QT_QPA_PLATFORMTHEME", detectPlatformTheme().toUtf8());
        }
        if (qEnvironmentVariableIsEmpty("XDG_CURRENT_DESKTOP")) {
            qputenv("XDG_CURRENT_DESKTOP", "XOTIC:KDE");
        }
        if (setupMode) {
            return;
        }

        if (qEnvironmentVariableIsEmpty("XDG_SESSION_TYPE")) {
            qputenv("XDG_SESSION_TYPE", "x11");
        }
        if (qEnvironmentVariableIsEmpty("XDG_SESSION_DESKTOP")) {
            qputenv("XDG_SESSION_DESKTOP", "xowm");
        }

        const QString cursor = cfg.cursorTheme.trimmed();
        if (!cursor.isEmpty()) {
            qputenv("XCURSOR_THEME", cursor.toUtf8());
        }
        qputenv("XCURSOR_SIZE", QByteArray::number(qBound(16, cfg.cursorSize, 64)));

        if (qEnvironmentVariableIsEmpty("GTK_THEME")) {
            const bool isDark = ThemeEngine::isDarkTheme(cfg);
            const QString gtkTheme = detectGtkTheme(isDark);
            if (!gtkTheme.isEmpty()) {
                qputenv("GTK_THEME", gtkTheme.toUtf8());
            }
        }
    }

    void applyX11SessionResources(const XowmConfig &cfg) {
        const int cursorSz = qBound(16, cfg.cursorSize, 64);

        // Push cursor settings into xrdb for X11/GTK3/Wine clients.
        const QString xrdb = QStandardPaths::findExecutable("xrdb");
        if (!xrdb.isEmpty()) {
            QByteArray payload;
            const QString cursor = cfg.cursorTheme.trimmed();
            if (!cursor.isEmpty()) {
                payload += "Xcursor.theme: " + cursor.toUtf8() + "\n";
            }
            payload += "Xcursor.size: " + QByteArray::number(cursorSz) + "\n";

            QProcess p;
            p.start(xrdb, {"-merge"});
            if (p.waitForStarted(1000)) {
                p.write(payload);
                p.closeWriteChannel();
                p.waitForFinished(1500);
            }
        }

        // Apply themed pointer to root window right away (avoids bare X11 'X').
        const QString xsetroot = QStandardPaths::findExecutable("xsetroot");
        if (!xsetroot.isEmpty()) {
            QProcess p;
            p.start(xsetroot, {"-cursor_name", "left_ptr"});
            p.waitForFinished(1000);
        }

        // Sync session environment to D-Bus/systemd only outside nested KDE sessions.
        if (!qEnvironmentVariableIsEmpty("KDE_FULL_SESSION")) {
            return;
        }
        const QString dbusUpdate = QStandardPaths::findExecutable("dbus-update-activation-environment");
        if (dbusUpdate.isEmpty() || qEnvironmentVariableIsEmpty("DBUS_SESSION_BUS_ADDRESS")) {
            return;
        }

        QStringList args;
        const QString runtimeDir = qEnvironmentVariable("XDG_RUNTIME_DIR");
        if (!runtimeDir.isEmpty() && QFileInfo::exists(runtimeDir + "/systemd")) {
            args << "--systemd";
        }
        static constexpr const char *kVars[] = {
            "DISPLAY", "XAUTHORITY",
            "XDG_SESSION_TYPE", "XDG_CURRENT_DESKTOP", "XDG_SESSION_DESKTOP",
            "QT_QPA_PLATFORM", "QT_QPA_PLATFORMTHEME",
            "XCURSOR_THEME", "XCURSOR_SIZE", "GTK_THEME"
        };
        bool anyVar = false;
        for (const char *v : kVars) {
            if (!qEnvironmentVariableIsEmpty(v)) {
                args << QLatin1String(v);
                anyVar = true;
            }
        }
        if (anyVar) {
            QProcess p;
            p.start(dbusUpdate, args);
            p.waitForFinished(1500);
        }
    }

} // namespace

int main(int argc, char *argv[]) {
    bool setupMode = (QFileInfo(QString::fromLocal8Bit(argv[0])).fileName() == "xowm-setup");
    bool enableNotifs = true;
    bool refreshFileAssociations = false;

    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (std::strcmp(arg, "--setup") == 0) {
            setupMode = true;
        } else if (std::strcmp(arg, "--refresh-file-associations") == 0) {
            refreshFileAssociations = true;
        } else if (std::strcmp(arg, "--no-notifs") == 0) {
            enableNotifs = false;
        } else if (std::strcmp(arg, "--version") == 0 || std::strcmp(arg, "-v") == 0) {
            QTextStream(stdout) << "xowm " << kVersion << "\n";
            return 0;
        } else if (std::strcmp(arg, "--help") == 0 || std::strcmp(arg, "-h") == 0) {
            printUsage();
            return 0;
        }
    }

    if (refreshFileAssociations) {
        QString error;
        if (!MimeDatabase::rebuildUserCache(QString(), QStringList(), &error)) {
            QTextStream(stderr) << "xowm: " << error << "\n";
            return 1;
        }

        const QString cacheBuilder = QStandardPaths::findExecutable("kbuildsycoca6");
        if (!cacheBuilder.isEmpty() &&
            QProcess::execute(cacheBuilder, {"--noincremental"}) != 0) {
            QTextStream(stderr) << "xowm: refreshed MIME cache, but kbuildsycoca6 failed\n";
            return 1;
        }

        QTextStream(stdout) << "Refreshed user MIME application cache.\n";
        return 0;
    }

    if (!setupMode) {
        ensureRuntimeDir();
        ensureDbusSession(argc, argv);
    }

    // Load .xowmrc (and trigger one-time migration) before QApplication starts
    // so Qt/X11/cursor env vars are active for both X.OWM and launched apps.
    XowmConfig bootCfg;
    if (!setupMode) {
        bootCfg.load();
    }
    exportSessionEnvironment(bootCfg, setupMode);

    QApplication app(argc, argv);
    app.setApplicationName(setupMode ? "X.OWM Setup" : "X.Otic Window Manager");
    app.setApplicationVersion(kVersion);

    if (setupMode) {
        SetupWindow w;
        w.show();
        return app.exec();
    }

    applyX11SessionResources(bootCfg);
    app.setQuitOnLastWindowClosed(false);

    WmCore wm(enableNotifs);
    if (!wm.init()) {
        return 1;
    }

    installSignalHandlers();
    QSocketNotifier *sigNotifier = nullptr;
    if (g_sigFd[1] >= 0) {
        sigNotifier = new QSocketNotifier(g_sigFd[1], QSocketNotifier::Read, &app);
        QObject::connect(sigNotifier, &QSocketNotifier::activated, &app, [&wm]() {
            unsigned char b = 0;
            while (::read(g_sigFd[1], &b, 1) > 0) {
                if (b == SIGUSR1) {
                    wm.requestReload();
                } else {
                    QCoreApplication::quit();
                }
            }
        });
    }

    const int rc = app.exec();
    wm.shutdown();

    delete sigNotifier;
    if (g_sigFd[0] >= 0) ::close(g_sigFd[0]);
    if (g_sigFd[1] >= 0) ::close(g_sigFd[1]);
    g_sigFd[0] = g_sigFd[1] = -1;
    return rc;
}
