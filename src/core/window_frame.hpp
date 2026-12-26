#pragma once

#include <QColor>
#include <QIcon>
#include <QRect>
#include <QString>
#include <xcb/xcb.h>

enum class FrameBtn {
    None,
    Minimize,
    Maximize,
    Close
};

enum class FrameHit {
    None,
    TitleBar,
    MinBtn,
    MaxBtn,
    CloseBtn,
    EdgeLeft,
    EdgeRight,
    EdgeTop,
    EdgeBottom,
    CornerTL,
    CornerTR,
    CornerBL,
    CornerBR
};

struct FrameStyle {
    bool isDark = true;
    QColor accent = QColor("#935cd8");
    QString fontFamily = "Sans Serif";
    int fontSize = 10;
};

// Pure-XCB single-layer reparenting frame (root -> frame -> client).
// Uses override_redirect = 0 so XDND target traversal and stacking work natively.
class XcbWindowFrame {
public:
    static constexpr int kDefaultTitleHeight = 28;
    static constexpr int kDefaultBorder = 2;
    static constexpr int kResizeMargin = 5;
    static constexpr int kBtnWidth = 28;
    static constexpr int kBtnHeight = 22;
    static constexpr int kBtnGap = 2;

    XcbWindowFrame(xcb_connection_t *conn, xcb_screen_t *screen,
                   xcb_window_t client, const FrameStyle &style);
    ~XcbWindowFrame();

    XcbWindowFrame(const XcbWindowFrame &) = delete;
    XcbWindowFrame &operator=(const XcbWindowFrame &) = delete;

    xcb_window_t frameWin() const { return frameWin_; }
    xcb_window_t clientWin() const { return clientWin_; }
    QRect geometry() const { return geo_; }

    int borderSize() const;
    int titleHeight() const;
    int clientOffsetX() const { return borderSize(); }
    int clientOffsetY() const { return borderSize() + titleHeight(); }
    QSize clientSizeForFrame(const QSize &frameSize) const;
    QSize frameSizeForClient(const QSize &clientSize) const;

    void setGeometry(const QRect &frameGeo);
    void setTitle(const QString &title);
    void setIcon(const QIcon &icon);
    void setActive(bool active);
    void setUrgent(bool urgent);
    void setMaximized(bool max);
    void setFullscreen(bool fs);
    void setBorderless(bool borderless);
    void setStyle(const FrameStyle &style);

    void map();
    void unmap();

    bool setHoveredButton(FrameBtn btn);
    bool setPressedButton(FrameBtn btn);
    FrameBtn hoveredButton() const { return hoveredBtn_; }
    FrameBtn pressedButton() const { return pressedBtn_; }

    FrameHit hitTest(int localX, int localY) const;
    void setCursor(xcb_cursor_t cursor);
    void paint();

private:
    QRect buttonRect(FrameBtn btn) const;
    void paintTitleBar();
    void paintBorders();

    xcb_connection_t *conn_ = nullptr;
    xcb_screen_t *screen_ = nullptr;
    xcb_window_t frameWin_ = XCB_NONE;
    xcb_window_t clientWin_ = XCB_NONE;
    xcb_gcontext_t gc_ = XCB_NONE;
    xcb_cursor_t currentCursor_ = XCB_NONE;

    QRect geo_;
    QString title_;
    QIcon icon_;
    FrameStyle style_;

    bool active_ = false;
    bool urgent_ = false;
    bool maximized_ = false;
    bool fullscreen_ = false;
    bool borderless_ = false;
    bool mapped_ = false;

    FrameBtn hoveredBtn_ = FrameBtn::None;
    FrameBtn pressedBtn_ = FrameBtn::None;
};
