# GTK4 global menus on Plasma Wayland (unreleased)

GTK4 applications can now export a menu bar to Plasma’s global menu.
The module follows the active menu bar as the application switches pages
and exports one mapped `GtkPopoverMenuBar` per window. Hamburger menus
are outside its scope.

- The desktop receives shortcuts, icons, toggle states and dynamically
  populated submenus. Menu commands run in the application.
- The local menu bar stays available when the global menu registrar
  is unavailable or the module cannot resolve a command. Set `APPMENU4_HIDE=0`
  to keep the local bar visible.

CMake builds GTK3 by default and adds GTK4 when pkg-config finds
`gtk4-wayland`. Use `-DBUILD_GTK4=OFF` to build only GTK3.
GTK4 loads the installed module from its standard immodules directory.
No session script or input method changes are required.

See the [GTK4 build and installation instructions](README.md#building-from-source).
