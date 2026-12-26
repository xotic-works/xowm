#pragma once

#include <QColor>
#include <QDateTime>
#include <QImage>
#include <QList>
#include <QMap>
#include <QRect>
#include <QString>
#include <xcb/xcb.h>

class X11Atoms;

struct WallpaperOutput {
    QString name;
    QRect geometry;
};

class WallpaperRenderer {
public:
    WallpaperRenderer() = default;
    ~WallpaperRenderer();

    WallpaperRenderer(const WallpaperRenderer &) = delete;
    WallpaperRenderer &operator=(const WallpaperRenderer &) = delete;

    void init(xcb_connection_t *conn, xcb_screen_t *screen, const X11Atoms *atoms);
    void apply(int width, int height, const QString &path, const QString &mode, const QColor &fallbackBg);
    void applyForOutputs(int width, int height, const QString &path, const QString &mode,
                         const QColor &fallbackBg, const QMap<QString, QString> &overrides,
                         const QList<WallpaperOutput> &outputs);
    void clear();

private:
    bool loadSourceCached(const QString &path);
    void releasePixmap();

    xcb_connection_t *conn_ = nullptr;
    xcb_screen_t *screen_ = nullptr;
    const X11Atoms *atoms_ = nullptr;
    xcb_pixmap_t pixmap_ = XCB_NONE;

    QString cachedPath_;
    QDateTime cachedMtime_;
    QImage cachedSource_;
};
