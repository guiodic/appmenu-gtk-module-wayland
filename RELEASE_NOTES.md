# Global menus on Plasma Wayland (unreleased)

## GTK4 support

GTK4 applications running on Wayland can now export their menu bar to Plasma.
The global menu follows the active menu bar as you switch pages.

- The desktop receives shortcuts, icons, toggle states and dynamically
  populated submenus. Menu commands run in the application.
- The local menu bar stays available when the global menu registrar
  is unavailable or the module cannot resolve a command. Set `APPMENU4_HIDE=0`
  to keep the local bar visible.
- GTK4 has its own GSettings preferences for excluding applications and
  keeping the local menu bar visible. GTK3 preferences remain independent.

See [GTK4 limitations](docs/gtk4-limitations.md) for details.

## GTK3 fixes

- Plasma can now display a menu bar even when the application starts
  with the local bar hidden.
- Menus reconnect more reliably when a window reappears.
- The local menu bar remains available while the module retries a
  connection to the session bus.
- Plasma now receives icons for menu items added after startup, including
  items in submenus attached later.

## Keyboard shortcuts

Both modules now update the global menu when an application changes or
removes a keyboard shortcut. The menu item keeps its identity throughout
the change.

## Building and packaging

CMake builds both modules by default. Use `-DBUILD_GTK4=OFF` for GTK3 alone
or `-DBUILD_GTK4=AUTO` to build GTK4 only when pkg-config finds `gtk4-wayland`.
GTK4 loads the installed module from its standard immodules directory.
GTK4 requires no session script or changes to the input method.

See the [build and installation instructions](README.md#building-from-source).
