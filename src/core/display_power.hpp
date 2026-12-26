#pragma once

#include "config/config.hpp"

#include <QString>
#include <QStringList>

class DisplayPowerController {
public:
    bool apply(const XowmConfig &config, QString *error = nullptr);
    bool restore(QString *error = nullptr);

private:
    struct Snapshot {
        int screenSaverTimeout = 0;
        int screenSaverCycle = 0;
        bool preferBlanking = true;
        bool allowExposures = true;
        bool dpmsSupported = false;
        bool dpmsEnabled = false;
        int dpmsStandby = 0;
        int dpmsSuspend = 0;
        int dpmsOff = 0;
    };

    bool captureSnapshot(QString *error);
    bool runXset(const QStringList &arguments, QString *output, QString *error) const;

    Snapshot snapshot_;
    bool snapshotCaptured_ = false;
};
