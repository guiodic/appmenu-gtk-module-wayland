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

GTK3 remains enabled by default. To build both modules, add
`-DBUILD_GTK4=ON` to the CMake configuration. Plasma session startup is
optional and leaves the existing input method unchanged.

See the [GTK4 build instructions](README.md#gtk4-support-cmake) and
[Plasma startup instructions](README.md#optional-plasma-startup-for-gtk4).
