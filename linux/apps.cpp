#include "xp.h"
#include <glib.h>
#include <glib/gstdio.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <set>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace Apps {

namespace {
Folder g_menu, g_control;
std::vector<App> g_all;

std::string Home() { const char* h = getenv("HOME"); return h ? h : "/"; }

std::vector<std::string> DataDirs()
{
    std::vector<std::string> v;
    const char* xdh = getenv("XDG_DATA_HOME");
    v.push_back(xdh && *xdh ? xdh : Home() + "/.local/share");
    const char* xdd = getenv("XDG_DATA_DIRS");
    std::string dirs = xdd && *xdd ? xdd : "/usr/local/share:/usr/share";
    size_t s = 0;
    while (s <= dirs.size()) {
        size_t e = dirs.find(':', s);
        if (e == std::string::npos) e = dirs.size();
        if (e > s) v.push_back(dirs.substr(s, e - s));
        s = e + 1;
    }
    return v;
}

bool ListContains(const std::string& list, const char* item)
{
    size_t s = 0;
    while (s < list.size()) {
        size_t e = list.find(';', s);
        if (e == std::string::npos) e = list.size();
        if (list.compare(s, e - s, item) == 0) return true;
        s = e + 1;
    }
    return false;
}

bool InPath(const std::string& exe)
{
    if (exe.empty()) return false;
    if (exe[0] == '/') return access(exe.c_str(), X_OK) == 0;
    const char* p = getenv("PATH");
    std::string path = p ? p : "/usr/bin:/bin";
    size_t s = 0;
    while (s <= path.size()) {
        size_t e = path.find(':', s);
        if (e == std::string::npos) e = path.size();
        if (access((path.substr(s, e - s) + "/" + exe).c_str(), X_OK) == 0) return true;
        s = e + 1;
    }
    return false;
}

// Exec field codes (%f %u ...) are dropped: launching from a menu passes no files.
std::string CleanExec(const std::string& exec, const App& app)
{
    std::string out;
    for (size_t i = 0; i < exec.size(); ++i) {
        if (exec[i] == '%' && i + 1 < exec.size()) {
            char c = exec[++i];
            if (c == '%') out += '%';
            else if (c == 'c') out += "'" + app.name + "'";
            else if (c == 'k') out += "'" + app.path + "'";
            continue;
        }
        out += exec[i];
    }
    return out;
}

void Collect(const std::string& dir, const std::string& rel, std::map<std::string, std::string>& byId)
{
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    while (dirent* e = readdir(d)) {
        std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        std::string full = dir + "/" + n;
        struct stat st;
        if (stat(full.c_str(), &st)) continue;
        if (S_ISDIR(st.st_mode)) { Collect(full, rel + n + "-", byId); continue; }
        if (n.size() < 9 || n.compare(n.size() - 8, 8, ".desktop")) continue;
        std::string id = rel + n;
        if (!byId.count(id)) byId[id] = full;     // earlier data dirs win (user overrides system)
    }
    closedir(d);
}

struct CatMap { const char* category; const char* folder; const char* icon; };
const CatMap kCats[] = {
    { "Settings", "Control Panel", "preferences-system" },
    { "Game", "Games", "applications-games" },
    { "Development", "Programming", "applications-development" },
    { "Graphics", "Graphics", "applications-graphics" },
    { "Network", "Internet", "applications-internet" },
    { "AudioVideo", "Multimedia", "applications-multimedia" },
    { "Audio", "Multimedia", "applications-multimedia" },
    { "Video", "Multimedia", "applications-multimedia" },
    { "Office", "Office", "applications-office" },
    { "Education", "Education", "applications-science" },
    { "Science", "Education", "applications-science" },
    { "System", "System Tools", "applications-system" },
    { "Utility", "Accessories", "applications-accessories" },
};

void SortFolder(Folder& f)
{
    auto lc = [](std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; };
    std::sort(f.folders.begin(), f.folders.end(), [&](auto& a, auto& b) { return lc(a.name) < lc(b.name); });
    std::sort(f.apps.begin(), f.apps.end(), [&](auto& a, auto& b) { return lc(a.name) < lc(b.name); });
    for (auto& s : f.folders) SortFolder(s);
}

Folder& Sub(Folder& parent, const std::string& name, const std::string& icon)
{
    for (auto& f : parent.folders) if (f.name == name) return f;
    parent.folders.push_back(Folder{ name, icon, {}, {} });
    return parent.folders.back();
}
} // namespace

std::string ConfigDir()
{
    const char* x = getenv("XDG_CONFIG_HOME");
    std::string d = (x && *x ? x : Home() + "/.config") + std::string("/xpshell");
    g_mkdir_with_parents(d.c_str(), 0755);   // ~/.config may not exist yet
    return d;
}

std::string UserDir(const char* xdgName, const char* fallback)
{
    // ~/.config/user-dirs.dirs: XDG_DOCUMENTS_DIR="$HOME/Documents"
    const char* x = getenv("XDG_CONFIG_HOME");
    std::ifstream f((x && *x ? x : Home() + "/.config") + std::string("/user-dirs.dirs"));
    std::string line, key = std::string(xdgName) + "=";
    while (std::getline(f, line)) {
        if (line.compare(0, key.size(), key)) continue;
        std::string v = line.substr(key.size());
        if (v.size() >= 2 && v.front() == '"') v = v.substr(1, v.size() - 2);
        if (v.compare(0, 5, "$HOME") == 0) v = Home() + v.substr(5);
        return v;
    }
    return Home() + "/" + fallback;
}

bool ParseDesktopFile(const std::string& path, App& out, bool forAutostart)
{
    std::ifstream f(path);
    if (!f) return false;
    std::string line, section;
    std::map<std::string, std::string> kv;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        if (line[0] == '[') { section = line; continue; }
        if (section != "[Desktop Entry]") continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        while (!k.empty() && k.back() == ' ') k.pop_back();
        while (!v.empty() && v.front() == ' ') v.erase(0, 1);
        kv[k] = v;
    }
    if (kv["Type"] != "Application" || kv["Exec"].empty()) return false;
    if (kv["Hidden"] == "true") return false;
    if (!forAutostart && kv["NoDisplay"] == "true") return false;
    const char* desk = "XPShell";
    if (kv.count("OnlyShowIn") && !ListContains(kv["OnlyShowIn"], desk)) return false;
    if (kv.count("NotShowIn") && ListContains(kv["NotShowIn"], desk)) return false;
    if (kv.count("TryExec") && !InPath(kv["TryExec"])) return false;

    out.path = path;
    // Prefer a localized name for the user's language, e.g. Name[de].
    out.name = kv["Name"];
    if (const char* lang = getenv("LANG")) {
        std::string l = lang;
        l = l.substr(0, l.find('.'));
        if (kv.count("Name[" + l + "]")) out.name = kv["Name[" + l + "]"];
        else if (kv.count("Name[" + l.substr(0, 2) + "]")) out.name = kv["Name[" + l.substr(0, 2) + "]"];
    }
    out.icon = kv["Icon"];
    out.terminal = kv["Terminal"] == "true";
    out.exec = CleanExec(kv["Exec"], out);
    std::string cats = kv["Categories"];
    size_t s = 0;
    while (s < cats.size()) {
        size_t e = cats.find(';', s);
        if (e == std::string::npos) e = cats.size();
        if (e > s) out.categories.push_back(cats.substr(s, e - s));
        s = e + 1;
    }
    return !out.name.empty();
}

void Load()
{
    g_menu = Folder{ "All Programs", "", {}, {} };
    g_control = Folder{ "Control Panel", "preferences-system", {}, {} };
    g_all.clear();

    std::map<std::string, std::string> byId;
    for (auto& d : DataDirs()) Collect(d + "/applications", "", byId);

    for (auto& kv : byId) {
        App app;
        if (!ParseDesktopFile(kv.second, app)) continue;
        app.id = kv.first;
        g_all.push_back(app);

        // Wine writes the Windows Start Menu to applications/wine/Programs/...:
        // keep that structure under a "Wine" folder, exactly like All Programs on Windows.
        size_t w = kv.second.find("/applications/wine/Programs/");
        if (w != std::string::npos) {
            std::string rel = kv.second.substr(w + strlen("/applications/wine/Programs/"));
            Folder* f = &Sub(g_menu, "Wine", "wine");
            size_t s = 0, e;
            while ((e = rel.find('/', s)) != std::string::npos) {
                f = &Sub(*f, rel.substr(s, e - s), "folder");
                s = e + 1;
            }
            f->apps.push_back(app);
            continue;
        }

        bool placed = false;
        for (auto& cm : kCats) {
            if (std::find(app.categories.begin(), app.categories.end(), cm.category) == app.categories.end()) continue;
            if (!strcmp(cm.category, "Settings")) {
                g_control.apps.push_back(app);
                // Settings apps that are also System tools show in both places, as on MATE.
                if (std::find(app.categories.begin(), app.categories.end(), "System") == app.categories.end()) {
                    placed = true;
                    break;
                }
                continue;
            }
            Sub(g_menu, cm.folder, cm.icon).apps.push_back(app);
            placed = true;
            break;
        }
        if (!placed) Sub(g_menu, "Other", "applications-other").apps.push_back(app);
    }
    SortFolder(g_menu);
    SortFolder(g_control);
}

const Folder& Menu() { return g_menu; }
const Folder& ControlPanel() { return g_control; }

const App* FindByCategory(const char* category)
{
    for (auto& a : g_all)
        if (std::find(a.categories.begin(), a.categories.end(), category) != a.categories.end()) return &a;
    return nullptr;
}

void Spawn(const std::string& cmd)
{
    pid_t pid = fork();
    if (pid == 0) {
        // Double fork so children are reparented to init and never become zombies of the shell.
        if (fork() == 0) {
            setsid();
            signal(SIGCHLD, SIG_DFL);
            if (const char* home = getenv("HOME")) if (chdir(home)) {}
            execl("/bin/sh", "sh", "-c", cmd.c_str(), (char*)nullptr);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0) { int st; waitpid(pid, &st, 0); }
}

static std::string Quote(const std::string& s)
{
    std::string o = "'";
    for (char c : s) { if (c == '\'') o += "'\\''"; else o += c; }
    return o + "'";
}

void Launch(const App& app)
{
    if (app.terminal) {
        const App* term = FindByCategory("TerminalEmulator");
        std::string t = term ? term->exec : "x-terminal-emulator";
        Spawn(t + " -e sh -c " + Quote(app.exec));
    } else {
        Spawn(app.exec);
    }
}

void Open(const std::string& target)
{
    // Windows programs and shortcuts open with Wine, like double-clicking them on Windows.
    auto ends = [&](const char* ext) {
        size_t n = strlen(ext);
        return target.size() > n && strcasecmp(target.c_str() + target.size() - n, ext) == 0;
    };
    if (ends(".exe") || ends(".lnk") || ends(".msi") || ends(".bat")) {
        Spawn("wine start /unix " + Quote(target));
        return;
    }
    if (ends(".desktop")) {
        App a;
        if (ParseDesktopFile(target, a)) { Launch(a); return; }
    }
    Spawn("xdg-open " + Quote(target));
}

} // namespace Apps
