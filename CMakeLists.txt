cmake_minimum_required(VERSION 3.16)
project(xpshell VERSION 0.1 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(WIN32)
  # Windows 10/11 and Wine: one Win32 binary.
  enable_language(RC)
  add_executable(xpshell WIN32
    win32/main.cpp win32/platform.cpp win32/theme.cpp win32/tasks.cpp
    win32/taskbar.cpp win32/tray.cpp win32/menu.cpp win32/startmenu.cpp win32/desktop.cpp win32/wallpaper.cpp win32/session.cpp
    win32/fxplat.cpp win32/skin.cpp common/theme.cpp common/msstyles.cpp common/msskin.cpp common/rbskin.cpp common/retrobar.cpp common/openshell.cpp common/emoji.cpp win32/emoji.cpp win32/xpshell.rc)
  target_compile_definitions(xpshell PRIVATE UNICODE _UNICODE NOMINMAX _WIN32_WINNT=0x0601 WINVER=0x0601)
  target_link_libraries(xpshell PRIVATE comctl32 shell32 shlwapi ole32 oleaut32 uuid msimg32 comdlg32 d2d1 dwrite
                        windowscodecs gdi32 user32 advapi32 wtsapi32)
  if(MINGW)
    target_link_options(xpshell PRIVATE -municode -static -static-libgcc -static-libstdc++)
  elseif(MSVC)
    target_link_options(xpshell PRIVATE /MANIFEST:NO)   # our .rc embeds the manifest
  endif()
  install(TARGETS xpshell RUNTIME DESTINATION .)
  install(DIRECTORY data/startmenu-skins DESTINATION .)
else()
  # Native Linux desktop environment (X11).
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(XPDEPS REQUIRED IMPORTED_TARGET x11 xext xrandr xcursor xtst cairo pangocairo gdk-pixbuf-2.0 gio-2.0 gtk+-3.0)
  pkg_check_modules(RSVG IMPORTED_TARGET librsvg-2.0)
  add_executable(xpshell
    linux/main.cpp linux/x11.cpp linux/draw.cpp linux/apps.cpp
    linux/menu.cpp linux/sni.cpp linux/tooltip.cpp linux/panel.cpp linux/startmenu.cpp linux/desktop.cpp linux/wallpaper.cpp linux/wallpaperdlg.cpp linux/session.cpp
    linux/skin.cpp linux/fxplat.cpp linux/cursor.cpp linux/emoji.cpp linux/xdnd.cpp common/emoji.cpp common/theme.cpp common/msstyles.cpp common/msskin.cpp common/rbskin.cpp common/retrobar.cpp common/openshell.cpp)
  target_link_libraries(xpshell PRIVATE PkgConfig::XPDEPS)
  if(RSVG_FOUND)
    target_link_libraries(xpshell PRIVATE PkgConfig::RSVG)
    target_compile_definitions(xpshell PRIVATE HAVE_RSVG=1)
  endif()
  include(GNUInstallDirs)
  install(TARGETS xpshell RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
  install(PROGRAMS linux/data/xpshell-session DESTINATION ${CMAKE_INSTALL_BINDIR})
  install(DIRECTORY data/startmenu-skins DESTINATION ${CMAKE_INSTALL_DATADIR}/xpshell)
  install(FILES linux/data/xpshell.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/xsessions)
  install(FILES linux/data/openbox/rc.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/xpshell/openbox)
  install(FILES linux/data/themes/XPShell/openbox-3/themerc
          DESTINATION ${CMAKE_INSTALL_DATADIR}/xpshell/themes/XPShell/openbox-3)
endif()
