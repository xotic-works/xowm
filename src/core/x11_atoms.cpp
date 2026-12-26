#include "core/x11_atoms.hpp"

#include <QByteArray>
#include <array>
#include <cstdlib>
#include <cstring>

void X11Atoms::init(xcb_connection_t *conn, int screenNum) {
    const QByteArray traySelName = QByteArray("_NET_SYSTEM_TRAY_S") + QByteArray::number(screenNum);

    struct Entry {
        const char *name;
        xcb_atom_t *target;
    };

    const std::array<Entry, 25> entries = {{
        {"WM_PROTOCOLS",                 &wmProtocols},
        {"WM_DELETE_WINDOW",             &wmDeleteWindow},
        {"WM_TAKE_FOCUS",                &wmTakeFocus},
        {"WM_STATE",                     &wmState},
        {"WM_CHANGE_STATE",              &wmChangeState},
        {"WM_CLIENT_LEADER",             &wmClientLeader},
        {"WM_TRANSIENT_FOR",             &wmTransientFor},
        {"WM_CLASS",                     &wmClass},
        {"WM_NORMAL_HINTS",              &wmNormalHints},
        {"WM_HINTS",                     &wmHints},
        {"_MOTIF_WM_HINTS",              &motifWmHints},
        {"_XROOTPMAP_ID",                &xRootPmapId},
        {"ESETROOT_PMAP_ID",             &esetRootPmapId},
        {"_NET_WM_STATE_FOCUSED",        &netWmStateFocused},
        {"UTF8_STRING",                  &utf8String},
        {"MANAGER",                      &manager},
        {traySelName.constData(),        &traySelection},
        {"_NET_SYSTEM_TRAY_OPCODE",      &trayOpcode},
        {"_NET_SYSTEM_TRAY_ORIENTATION", &trayOrientation},
        {"_NET_SYSTEM_TRAY_VISUAL",      &trayVisual},
        {"_NET_SYSTEM_TRAY_COLORS",      &trayColors},
        {"_XEMBED",                      &xembed},
        {"_XEMBED_INFO",                 &xembedInfo},
        {"XdndAware",                    &xdndAware},
        {"XdndProxy",                    &xdndProxy},
    }};

    // Batch requests into a single round-trip
    std::array<xcb_intern_atom_cookie_t, entries.size()> cookies{};
    for (size_t i = 0; i < entries.size(); ++i) {
        cookies[i] = xcb_intern_atom(conn, 0, static_cast<uint16_t>(std::strlen(entries[i].name)), entries[i].name);
    }

    for (size_t i = 0; i < entries.size(); ++i) {
        xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(conn, cookies[i], nullptr);
        if (reply) {
            *(entries[i].target) = reply->atom;
            std::free(reply);
        }
    }
}
