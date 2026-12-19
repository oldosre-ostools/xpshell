// XDND (version 5) drop target: files dragged from file managers and other programs.
#include "xp.h"
#include <gio/gio.h>
#include <X11/Xatom.h>

namespace Xdnd {

void Target::Enable(Window w)
{
    self = w;
    long version = 5;
    XChangeProperty(dpy, w, X::A("XdndAware"), XA_ATOM, 32, PropModeReplace, (unsigned char*)&version, 1);
}

void Target::Reply(bool accept)
{
    XEvent e{};
    e.xclient.type = ClientMessage;
    e.xclient.window = source;
    e.xclient.message_type = X::A("XdndStatus");
    e.xclient.format = 32;
    e.xclient.data.l[0] = (long)self;
    e.xclient.data.l[1] = accept ? 3 : 2;   // accept, and keep sending positions
    e.xclient.data.l[4] = accept ? (long)X::A("XdndActionCopy") : None;
    XSendEvent(dpy, source, False, NoEventMask, &e);
}

void Target::Finish(bool ok)
{
    XEvent e{};
    e.xclient.type = ClientMessage;
    e.xclient.window = source;
    e.xclient.message_type = X::A("XdndFinished");
    e.xclient.format = 32;
    e.xclient.data.l[0] = (long)self;
    e.xclient.data.l[1] = ok ? 1 : 0;
    e.xclient.data.l[2] = ok ? (long)X::A("XdndActionCopy") : None;
    XSendEvent(dpy, source, False, NoEventMask, &e);
    XFlush(dpy);
}

bool Target::Handle(XEvent& ev)
{
    if (ev.type == SelectionNotify && ev.xselection.requestor == self && waiting) {
        waiting = false;
        std::vector<std::string> paths;
        if (ev.xselection.property != None) {
            Atom type;
            int fmt;
            unsigned long n, after;
            unsigned char* data = nullptr;
            XGetWindowProperty(dpy, self, ev.xselection.property, 0, 1 << 20, True, AnyPropertyType, &type, &fmt, &n,
                               &after, &data);
            std::string text = data ? std::string((char*)data, n) : "";
            if (data) XFree(data);
            size_t s = 0;
            while (s < text.size()) {
                size_t e = text.find_first_of("\r\n", s);
                if (e == std::string::npos) e = text.size();
                std::string line = text.substr(s, e - s);
                s = e + 1;
                if (line.empty() || line[0] == '#') continue;
                gchar* p = g_filename_from_uri(line.c_str(), nullptr, nullptr);
                if (p) { paths.push_back(p); g_free(p); }
            }
        }
        bool ok = !paths.empty() && onDrop && onDrop(paths, dropX, dropY);
        Finish(ok);
        if (onLeave) onLeave();
        return true;
    }
    if (ev.type != ClientMessage) return false;
    Atom t = ev.xclient.message_type;
    const long* l = ev.xclient.data.l;
    if (t == X::A("XdndEnter")) {
        source = (Window)l[0];
        return true;
    }
    if (t == X::A("XdndPosition")) {
        source = (Window)l[0];
        int rx = (int)((unsigned long)l[2] >> 16), ry = (int)(l[2] & 0xFFFF);
        Window child;
        XTranslateCoordinates(dpy, root, self, rx, ry, &dropX, &dropY, &child);
        accepting = onOver ? onOver(dropX, dropY) : true;
        Reply(accepting);
        return true;
    }
    if (t == X::A("XdndLeave")) {
        accepting = false;
        if (onLeave) onLeave();
        return true;
    }
    if (t == X::A("XdndDrop")) {
        source = (Window)l[0];
        if (!accepting) { Finish(false); if (onLeave) onLeave(); return true; }
        waiting = true;
        XConvertSelection(dpy, X::A("XdndSelection"), X::A("text/uri-list"), X::A("XPSHELL_DROP"), self,
                          (Time)l[2]);
        return true;
    }
    return false;
}

} // namespace Xdnd
