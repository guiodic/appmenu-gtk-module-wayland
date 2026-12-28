# GTK 3/4 modules for Global Menu on Plasma Wayland

These modules export GTK3 and GTK4 application menus over D-Bus using the
`com.canonical.dbusmenu` interface. On native Wayland, they use the
[KDE AppMenu protocol](https://wayland.app/protocols/kde-appmenu) to
associate each menu with its window.

This enables the user to use the menu bar of the active GTK application in Plasma’s **Global Menu**
widget or in a window decoration that supports global menus (e.g. [Material Decoration with LIM](https://github.com/guiodic/material-decoration)).

| Application | Supported in a Plasma Wayland session |
| :--- | :--- |
| GTK3 | Applications with a menu bar, including those running through XWayland |
| GTK4 | Native Wayland applications with a `GtkPopoverMenuBar`, one menu bar per window |

If a GTK4 application only has a hamburger menu, it will keep that menu in
the window. The module does not turn it into a menu bar.

## Getting started

1. Install the module for your application’s GTK version from your distribution,
   if available, or [build it from source](#building-from-source).
2. Add **Global Menu** to a Plasma panel or use a [compatible window decoration](https://github.com/guiodic/material-decoration).
3. For GTK3, sign out and back in so the session picks up the module.
   For GTK4, quit and reopen the application.
4. Focus a window with a menu bar. Its menus should appear in the panel
   or decoration and follow the active window.

A session script in `/etc/profile.d` enables the GTK3 module. GTK4 loads its
module automatically from the standard `immodules` directory without
changing your input method.

## Building from source

Use CMake 3.28 or later, a C compiler, pkg-config and the development
packages for the modules you want to build.

| Module | Required pkg-config packages | Default |
| :--- | :--- | :--- |
| Both | `dbusmenu-glib-0.4`, `wayland-client` |  |
| GTK3 | `gtk+-3.0`, `dbusmenu-gtk3-0.4`, `x11` | Enabled |
| GTK4 | `gtk4-wayland` | Enabled when detected |

Both modules require `glib-compile-schemas` on the build machine.

```sh
cmake -S . -B build
cmake --build build
sudo cmake --install build
```

The default prefix is `/usr`.

## If the menu is missing

Check that you are in a Plasma Wayland session and that the application
normally has a menu bar. If the menu disappears from the window but never
appears in Plasma, you can keep the local menu while troubleshooting.

### GTK4

By default, the GTK4 module hides the local menu bar when the global menu
is available and the module can export all commands.

Quit the application completely, then start a new process with one of
these settings. Replace `executable` with your application’s command.

| Command | Effect |
| :--- | :--- |
| `APPMENU4_HIDE=0 executable` | Keep the local menu bar and export the menu to Plasma |
| `APPMENU4_HIDE=1 executable` | Allow automatic hiding even if the local bar is enabled in GSettings |
| `APPMENU4_DISABLE=1 executable` | Disable menu export for this process |

GTK4 may keep the local bar visible if some commands cannot be exported.
A visible local bar alone does not mean export failed.

#### Persistent GTK4 settings

To keep the local menu visible in running GTK4 applications while still
exporting it, use the following command. An explicit `APPMENU4_HIDE`
setting takes precedence for that process.

```sh
gsettings set org.appmenu.gtk4-module.wayland always-show-inner-menu true
```

To exclude specific programs from GTK4 menu export, use the exact GLib
program name (`g_get_prgname()`) and restart the application. This can differ
from the executable name. The list is empty by default. Each
`set` replaces the entire list. For example, to exclude HandBrake, run

```sh
gsettings get org.appmenu.gtk4-module.wayland blacklist
gsettings set org.appmenu.gtk4-module.wayland blacklist "['fr.handbrake.ghb']"
```

Reset either preference independently of GTK3.

```sh
gsettings reset org.appmenu.gtk4-module.wayland blacklist
gsettings reset org.appmenu.gtk4-module.wayland always-show-inner-menu
```

### GTK3

Keep the local menu visible in GTK3 applications while exporting it to Plasma.

```sh
gsettings set org.appmenu.gtk-module.wayland always-show-inner-menu true
```

To restore the default, replace `set` with `reset` and omit `true`.
To disable export for one application, launch it with `UBUNTU_MENUPROXY=0`.

If GTK3 menus never appear, check that `GTK_MODULES` includes
`appmenu-gtk-module-wayland`. See [GTK3 session setup and settings](docs/packaging.md#gtk3-session-setup)
for the optional systemd user service and per-application exclusions.

### Per-application exceptions (GTK3 only)

Use `blacklist` to disable the module for specific programs. Use `whitelist`
to override both your exclusions and the [built-in list](src/blacklist.c).
It cannot override `UBUNTU_MENUPROXY=0`.

Check your current lists first. Each `set` replaces the entire list, so
include any entries you want to keep.

```sh
gsettings get org.appmenu.gtk-module.wayland blacklist
gsettings get org.appmenu.gtk-module.wayland whitelist
```

For example, to add Mousepad and Geany to the default list and override the built-in
exclusion for Emacs, run the following commands.

```sh
gsettings set org.appmenu.gtk-module.wayland blacklist "['anjuta', 'freeciv', 'freeciv-gtk3', 'glade', 'gwyddion', 'mousepad', 'geany']"
gsettings set org.appmenu.gtk-module.wayland whitelist "['emacs']"
```

Use the exact, case-sensitive program name reported by GLib
(`g_get_prgname()`), usually the executable name without its path.
Restart affected applications after changing either list.

To clear all custom exceptions and restore the GSettings defaults, run

```sh
gsettings reset org.appmenu.gtk-module.wayland blacklist
gsettings reset org.appmenu.gtk-module.wayland whitelist
```

## For distributions

Use CMake for packages that include GTK4. Choose the flags below to make
the package contents independent of automatic detection.

| Package contents | CMake flags |
| :--- | :--- |
| GTK3 and GTK4 | `-DBUILD_GTK4=ON` |
| GTK3 only | `-DBUILD_GTK4=OFF` |
| GTK4 only | `-DBUILD_GTK3=OFF -DBUILD_GTK4=ON` |

Stage the configured build with `DESTDIR="$pkgdir" cmake --install build`,
where `pkgdir` is the absolute staging directory. For either module, use the
distribution’s GLib schema trigger. GTK4 installs into the standard
`gtk-4.0/<gtk_binary_version>/immodules` directory under the library directory.

See the [packaging guide](docs/packaging.md) for install paths, upgrades,
cross-compilation and the GTK3-only Meson build.
See [Testing and integration](docs/testing.md) for regression tests and manual checks.
