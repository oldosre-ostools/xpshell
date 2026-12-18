// xpshell --background-settings: the Desktop Background dialog, laid out like the Desktop tab
// of XP's Display Properties (monitor preview, background list, Browse, Position, Color).
// It runs as its own process with GTK 3 and saves to settings.ini; the shell notices the change.
#include "xp.h"
#include "../common/theme.h"
#include "../common/toolbars.h"
#include <gtk/gtk.h>
#include <algorithm>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

struct Dlg {
    GtkWidget* win = nullptr;
    GtkWidget* preview = nullptr;
    GtkListStore* store = nullptr;
    GtkWidget* list = nullptr;
    GtkWidget* position = nullptr;
    GtkWidget* color = nullptr;
    GtkWidget* note = nullptr;
    GtkWidget* apply = nullptr;
    std::string value;              // "auto", "none" or a picture
    GdkPixbuf* pic = nullptr;       // the selected picture, scaled down for the preview
    std::string picPath;
    bool loading = false;
};

Dlg g;
enum { COL_NAME, COL_VALUE, COL_ICON };

bool IsPicture(const std::string& n)
{
    std::string l = n;
    for (auto& c : l) c = (char)tolower((unsigned char)c);
    for (const char* e : { ".jpg", ".jpeg", ".png", ".bmp", ".gif", ".webp", ".svg", ".tif", ".tiff", ".jxl" })
        if (l.size() > strlen(e) && l.compare(l.size() - strlen(e), strlen(e), e) == 0) return true;
    return false;
}

// Pictures in the usual wallpaper folders (two levels deep; Plasma packages give their biggest image).
void Scan(const std::string& dir, int depth, std::vector<std::string>& out)
{
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        std::string p = dir + "/" + e->d_name;
        struct stat st;
        if (stat(p.c_str(), &st)) continue;
        if (S_ISDIR(st.st_mode)) {
            std::string imgs = p + "/contents/images";
            struct stat s2;
            if (stat(imgs.c_str(), &s2) == 0 && S_ISDIR(s2.st_mode)) {
                std::vector<std::string> v;
                Scan(imgs, 0, v);
                std::string best;
                long px = -1;
                for (auto& f : v) {
                    int w = 0, h = 0;
                    sscanf(f.substr(f.rfind('/') + 1).c_str(), "%dx%d", &w, &h);
                    if ((long)w * h > px) { px = (long)w * h; best = f; }
                }
                if (!best.empty()) out.push_back(best);
            } else if (depth > 0) {
                Scan(p, depth - 1, out);
            }
        } else if (S_ISREG(st.st_mode) && IsPicture(p)) {
            out.push_back(p);
        }
    }
    closedir(d);
}

std::string Pretty(const std::string& path)
{
    // Plasma packages: the package's folder name, not "1920x1080.png"
    size_t ci = path.find("/contents/images/");
    std::string n = ci != std::string::npos ? path.substr(0, ci) : path;
    n = n.substr(n.rfind('/') + 1);
    size_t dot = n.rfind('.');
    if (dot != std::string::npos && dot > 0 && ci == std::string::npos) n = n.substr(0, dot);
    for (auto& c : n) if (c == '_' || c == '-') c = ' ';
    return n;
}

Wall::Mode CurrentMode() { return (Wall::Mode)std::max(0, gtk_combo_box_get_active(GTK_COMBO_BOX(g.position))); }

uint32_t CurrentColor()
{
    GdkRGBA c;
    gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(g.color), &c);
    return (uint32_t)(c.red * 255 + 0.5) << 16 | (uint32_t)(c.green * 255 + 0.5) << 8 | (uint32_t)(c.blue * 255 + 0.5);
}

void SetColor(uint32_t c)
{
    GdkRGBA r{ ((c >> 16) & 255) / 255.0, ((c >> 8) & 255) / 255.0, (c & 255) / 255.0, 1 };
    gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(g.color), &r);
}

// What the preview and the note show for the current choice.
Wallpaper::Spec Shown()
{
    if (g.value == "auto") return Wallpaper::Automatic();
    Wallpaper::Spec s;
    s.mode = CurrentMode();
    s.color = CurrentColor();
    if (g.value == "none") s.colorOnly = true;
    else s.path = g.value;
    return s;
}

void LoadPreviewPicture(const std::string& path)
{
    if (path == g.picPath) return;
    if (g.pic) g_object_unref(g.pic);
    g.pic = nullptr;
    g.picPath = path;
    if (!path.empty()) g.pic = gdk_pixbuf_new_from_file_at_scale(path.c_str(), 640, 640, TRUE, nullptr);
}

void Update()
{
    Wallpaper::Spec s = Shown();
    LoadPreviewPicture(s.path);
    bool own = g.value != "auto";
    gtk_widget_set_sensitive(g.position, own && g.value != "none");
    gtk_widget_set_sensitive(g.color, own);
    std::string note;
    if (!own) {
        if (s.builtin) note = "No other program has set a wallpaper, so xpshell draws its own picture.";
        else if (s.colorOnly) note = "Using the plain colour set in " + s.source + ".";
        else note = "Using the wallpaper set in " + s.source + ": " + s.path;
    }
    gtk_label_set_text(GTK_LABEL(g.note), note.c_str());
    gtk_widget_queue_draw(g.preview);
}

gboolean DrawPreview(GtkWidget* w, cairo_t* cr, gpointer)
{
    int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
    Rect scr = X::ScreenRect();
    double aspect = scr.w > 0 && scr.h > 0 ? (double)scr.w / scr.h : 4.0 / 3.0;
    // a monitor: bezel, screen, stand
    double sh = H * 0.70, sw = sh * aspect;
    if (sw > W * 0.86) { sw = W * 0.86; sh = sw / aspect; }
    double bz = 9, x0 = (W - sw) / 2, y0 = 8 + bz;
    cairo_set_source_rgb(cr, 0.80, 0.80, 0.78);
    cairo_rectangle(cr, x0 - bz, y0 - bz, sw + 2 * bz, sh + 2 * bz + 6);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.55, 0.55, 0.53);
    cairo_rectangle(cr, x0 - bz + 0.5, y0 - bz + 0.5, sw + 2 * bz - 1, sh + 2 * bz + 5);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    cairo_set_source_rgb(cr, 0.72, 0.72, 0.70);
    cairo_rectangle(cr, W / 2.0 - 18, y0 + sh + bz + 6, 36, 10);
    cairo_rectangle(cr, W / 2.0 - 40, y0 + sh + bz + 16, 80, 6);
    cairo_fill(cr);

    Wallpaper::Spec s = Shown();
    cairo_save(cr);
    cairo_rectangle(cr, x0, y0, sw, sh);
    cairo_clip(cr);
    double k = sw / scr.w;
    uint32_t c = s.color;
    cairo_set_source_rgb(cr, ((c >> 16) & 255) / 255.0, ((c >> 8) & 255) / 255.0, (c & 255) / 255.0);
    cairo_paint(cr);
    if (g.pic && !s.path.empty()) {
        int fw = 0, fh = 0;
        gdk_pixbuf_get_file_info(s.path.c_str(), &fw, &fh);
        double iw = fw > 0 ? fw : gdk_pixbuf_get_width(g.pic), ih = fh > 0 ? fh : gdk_pixbuf_get_height(g.pic);
        double pw = gdk_pixbuf_get_width(g.pic), ph = gdk_pixbuf_get_height(g.pic);
        Wall::Place p = Wall::Position(s.mode, iw, ih, scr.w, scr.h);
        cairo_translate(cr, x0, y0);
        cairo_scale(cr, k, k);
        if (p.tile) {
            cairo_scale(cr, iw / pw, ih / ph);
            gdk_cairo_set_source_pixbuf(cr, g.pic, 0, 0);
            cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_REPEAT);
            cairo_paint(cr);
        } else {
            cairo_translate(cr, p.x, p.y);
            cairo_scale(cr, p.w / pw, p.h / ph);
            gdk_cairo_set_source_pixbuf(cr, g.pic, 0, 0);
            cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
            cairo_paint(cr);
        }
    } else if (s.builtin) {
        // the built-in sky and hill, in miniature
        for (int x = 0; x < (int)sw; ++x) {
            double fx = x / sw;
            double hill = sh * (0.60 + 0.07 * std::sin(fx * 3.1 + 0.4) - 0.05 * std::cos(fx * 7.3));
            cairo_pattern_t* sky = cairo_pattern_create_linear(0, y0, 0, y0 + hill);
            cairo_pattern_add_color_stop_rgb(sky, 0, 0x1F / 255.0, 0x5B / 255.0, 0xC6 / 255.0);
            cairo_pattern_add_color_stop_rgb(sky, 1, 0x9C / 255.0, 0xC8 / 255.0, 0xF2 / 255.0);
            cairo_set_source(cr, sky);
            cairo_rectangle(cr, x0 + x, y0, 1, hill);
            cairo_fill(cr);
            cairo_pattern_destroy(sky);
            cairo_set_source_rgb(cr, 0x4A / 255.0, 0x8E / 255.0, 0x24 / 255.0);
            cairo_rectangle(cr, x0 + x, y0 + hill, 1, sh - hill);
            cairo_fill(cr);
        }
    }
    cairo_restore(cr);
    return TRUE;
}

GtkTreeIter Add(const std::string& name, const std::string& value, const char* icon)
{
    GtkTreeIter it;
    gtk_list_store_append(g.store, &it);
    gtk_list_store_set(g.store, &it, COL_NAME, name.c_str(), COL_VALUE, value.c_str(), COL_ICON, icon, -1);
    return it;
}

void Select(const std::string& value)
{
    GtkTreeModel* m = GTK_TREE_MODEL(g.store);
    GtkTreeIter it;
    bool found = false;
    for (bool ok = gtk_tree_model_get_iter_first(m, &it); ok; ok = gtk_tree_model_iter_next(m, &it)) {
        gchar* v = nullptr;
        gtk_tree_model_get(m, &it, COL_VALUE, &v, -1);
        found = v && value == v;
        g_free(v);
        if (found) break;
    }
    if (!found) it = Add(Pretty(value), value, "image-x-generic");
    GtkTreeSelection* sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(g.list));
    gtk_tree_selection_select_iter(sel, &it);
    GtkTreePath* p = gtk_tree_model_get_path(m, &it);
    gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(g.list), p, nullptr, TRUE, 0.3f, 0);
    gtk_tree_path_free(p);
}

void OnSelect(GtkTreeSelection* sel, gpointer)
{
    GtkTreeModel* m;
    GtkTreeIter it;
    if (!gtk_tree_selection_get_selected(sel, &m, &it)) return;
    gchar* v = nullptr;
    gtk_tree_model_get(m, &it, COL_VALUE, &v, -1);
    g.value = v ? v : "auto";
    g_free(v);
    if (!g.loading) gtk_widget_set_sensitive(g.apply, TRUE);
    Update();
}

void OnChanged(GtkWidget*, gpointer)
{
    if (!g.loading) gtk_widget_set_sensitive(g.apply, TRUE);
    Update();
}

void OnBrowse(GtkWidget*, gpointer)
{
    GtkWidget* fc = gtk_file_chooser_dialog_new("Browse", GTK_WINDOW(g.win), GTK_FILE_CHOOSER_ACTION_OPEN,
                                                "_Cancel", GTK_RESPONSE_CANCEL, "_Open", GTK_RESPONSE_ACCEPT, nullptr);
    GtkFileFilter* f = gtk_file_filter_new();
    gtk_file_filter_set_name(f, "Pictures");
    gtk_file_filter_add_pixbuf_formats(f);
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(fc), f);
    std::string pics = Apps::UserDir("XDG_PICTURES_DIR", "Pictures");
    gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(fc), pics.c_str());
    if (gtk_dialog_run(GTK_DIALOG(fc)) == GTK_RESPONSE_ACCEPT) {
        gchar* p = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc));
        if (p) Select(p);
        g_free(p);
    }
    gtk_widget_destroy(fc);
}

void Save()
{
    XpTheme::SetSetting("WallpaperStyle", Wall::Name(CurrentMode()));
    XpTheme::SetSetting("WallpaperColor", Wall::ColorString(CurrentColor()));
    XpTheme::SetSetting("Wallpaper", g.value);   // last: the shell reloads on this write
    // the older one-line setting would otherwise come back when Wallpaper=auto is read
    std::string legacy = Apps::ConfigDir() + "/wallpaper";
    if (access(legacy.c_str(), F_OK) == 0) unlink(legacy.c_str());
    gtk_widget_set_sensitive(g.apply, FALSE);
}

} // namespace

namespace Wallpaper {

void Spawn()
{
    char exe[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n <= 0) return;
    exe[n] = 0;
    std::string q = exe;
    std::string esc;
    for (char c : q) { if (c == '\'') esc += "'\\''"; else esc += c; }
    Apps::Spawn("'" + esc + "' --background-settings");
}

int RunSettings()
{
    gtk_init(nullptr, nullptr);
    g.win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(g.win), "Desktop Background");
    gtk_window_set_icon_name(GTK_WINDOW(g.win), "preferences-desktop-wallpaper");
    gtk_window_set_default_size(GTK_WINDOW(g.win), 420, 560);
    gtk_window_set_position(GTK_WINDOW(g.win), GTK_WIN_POS_CENTER);
    g_signal_connect(g.win, "destroy", G_CALLBACK(gtk_main_quit), nullptr);

    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(box), 10);
    gtk_container_add(GTK_CONTAINER(g.win), box);

    g.preview = gtk_drawing_area_new();
    gtk_widget_set_size_request(g.preview, 300, 200);
    g_signal_connect(g.preview, "draw", G_CALLBACK(DrawPreview), nullptr);
    gtk_box_pack_start(GTK_BOX(box), g.preview, FALSE, FALSE, 0);

    GtkWidget* lbl = gtk_label_new_with_mnemonic("_Background:");
    gtk_label_set_xalign(GTK_LABEL(lbl), 0);
    gtk_box_pack_start(GTK_BOX(box), lbl, FALSE, FALSE, 0);

    GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(box), row, TRUE, TRUE, 0);

    g.store = gtk_list_store_new(3, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    g.list = gtk_tree_view_new_with_model(GTK_TREE_MODEL(g.store));
    gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(g.list), FALSE);
    gtk_label_set_mnemonic_widget(GTK_LABEL(lbl), g.list);
    GtkTreeViewColumn* col = gtk_tree_view_column_new();
    GtkCellRenderer* ri = gtk_cell_renderer_pixbuf_new();
    GtkCellRenderer* rt = gtk_cell_renderer_text_new();
    gtk_tree_view_column_pack_start(col, ri, FALSE);
    gtk_tree_view_column_pack_start(col, rt, TRUE);
    gtk_tree_view_column_add_attribute(col, ri, "icon-name", COL_ICON);
    gtk_tree_view_column_add_attribute(col, rt, "text", COL_NAME);
    gtk_tree_view_append_column(GTK_TREE_VIEW(g.list), col);
    GtkWidget* sc = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_shadow_type(GTK_SCROLLED_WINDOW(sc), GTK_SHADOW_IN);
    gtk_container_add(GTK_CONTAINER(sc), g.list);
    gtk_box_pack_start(GTK_BOX(row), sc, TRUE, TRUE, 0);

    GtkWidget* side = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_pack_start(GTK_BOX(row), side, FALSE, FALSE, 0);
    GtkWidget* browse = gtk_button_new_with_mnemonic("B_rowse...");
    g_signal_connect(browse, "clicked", G_CALLBACK(OnBrowse), nullptr);
    gtk_box_pack_start(GTK_BOX(side), browse, FALSE, FALSE, 0);
    GtkWidget* pl = gtk_label_new_with_mnemonic("_Position:");
    gtk_label_set_xalign(GTK_LABEL(pl), 0);
    gtk_widget_set_margin_top(pl, 8);
    gtk_box_pack_start(GTK_BOX(side), pl, FALSE, FALSE, 0);
    g.position = gtk_combo_box_text_new();
    for (int i = 0; i < Wall::MODE_COUNT; ++i) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(g.position), Wall::Label((Wall::Mode)i));
    gtk_label_set_mnemonic_widget(GTK_LABEL(pl), g.position);
    gtk_box_pack_start(GTK_BOX(side), g.position, FALSE, FALSE, 0);
    GtkWidget* cl = gtk_label_new_with_mnemonic("_Color:");
    gtk_label_set_xalign(GTK_LABEL(cl), 0);
    gtk_widget_set_margin_top(cl, 8);
    gtk_box_pack_start(GTK_BOX(side), cl, FALSE, FALSE, 0);
    g.color = gtk_color_button_new();
    gtk_label_set_mnemonic_widget(GTK_LABEL(cl), g.color);
    gtk_box_pack_start(GTK_BOX(side), g.color, FALSE, FALSE, 0);

    g.note = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(g.note), 0);
    gtk_label_set_line_wrap(GTK_LABEL(g.note), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(g.note), PANGO_WRAP_WORD_CHAR);
    gtk_box_pack_start(GTK_BOX(box), g.note, FALSE, FALSE, 0);

    GtkWidget* buttons = gtk_button_box_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_button_box_set_layout(GTK_BUTTON_BOX(buttons), GTK_BUTTONBOX_END);
    gtk_box_set_spacing(GTK_BOX(buttons), 6);
    GtkWidget* ok = gtk_button_new_with_label("OK");
    GtkWidget* cancel = gtk_button_new_with_label("Cancel");
    g.apply = gtk_button_new_with_mnemonic("_Apply");
    gtk_container_add(GTK_CONTAINER(buttons), ok);
    gtk_container_add(GTK_CONTAINER(buttons), cancel);
    gtk_container_add(GTK_CONTAINER(buttons), g.apply);
    gtk_box_pack_start(GTK_BOX(box), buttons, FALSE, FALSE, 0);
    g_signal_connect(ok, "clicked", G_CALLBACK(+[](GtkWidget*, gpointer) {
        if (gtk_widget_get_sensitive(g.apply)) Save();
        gtk_widget_destroy(g.win);
    }), nullptr);
    g_signal_connect(cancel, "clicked", G_CALLBACK(+[](GtkWidget*, gpointer) { gtk_widget_destroy(g.win); }), nullptr);
    g_signal_connect(g.apply, "clicked", G_CALLBACK(+[](GtkWidget*, gpointer) { Save(); }), nullptr);

    // the list: automatic, none, then the system's and the user's wallpapers
    g.loading = true;
    Add("(Automatic)", "auto", "preferences-desktop-wallpaper");
    Add("(None)", "none", "window-close");
    std::vector<std::string> pics;
    const char* xdd = getenv("XDG_DATA_DIRS");
    std::string dirs = xdd && *xdd ? xdd : "/usr/local/share:/usr/share";
    for (size_t s = 0; s <= dirs.size();) {
        size_t e = dirs.find(':', s);
        if (e == std::string::npos) e = dirs.size();
        std::string d = dirs.substr(s, e - s);
        if (!d.empty()) {
            Scan(d + "/backgrounds", 2, pics);
            Scan(d + "/wallpapers", 1, pics);
            Scan(d + "/pixmaps/backgrounds", 2, pics);
        }
        s = e + 1;
    }
    const char* home = getenv("HOME");
    if (home) Scan(std::string(home) + "/.local/share/backgrounds", 1, pics);
    Scan(Apps::UserDir("XDG_PICTURES_DIR", "Pictures"), 0, pics);
    std::sort(pics.begin(), pics.end());
    pics.erase(std::unique(pics.begin(), pics.end()), pics.end());
    std::sort(pics.begin(), pics.end(), [](const std::string& a, const std::string& b) {
        return g_utf8_collate(Pretty(a).c_str(), Pretty(b).c_str()) < 0;
    });
    for (auto& p : pics) Add(Pretty(p), p, "image-x-generic");

    // the current settings
    std::string cur = XpTheme::Setting("Wallpaper");
    if (cur.empty()) {
        FILE* f = fopen((Apps::ConfigDir() + "/wallpaper").c_str(), "r");
        char buf[4096] = "";
        if (f) { if (fgets(buf, sizeof buf, f)) cur = buf; fclose(f); }
        while (!cur.empty() && (cur.back() == '\n' || cur.back() == '\r' || cur.back() == ' ')) cur.pop_back();
    }
    if (cur.empty()) cur = "auto";
    Wallpaper::Spec auto_ = Wallpaper::Automatic();
    gtk_combo_box_set_active(GTK_COMBO_BOX(g.position),
                             Wall::Parse(XpTheme::Setting("WallpaperStyle"), cur == "auto" ? auto_.mode : Wall::FILL));
    SetColor(Wall::ParseColor(XpTheme::Setting("WallpaperColor"), cur == "auto" ? auto_.color : 0x3A6EA5));
    g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(g.list)), "changed", G_CALLBACK(OnSelect), nullptr);
    g_signal_connect(g.position, "changed", G_CALLBACK(OnChanged), nullptr);
    g_signal_connect(g.color, "color-set", G_CALLBACK(OnChanged), nullptr);
    Select(cur);
    gtk_widget_set_sensitive(g.apply, FALSE);
    g.loading = false;
    Update();

    gtk_widget_show_all(g.win);
    gtk_main();
    return 0;
}

} // namespace Wallpaper

namespace Panel {

// xpshell --new-toolbar: Windows' "New Toolbar" folder chooser; the shell sees settings.ini change.
int RunNewToolbar()
{
    gtk_init(nullptr, nullptr);
    GtkWidget* fc = gtk_file_chooser_dialog_new("New Toolbar", nullptr, GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER,
                                                "_Cancel", GTK_RESPONSE_CANCEL, "_OK", GTK_RESPONSE_ACCEPT, nullptr);
    const char* home = getenv("HOME");
    if (home) gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(fc), home);
    if (gtk_dialog_run(GTK_DIALOG(fc)) == GTK_RESPONSE_ACCEPT) {
        gchar* p = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc));
        if (p && !Toolbars::Has(p)) Toolbars::Toggle(p);
        g_free(p);
    }
    gtk_widget_destroy(fc);
    return 0;
}

} // namespace Panel
