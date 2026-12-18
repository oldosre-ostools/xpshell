// The taskbar: Start button, one button per window, clock. Same layout and
// colours as win32/taskbar.cpp.
#include "skin.h"
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <ctime>
#include <X11/extensions/shape.h>

namespace {

struct Task {
    Window win;
    std::string title;
    cairo_surface_t* icon = nullptr;
    bool minimized = false, attention = false;
};

constexpr int HIT_NONE = -1, HIT_START = -2, HIT_TRAY = -3;

class Bar : public XWin {
public:
    std::vector<Task> tasks;
    std::vector<Rect> btn;
    Rect rcStart, rcTasks, rcTray;
    Window active = 0;
    int hot = HIT_NONE;
    int pressed = HIT_NONE;
    std::string clock;
    int clockW = 0;

    // System tray (freedesktop XEmbed protocol): icon windows are reparented into the bar.
    struct TrayIcon { Window win; bool visible; };
    std::vector<TrayIcon> tray;
    bool trayOwner = false;
    bool trayMoved = false;
    std::vector<int> trayPos;
    Pixmap bg = 0;
    int bgW = 0, bgH = 0;
    int TraySide() const { return S(16); }
    int TrayGap() const { return S(4); }

    // StatusNotifierItem icons are drawn by us. "Passive" items (the protocol's way of
    // saying "nothing important right now") collapse behind the XP chevron.
    bool expanded = false;
    int collapseTimer = 0, tipTimer = 0;
    Rect rcChevron;
    Sni::Item* hoverSni = nullptr;
    static bool SniShown(const Sni::Item* it, bool expanded)
    {
        return it->ready && (it->status != "Passive" || expanded);
    }
    static bool SniCollapsible(const Sni::Item* it) { return it->ready && it->status == "Passive"; }

    void Layout()
    {
        cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
        cairo_t* cr = cairo_create(s);
        int cw = Draw::TextWidth(cr, clock, S(11));
        cairo_destroy(cr);
        cairo_surface_destroy(s);

        int sw = Skin::StartButtonWidth(h);
        rcStart = { 0, 0, sw ? sw : S(100), h };
        clockW = cw + S(22);
        int visible = 0, collapsible = 0;
        for (auto& t : tray) if (t.visible) ++visible;
        for (auto* it : Sni::Items()) {
            if (SniShown(it, expanded)) ++visible;
            if (SniCollapsible(it)) ++collapsible;
        }
        if (!collapsible) expanded = false;
        int chevronW = collapsible ? S(20) : 0;
        int iconsW = visible ? S(8) + visible * (TraySide() + TrayGap()) : 0;
        rcTray = { w - clockW - S(4) - iconsW - chevronW, 0, clockW + S(4) + iconsW + chevronW, h };
        rcChevron = collapsible ? Rect{ rcTray.x + S(6), (h - S(15)) / 2, S(15), S(15) } : Rect{};
        int ix = rcTray.x + chevronW + S(8);
        std::vector<int> pos;
        for (auto& t : tray) {
            if (!t.visible) continue;
            XMoveResizeWindow(dpy, t.win, ix, (h - TraySide()) / 2, TraySide(), TraySide());
            pos.push_back(ix);
            ix += TraySide() + TrayGap();
        }
        if (pos != trayPos) { trayPos = pos; trayMoved = true; }
        for (auto* it : Sni::Items()) {
            if (!SniShown(it, expanded)) { it->rc = Rect{}; continue; }
            it->rc = Rect{ ix, (h - TraySide()) / 2, TraySide(), TraySide() };
            ix += TraySide() + TrayGap();
        }
        int top = S(3), bottom = S(2), gap = S(3), maxW = S(160), minW = S(28);
        bool themed = Skin::TaskMetrics(top, bottom, gap, maxW, minW);
        int left = rcStart.right() + (themed ? S(2) : S(6));
        rcTasks = { left, top, rcTray.x - S(6) - left, h - top - bottom };
        UpdateOrb();
        btn.clear();
        int n = (int)tasks.size();
        if (!n) return;
        int bw = std::min(maxW, (rcTasks.w - (n - 1) * gap) / n);
        bw = std::max(bw, minW);
        int x = rcTasks.x;
        for (int i = 0; i < n; ++i) { btn.push_back(Rect{ x, rcTasks.y, bw, rcTasks.h }); x += bw + gap; }
    }

    int HitTest(int x, int y)
    {
        if (rcStart.contains(x, y)) return HIT_START;
        if (rcTray.contains(x, y)) return HIT_TRAY;
        for (size_t i = 0; i < btn.size(); ++i)
            if (btn[i].contains(x, y) && btn[i].right() <= rcTasks.right()) return (int)i;
        return HIT_NONE;
    }

    // Vista's orb is taller than the bar: RetroBar shows it whole in a click-through window
    // of its own. With a compositor the window has real transparency; without one its shape
    // is cut from the picture's alpha.
    Window orb = 0;
    int orbState = -1, orbW = 0, orbH = 0;
    bool orbArgb = false;

    void DestroyOrb()
    {
        if (orb) XDestroyWindow(dpy, orb);
        orb = 0;
        orbState = -1;
    }

    void UpdateOrb()
    {
        int w, hh;
        if (!Skin::FloatingStart(w, hh) || !win) { DestroyOrb(); return; }
        int state = (StartMenu::IsVisible() ? Skin::Checked : 0) | (hot == HIT_START ? Skin::Hover : 0);
        int bx = 0, by = 0;
        Window child;
        XTranslateCoordinates(dpy, win, root, 0, 0, &bx, &by, &child);
        int x = bx + rcStart.x + (rcStart.w - w) / 2, y = by + (h - hh) / 2;
        if (orb && (w != orbW || hh != orbH)) DestroyOrb();
        if (!orb) {
            orbArgb = XGetSelectionOwner(dpy, X::A("_NET_WM_CM_S0")) != None;
            XVisualInfo vi{};
            XSetWindowAttributes a{};
            a.override_redirect = True;
            a.border_pixel = 0;
            a.background_pixmap = None;
            unsigned long mask = CWOverrideRedirect | CWBorderPixel | CWBackPixmap;
            Visual* vis = CopyFromParent;
            int depth = CopyFromParent;
            if (orbArgb && XMatchVisualInfo(dpy, DefaultScreen(dpy), 32, TrueColor, &vi)) {
                vis = vi.visual;
                depth = 32;
                a.colormap = XCreateColormap(dpy, root, vi.visual, AllocNone);
                mask |= CWColormap;
            } else {
                orbArgb = false;
            }
            orb = XCreateWindow(dpy, root, x, y, w, hh, 0, depth, InputOutput, vis, mask, &a);
            XStoreName(dpy, orb, "xpshell start orb");
            // clicks fall through to the bar beneath
            XShapeCombineRectangles(dpy, orb, ShapeInput, 0, 0, nullptr, 0, ShapeSet, Unsorted);
            orbW = w;
            orbH = hh;
            XMapWindow(dpy, orb);
            orbState = -1;
        }
        XMoveWindow(dpy, orb, x, y);
        XRaiseWindow(dpy, orb);
        if (state == orbState) return;
        orbState = state;

        cairo_surface_t* img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, hh);
        cairo_t* cr = cairo_create(img);
        Skin::PaintFloatingStart(cr, Rect{ 0, 0, w, hh }, state);
        cairo_destroy(cr);
        cairo_surface_flush(img);
        unsigned char* px = cairo_image_surface_get_data(img);
        int stride = cairo_image_surface_get_stride(img);
        if (!orbArgb) {
            // 1-bit shape from the alpha; the visible pixels are shown at full strength
            std::vector<XRectangle> rects;
            for (int yy = 0; yy < hh; ++yy) {
                uint32_t* row = (uint32_t*)(px + (size_t)yy * stride);
                for (int xx = 0; xx < w;) {
                    while (xx < w && (row[xx] >> 24) < 110) ++xx;
                    int x0 = xx;
                    while (xx < w && (row[xx] >> 24) >= 110) {
                        uint32_t p = row[xx], al = p >> 24;
                        auto u = [&](uint32_t c) { return std::min<uint32_t>(255, c * 255 / al); };
                        row[xx] = 0xff000000u | (u((p >> 16) & 255) << 16) | (u((p >> 8) & 255) << 8) | u(p & 255);
                        ++xx;
                    }
                    if (xx > x0) rects.push_back(XRectangle{ (short)x0, (short)yy, (unsigned short)(xx - x0), 1 });
                }
            }
            XShapeCombineRectangles(dpy, orb, ShapeBounding, 0, 0, rects.data(), (int)rects.size(), ShapeSet, Unsorted);
        }
        XWindowAttributes wa;
        XGetWindowAttributes(dpy, orb, &wa);
        Pixmap pm = XCreatePixmap(dpy, orb, w, hh, wa.depth);
        XImage* xi = XCreateImage(dpy, wa.visual, wa.depth, ZPixmap, 0, (char*)px, w, hh, 32, stride);
        GC gc = XCreateGC(dpy, pm, 0, nullptr);
        XPutImage(dpy, pm, gc, xi, 0, 0, 0, 0, w, hh);
        XFreeGC(dpy, gc);
        xi->data = nullptr;
        XDestroyImage(xi);
        XSetWindowBackgroundPixmap(dpy, orb, pm);
        XClearWindow(dpy, orb);
        XFreePixmap(dpy, pm);
        cairo_surface_destroy(img);
    }

    void PaintStart(cairo_t* cr)
    {
        bool down = StartMenu::IsVisible();
        bool hl = hot == HIT_START;
        Rect r = rcStart;
        if (orb) UpdateOrb();
        if (Skin::Gtk()) { Skin::StartButton(cr, r, (down ? Skin::Checked : 0) | (hl ? Skin::Hover : 0)); return; }
        double rad = r.h / 2.0 + S(4);
        cairo_save(cr);
        // Square left edge, rounded right edge like XP.
        cairo_new_path(cr);
        cairo_move_to(cr, r.x, r.y);
        cairo_line_to(cr, r.right() - rad, r.y);
        cairo_arc(cr, r.right() - rad, r.y + rad, rad, -M_PI / 2, 0);
        cairo_line_to(cr, r.right(), r.bottom());
        cairo_line_to(cr, r.x, r.bottom());
        cairo_close_path(cr);
        cairo_clip(cr);
        if (down)    Draw::Gradient3(cr, r, C(0x2A7A2A), C(0x246E24), C(0x2F862F), 0.5);
        else if (hl) Draw::Gradient3(cr, r, C(0x6CC86C), C(0x47B047), C(0x349334), 0.45);
        else         Draw::Gradient3(cr, r, C(0x5BB85B), C(0x389E38), C(0x2A822A), 0.45);
        Draw::HLine(cr, r.x, r.right(), r.y, C(0x8AD68A));
        cairo_restore(cr);
        Rect tr = r;
        tr.x += S(14);
        tr.w -= S(14);
        if (down) { tr.x += 1; tr.y += 1; }
        Draw::ShadowText(cr, "start", tr, S(18), C(0xFFFFFF), C(0x164A16), Draw::Left, true, true);
    }

    void PaintTask(cairo_t* cr, size_t i)
    {
        Rect r = btn[i];
        if (r.right() > rcTasks.right()) return;
        auto& t = tasks[i];
        bool act = t.win == active && !t.minimized;
        bool hl = hot == (int)i;
        if (Skin::Gtk()) {
            cairo_surface_t* ic = t.icon ? t.icon : Draw::ThemeIcon("application-x-executable", S(16));
            Skin::TaskButton(cr, r, (act ? Skin::Checked : 0) | (hl ? Skin::Hover : 0), t.attention, ic, t.title);
            return;
        }
        if (t.attention && !act) Draw::RoundFill(cr, r, S(3), C(0xF29E2C), C(0xA86008));
        else if (act) Draw::RoundFill(cr, r, S(3), C(0x1E4FB8), C(0x103488));
        else {
            Draw::RoundFill(cr, r, S(3), hl ? C(0x5396F8) : C(0x3C81F3), C(0x1B4CC0));
            Draw::HLine(cr, r.x + S(2), r.right() - S(2), r.y + 1, hl ? C(0x8CBAFF) : C(0x6EA4F8));
        }
        int is = S(16), off = act ? 1 : 0;
        int ix = r.x + S(6) + off, iy = r.y + (r.h - is) / 2 + off;
        cairo_surface_t* ic = t.icon ? t.icon : Draw::ThemeIcon("application-x-executable", is);
        Draw::Icon(cr, ic, ix, iy, is);
        Rect tr{ ix + is + S(5), r.y + off, r.right() - S(5) - (ix + is + S(5)), r.h };
        Draw::ShadowText(cr, t.title, tr, S(11), C(0xFFFFFF), act ? C(0x0E2C70) : C(0x1B4CB0));
    }

    void PaintTray(cairo_t* cr)
    {
        Rect r = rcTray;
        Rect tr{ r.right() - clockW, r.y, clockW, r.h };
        if (Skin::Gtk()) {
            Skin::Tray(cr, Rect{ r.x + S(2), r.y, r.w - S(2), r.h });
            Skin::Clock(cr, tr, clock);
        } else {
            Draw::Gradient3(cr, r, C(0x2BA7F2), C(0x1391EB), C(0x0E76DA), 0.45);
            Draw::VLine(cr, r.x, r.y, r.bottom(), C(0x0F46AE));
            Draw::VLine(cr, r.x + 1, r.y, r.bottom(), C(0x6CC6F8));
            Draw::HLine(cr, r.x, r.right(), r.y, C(0x7FD2FA));
            Draw::ShadowText(cr, clock, tr, S(11), C(0xFFFFFF), C(0x0B50A8), Draw::Center);
        }

        for (auto* it : Sni::Items()) {
            if (!it->rc.w) continue;
            cairo_surface_t* ic = it->icon ? it->icon : Draw::ThemeIcon("application-x-executable", TraySide());
            Draw::Icon(cr, ic, it->rc.x, it->rc.y, TraySide());
        }

        if (rcChevron.w && Skin::Gtk()) {
            Skin::Chevron(cr, Rect{ rcChevron.x - S(2), S(3), rcChevron.w + S(4), h - S(6) }, expanded, false);
        } else if (rcChevron.w) {
            // XP's round "show hidden icons" button: << when collapsed, >> when expanded.
            Rect c = rcChevron;
            double cx = c.x + c.w / 2.0, cy = c.y + c.h / 2.0, rad = c.w / 2.0;
            cairo_pattern_t* p = cairo_pattern_create_linear(0, c.y, 0, c.bottom());
            cairo_pattern_add_color_stop_rgb(p, 0, 0.62, 0.86, 0.99);
            cairo_pattern_add_color_stop_rgb(p, 1, 0.16, 0.52, 0.90);
            cairo_new_path(cr);   // text drawing leaves a current point behind
            cairo_arc(cr, cx, cy, rad - 0.5, 0, 2 * M_PI);
            cairo_set_source(cr, p);
            cairo_fill_preserve(cr);
            cairo_pattern_destroy(p);
            cairo_set_source_rgb(cr, 0.10, 0.36, 0.75);
            cairo_set_line_width(cr, 1);
            cairo_stroke(cr);
            cairo_set_source_rgb(cr, 1, 1, 1);
            cairo_set_line_width(cr, std::max(1.4, S(2) * 0.75));
            double d = expanded ? 1 : -1, a = rad * 0.32;
            cairo_new_path(cr);
            for (double off : { -a * 0.9, a * 0.9 }) {
                cairo_move_to(cr, cx + off - d * a, cy - a);
                cairo_line_to(cr, cx + off + d * a * 0.2, cy);
                cairo_line_to(cr, cx + off - d * a, cy + a);
            }
            cairo_stroke(cr);
        }
    }

    Sni::Item* SniAt(int x, int y)
    {
        for (auto* it : Sni::Items()) {
            Rect r = it->rc;
            r.x -= TrayGap() / 2; r.w += TrayGap();
            r.y = 0; r.h = h;
            if (it->rc.w && r.contains(x, y)) return it;
        }
        return nullptr;
    }

    void ArmCollapse()
    {
        if (collapseTimer) Timers::Cancel(collapseTimer);
        collapseTimer = expanded ? Timers::Add(10000, [this] { collapseTimer = 0; expanded = false; Layout(); redraw(); }) : 0;
    }

    void ScreenPoint(int x, int y, int& rx, int& ry)
    {
        Window child;
        XTranslateCoordinates(dpy, win, root, x, y, &rx, &ry, &child);
    }

    // Returns true if the press was on the tray's own controls.
    bool TrayPress(XButtonEvent& b)
    {
        if (rcChevron.w) {
            Rect hit{ rcChevron.x - S(3), 0, rcChevron.w + S(6), h };
            if (hit.contains(b.x, b.y)) {
                if (b.button == 1) { expanded = !expanded; ArmCollapse(); Layout(); redraw(); }
                return true;
            }
        }
        Sni::Item* it = SniAt(b.x, b.y);
        if (!it) return false;
        Tooltip::Hide();
        int rx, ry;
        ScreenPoint(it->rc.x + it->rc.w / 2, 0, rx, ry);
        switch (b.button) {
        case 1: Sni::Activate(it, rx, ry); break;
        case 2: Sni::SecondaryActivate(it, rx, ry); break;
        case 3: Sni::ContextMenu(it, rx, ry); break;
        case 4: Sni::Scroll(it, -120); break;
        case 5: Sni::Scroll(it, 120); break;
        }
        if (expanded) ArmCollapse();
        return true;
    }

    void TrayHover(int x, int y)
    {
        Sni::Item* it = SniAt(x, y);
        if (it == hoverSni) return;
        hoverSni = it;
        Tooltip::Hide();
        if (tipTimer) { Timers::Cancel(tipTimer); tipTimer = 0; }
        if (!it) return;
        if (expanded) ArmCollapse();
        tipTimer = Timers::Add(500, [this] {
            tipTimer = 0;
            if (!hoverSni) return;
            // Only show it if the item still exists.
            for (auto* i : Sni::Items()) {
                if (i != hoverSni) continue;
                int rx, ry;
                ScreenPoint(i->rc.x + i->rc.w / 2, 0, rx, ry);
                Tooltip::Show(i->tip, rx, ry - S(2));
            }
        });
    }

    // Paint into a pixmap and make it the window background: tray icons with a
    // ParentRelative background then show the tray gradient behind them.
    void redraw() override
    {
        if (!win || !mapped) return;
        if (!bg || bgW != w || bgH != h) {
            if (bg) XFreePixmap(dpy, bg);
            bg = XCreatePixmap(dpy, win, w, h, DefaultDepth(dpy, scr));
            bgW = w; bgH = h;
            trayMoved = true;
        }
        cairo_surface_t* s = cairo_xlib_surface_create(dpy, bg, DefaultVisual(dpy, scr), w, h);
        cairo_t* cr = cairo_create(s);
        paint(cr);
        cairo_destroy(cr);
        cairo_surface_flush(s);
        cairo_surface_destroy(s);
        XSetWindowBackgroundPixmap(dpy, win, bg);
        XClearWindow(dpy, win);
        if (trayMoved) {
            for (auto& t : tray) if (t.visible) XClearArea(dpy, t.win, 0, 0, 0, 0, True);
            trayMoved = false;
        }
        XFlush(dpy);
    }

    static bool XembedMapped(Window icon)
    {
        auto v = X::Cardinals(icon, X::A("_XEMBED_INFO"));
        return v.size() < 2 || (v[1] & 1);   // XEMBED_MAPPED; no property means "show it"
    }

    void AcquireTray()
    {
        char name[64];
        snprintf(name, sizeof(name), "_NET_SYSTEM_TRAY_S%d", scr);
        Atom sel = X::A(name);
        if (XGetSelectionOwner(dpy, sel) != None) {
            fprintf(stderr, "xpshell: another system tray is already running; tray icons stay there\n");
            return;
        }
        long orientation = 0;   // horizontal
        XChangeProperty(dpy, win, X::A("_NET_SYSTEM_TRAY_ORIENTATION"), XA_CARDINAL, 32, PropModeReplace,
                        (unsigned char*)&orientation, 1);
        long visual = (long)XVisualIDFromVisual(DefaultVisual(dpy, scr));
        XChangeProperty(dpy, win, X::A("_NET_SYSTEM_TRAY_VISUAL"), XA_VISUALID, 32, PropModeReplace,
                        (unsigned char*)&visual, 1);
        long icon = TraySide();
        XChangeProperty(dpy, win, X::A("_NET_SYSTEM_TRAY_ICON_SIZE"), XA_CARDINAL, 32, PropModeReplace,
                        (unsigned char*)&icon, 1);
        XSetSelectionOwner(dpy, sel, win, CurrentTime);
        if (XGetSelectionOwner(dpy, sel) != win) return;
        trayOwner = true;
        XEvent ev{};
        ev.xclient.type = ClientMessage;
        ev.xclient.window = root;
        ev.xclient.message_type = X::A("MANAGER");
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = CurrentTime;
        ev.xclient.data.l[1] = (long)sel;
        ev.xclient.data.l[2] = (long)win;
        XSendEvent(dpy, root, False, StructureNotifyMask, &ev);
        XFlush(dpy);
    }

    void Dock(Window icon)
    {
        for (auto& t : tray) if (t.win == icon) return;
        XSelectInput(dpy, icon, StructureNotifyMask | PropertyChangeMask);
        XAddToSaveSet(dpy, icon);          // if we exit, icons go back to the root instead of dying
        XReparentWindow(dpy, icon, win, 0, 0);
        bool vis = XembedMapped(icon);
        tray.push_back(TrayIcon{ icon, vis });
        Layout();
        if (vis) XMapRaised(dpy, icon);
        XEvent ev{};
        ev.xclient.type = ClientMessage;
        ev.xclient.window = icon;
        ev.xclient.message_type = X::A("_XEMBED");
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = (long)X::Now();
        ev.xclient.data.l[1] = 0;          // XEMBED_EMBEDDED_NOTIFY
        ev.xclient.data.l[3] = (long)win;
        ev.xclient.data.l[4] = 0;          // protocol version
        XSendEvent(dpy, icon, False, NoEventMask, &ev);
        redraw();
    }

    void Undock(Window icon)
    {
        auto it = std::find_if(tray.begin(), tray.end(), [&](const TrayIcon& t) { return t.win == icon; });
        if (it == tray.end()) return;
        tray.erase(it);
        Layout();
        redraw();
    }

    void TrayEvent(XEvent& ev)
    {
        switch (ev.type) {
        case DestroyNotify: Undock(ev.xdestroywindow.window); break;
        case ReparentNotify:
            if (ev.xreparent.parent != win) Undock(ev.xreparent.window);
            break;
        case ConfigureNotify:
            // Icons may try to resize themselves; keep them the tray size.
            for (auto& t : tray)
                if (t.win == ev.xconfigure.window && (ev.xconfigure.width != TraySide() || ev.xconfigure.height != TraySide()))
                    XResizeWindow(dpy, t.win, TraySide(), TraySide());
            break;
        }
    }

    void TrayInfoChanged(Window icon)
    {
        for (auto& t : tray) {
            if (t.win != icon) continue;
            bool vis = XembedMapped(icon);
            if (vis == t.visible) return;
            t.visible = vis;
            if (vis) XMapRaised(dpy, icon); else XUnmapWindow(dpy, icon);
            Layout();
            redraw();
            return;
        }
    }

    void paint(cairo_t* cr) override
    {
        Rect all{ 0, 0, w, h };
        if (Skin::Gtk()) Skin::Bar(cr, all);
        else {
            Draw::Gradient3(cr, all, C(0x3D8CF5), C(0x245EDC), C(0x1B48C0), 0.3);
            Draw::HLine(cr, 0, w, 0, C(0x0E3A9E));
            Draw::HLine(cr, 0, w, 1, C(0x6AA8FA));
        }
        PaintStart(cr);
        for (size_t i = 0; i < tasks.size() && i < btn.size(); ++i) PaintTask(cr, i);
        PaintTray(cr);
    }

    void ClickTask(int i)
    {
        auto& t = tasks[i];
        if (t.win == active && !t.minimized) X::Minimize(t.win);
        else X::Activate(t.win);
    }

    void TaskMenu(int i, int rx, int ry)
    {
        Window win = tasks[i].win;
        bool minimized = tasks[i].minimized;
        bool maxed = X::HasState(win, "_NET_WM_STATE_MAXIMIZED_VERT") && X::HasState(win, "_NET_WM_STATE_MAXIMIZED_HORZ");
        std::vector<MenuItem> m;
        MenuItem restore; restore.text = "Restore"; restore.disabled = !(minimized || maxed);
        restore.action = [win, maxed] { if (maxed) X::SetMaximized(win, false); X::Activate(win); };
        MenuItem minimize; minimize.text = "Minimize"; minimize.disabled = minimized;
        minimize.action = [win] { X::Minimize(win); };
        MenuItem maximize; maximize.text = "Maximize"; maximize.disabled = maxed;
        maximize.action = [win] { X::Activate(win); X::SetMaximized(win, true); };
        MenuItem close; close.text = "Close"; close.bold = true;
        close.action = [win] { X::Close(win); };
        m = { restore, minimize, maximize, MenuItem::Sep(), close };
        Popups::ShowMenu(m, rx, ry, true);
    }

    void BarMenu(int rx, int ry)
    {
        MenuItem desk; desk.text = "Show the Desktop"; desk.action = [] { X::SetShowingDesktop(!X::ShowingDesktop()); };
        MenuItem tm; tm.text = "Task Manager";
        tm.action = [] {
            Apps::Spawn("mate-system-monitor || gnome-system-monitor || xfce4-taskmanager || "
                        "x-terminal-emulator -e top");
        };
        MenuItem run; run.text = "Run..."; run.action = [] { Session::ShowRun(); };
        MenuItem theme; theme.text = "Theme";
        theme.submenu = [] {
            std::vector<MenuItem> v, retro;   // RetroBar's taskbar styles go in a submenu of their own
            std::string current = Skin::Theme().name;
            for (auto& e : XpTheme::Available()) {
                MenuItem t; t.text = e.name; t.check = e.name == current ? 2 : 0;
                std::string spec = e.dir.empty() ? e.name : e.dir, name = e.name;
                t.action = [spec, name] {
                    std::string err;
                    if (!Skin::Load(spec, err)) { fprintf(stderr, "xpshell: %s\n", err.c_str()); return; }
                    XpTheme::SetSetting("Theme", name);
                    Panel::OnScreenChange();   // the new theme's bar may be taller or shorter
                    Panel::Update();
                    RepaintAll();
                };
                (e.dir.compare(0, 9, "retrobar:") == 0 ? retro : v).push_back(t);
            }
            if (!retro.empty()) {
                MenuItem sub;
                sub.text = "RetroBar";
                sub.check = std::any_of(retro.begin(), retro.end(), [](const MenuItem& m) { return m.check != 0; }) ? 2 : 0;
                sub.submenu = [retro] { return retro; };
                v.push_back(MenuItem::Sep());
                v.push_back(sub);
            }
            return v;
        };
        MenuItem start; start.text = "Start Menu";
        start.submenu = [] { return StartMenu::StyleMenu(); };
        std::vector<MenuItem> m = { desk, tm, run, MenuItem::Sep(), theme, start };
        if (!g_sessionMode) {
            MenuItem ex; ex.text = "Exit xpshell"; ex.action = [] { g_quit = true; };
            m.push_back(MenuItem::Sep());
            m.push_back(ex);
        }
        Popups::ShowMenu(m, rx, ry, true);
    }

    void onEvent(XEvent& ev) override
    {
        switch (ev.type) {
        case Expose: if (ev.xexpose.count == 0) redraw(); break;
        case ClientMessage:
            if (ev.xclient.message_type == X::A("_NET_SYSTEM_TRAY_OPCODE") && ev.xclient.data.l[1] == 0)
                Dock((Window)ev.xclient.data.l[2]);       // SYSTEM_TRAY_REQUEST_DOCK
            break;
        case SelectionClear:
            trayOwner = false;
            break;
        case ConfigureNotify:
            if (ev.xconfigure.width != w || ev.xconfigure.height != h) {
                w = ev.xconfigure.width; h = ev.xconfigure.height; Layout(); redraw();
            }
            break;
        case MotionNotify: {
            TrayHover(ev.xmotion.x, ev.xmotion.y);
            int ht = HitTest(ev.xmotion.x, ev.xmotion.y);
            if (ht != hot) { hot = ht; redraw(); }
            break;
        }
        case LeaveNotify: hot = HIT_NONE; TrayHover(-1, -1); redraw(); break;
        case ButtonPress: {
            if (rcTray.contains(ev.xbutton.x, ev.xbutton.y)) {
                if (Popups::AnyOpen()) Popups::CloseAll();
                if (TrayPress(ev.xbutton)) break;
            }
            int ht = HitTest(ev.xbutton.x, ev.xbutton.y);
            if (ev.xbutton.button == 1) {
                if (ht == HIT_START) { StartMenu::Toggle(); break; }
                if (Popups::AnyOpen()) Popups::CloseAll();
                static Time lastTray = 0;
                if (ht == HIT_TRAY) {
                    // Double-click the clock: date/time settings.
                    if (ev.xbutton.time - lastTray < 400)
                        Apps::Spawn("mate-time-admin || gnome-control-center datetime || time-admin");
                    lastTray = ev.xbutton.time;
                }
                if (ht >= 0) ClickTask(ht);
            } else if (ev.xbutton.button == 3) {
                if (Popups::AnyOpen()) Popups::CloseAll();
                if (ht >= 0) TaskMenu(ht, ev.xbutton.x_root, ev.xbutton.y_root);
                else BarMenu(ev.xbutton.x_root, ev.xbutton.y_root);
            } else if (ev.xbutton.button == 4 || ev.xbutton.button == 5) {
                // Scroll wheel over buttons cycles windows, a small Linux convenience.
                if (!tasks.empty()) {
                    int cur = 0;
                    for (size_t i = 0; i < tasks.size(); ++i) if (tasks[i].win == active) cur = (int)i;
                    int n = (int)tasks.size();
                    cur = (cur + (ev.xbutton.button == 5 ? 1 : n - 1)) % n;
                    X::Activate(tasks[cur].win);
                }
            }
            break;
        }
        }
    }

    void Refresh()
    {
        auto list = X::ClientList();
        std::vector<Task> next;
        for (Window wnd : list) {
            if (!X::IsTaskWindow(wnd)) continue;
            Task t;
            t.win = wnd;
            auto it = std::find_if(tasks.begin(), tasks.end(), [&](const Task& o) { return o.win == wnd; });
            if (it != tasks.end()) { t.icon = it->icon; it->icon = nullptr; }
            else {
                // Follow title/state/icon changes of new windows.
                XSelectInput(dpy, wnd, PropertyChangeMask);
                t.icon = X::WindowIcon(wnd, S(16));
            }
            t.title = X::Title(wnd);
            t.minimized = X::HasState(wnd, "_NET_WM_STATE_HIDDEN");
            t.attention = X::HasState(wnd, "_NET_WM_STATE_DEMANDS_ATTENTION");
            next.push_back(t);
        }
        for (auto& t : tasks) if (t.icon) cairo_surface_destroy(t.icon);
        tasks = std::move(next);
        active = X::ActiveWindow();
        Layout();
        redraw();
    }

    void UpdateClock()
    {
        char buf[64];
        time_t now = time(nullptr);
        strftime(buf, sizeof(buf), "%l:%M %p", localtime(&now));
        std::string c = buf;
        while (!c.empty() && c[0] == ' ') c.erase(0, 1);
        if (c != clock) { clock = c; Layout(); redraw(); }
    }
};

Bar* g_bar = nullptr;

} // namespace

namespace Panel {

int Height()
{
    int h = Skin::BarHeight();
    return h ? h : S(30);
}

void Create()
{
    g_bar = new Bar();
    Rect s = X::ScreenRect();
    g_bar->create(s.x, s.bottom() - Height(), s.w, Height(), false,
                  ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask);
    Window w = g_bar->win;
    XStoreName(dpy, w, "xpshell taskbar");
    X::SetWindowType(w, "_NET_WM_WINDOW_TYPE_DOCK");
    X::SetStates(w, { "_NET_WM_STATE_ABOVE", "_NET_WM_STATE_STICKY", "_NET_WM_STATE_SKIP_TASKBAR",
                      "_NET_WM_STATE_SKIP_PAGER" });
    X::SetSticky(w);
    X::SetStrutBottom(w, Height(), s.x, s.right());
    // The bar never takes keyboard focus.
    XWMHints hints{};
    hints.flags = InputHint;
    hints.input = False;
    XSetWMHints(dpy, w, &hints);
    XSizeHints sh{};
    sh.flags = PPosition | PMinSize | PMaxSize;
    sh.x = s.x; sh.y = s.bottom() - Height();
    sh.min_width = sh.max_width = s.w;
    sh.min_height = sh.max_height = Height();
    XSetWMNormalHints(dpy, w, &sh);

    g_bar->UpdateClock();
    g_bar->show();
    g_bar->AcquireTray();
    Sni::Init([] {
        // Keep a pointer we hand to timers valid: drop it if its item went away.
        bool found = false;
        for (auto* i : Sni::Items()) if (i == g_bar->hoverSni) found = true;
        if (!found) { g_bar->hoverSni = nullptr; Tooltip::Hide(); }
        g_bar->Layout();
        g_bar->redraw();
    });
    XMoveWindow(dpy, w, s.x, s.bottom() - Height());
    g_bar->Refresh();
    Timers::Add(1000, [] { g_bar->UpdateClock(); }, true);
}

void Update() { if (g_bar) g_bar->Refresh(); }

void OnRootProperty(Atom a)
{
    if (!g_bar) return;
    if (a == X::A("_NET_CLIENT_LIST") || a == X::A("_NET_ACTIVE_WINDOW")) g_bar->Refresh();
}

void OnClientProperty(Window w, Atom a)
{
    if (!g_bar) return;
    if (a == X::A("_XEMBED_INFO")) { g_bar->TrayInfoChanged(w); return; }
    for (auto& t : g_bar->tasks) {
        if (t.win != w) continue;
        if (a == X::A("_NET_WM_ICON")) {
            if (t.icon) cairo_surface_destroy(t.icon);
            t.icon = X::WindowIcon(w, S(16));
        }
        if (a == X::A("_NET_WM_NAME") || a == XA_WM_NAME || a == X::A("_NET_WM_STATE") || a == X::A("_NET_WM_ICON")) {
            t.title = X::Title(w);
            t.minimized = X::HasState(w, "_NET_WM_STATE_HIDDEN");
            t.attention = X::HasState(w, "_NET_WM_STATE_DEMANDS_ATTENTION");
            g_bar->redraw();
        }
        return;
    }
}

Rect StartButtonRect()
{
    Rect r = g_bar ? g_bar->rcStart : Rect{};
    if (g_bar) {
        // The window manager may have reparented the bar; ask for root coordinates.
        int rx = 0, ry = 0;
        Window child;
        XTranslateCoordinates(dpy, g_bar->win, root, 0, 0, &rx, &ry, &child);
        r.x += rx;
        r.y += ry;
    }
    return r;
}

void Invalidate() { if (g_bar) g_bar->redraw(); }

void OnForeignEvent(XEvent& ev) { if (g_bar) g_bar->TrayEvent(ev); }

void OnScreenChange()
{
    if (!g_bar) return;
    Rect s = X::ScreenRect();
    g_bar->moveResize(s.x, s.bottom() - Height(), s.w, Height());
    X::SetStrutBottom(g_bar->win, Height(), s.x, s.right());
    XSizeHints sh{};
    sh.flags = PPosition | PMinSize | PMaxSize;
    sh.x = s.x; sh.y = s.bottom() - Height();
    sh.min_width = sh.max_width = s.w;
    sh.min_height = sh.max_height = Height();
    XSetWMNormalHints(dpy, g_bar->win, &sh);
    g_bar->Layout();
    g_bar->redraw();
}

} // namespace Panel
