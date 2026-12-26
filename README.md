# xpshell

A small, Windows XP-style desktop: a Luna-blue taskbar, the two-column Start menu with
cascading **All Programs**, desktop icons, the notification area (tray icons) and clock,
and the XP "Turn off computer" box.

There are two builds with the same layout, colours and controls:

| Build | Where | Code |
|---|---|---|
| **Win32** | Windows 10/11 (as a shell replacement or a launcher) and **Wine**, as one `.exe` | `win32/` |
| **Native Linux** | A complete X11 desktop session, like MATE | `linux/` |

The Win32 build calls only documented Win32 APIs (plus `SetShellWindow`, `RunFileDlg` and
`InternalGetWindowText`, which Wine implements). Under Wine it therefore behaves as it does on Windows.

## Building

Everything is built with CMake.

**Windows (MSVC or MinGW):**
```
cmake -B build
cmake --build build --config Release
```

**Windows/Wine `.exe`, cross-compiled from Linux:**
```
sudo apt install g++-mingw-w64-x86-64-posix cmake
cmake -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-win
```
The result is a single static `xpshell.exe`.

**Native Linux:**
```
sudo apt install build-essential cmake pkg-config libx11-dev libxrandr-dev \
    libcairo2-dev libpango1.0-dev libgdk-pixbuf-2.0-dev libglib2.0-dev libgtk-3-dev librsvg2-dev \
    libxcursor-dev openbox
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
sudo cmake --install build          # xpshell, xpshell-session, xsessions entry, Openbox theme
```
librsvg is optional; without it, only PNG icons are loaded.

## Windows 10/11

**As a launcher, next to Explorer:** run `xpshell.exe`. It docks at the bottom of the screen
as an AppBar, so maximized windows stop above it.

**As the shell, replacing Explorer for your account only:**
```
reg add "HKCU\Software\Microsoft\Windows NT\CurrentVersion\Winlogon" /v Shell /t REG_SZ /d "C:\path\xpshell.exe"
```
Sign out and back in. In shell mode xpshell draws the desktop and sets the work area. It also
starts your `Run` keys and Startup folders, respecting what Task Manager has disabled, and it
handles the Windows key: Win opens Start; Win+R, Win+E, Win+D and Ctrl+Esc also work.

To undo it, delete that value, from xpshell's Run dialog or Task Manager → Run:
```
reg delete "HKCU\Software\Microsoft\Windows NT\CurrentVersion\Winlogon" /v Shell /f
```

When you come back to a disconnected session (Remote Desktop, or switching users), xpshell restarts
itself about two seconds after the session is connected, to pick up the new screen and DPI. Your
programs keep running and startup programs are not run again. It waits while one of its own dialogs,
such as Run or a file copy, is open. Locking and unlocking alone does not restart it.

## Wine

```
wine xpshell.exe                 # launcher: taskbar + Start menu for this prefix
wine xpshell.exe --desktop       # ...plus desktop icons
wine explorer /desktop=xp,1280x800 xpshell.exe --shell    # full desktop inside a Wine virtual desktop
```
The Start menu reads the prefix's Start Menu folders, so everything you install in Wine shows
up under All Programs.

Under Wine there is no machine to power off. Turn Off and Log Off close the prefix's programs the
way Windows does: a close request, then "End Now" for any program that doesn't exit. xpshell then
exits with code 10 (turn off), 11 (restart) or 0 (log off), and also writes the action to
`%XPSHELL_ACTION_FILE%` if that variable is set, so a wrapper script can act on it.

## Native Linux

Pick **xpshell** on your display manager's login screen. `xpshell-session` starts Openbox with
the bundled XP title-bar theme, then `xpshell --session`. To use a different window manager:
`XPSHELL_WM="marco --replace"`. To try it inside another desktop: `xpshell --no-desktop`.

- **Start menu:** built from your `.desktop` files and grouped into XP-style folders:
  Accessories, Games, Graphics, Internet, Multimedia, Office, Programming, System Tools.
  Settings apps go under **Control Panel**. Apps installed in Wine appear under **Wine** with
  their Windows Start Menu folder structure.
- **Desktop:** shows `~/Desktop` (or your XDG desktop folder). `.exe`, `.msi` and `.lnk` files
  open with Wine. A `.desktop` launcher runs only if it is marked executable, as in GNOME and MATE.
- **Session:** XDG autostart. Turn Off, Restart and Stand By use `systemctl`. Log Off closes
  your programs and ends the session.
- **Keys:** Super opens Start; Super+R, Super+E, Super+D and Super+L work. Alt+Tab, Alt+F4 and
  Ctrl+Shift+Esc come from the bundled Openbox settings.

## Notification area (tray icons)

- **Windows:** xpshell's taskbar is the `Shell_TrayWnd` window, so `Shell_NotifyIcon` from any
  program lands there. It handles tooltips, balloons, hidden icons, `NOTIFYICON_VERSION_4`
  callbacks and GUID-identified icons. It also broadcasts `TaskbarCreated` at startup, so
  programs that are already running re-add their icons. This works in shell mode only; when
  Explorer is running, the tray stays Explorer's.
- **Wine:** the same code, always on. Wine programs send their icons in Wine's own message
  format, which xpshell also reads, including the newer layout from Wine 10.
- **Linux:** both tray protocols:
  - XEmbed (`_NET_SYSTEM_TRAY_S0`): Wine programs, older GTK/Qt apps, nm-applet and others.
  - StatusNotifierItem over D-Bus (AppIndicator): Electron apps, newer Qt/GTK apps, and so on.
    If no `org.kde.StatusNotifierWatcher` is running, xpshell provides one. Left click
    activates, middle click is the secondary action, the wheel scrolls, and right click opens
    the program's dbusmenu, drawn as an XP menu with check marks, radio items and submenus.

### Hidden icons and the chevron

When some icons are hidden, a round **«** button appears at the left of the tray. Clicking it
shows them; they tuck away again 10 seconds after you stop using them.

xpshell keeps no hiding settings of its own. It follows each system's own:

| | What decides that an icon is hidden |
|---|---|
| Windows 11 | `HKCU\Control Panel\NotifyIconSettings\*`: `IsPromoted` = 0 for the icon's program |
| Windows 10 | The `IconStreams` record for the program says "Hide icon and notifications" or "Only show notifications" |
| Both, and Wine | Nothing is hidden when `EnableAutoTray` (XP's "Hide inactive icons") is 0. Missing counts as on for Windows and off for Wine, matching each system's own tray. |
| Linux | The program marks its StatusNotifierItem `Passive`, the protocol's own "nothing important right now" state. Linux has no system-wide per-icon preference. |

Icons that have no stored preference are shown, as XP showed new icons.

On Windows and Wine, right-clicking the chevron, or choosing **Customize Notifications...** from
the taskbar menu, opens XP's "Hide inactive icons" switch and an "Always show / Always hide"
choice for each icon. These write back to the same registry settings: `IsPromoted`, the
`IconStreams` record, or a new `NotifyIconSettings` entry for a program Windows hasn't seen.

## Menus

All Programs and its folders are drawn by xpshell in both builds, so they look and behave the
same. A folder taller than the screen fills the screen height and scrolls: with the mouse wheel
(three rows per notch), by resting the pointer on the arrow bands at the top or bottom, or with
the arrow keys, Page Up/Down and Home/End.

## Themes

xpshell reads themes with FauxDWM's theme loader (`common/fx/`, vendored unchanged), so it
accepts the same theme folders FauxDWM does: GTK2 and GTK3 themes, xfwm4, Metacity and
Openbox window-border themes, and metathemes that point at them. **Luna** is the built-in XP look.

Pick a theme with **Theme** on the taskbar's right-click menu (it switches live and is
remembered), with `Theme=<name>` in `settings.ini`, or with `--theme <name or folder>`.

| | How a theme is drawn |
|---|---|
| **Linux** | By real GTK 3. xpshell describes its parts to GTK as the Xfce panel and Whisker Menu nodes (`.xfce4-panel`, `.tasklist .toggle`, `#whiskermenu-button`, `#whiskermenu-window`, `#clock-button`, popup `decoration`...), so a theme's own rules for those apply, border images included. Themes without GTK 3 CSS (GTK2-only, or border-only) get CSS that xpshell writes from the theme's colours. |
| **Windows / Wine** | From the theme's GTK colours, in the theme's style: raised/sunken 3D edges for classic themes such as Chicago95, thin borders for flat ones. |
| **Both** | The theme's window-border engine (xfwm4, Metacity, Openbox, or flat) draws the active title bar used as the Start menu header and the Turn Off box title. |

### Windows visual styles (.msstyles)

Windows' own visual styles work on both builds: **XP** (`luna.msstyles`, Royale, Royale Noir and
other XP-format styles), **Vista**, **7** and **8 / 10 / 11** (`aero.msstyles`). Put styles in a
theme folder, e.g. `~/.themes/Aero7/aero.msstyles`; on Windows, the styles in
`%WINDIR%\Resources\Themes` are listed too. A folder holding one style is named after the
folder; a folder holding several lists each by file name (`Royale`, `luna (Blue)`...). An XP
style shows up once per colour scheme: `luna (Blue)`, `luna (Olive Green)`, `luna (Silver)`.
XP's `Shell\...\ShellStyle.dll` files style Explorer's task panes and are not needed.

xpshell reads the style's art itself (`common/msstyles.cpp`): XP's INI files and bitmaps, and the
class map, property records and PNG images of Vista and later. Each part uses its generation's
own classes:

| | XP | Vista | 7 | 8 / 10 / 11 |
|---|---|---|---|---|
| Taskbar | `TaskBar` | glass + `TaskBar` | glass + `TaskBar` | flat dark |
| Start button | `Start::Button` | orb | orb | logo |
| Task buttons | `TaskBand::Toolbar` | `TaskBand::Toolbar` | `TaskBand2` | `TaskBand2`, accent underline |
| Notification area | `TrayNotify`, chevron | `TrayNotify`, chevron | `TrayNotify`, chevron | chevron |
| Start menu | `StartPanel` (user pane, lists, Log Off strip) | glass, `StartPanel` | glass, `StartPanelPriv` | flat dark |
| Menus, tooltips | `[SysMetrics]` colours | `Menu`, `Tooltip` | `Menu`, `Tooltip` | `Menu`, `Tooltip` |
| Turn Off box | `Window` caption and frame, `Button` | FauxDWM glass title, `Button` | FauxDWM glass title, `Button` | flat, `Button` |

Some things were never in a visual style, so xpshell draws them in the same spirit: the Vista
and 7 Start orb and the Windows logo (explorer.exe drew those), and the glass itself (the
compositor made it; xpshell tints it from the style's colour hint and the accent colour, as
FauxDWM does). The Vista taskbar and orb follow [RetroBar](https://github.com/dremin/RetroBar)'s
"Windows Vista Aero" theme (Apache 2.0), which recreates them closely: the opaque bar's gradient
and edge lines are its colours, and the orb's states are drawn to match its art. The style's fonts live in a separate `.mui` file for Vista and later, so those
use Segoe UI 9 (or a look-alike); XP fonts come from the style.

Themes are found in:
- **Linux:** `~/.config/xpshell/themes`, `~/.themes`, `~/.local/share/themes`, `$XDG_DATA_DIRS/themes`
- **Windows:** `%APPDATA%\xpshell\themes`, `themes\` next to `xpshell.exe`, `%USERPROFILE%\.themes`, `%WINDIR%\Resources\Themes`
- **Wine:** the Windows locations, plus the Linux user's `~/.themes`, `~/.local/share/themes` and `/usr/share/themes` through `Z:`

On Linux, window title bars are still drawn by the window manager. The session's Openbox uses
its own XPShell theme unless you change it.

### RetroBar taskbar styles (built in)

These need no files; they are in the Theme menu on both builds:

| Family | Themes |
|---|---|
| Classic | Windows 95-98, Windows Me, Windows 2000, Windows XP Classic, Windows Vista Classic |
| XP | Windows XP Blue, Olive Green, Silver, Royale, Royale Noir, Embedded, Zune |
| Glass | Windows Longhorn Aero, Windows Vista Aero, Windows Vista Basic |
| Other | Watercolor (the Whistler beta theme) |

They come from [RetroBar](https://github.com/dremin/RetroBar)'s themes (Apache License 2.0,
see `third_party/RetroBar-LICENSE`). `tools/retrobar_gen.py` reads RetroBar's XAML,
resolves each theme the way WPF does (System.xaml, merged dictionaries, the theme's own
resources, style inheritance, the triggers for hover, pressed, active and flashing), and writes
the brushes and the nested-border layouts of the taskbar, tray, task buttons, Start button and
tray toggle to `common/retrobar_data.inc`. `common/retrobar.cpp` paints those layouts as WPF
would: linear and radial gradients, rounded corners, the classic checkerboard. To refresh the
data from a newer RetroBar:

    python3 tools/retrobar_gen.py path/to/RetroBar/RetroBar > common/retrobar_data.inc

RetroBar's own images are embedded too: the Start buttons (the XP pills, Longhorn's and
Vista's buttons, the 95 flag) and Vista's floating orb. The orb is taller than the bar, as in
RetroBar, so it gets a click-through window of its own (per-pixel alpha with a compositor on
Linux and always on Windows; a shape cut from its alpha without one). Bar height, task-button
widths, margins and the Start button's size come from each theme's own values. RetroBar covers
only the taskbar, so the Start menu, menus,
tooltips and the Turn Off box follow each family (`common/rbskin.cpp`): classic bevels and
title gradients, the XP taskbar gradient for headers and title bars, glass for Vista and
Longhorn. Longhorn's taskbar is translucent; it is drawn over the Windows accent colour (or a
default blue on Linux). Vista Aero uses its opaque "maximized" look, so it matches Vista Basic.

## Classic Start menu (Open-Shell skins)

Besides the XP two-column panel, the Start menu can use the Classic styles of
[Open-Shell](https://github.com/Open-Shell/Open-Shell-Menu) (MIT, see
`third_party/Open-Shell-LICENSE.txt`), painted with Open-Shell's own skins. Pick it from the
taskbar's right-click menu, **Start Menu**, or from the classic menu's **Settings > Taskbar and
Start Menu**:

- **Windows XP Style**: the two-column panel described above.
- **Classic Style**: one column with the vertical caption (the distribution's name on Linux,
  the Windows edition or the Wine version on Windows), Programs, Documents, Settings, Search,
  Help and Support, Run, Log Off and Shut Down. Pinned programs go above Programs.
- **Classic with Two Columns**: pinned programs and Programs on the left; folders, Recent Items,
  Settings and the commands on the right.

Then **Classic Skin** picks the skin:

- **Match Desktop Theme** (the default) picks the skin that goes with the desktop theme:

  | Desktop theme | Start menu skin |
  |---|---|
  | Luna; XP's `luna.msstyles`; RetroBar's XP Blue, Olive Green, Silver | Windows XP Luna (Default, Olive, Silver) |
  | Vista and 7 `.msstyles`; RetroBar's Vista Aero | Windows Aero |
  | RetroBar's Vista Basic | Windows Basic |
  | RetroBar's Longhorn Aero | Smoked Glass |
  | Windows 8, 10 and 11 `.msstyles` | Windows 8 |
  | anything else: GTK themes, other XP styles (Royale, Zune...), the classic RetroBar styles | Desktop Theme |

- **Desktop Theme** draws the classic menus with the active theme itself: its menu
  background, frame, selection, separators and text colours, and for the caption its own title
  bar turned on its side, as Windows 98 and 2000 did. Chicago95 or RetroBar's Windows 95-98
  give a Windows 9x menu, Clearlooks a Clearlooks one, and so on. It follows theme changes.
- Or any Open-Shell skin. A skin you pick (or a variation you pick) stays, whatever the theme.

**Variation** picks a skin's colour set (Luna's Olive and Silver, for example), and four of
the skins' options can be switched: caption, user picture, user name and small icons.

`common/openshell.cpp` reads Open-Shell's skin descriptions the way its SkinManager does:
conditional sections (`[TWO_COLUMNS AND NOT SMALL_ICONS]`), the skin's OPTIONs, variations,
the main bitmap cut into caption and column slices, selection and separator bitmaps,
sub-menu arrows, `_mask`/`_tint` colouring with the glass colour, paddings, fonts and text
colours, the user picture frame and name. Layout and painting follow MenuContainer and
MenuPaint. There is no Windows glass blur, so the parts a skin leaves see-through are laid over
a frosted glass colour; rounded corners are cut from the window.

Bundled skins (their source folders, in `data/startmenu-skins`): Classic Skin, Windows XP Luna,
Windows Aero, Windows Basic, Smoked Glass, Full Glass and Windows 8. More are read from:

| Windows / Wine | Linux |
|---|---|
| `%APPDATA%\xpshell\startmenu-skins` | `~/.config/xpshell/startmenu-skins` |
| `startmenu-skins` beside `xpshell.exe` (the bundled ones) | `~/.local/share/xpshell/startmenu-skins` |
| `Program Files\Open-Shell\Skins` (Open-Shell's compiled `.skin` files) | `share/xpshell/startmenu-skins` in each XDG data folder (the bundled ones) |

Either form works anywhere: a folder with `SkinDescription.txt`, its `.rc` and `.bmp` files, or
a compiled `.skin` file. Metro and Immersive skins need Windows 8's colour table and are not
included.

On Linux the classic menu's entries map to what the system has: Programs is the application
menu, Documents opens your XDG folders and lists recent files (GTK's `recently-used.xbel`),
Settings holds Control Panel (the settings apps), the desktop's settings manager
(MATE, Xfce, Cinnamon, GNOME, KDE, LXQt or Budgie), Network Connections and Printers when
their tools are installed; Search runs Catfish, the MATE or GNOME search tool, KFind or
FSearch; Help runs Yelp or KHelpCenter. Entries whose tool is missing are greyed out.

## Wallpaper

Right-click the desktop and untick **Show Desktop Icons** to hide the icons and keep the wallpaper.

Right-click the desktop and choose **Desktop Background...** (also under the classic Start
menu's **Settings**). The dialog follows the Desktop tab of XP's Display Properties: a monitor
preview, the list of backgrounds, **Browse...**, **Position** (Fill, Fit, Stretch, Center, Tile,
Span) and **Color**.

- **Windows / Wine:** it sets Windows' own wallpaper (`SPI_SETDESKWALLPAPER`), its position
  (`WallpaperStyle`/`TileWallpaper`) and the desktop colour, so other programs see the same
  wallpaper. The list holds `%WINDIR%\Web\Wallpaper`, the pictures in the Windows folder and
  in My Pictures.
- **Linux:** it saves xpshell's own setting in `settings.ini`. The list holds `(Automatic)`,
  `(None)`, the system's wallpapers (`backgrounds`, `wallpapers` and `pixmaps/backgrounds` in each
  XDG data folder, including Plasma's wallpaper packages), `~/.local/share/backgrounds` and your
  Pictures folder. The dialog uses GTK 3 and runs as its own process (`xpshell
  --background-settings`).

On Linux, **(Automatic)** (the default) shows the wallpaper another program set, in this order:

1. **Nitrogen** (`~/.config/nitrogen/bg-saved.cfg`), whenever it has a saved wallpaper.
2. Otherwise, whichever of these changed most recently: **feh** (`~/.fehbg`), **KDE Plasma**,
   **Xfce**, **LXQt**, **LXDE** (PCManFM), **MATE**, **Cinnamon** and **GNOME/Budgie**
   (GSettings, only a picture you set, not the schema's default; GNOME's dark-style picture when
   the dark style is on).
3. Otherwise, xpshell's sky-and-hill picture.

Each source's position and background colour come along with its picture. xpshell watches
those files (and dconf) and updates the desktop when one changes. Each monitor gets its own
copy of the picture, except with Span.

## Emoji (Win+. or Win+;)

Like Windows 10's emoji panel: it opens by the text caret (Windows) or the pointer (Linux).
Type to search names and keywords, Tab and Shift+Tab move between the categories, the arrow
keys and Enter pick, Escape closes. Recently used emoji come first, and the circles at the
bottom pick a skin tone for the emoji that have them. The emoji is typed into the window that
had the focus.

- **Linux:** the panel holds the keyboard while it is open, so the focus never leaves the
  application; the emoji is typed with XTest, each code point mapped for a moment to a spare
  keycode. Colour emoji need a colour emoji font (Noto Color Emoji).
- **Windows / Wine:** xpshell's keyboard hook already takes the Windows key, so this panel
  stands in for the system's; the emoji is typed with SendInput's Unicode keystrokes. Emoji are
  drawn with DirectWrite's colour fonts (Segoe UI Emoji) where there are some, else in plain
  GDI.

The emoji list, names and keywords come from emojibase-data (MIT, see
`third_party/emojibase-LICENSE`), turned into `common/emoji_data.inc` by
`tools/emoji_gen.py`. Emoji newer than Unicode 15 are left out, since many installed fonts
lack them.

## Taskbar position and size

Right-click the taskbar and untick **Lock the Taskbar** to change it:

- **Move it:** drag an empty part of the bar to any edge of the screen. It goes to the edge the
  pointer is nearest, as Windows does.
- **Resize it:** drag the edge that faces the screen. A horizontal bar grows by whole rows (task
  buttons then fill the rows), a vertical one by pixels.
- On a vertical bar the Start button stays at the top, task buttons stack under it, and the
  notification area and clock sit at the bottom. The bar's and tray's theme pictures are
  turned on their side.
- Start menus, the Run box and the desktop's icons keep clear of the bar wherever it is.

Unlocked, the bar shows grips between its sections. The settings are `TaskbarEdge=`
(bottom, top, left, right), `TaskbarRows=`, `TaskbarWidth=` (a vertical bar's width at 96 dpi)
and `TaskbarLocked=`. On Windows, with Explorer running, the bar asks for its space through the
AppBar API on that edge.

## Toolbars

Windows 98's taskbar toolbars: right-click the taskbar, **Toolbars**:

- **Quick Launch:** Windows' own Quick Launch folder
  (`%APPDATA%\Microsoft\Internet Explorer\Quick Launch`), or `~/.config/xpshell/Quick Launch` on
  Linux (created with your browser, file manager and terminal). A Show Desktop button comes
  first, as on XP.
- **Desktop:** your desktop folder.
- **Links:** Favorites\Links on Windows; GTK's bookmarks (the file managers' places) on Linux.
- **New Toolbar...:** any folder.

Each toolbar's right-click menu has **Show Text**, **Show Title**, **Open Folder** and **Close
Toolbar**. Buttons that do not fit go behind a » chevron. A folder inside a toolbar opens as a
menu of its contents, with sub-folders as cascading sub-menus, like the Start menu (also from
the chevron and from floating toolbars). Toolbars follow changes to their folders. They are
kept as `Toolbars=` in settings.ini.

The taskbar's right-click menus open clear of the taskbar (moved up, or beside it on a side
edge), so the bar never covers part of them.

With the taskbar unlocked:

- **Move a toolbar:** drag it by its grip (or its title). It changes places with the toolbar it
  is dragged past. Dragging it over the far side of the task buttons snaps it next to the
  clock and tray, as on Windows; dragging it back over the near side returns it beside Start.
- **Resize a toolbar:** drag its far end.
- **Float a toolbar:** drag it well away from the taskbar and let go. It gets a small window of
  its own, always on top, that remembers where it was and how big. Moving that window back
  over the taskbar docks the toolbar again (or use **Dock to Taskbar** in its menu); closing it
  closes the toolbar.

**Dropping files** on a toolbar, docked or floating:

| Toolbar | Windows / Wine | Linux |
|---|---|---|
| Quick Launch | a shortcut (`.lnk`; a dropped shortcut is copied) | a program's `.desktop` file is copied; an executable gets a launcher; anything else a symbolic link |
| Links | a shortcut | a bookmark for each folder |
| Desktop, other folders | a copy, through Windows' own copy (progress, questions, undo) | a copy (`cp -rn`: nothing is overwritten) |

Nothing is moved away from where it was. On Linux the bar and floating toolbars take XDND drops
from file managers and other programs, and the toolbar under the pointer is outlined while
files are dragged over it. Under Wine, drops from Linux programs come in through Wine's own XDND
support.

## Mouse pointer (Linux)

xpshell sets its own pointer on its windows, and on the root window in a session, instead of
relying on the window manager. It uses your Xcursor theme and size (`XCURSOR_THEME`/`XCURSOR_SIZE`,
`Xcursor.theme`/`Xcursor.size` in X resources, or GTK's `gtk-cursor-theme-name`), then the usual
installed themes. If none can be found, it uses a built-in arrow, so there is always a visible pointer.

## Configuration

| | Windows / Wine | Linux |
|---|---|---|
| Theme | `Theme=` in `%APPDATA%\xpshell\settings.ini` | `Theme=` in `~/.config/xpshell/settings.ini` |
| Start menu | `StartMenuStyle=XP\|Classic\|Classic2`, `StartMenuSkin=auto\|Theme\|<skin name>`, `StartMenuSkinVariation=`, `StartMenuSkinOptions=CAPTION=1,SMALL_ICONS=0` in the same file | the same keys |
| Pinned programs, top left of Start | Shortcuts in `%APPDATA%\xpshell\Pinned` | `.desktop` files in `~/.config/xpshell/pinned/` |
| Wallpaper | Windows' own wallpaper, position and desktop colour | `Wallpaper=` (a picture, `none` or `auto`), `WallpaperStyle=fill\|fit\|stretch\|center\|tile\|span`, `WallpaperColor=#RRGGBB` |
| Taskbar | `TaskbarEdge=`, `TaskbarRows=`, `TaskbarWidth=`, `TaskbarLocked=` | the same keys |
| Toolbars | `Toolbars=<folder>*<flags>*<width>\|...` (folders or `:quicklaunch`, `:desktop`, `:links`; flags `t` text, `n` title, `f` floating, `r` beside the tray) | the same key |
| Emoji | `EmojiTone=`, `EmojiRecent=` | the same keys |
| Scaling | System DPI | `Xft.dpi`, or `XPSHELL_SCALE=1.5` |
| Icon theme | Shell icons | `XPSHELL_ICON_THEME=<name>` |

With no wallpaper set, both builds draw the same sky-and-hill picture.

## Not done yet

- Visual styles on Windows: balloon notifications keep the system's tooltip look.
- Multiple monitors: the taskbar sits on the primary monitor only.
- RetroBar's show-desktop button. Vertical bars turn the theme's horizontal pictures rather
  than using a theme's own vertical parts.
- Toolbars: the Address bar; docking a toolbar to a screen edge of its own; reordering the
  buttons inside a toolbar (they are sorted by name).
- Emoji on Linux go in through XTest, which programs that ignore synthetic keys (rare) miss.
- Open-Shell: only the Classic styles; its Windows 7 style, search box, jump lists and
  drag-and-drop editing of the menu are not there.
- On Linux, task buttons use `_NET_WM_ICON`. Old X apps that only set legacy icon pixmaps
  get a generic icon.
