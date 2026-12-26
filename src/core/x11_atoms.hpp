#pragma once

#include <xcb/xcb.h>

struct X11Atoms {
    // ICCCM
    xcb_atom_t wmProtocols = XCB_NONE;
    xcb_atom_t wmDeleteWindow = XCB_NONE;
    xcb_atom_t wmTakeFocus = XCB_NONE;
    xcb_atom_t wmState = XCB_NONE;
    xcb_atom_t wmChangeState = XCB_NONE;
    xcb_atom_t wmClientLeader = XCB_NONE;
    xcb_atom_t wmTransientFor = XCB_NONE;
    xcb_atom_t wmClass = XCB_NONE;
    xcb_atom_t wmNormalHints = XCB_NONE;
    xcb_atom_t wmHints = XCB_NONE;

    // Motif hints (CSD / frameless clients like Chromium)
    xcb_atom_t motifWmHints = XCB_NONE;

    // Root wallpaper properties
    xcb_atom_t xRootPmapId = XCB_NONE;
    xcb_atom_t esetRootPmapId = XCB_NONE;

    // EWMH extras not guaranteed across all xcb-ewmh headers
    xcb_atom_t netWmStateFocused = XCB_NONE;

    // UTF-8
    xcb_atom_t utf8String = XCB_NONE;

    // Selection / XEmbed / System Tray
    xcb_atom_t manager = XCB_NONE;
    xcb_atom_t traySelection = XCB_NONE;
    xcb_atom_t trayOpcode = XCB_NONE;
    xcb_atom_t trayOrientation = XCB_NONE;
    xcb_atom_t trayVisual = XCB_NONE;
    xcb_atom_t trayColors = XCB_NONE;
    xcb_atom_t xembed = XCB_NONE;
    xcb_atom_t xembedInfo = XCB_NONE;

    // XDND inspection
    xcb_atom_t xdndAware = XCB_NONE;
    xcb_atom_t xdndProxy = XCB_NONE;

    void init(xcb_connection_t *conn, int screenNum);
};
