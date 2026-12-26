#include "core/window_frame.hpp"

#include <QFont>
#include <QFontMetrics>
#include <QImage>
#include <QPainter>
#include <QPixmap>
#include <QtGlobal>

XcbWindowFrame::XcbWindowFrame(xcb_connection_t *conn, xcb_screen_t *screen,
                               xcb_window_t client, const FrameStyle &style)
: conn_(conn), screen_(screen), clientWin_(client), style_(style) {
    const uint32_t bgPixel = style_.isDark ? 0x1a171d : 0xeff0f1;
    const uint32_t mask = XCB_CW_BACK_PIXEL |
    XCB_CW_BORDER_PIXEL |
    XCB_CW_OVERRIDE_REDIRECT |
    XCB_CW_EVENT_MASK;
    const uint32_t values[] = {
        bgPixel,
        0,
        0, // override_redirect MUST be 0 for standard stacking & XDND traversal
        XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT |
        XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY |
        XCB_EVENT_MASK_BUTTON_PRESS |
        XCB_EVENT_MASK_BUTTON_RELEASE |
        XCB_EVENT_MASK_POINTER_MOTION |
        XCB_EVENT_MASK_LEAVE_WINDOW |
        XCB_EVENT_MASK_EXPOSURE
    };

    frameWin_ = xcb_generate_id(conn_);
    xcb_create_window(conn_,
                      screen_->root_depth,
                      frameWin_,
                      screen_->root,
                      0, 0, 320, 240,
                      0,
                      XCB_WINDOW_CLASS_INPUT_OUTPUT,
                      screen_->root_visual,
                      mask,
                      values);

    gc_ = xcb_generate_id(conn_);
    xcb_create_gc(conn_, gc_, frameWin_, 0, nullptr);
    geo_ = QRect(0, 0, 320, 240);
}

XcbWindowFrame::~XcbWindowFrame() {
    if (!conn_) return;
    if (gc_ != XCB_NONE) {
        xcb_free_gc(conn_, gc_);
        gc_ = XCB_NONE;
    }
    if (frameWin_ != XCB_NONE) {
        xcb_destroy_window(conn_, frameWin_);
        frameWin_ = XCB_NONE;
    }
}

int XcbWindowFrame::borderSize() const {
    if (fullscreen_ || borderless_ || maximized_) return 0;
    return kDefaultBorder;
}

int XcbWindowFrame::titleHeight() const {
    if (fullscreen_ || borderless_) return 0;
    return kDefaultTitleHeight;
}

QSize XcbWindowFrame::clientSizeForFrame(const QSize &frameSize) const {
    const int b = borderSize();
    const int t = titleHeight();
    return QSize(qMax(1, frameSize.width() - b * 2),
                 qMax(1, frameSize.height() - t - b * 2));
}

QSize XcbWindowFrame::frameSizeForClient(const QSize &clientSize) const {
    const int b = borderSize();
    const int t = titleHeight();
    return QSize(qMax(1, clientSize.width() + b * 2),
                 qMax(1, clientSize.height() + t + b * 2));
}

void XcbWindowFrame::setGeometry(const QRect &frameGeo) {
    const int w = qMax(1, frameGeo.width());
    const int h = qMax(1, frameGeo.height());
    geo_ = QRect(frameGeo.x(), frameGeo.y(), w, h);

    const uint32_t vals[4] = {
        static_cast<uint32_t>(static_cast<int32_t>(geo_.x())),
        static_cast<uint32_t>(static_cast<int32_t>(geo_.y())),
        static_cast<uint32_t>(w),
        static_cast<uint32_t>(h)
    };
    xcb_configure_window(conn_, frameWin_,
                         XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y |
                         XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT,
                         vals);

    const QSize csz = clientSizeForFrame(geo_.size());
    const uint32_t cvals[4] = {
        static_cast<uint32_t>(clientOffsetX()),
        static_cast<uint32_t>(clientOffsetY()),
        static_cast<uint32_t>(csz.width()),
        static_cast<uint32_t>(csz.height())
    };
    xcb_configure_window(conn_, clientWin_,
                         XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y |
                         XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT,
                         cvals);
}

void XcbWindowFrame::setTitle(const QString &title) {
    if (title_ == title) return;
    title_ = title;
    if (mapped_) paintTitleBar();
}

void XcbWindowFrame::setIcon(const QIcon &icon) {
    icon_ = icon;
    if (mapped_) paintTitleBar();
}

void XcbWindowFrame::setActive(bool active) {
    if (active_ == active) return;
    active_ = active;
    if (mapped_) paint();
}

void XcbWindowFrame::setUrgent(bool urgent) {
    if (urgent_ == urgent) return;
    urgent_ = urgent;
    if (mapped_) paint();
}

void XcbWindowFrame::setMaximized(bool max) {
    if (maximized_ == max) return;
    maximized_ = max;
}

void XcbWindowFrame::setFullscreen(bool fs) {
    if (fullscreen_ == fs) return;
    fullscreen_ = fs;
}

void XcbWindowFrame::setBorderless(bool borderless) {
    if (borderless_ == borderless) return;
    borderless_ = borderless;
}

void XcbWindowFrame::setStyle(const FrameStyle &style) {
    style_ = style;
    if (mapped_) paint();
}

void XcbWindowFrame::map() {
    mapped_ = true;
    xcb_map_window(conn_, frameWin_);
    paint();
}

void XcbWindowFrame::unmap() {
    mapped_ = false;
    xcb_unmap_window(conn_, frameWin_);
}

bool XcbWindowFrame::setHoveredButton(FrameBtn btn) {
    if (hoveredBtn_ == btn) return false;
    hoveredBtn_ = btn;
    if (mapped_) paintTitleBar();
    return true;
}

bool XcbWindowFrame::setPressedButton(FrameBtn btn) {
    if (pressedBtn_ == btn) return false;
    pressedBtn_ = btn;
    if (mapped_) paintTitleBar();
    return true;
}

QRect XcbWindowFrame::buttonRect(FrameBtn btn) const {
    const int th = titleHeight();
    if (th <= 0 || btn == FrameBtn::None) return QRect();

    const int b = borderSize();
    const int y = b + (th - kBtnHeight) / 2;
    const int rightEdge = geo_.width() - b - 4;

    switch (btn) {
        case FrameBtn::Close:
            return QRect(rightEdge - kBtnWidth, y, kBtnWidth, kBtnHeight);
        case FrameBtn::Maximize:
            return QRect(rightEdge - kBtnWidth * 2 - kBtnGap, y, kBtnWidth, kBtnHeight);
        case FrameBtn::Minimize:
            return QRect(rightEdge - kBtnWidth * 3 - kBtnGap * 2, y, kBtnWidth, kBtnHeight);
        case FrameBtn::None:
            break;
    }
    return QRect();
}

FrameHit XcbWindowFrame::hitTest(int localX, int localY) const {
    if (fullscreen_ || borderless_) return FrameHit::None;

    const int w = geo_.width();
    const int h = geo_.height();
    const int b = borderSize();
    const int th = titleHeight();

    if (!maximized_) {
        const bool left   = (localX < kResizeMargin);
        const bool right  = (localX >= w - kResizeMargin);
        const bool top    = (localY < kResizeMargin);
        const bool bottom = (localY >= h - kResizeMargin);

        if (left && top)     return FrameHit::CornerTL;
        if (right && top)    return FrameHit::CornerTR;
        if (left && bottom)  return FrameHit::CornerBL;
        if (right && bottom) return FrameHit::CornerBR;
        if (left)            return FrameHit::EdgeLeft;
        if (right)           return FrameHit::EdgeRight;
        if (top)             return FrameHit::EdgeTop;
        if (bottom)          return FrameHit::EdgeBottom;
    }

    if (localY >= b && localY < b + th) {
        if (buttonRect(FrameBtn::Close).contains(localX, localY))    return FrameHit::CloseBtn;
        if (buttonRect(FrameBtn::Maximize).contains(localX, localY)) return FrameHit::MaxBtn;
        if (buttonRect(FrameBtn::Minimize).contains(localX, localY)) return FrameHit::MinBtn;
        return FrameHit::TitleBar;
    }

    return FrameHit::None;
}

void XcbWindowFrame::setCursor(xcb_cursor_t cursor) {
    if (currentCursor_ == cursor) return;
    currentCursor_ = cursor;
    const uint32_t val = cursor;
    xcb_change_window_attributes(conn_, frameWin_, XCB_CW_CURSOR, &val);
}

void XcbWindowFrame::paint() {
    if (!mapped_ || fullscreen_ || borderless_) return;
    paintBorders();
    paintTitleBar();
}

void XcbWindowFrame::paintBorders() {
    const int b = borderSize();
    if (b <= 0) return;

    const QColor borderColor = urgent_
    ? QColor("#f67400")
    : (active_ ? style_.accent : QColor(style_.isDark ? "#3c3544" : "#b8bcc0"));

    const uint32_t px = ((borderColor.red() & 0xff) << 16) |
    ((borderColor.green() & 0xff) << 8) |
    (borderColor.blue() & 0xff);
    xcb_change_gc(conn_, gc_, XCB_GC_FOREGROUND, &px);

    const int16_t w = static_cast<int16_t>(geo_.width());
    const int16_t h = static_cast<int16_t>(geo_.height());
    const uint16_t bs = static_cast<uint16_t>(b);

    const xcb_rectangle_t rects[4] = {
        {0, 0, static_cast<uint16_t>(w), bs},                                     // top
        {0, static_cast<int16_t>(h - b), static_cast<uint16_t>(w), bs},           // bottom
        {0, 0, bs, static_cast<uint16_t>(h)},                                     // left
        {static_cast<int16_t>(w - b), 0, bs, static_cast<uint16_t>(h)},           // right
    };
    xcb_poly_fill_rectangle(conn_, frameWin_, gc_, 4, rects);
}

void XcbWindowFrame::paintTitleBar() {
    const int th = titleHeight();
    const int b = borderSize();
    const int barW = geo_.width() - b * 2;
    if (th <= 0 || barW <= 0) return;

    const QColor titleBg = active_
    ? QColor(style_.isDark ? "#28232d" : "#dee0e2")
    : QColor(style_.isDark ? "#1a171d" : "#eff0f1");
    const QColor dividerColor = active_
    ? style_.accent.darker(style_.isDark ? 140 : 110)
    : QColor(style_.isDark ? "#352e3c" : "#c8ccd0");
    const QColor fg = active_
    ? QColor(style_.isDark ? "#eff0f1" : "#232629")
    : QColor(style_.isDark ? "#a899bc" : "#6c757d");

    QImage img(barW, th, QImage::Format_RGB32);
    img.fill(titleBg);

    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);

    // Subtle bottom separator between titlebar and client window
    p.fillRect(0, th - 1, barW, 1, dividerColor);

    // Window icon (left)
    const int iconSize = 16;
    const int iconX = 8;
    const int iconY = (th - iconSize) / 2;
    QPixmap iconPx;
    if (!icon_.isNull()) {
        iconPx = icon_.pixmap(iconSize, iconSize);
    } else {
        iconPx = QIcon::fromTheme("application-x-executable").pixmap(iconSize, iconSize);
    }
    if (!iconPx.isNull()) {
        p.drawPixmap(iconX, iconY, iconPx);
    }

    // Window title (elided between icon and buttons)
    const int textLeft = iconX + iconSize + 7;
    const int buttonsLeft = buttonRect(FrameBtn::Minimize).x() - b - 8;
    const int textWidth = qMax(0, buttonsLeft - textLeft);

    QFont f(style_.fontFamily);
    f.setPointSize(qBound(8, style_.fontSize, 12));
    f.setBold(true);
    p.setFont(f);
    p.setPen(fg);
    const QFontMetrics fm(f);
    const QString shown = fm.elidedText(title_.isEmpty() ? "(Untitled)" : title_,
                                        Qt::ElideRight, textWidth);
    p.drawText(QRect(textLeft, 0, textWidth, th - 1),
               Qt::AlignVCenter | Qt::AlignLeft, shown);

    // Titlebar control buttons (drawn crisply without QWidget overhead)
    auto drawBtn = [&](FrameBtn btn) {
        QRect r = buttonRect(btn).translated(-b, -b);
        if (!r.isValid()) return;

        const bool isHover = (hoveredBtn_ == btn);
        const bool isPress = (pressedBtn_ == btn && isHover);
        const bool isClose = (btn == FrameBtn::Close);

        QColor iconColor = fg;
        if (isHover || isPress) {
            QColor bg = isClose ? QColor("#da4453") : style_.accent;
            if (isPress) bg = bg.darker(125);
            p.setPen(Qt::NoPen);
            p.setBrush(bg);
            p.drawRoundedRect(r, 3, 3);
            iconColor = Qt::white;
        }

        QPen pen(iconColor, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);

        const int cx = r.center().x();
        const int cy = r.center().y();
        if (btn == FrameBtn::Minimize) {
            p.drawLine(cx - 4, cy + 3, cx + 4, cy + 3);
        } else if (btn == FrameBtn::Maximize) {
            if (maximized_) {
                p.drawRect(cx - 2, cy - 4, 6, 6);
                p.drawRect(cx - 4, cy - 2, 6, 6);
            } else {
                p.drawRect(cx - 4, cy - 4, 8, 8);
            }
        } else if (btn == FrameBtn::Close) {
            p.drawLine(cx - 4, cy - 4, cx + 4, cy + 4);
            p.drawLine(cx + 4, cy - 4, cx - 4, cy + 4);
        }
    };

    drawBtn(FrameBtn::Minimize);
    drawBtn(FrameBtn::Maximize);
    drawBtn(FrameBtn::Close);
    p.end();

    const uint32_t maxReqBytes = xcb_get_maximum_request_length(conn_) * 4;
    const int bytesPerLine = img.bytesPerLine();
    const int safeMaxPayload = (maxReqBytes > 1024) ? static_cast<int>(maxReqBytes - 1024) : 65536;
    const int stripH = qMax(1, qMin(th, safeMaxPayload / qMax(1, bytesPerLine)));

    for (int y = 0; y < th; y += stripH) {
        const int h = qMin(stripH, th - y);
        const uint8_t *ptr = img.constScanLine(y);
        xcb_put_image(conn_, XCB_IMAGE_FORMAT_Z_PIXMAP, frameWin_, gc_,
                      static_cast<uint16_t>(barW), static_cast<uint16_t>(h),
                      static_cast<int16_t>(b), static_cast<int16_t>(b + y),
                      0, screen_->root_depth,
                      static_cast<uint32_t>(bytesPerLine * h), ptr);
    }
}
