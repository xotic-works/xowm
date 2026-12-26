#include "core/wallpaper.hpp"
#include "core/x11_atoms.hpp"

#include <QFileInfo>
#include <QPainter>
#include <QtGlobal>

WallpaperRenderer::~WallpaperRenderer() {
    clear();
}

void WallpaperRenderer::init(xcb_connection_t *conn, xcb_screen_t *screen, const X11Atoms *atoms) {
    conn_ = conn;
    screen_ = screen;
    atoms_ = atoms;
}

void WallpaperRenderer::releasePixmap() {
    if (conn_ && pixmap_ != XCB_NONE) {
        xcb_free_pixmap(conn_, pixmap_);
        pixmap_ = XCB_NONE;
    }
}

void WallpaperRenderer::clear() {
    if (!conn_ || !screen_) return;

    if (atoms_) {
        if (atoms_->xRootPmapId != XCB_NONE) {
            xcb_delete_property(conn_, screen_->root, atoms_->xRootPmapId);
        }
        if (atoms_->esetRootPmapId != XCB_NONE) {
            xcb_delete_property(conn_, screen_->root, atoms_->esetRootPmapId);
        }
    }

    const uint32_t nonePix = XCB_BACK_PIXMAP_NONE;
    xcb_change_window_attributes(conn_, screen_->root, XCB_CW_BACK_PIXMAP, &nonePix);
    releasePixmap();
}

bool WallpaperRenderer::loadSourceCached(const QString &path) {
    if (path.isEmpty()) {
        cachedPath_.clear();
        cachedMtime_ = QDateTime();
        cachedSource_ = QImage();
        return false;
    }

    const QFileInfo fi(path);
    if (!fi.exists() || !fi.isFile()) {
        return false;
    }

    if (path == cachedPath_ && fi.lastModified() == cachedMtime_ && !cachedSource_.isNull()) {
        return true;
    }

    QImage img(path);
    if (img.isNull()) {
        return false;
    }

    cachedPath_ = path;
    cachedMtime_ = fi.lastModified();
    cachedSource_ = std::move(img);
    return true;
}

void WallpaperRenderer::apply(int width, int height, const QString &path,
                              const QString &mode, const QColor &fallbackBg) {
    applyForOutputs(width, height, path, mode, fallbackBg, {}, {});
}

void WallpaperRenderer::applyForOutputs(int width, int height, const QString &path,
                                        const QString &mode, const QColor &fallbackBg,
                                        const QMap<QString, QString> &overrides,
                                        const QList<WallpaperOutput> &outputs) {
    if (!conn_ || !screen_ || width <= 0 || height <= 0) return;

    QImage canvas(width, height, QImage::Format_RGB32);
    canvas.fill(fallbackBg.isValid() ? fallbackBg : QColor("#121016"));

    auto drawToRect = [&canvas, &mode](const QImage &source, const QRect &requestedRect) {
        if (source.isNull()) return;
        const QRect rect = requestedRect.intersected(canvas.rect());
        if (rect.isEmpty()) return;

        QPainter painter(&canvas);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter.setClipRect(rect);
        if (mode == "stretch") {
            painter.drawImage(rect, source);
        } else if (mode == "fit") {
            const QSize scaled = source.size().scaled(rect.size(), Qt::KeepAspectRatio);
            painter.drawImage(QRect(rect.center().x() - scaled.width() / 2,
                                    rect.center().y() - scaled.height() / 2,
                                    scaled.width(), scaled.height()), source);
        } else if (mode == "center") {
            painter.drawImage(QRect(rect.center().x() - source.width() / 2,
                                    rect.center().y() - source.height() / 2,
                                    source.width(), source.height()), source);
        } else {
            const QSize scaled = source.size().scaled(rect.size(), Qt::KeepAspectRatioByExpanding);
            painter.drawImage(QRect(rect.center().x() - scaled.width() / 2,
                                    rect.center().y() - scaled.height() / 2,
                                    scaled.width(), scaled.height()), source);
        }
    };

    if (loadSourceCached(path)) drawToRect(cachedSource_, canvas.rect());
    for (const WallpaperOutput &output : outputs) {
        const QString outputPath = overrides.value(output.name);
        if (outputPath.isEmpty()) continue;
        QImage source(outputPath);
        if (!source.isNull()) drawToRect(source, output.geometry);
    }

    const xcb_pixmap_t newPixmap = xcb_generate_id(conn_);
    xcb_create_pixmap(conn_, screen_->root_depth, newPixmap, screen_->root,
                      static_cast<uint16_t>(width), static_cast<uint16_t>(height));

    const xcb_gcontext_t gc = xcb_generate_id(conn_);
    xcb_create_gc(conn_, gc, newPixmap, 0, nullptr);

    const uint32_t maxReqBytes = xcb_get_maximum_request_length(conn_) * 4;
    const int bytesPerLine = canvas.bytesPerLine();
    const int safeMaxPayload = (maxReqBytes > 1024) ? static_cast<int>(maxReqBytes - 1024) : 65536;
    const int stripH = qMax(1, qMin(64, safeMaxPayload / qMax(1, bytesPerLine)));

    for (int y = 0; y < height; y += stripH) {
        const int h = qMin(stripH, height - y);
        const uint8_t *ptr = canvas.constScanLine(y);
        xcb_put_image(conn_, XCB_IMAGE_FORMAT_Z_PIXMAP, newPixmap, gc,
                      static_cast<uint16_t>(width), static_cast<uint16_t>(h),
                      0, static_cast<int16_t>(y),
                      0, screen_->root_depth,
                      static_cast<uint32_t>(bytesPerLine * h), ptr);
    }

    xcb_free_gc(conn_, gc);

    const uint32_t pix = newPixmap;
    xcb_change_window_attributes(conn_, screen_->root, XCB_CW_BACK_PIXMAP, &pix);

    if (atoms_) {
        if (atoms_->xRootPmapId != XCB_NONE) {
            xcb_change_property(conn_, XCB_PROP_MODE_REPLACE, screen_->root,
                                atoms_->xRootPmapId, XCB_ATOM_PIXMAP, 32, 1, &newPixmap);
        }
        if (atoms_->esetRootPmapId != XCB_NONE) {
            xcb_change_property(conn_, XCB_PROP_MODE_REPLACE, screen_->root,
                                atoms_->esetRootPmapId, XCB_ATOM_PIXMAP, 32, 1, &newPixmap);
        }
    }

    releasePixmap();
    pixmap_ = newPixmap;

    xcb_clear_area(conn_, 0, screen_->root, 0, 0,
                   static_cast<uint16_t>(width), static_cast<uint16_t>(height));
    xcb_flush(conn_);
                              }
