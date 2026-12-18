// StatusNotifierItem tray icons (the D-Bus "AppIndicator" protocol), with
// com.canonical.dbusmenu menus drawn as xpshell's own XP-style menus.
//
// If no org.kde.StatusNotifierWatcher is running, xpshell provides one, as every
// desktop with an SNI tray does. Either way it registers as a StatusNotifierHost.
#include "xp.h"
#include <gio/gio.h>
#include <algorithm>
#include <cstring>
#include <unistd.h>

namespace {

const char* kWatcherXml =
    "<node><interface name='org.kde.StatusNotifierWatcher'>"
    "<method name='RegisterStatusNotifierItem'><arg name='service' type='s' direction='in'/></method>"
    "<method name='RegisterStatusNotifierHost'><arg name='service' type='s' direction='in'/></method>"
    "<property name='RegisteredStatusNotifierItems' type='as' access='read'/>"
    "<property name='IsStatusNotifierHostRegistered' type='b' access='read'/>"
    "<property name='ProtocolVersion' type='i' access='read'/>"
    "<signal name='StatusNotifierItemRegistered'><arg type='s'/></signal>"
    "<signal name='StatusNotifierItemUnregistered'><arg type='s'/></signal>"
    "<signal name='StatusNotifierHostRegistered'/>"
    "<signal name='StatusNotifierHostUnregistered'/>"
    "</interface></node>";

GDBusConnection* g_bus = nullptr;
std::vector<Sni::Item*> g_items;
std::function<void()> g_changed;
bool g_ownWatcher = false;

struct Watched { std::string key; guint watch; };
std::vector<Watched> g_registered;   // our watcher's registrations

void Changed() { if (g_changed) g_changed(); }

Sni::Item* FindItem(const std::string& key)
{
    for (auto* i : g_items) if (i->key == key) return i;
    return nullptr;
}

// "service/object/path" or bare service (default object path).
void SplitKey(const std::string& key, std::string& service, std::string& path)
{
    size_t slash = key.find('/');
    if (slash == std::string::npos) { service = key; path = "/StatusNotifierItem"; }
    else { service = key.substr(0, slash); path = key.substr(slash); }
}

// ---- icons ------------------------------------------------------------------

cairo_surface_t* FromPixmaps(GVariant* arr, int want)
{
    // a(iiay): ARGB32 in network byte order. Pick the smallest that is >= want, else the largest.
    if (!arr) return nullptr;
    GVariantIter it;
    g_variant_iter_init(&it, arr);
    int bw = 0, bh = 0;
    GVariant* best = nullptr;
    gint32 w, h;
    GVariant* bytes;
    while (g_variant_iter_next(&it, "(ii@ay)", &w, &h, &bytes)) {
        gsize n = g_variant_get_size(bytes);
        bool ok = w > 0 && h > 0 && n >= (gsize)w * h * 4;
        bool better = ok && (!best || (w >= want && (bw < want || w < bw)) || (bw < want && w > bw));
        if (better) {
            if (best) g_variant_unref(best);
            best = bytes; bw = w; bh = h;
        } else {
            g_variant_unref(bytes);
        }
    }
    if (!best) return nullptr;
    const guint8* src = (const guint8*)g_variant_get_data(best);
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, bw, bh);
    unsigned char* d = cairo_image_surface_get_data(s);
    int stride = cairo_image_surface_get_stride(s);
    for (int y = 0; y < bh; ++y) {
        uint32_t* row = (uint32_t*)(d + y * stride);
        for (int x = 0; x < bw; ++x) {
            const guint8* p = src + (y * bw + x) * 4;
            uint32_t a = p[0];
            row[x] = (a << 24) | ((p[1] * a / 255) << 16) | ((p[2] * a / 255) << 8) | (p[3] * a / 255);
        }
    }
    cairo_surface_mark_dirty(s);
    g_variant_unref(best);
    return s;
}

cairo_surface_t* FromName(const std::string& name, const std::string& themePath, int size)
{
    if (name.empty()) return nullptr;
    // Programs that ship their own icons say where with IconThemePath.
    if (!themePath.empty() && name[0] != '/') {
        for (auto sub : { "", "/hicolor/16x16/apps", "/hicolor/22x22/apps", "/hicolor/24x24/apps",
                          "/hicolor/32x32/apps", "/hicolor/48x48/apps", "/hicolor/scalable/apps" })
            for (auto ext : { ".png", ".svg" }) {
                std::string p = themePath + sub + "/" + name + ext;
                if (access(p.c_str(), R_OK) == 0)
                    if (auto s = Draw::ThemeIcon(p, size)) return cairo_surface_reference(s);
            }
    }
    if (auto s = Draw::ThemeIcon(name, size)) return cairo_surface_reference(s);
    return nullptr;
}

std::string StripMarkup(const std::string& s)
{
    std::string o;
    bool tag = false;
    for (char c : s) {
        if (c == '<') tag = true;
        else if (c == '>') tag = false;
        else if (!tag) o += c;
    }
    return o;
}

void ApplyProperties(Sni::Item* it, GVariant* dict)
{
    GVariantDict d;
    g_variant_dict_init(&d, dict);
    auto str = [&](const char* k) {
        const char* v = nullptr;
        return g_variant_dict_lookup(&d, k, "&s", &v) && v ? std::string(v) : std::string();
    };
    it->id = str("Id");
    it->title = str("Title");
    it->status = str("Status");
    std::string themePath = str("IconThemePath");
    std::string iconName = str("IconName"), attName = str("AttentionIconName");
    const char* menu = nullptr;
    it->menuPath = g_variant_dict_lookup(&d, "Menu", "&o", &menu) && menu ? menu : "";
    gboolean isMenu = FALSE;
    it->itemIsMenu = g_variant_dict_lookup(&d, "ItemIsMenu", "b", &isMenu) && isMenu;

    // ToolTip: (s icon, a(iiay) pixmaps, s title, s description)
    it->tip.clear();
    if (GVariant* tt = g_variant_dict_lookup_value(&d, "ToolTip", G_VARIANT_TYPE("(sa(iiay)ss)"))) {
        const char *ttTitle = nullptr, *ttText = nullptr;
        g_variant_get_child(tt, 2, "&s", &ttTitle);
        g_variant_get_child(tt, 3, "&s", &ttText);
        it->tip = ttTitle ? ttTitle : "";
        std::string body = StripMarkup(ttText ? ttText : "");
        if (!body.empty()) it->tip += (it->tip.empty() ? "" : "\n") + body;
        g_variant_unref(tt);
    }
    if (it->tip.empty()) it->tip = it->title;

    int size = S(16);
    cairo_surface_t* icon = nullptr;
    if (it->status == "NeedsAttention") {
        icon = FromName(attName, themePath, size);
        if (!icon) {
            GVariant* px = g_variant_dict_lookup_value(&d, "AttentionIconPixmap", G_VARIANT_TYPE("a(iiay)"));
            icon = FromPixmaps(px, size);
            if (px) g_variant_unref(px);
        }
    }
    if (!icon) icon = FromName(iconName, themePath, size);
    if (!icon) {
        GVariant* px = g_variant_dict_lookup_value(&d, "IconPixmap", G_VARIANT_TYPE("a(iiay)"));
        icon = FromPixmaps(px, size);
        if (px) g_variant_unref(px);
    }
    if (it->icon) cairo_surface_destroy(it->icon);
    it->icon = icon;
    g_variant_dict_clear(&d);
}

void Refresh(const std::string& key);

void OnGetAll(GObject* src, GAsyncResult* res, gpointer data)
{
    std::string key = (char*)data;
    g_free(data);
    GError* err = nullptr;
    GVariant* r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
    if (!r) { g_error_free(err); return; }
    if (Sni::Item* it = FindItem(key)) {
        GVariant* dict = g_variant_get_child_value(r, 0);
        ApplyProperties(it, dict);
        g_variant_unref(dict);
        it->ready = true;
        Changed();
    }
    g_variant_unref(r);
}

void Refresh(const std::string& key)
{
    std::string service, path;
    SplitKey(key, service, path);
    g_dbus_connection_call(g_bus, service.c_str(), path.c_str(), "org.freedesktop.DBus.Properties", "GetAll",
                           g_variant_new("(s)", "org.kde.StatusNotifierItem"), G_VARIANT_TYPE("(a{sv})"),
                           G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, OnGetAll, g_strdup(key.c_str()));
}

void OnItemSignal(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, GVariant*, gpointer data)
{
    // NewIcon, NewStatus, NewToolTip, NewTitle, NewAttentionIcon...: re-read everything.
    Refresh((const char*)data);
}

void AddItem(const std::string& key)
{
    if (FindItem(key)) return;
    auto* it = new Sni::Item();
    it->key = key;
    std::string service, path;
    SplitKey(key, service, path);
    it->subscription = g_dbus_connection_signal_subscribe(g_bus, service.c_str(), "org.kde.StatusNotifierItem", nullptr,
                                                          path.c_str(), nullptr, G_DBUS_SIGNAL_FLAGS_NONE, OnItemSignal,
                                                          g_strdup(key.c_str()), g_free);
    g_items.push_back(it);
    Refresh(key);
}

void RemoveItem(const std::string& key)
{
    auto pos = std::find_if(g_items.begin(), g_items.end(), [&](Sni::Item* i) { return i->key == key; });
    if (pos == g_items.end()) return;
    Sni::Item* it = *pos;
    g_items.erase(pos);
    g_dbus_connection_signal_unsubscribe(g_bus, it->subscription);
    if (it->icon) cairo_surface_destroy(it->icon);
    delete it;
    Changed();
}

// ---- our own StatusNotifierWatcher ---------------------------------------------

GVariant* RegisteredList()
{
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE("as"));
    for (auto& r : g_registered) g_variant_builder_add(&b, "s", r.key.c_str());
    return g_variant_builder_end(&b);
}

void EmitWatcher(const char* signal, const std::string& key)
{
    g_dbus_connection_emit_signal(g_bus, nullptr, "/StatusNotifierWatcher", "org.kde.StatusNotifierWatcher", signal,
                                  key.empty() ? nullptr : g_variant_new("(s)", key.c_str()), nullptr);
}

void OnItemVanished(GDBusConnection*, const gchar*, gpointer data)
{
    std::string key = (const char*)data;
    auto pos = std::find_if(g_registered.begin(), g_registered.end(), [&](const Watched& w) { return w.key == key; });
    if (pos == g_registered.end()) return;
    guint watch = pos->watch;
    g_registered.erase(pos);
    g_bus_unwatch_name(watch);    // frees `data`
    EmitWatcher("StatusNotifierItemUnregistered", key);
    RemoveItem(key);
}

void WatcherMethod(GDBusConnection*, const gchar* sender, const gchar*, const gchar*, const gchar* method,
                   GVariant* params, GDBusMethodInvocation* inv, gpointer)
{
    const char* arg = nullptr;
    g_variant_get(params, "(&s)", &arg);
    if (!strcmp(method, "RegisterStatusNotifierItem")) {
        // The argument is either a bus name (default object path) or an object path on the sender.
        std::string a = arg ? arg : "";
        std::string busName = (!a.empty() && a[0] == '/') ? sender : a;
        std::string key = (!a.empty() && a[0] == '/') ? busName + a : busName + "/StatusNotifierItem";
        bool known = std::any_of(g_registered.begin(), g_registered.end(), [&](const Watched& w) { return w.key == key; });
        if (!known) {
            guint watch = g_bus_watch_name_on_connection(g_bus, busName.c_str(), G_BUS_NAME_WATCHER_FLAGS_NONE, nullptr,
                                                         OnItemVanished, g_strdup(key.c_str()), g_free);
            g_registered.push_back(Watched{ key, watch });
            EmitWatcher("StatusNotifierItemRegistered", key);
            AddItem(key);
        }
    } else if (!strcmp(method, "RegisterStatusNotifierHost")) {
        EmitWatcher("StatusNotifierHostRegistered", "");
    }
    g_dbus_method_invocation_return_value(inv, nullptr);
}

GVariant* WatcherProperty(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* prop, GError**, gpointer)
{
    if (!strcmp(prop, "RegisteredStatusNotifierItems")) return RegisteredList();
    if (!strcmp(prop, "IsStatusNotifierHostRegistered")) return g_variant_new_boolean(TRUE);
    if (!strcmp(prop, "ProtocolVersion")) return g_variant_new_int32(0);
    return nullptr;
}

// ---- using someone else's watcher -----------------------------------------------------

void OnExternalWatcherSignal(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* signal,
                             GVariant* params, gpointer)
{
    const char* key = nullptr;
    if (!g_variant_is_of_type(params, G_VARIANT_TYPE("(s)"))) return;
    g_variant_get(params, "(&s)", &key);
    if (!strcmp(signal, "StatusNotifierItemRegistered")) AddItem(key);
    else if (!strcmp(signal, "StatusNotifierItemUnregistered")) RemoveItem(key);
}

void UseExternalWatcher(const std::string& hostName)
{
    g_dbus_connection_signal_subscribe(g_bus, "org.kde.StatusNotifierWatcher", "org.kde.StatusNotifierWatcher", nullptr,
                                       "/StatusNotifierWatcher", nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
                                       OnExternalWatcherSignal, nullptr, nullptr);
    g_dbus_connection_call(g_bus, "org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher",
                           "org.kde.StatusNotifierWatcher", "RegisterStatusNotifierHost",
                           g_variant_new("(s)", hostName.c_str()), nullptr, G_DBUS_CALL_FLAGS_NONE, 3000, nullptr,
                           nullptr, nullptr);
    GVariant* r = g_dbus_connection_call_sync(g_bus, "org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher",
                                              "org.freedesktop.DBus.Properties", "Get",
                                              g_variant_new("(ss)", "org.kde.StatusNotifierWatcher",
                                                            "RegisteredStatusNotifierItems"),
                                              G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, nullptr);
    if (!r) return;
    GVariant* v = nullptr;
    g_variant_get(r, "(v)", &v);
    if (v && g_variant_is_of_type(v, G_VARIANT_TYPE("as"))) {
        GVariantIter it;
        const char* key;
        g_variant_iter_init(&it, v);
        while (g_variant_iter_next(&it, "&s", &key)) AddItem(key);
    }
    if (v) g_variant_unref(v);
    g_variant_unref(r);
}

// ---- dbusmenu ---------------------------------------------------------------------

std::string Unmnemonic(const std::string& s)
{
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '_') {
            if (i + 1 < s.size() && s[i + 1] == '_') { o += '_'; ++i; }
            continue;
        }
        o += s[i];
    }
    return o;
}

struct MenuCtx { std::string service, path; int x, y; };

std::vector<MenuItem> BuildMenu(GVariant* node, const std::string& service, const std::string& path);

MenuItem BuildEntry(GVariant* node, const std::string& service, const std::string& path, bool& visible)
{
    gint32 id = 0;
    GVariant* props = nullptr;
    g_variant_get_child(node, 0, "i", &id);
    props = g_variant_get_child_value(node, 1);
    GVariantDict d;
    g_variant_dict_init(&d, props);
    const char *label = nullptr, *type = nullptr, *iconName = nullptr, *toggleType = nullptr, *childDisplay = nullptr;
    gboolean vis = TRUE, enabled = TRUE;
    gint32 toggleState = 0;
    g_variant_dict_lookup(&d, "label", "&s", &label);
    g_variant_dict_lookup(&d, "type", "&s", &type);
    g_variant_dict_lookup(&d, "icon-name", "&s", &iconName);
    g_variant_dict_lookup(&d, "visible", "b", &vis);
    g_variant_dict_lookup(&d, "enabled", "b", &enabled);
    g_variant_dict_lookup(&d, "toggle-type", "&s", &toggleType);
    g_variant_dict_lookup(&d, "toggle-state", "i", &toggleState);
    g_variant_dict_lookup(&d, "children-display", "&s", &childDisplay);

    MenuItem m;
    visible = vis;
    if (type && !strcmp(type, "separator")) {
        m.separator = true;
    } else {
        m.text = Unmnemonic(label ? label : "");
        m.icon = iconName ? iconName : "";
        m.disabled = !enabled;
        if (toggleType && *toggleType) { m.check = toggleState == 1 ? (strcmp(toggleType, "radio") ? 1 : 2) : 0; }
        GVariant* kids = g_variant_get_child_value(node, 2);
        bool hasKids = g_variant_n_children(kids) > 0;
        if (hasKids || (childDisplay && !strcmp(childDisplay, "submenu"))) {
            auto sub = std::make_shared<std::vector<MenuItem>>(BuildMenu(node, service, path));
            m.submenu = [sub] { return *sub; };
        } else {
            std::string svc = service, p = path;
            m.action = [svc, p, id] {
                g_dbus_connection_call(g_bus, svc.c_str(), p.c_str(), "com.canonical.dbusmenu", "Event",
                                       g_variant_new("(isvu)", id, "clicked", g_variant_new_int32(0), (guint32)X::Now()),
                                       nullptr, G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, nullptr, nullptr);
            };
        }
        g_variant_unref(kids);
    }
    g_variant_dict_clear(&d);
    g_variant_unref(props);
    return m;
}

std::vector<MenuItem> BuildMenu(GVariant* node, const std::string& service, const std::string& path)
{
    std::vector<MenuItem> v;
    GVariant* kids = g_variant_get_child_value(node, 2);
    gsize n = g_variant_n_children(kids);
    for (gsize i = 0; i < n; ++i) {
        GVariant* boxed = g_variant_get_child_value(kids, i);
        GVariant* child = g_variant_get_variant(boxed);
        bool visible = true;
        MenuItem m = BuildEntry(child, service, path, visible);
        if (visible) v.push_back(m);
        g_variant_unref(child);
        g_variant_unref(boxed);
    }
    g_variant_unref(kids);
    // No leading, trailing or doubled separators.
    std::vector<MenuItem> out;
    for (auto& m : v) {
        if (m.separator && (out.empty() || out.back().separator)) continue;
        out.push_back(m);
    }
    while (!out.empty() && out.back().separator) out.pop_back();
    return out;
}

void OnLayout(GObject* src, GAsyncResult* res, gpointer data)
{
    std::unique_ptr<MenuCtx> ctx((MenuCtx*)data);
    GError* err = nullptr;
    GVariant* r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
    if (!r) { g_error_free(err); return; }
    GVariant* layout = g_variant_get_child_value(r, 1);   // (ia{sv}av)
    auto items = BuildMenu(layout, ctx->service, ctx->path);
    g_variant_unref(layout);
    g_variant_unref(r);
    if (!items.empty()) Popups::ShowMenu(items, ctx->x, ctx->y, true);
}

void Call(Sni::Item* it, const char* method, GVariant* params)
{
    std::string service, path;
    SplitKey(it->key, service, path);
    g_dbus_connection_call(g_bus, service.c_str(), path.c_str(), "org.kde.StatusNotifierItem", method, params, nullptr,
                           G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, nullptr, nullptr);
}

} // namespace

namespace Sni {

bool Init(std::function<void()> onChange)
{
    g_changed = std::move(onChange);
    GError* err = nullptr;
    g_bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &err);
    if (!g_bus) {
        fprintf(stderr, "xpshell: no D-Bus session bus, so no StatusNotifierItem icons: %s\n", err->message);
        g_error_free(err);
        return false;
    }

    std::string hostName = "org.kde.StatusNotifierHost-" + std::to_string(getpid());
    g_bus_own_name_on_connection(g_bus, hostName.c_str(), G_BUS_NAME_OWNER_FLAGS_NONE, nullptr, nullptr, nullptr, nullptr);

    GVariant* r = g_dbus_connection_call_sync(g_bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                              "org.freedesktop.DBus", "NameHasOwner",
                                              g_variant_new("(s)", "org.kde.StatusNotifierWatcher"),
                                              G_VARIANT_TYPE("(b)"), G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, nullptr);
    gboolean hasWatcher = FALSE;
    if (r) { g_variant_get(r, "(b)", &hasWatcher); g_variant_unref(r); }

    if (hasWatcher) {
        UseExternalWatcher(hostName);
        return true;
    }

    static GDBusNodeInfo* info = g_dbus_node_info_new_for_xml(kWatcherXml, nullptr);
    static const GDBusInterfaceVTable vtable = { WatcherMethod, WatcherProperty, nullptr, { nullptr } };
    g_dbus_connection_register_object(g_bus, "/StatusNotifierWatcher", info->interfaces[0], &vtable, nullptr, nullptr,
                                      nullptr);
    g_bus_own_name_on_connection(g_bus, "org.kde.StatusNotifierWatcher", G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE, nullptr,
                                 nullptr, nullptr, nullptr);
    g_ownWatcher = true;
    EmitWatcher("StatusNotifierHostRegistered", "");
    return true;
}

const std::vector<Item*>& Items() { return g_items; }

void Activate(Item* it, int x, int y)
{
    if (it->itemIsMenu && !it->menuPath.empty()) { ContextMenu(it, x, y); return; }
    Call(it, "Activate", g_variant_new("(ii)", x, y));
}

void SecondaryActivate(Item* it, int x, int y) { Call(it, "SecondaryActivate", g_variant_new("(ii)", x, y)); }

void ContextMenu(Item* it, int x, int y)
{
    if (it->menuPath.empty() || it->menuPath == "/") {
        Call(it, "ContextMenu", g_variant_new("(ii)", x, y));
        return;
    }
    std::string service, path;
    SplitKey(it->key, service, path);
    // Let the program refresh its menu, then fetch the whole tree.
    g_dbus_connection_call(g_bus, service.c_str(), it->menuPath.c_str(), "com.canonical.dbusmenu", "AboutToShow",
                           g_variant_new("(i)", 0), nullptr, G_DBUS_CALL_FLAGS_NONE, 1000, nullptr, nullptr, nullptr);
    const gchar* none[] = { nullptr };
    g_dbus_connection_call(g_bus, service.c_str(), it->menuPath.c_str(), "com.canonical.dbusmenu", "GetLayout",
                           g_variant_new("(ii^as)", 0, -1, none), G_VARIANT_TYPE("(u(ia{sv}av))"),
                           G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, OnLayout, new MenuCtx{ service, it->menuPath, x, y });
}

void Scroll(Item* it, int delta) { Call(it, "Scroll", g_variant_new("(is)", delta, "vertical")); }

} // namespace Sni
