# GTK global menu on Plasma Wayland

CMake builds the GTK3 module by default and adds the GTK4 module when
pkg-config finds `gtk4-wayland`. For applications with a `GtkPopoverMenuBar`,
see [GTK4 support](#gtk4-support-cmake).

## GTK3

### dependencies

- libdbusmenu-gtk3

### build instruction

```console
mkdir build
cmake -B build .
cmake --build build
```

### run the tester

```console
GTK_MODULES=$PWD/build/libappmenu-gtk-module-wayland.so your_gtk_app
```

### install it

```console
cmake -S . -B build
cmake --build build
sudo cmake --install build
```

CMake installs the module in `${CMAKE_INSTALL_LIBDIR}/gtk-3.0/modules`, the
session script in `/etc/profile.d` (independent of the prefix), and the GSettings
schema in `${CMAKE_INSTALL_DATADIR}/glib-2.0/schemas`. The default prefix is
`/usr`; set `-DCMAKE_INSTALL_PREFIX=/your/prefix` to choose another prefix. Override
`GTK_MODULE_INSTALL_DIR` or `PROFILE_INSTALL_DIR` if your distribution needs
other locations. When reusing an existing build directory configured for
`/usr/local`, run
`cmake -S . -B build -DCMAKE_INSTALL_PREFIX=/usr -DPROFILE_INSTALL_DIR=/etc/profile.d`
to replace cached destinations.
Alternatively, configure a fresh build directory to use the new defaults.
Log out and back in after installing the session script.

The session script activates the module only when `XDG_SESSION_TYPE=wayland`.
If that variable is unset or empty, a nonempty `WAYLAND_DISPLAY` is used as a
fallback. An explicit X11 session is never treated as Wayland. Repeated sourcing
does not add duplicate entries to `GTK_MODULES`.

When both systemd development metadata and `dbus-update-activation-environment`
are available, CMake and Meson also install
`appmenu-gtk-module-wayland.service` as an optional user service. It uses the same
session detection and can be enabled with
`systemctl --user enable appmenu-gtk-module-wayland.service` for subsequent
graphical sessions. The user manager must receive `XDG_SESSION_TYPE` and, when
needed, `WAYLAND_DISPLAY` from the desktop session. A manually started service
uses the user manager's environment, not the invoking terminal's environment.
The service preserves other GTK modules, including the X11 counterpart; stopping
it removes only `appmenu-gtk-module-wayland`. The module's settings remain
separate, but enabling both appmenu modules in the same application should be
avoided.

Direct installation with CMake or Meson compiles the installed schemas. For packaging, use
`DESTDIR=/path/to/staging cmake --install build`; the package must run
`glib-compile-schemas` on the destination schema directory through its usual
package trigger. Cross builds need a host `glib-compile-schemas` executable.

With Meson, the GTK module is also named `libappmenu-gtk-module-wayland.so`.
The parser library, pkg-config file and public include directory use the
`appmenu-gtk3-parser-wayland` / `appmenu-gtk-parser-wayland` names, so they do not
replace the X11 package's files. Meson installs the GTK module in the installed
GTK library directory's `gtk-3.0/modules` subdirectory, independently of
`--prefix` and `--libdir`, so GTK can discover it by name. Override this with
`-Dgtk_module_install_dir=/your/gtk-3.0/modules` if needed; GTK must be configured
to search a custom module location. Other library files respect `--prefix` and
`--libdir`. Override `-Dprofile_install_dir=/your/profile.d` for the session
script if needed.

For Meson cross builds, the default GTK module and systemd user-unit directories
have the cross file's `sys_root` prefix removed when it matches a complete path
component. These are target paths; `DESTDIR` supplies the staging root. An explicit
`gtk_module_install_dir` is used unchanged.

Set `-Ddbus_update_activation_environment=/usr/bin/dbus-update-activation-environment`
to the absolute path on the target to enable the optional user service in a
Meson cross build. The helper need not exist on the build machine and is never
executed during configuration. Without this option cross builds skip the
service, while native builds keep autodetecting the helper. Native builds may
also use the option to specify a target path explicitly. The target package
must supply the executable at that path. With CMake, the existing cache variable
`-DDBUS_UPDATE_ACTIVATION_ENVIRONMENT=/usr/bin/dbus-update-activation-environment`
can likewise supply the target path.

On upgrade, package managers should remove the former Wayland package's old
service and schema files. Do not delete files belonging to an installed X11
package. An enabled old `appmenu-gtk-module.service` must be handled according
to which package owns it.

### GSettings

The Wayland module uses schema ID `org.appmenu.gtk-module.wayland` and
settings path `/org/appmenu/gtk-module/wayland/`, separate from the X11
module. Settings previously stored under `/org/appmenu/gtk-module/` are
not migrated automatically.

```sh
gsettings list-recursively org.appmenu.gtk-module.wayland
gsettings set org.appmenu.gtk-module.wayland always-show-inner-menu true
```

- `blacklist`: additional program names to disable, alongside the built-in list.
- `whitelist`: program names that override both blacklists. Names match
  `g_get_prgname()` exactly; this does not override `UBUNTU_MENUPROXY=0`.
- `run-on-wayland`: allow native Wayland applications (default `true`);
  X11 and Xwayland applications are unaffected.
- `always-show-inner-menu`: retain application menus even when a registrar is
  available. Changes apply to running applications; export remains enabled.

Restart applications after changing the lists or `run-on-wayland`, since these
control module initialization. Without an installed schema the module keeps
its built-in defaults. For an uninstalled build, set
`GSETTINGS_SCHEMA_DIR=$PWD/build/schemas` when launching an application.

### Nix / NixOS

This repository provides a Nix flake with a package, an overlay, a dev shell,
regression test checks (`nix flake check`), and a NixOS module:

```nix
{
  inputs.appmenu-gtk-module-wayland = {
    url = "github:guiodic/appmenu-gtk-module-wayland";
    inputs.nixpkgs.follows = "nixpkgs";
  };

  outputs = { self, nixpkgs, appmenu-gtk-module-wayland, ... }: {
    nixosConfigurations.my-host = nixpkgs.lib.nixosSystem {
      modules = [
        appmenu-gtk-module-wayland.nixosModules.default
        {
          programs.appmenu-gtk-module-wayland.enable = true;
        }
      ];
    };
  };
}
```

The NixOS module installs the GTK3 module into the system profile, places the
Wayland session script in `/etc/xdg/plasma-workspace/env/`, and appends the
package's GTK3 module directory to `GTK_PATH` and its compiled GSettings schema
directory to `XDG_DATA_DIRS` so `org.appmenu.gtk-module.wayland` is discoverable
without replacing or shadowing existing schemas.

###

---
Application Menu GTK+ Module
---

This is renamed port of [Launchpad repository](https://launchpad.net/unity-gtk-module) of Unity GTK+ Module.

Unity GTK+ Module is small GTK Module than strips menus from all GTK programs, converts to MenuModel and send to AppMenu.
Ubuntu users now does not need to install this.

**REQUIRED DEPENDENCES**

*All:*
 * GLib (>= 2.50.0)
 * GTK+ (>= 3.22.0)

*Demos*
 * valac (>= 0.24.0)
 
---
Usage Instructions
---
Use the installed session script or the optional systemd user service described
above. For manual activation in the current shell, source the script:

```sh
. /etc/profile.d/appmenu-gtk-module-wayland.sh
```

Use the configured profile directory if you overrode its installation location.
Session variables may become available only after login profiles have run; in
that case use the user service after the desktop imports its session environment.
Do not set the module unconditionally in GTK settings, XSettings or `.bashrc`:
that would bypass Wayland session detection. Remove any such older configuration
before relying on automatic selection. Log out and back in after installation.

### Regression tests

Tests require Python 3, D-Bus, Xvfb and xauth in addition to the GTK 3,
libdbusmenu-gtk3, Wayland and X11 development dependencies.

With CMake and Ninja:

```sh
cmake -S . -B build -G Ninja -DBUILD_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

With Meson:

```sh
meson setup build-meson -Dtests=true
meson compile -C build-meson
meson test -C build-meson --print-errorlogs
```

The suite checks mnemonic forwarding, GTK action fallback, menu export lifecycle
and recovery from initial session-bus connection failures without requiring Plasma.
Check actual popup placement separately with Material in a Plasma Wayland session,
using both native Wayland applications and Xwayland applications (`GDK_BACKEND=x11`).

See [Testing and appmenu integration](docs/testing.md) for cross-compilation,
test isolation, integration checks and supported recovery behavior.

The CMake `settings` test uses the compiled build schema and an isolated memory
backend to check blacklist/whitelist precedence, live inner-menu changes and
X11 startup with Wayland disabled. Native Wayland startup should additionally
be checked in a Wayland session with `run-on-wayland` both enabled and disabled.

## GTK4 support (CMake)

The default `-DBUILD_GTK4=AUTO` skips GTK4 if its Wayland development files
are missing. Use `ON` to require GTK4 or `OFF` to skip it. If an existing build
directory has cached `OFF`, pass `-DBUILD_GTK4=AUTO` to enable detection.

To build just the GTK4 module and demo,
install the dependencies in [the GTK4 notes](tests/gtk4/README.md) and run
the following from the repository root in a Wayland session.

```sh
cmake -S . -B build4 -DBUILD_GTK3=OFF -DBUILD_GTK4=ON -DBUILD_TESTS=ON
cmake --build build4
GDK_BACKEND=wayland ctest --test-dir build4 --output-on-failure
GTK_PATH="$PWD/build4/gtk4${GTK_PATH:+:$GTK_PATH}" GDK_BACKEND=wayland \
    ./build4/gtk4/appmenu4-demo
```

One mapped GtkPopoverMenuBar is exported per window. If it is removed,
the first remaining mapped bar in widget order takes over. This also applies
when a hidden bar’s container is unmapped, for example on a GtkStack page
change. A bar that is itself a GtkStack page stays visible locally to avoid
switching pages. GTK emits no notification when an application hides an
already hidden bar, so the module cannot detect that request.
Hamburger menus
are ignored. Repeating an Alt mnemonic cycles through matching headings
while the local bar is hidden.

Themed icons retain `icon-name`. For symbolic theme icons, the desktop
chooses the artwork and colors. Themed SVGs with KDE’s `current-color-scheme`
marker also use the desktop palette. If the desktop cannot resolve the name, the
command may appear without an icon. Regular theme icons, embedded images
and GResource icons can supply PNG data (`icon-data`) at 16 logical pixels
scaled for the window.
File paths supplied by menu models are ignored because models can be imported.

Boolean `win.` and `app.` actions can populate lazy submenus through
`submenu-action`. A shared action stays open until the last exported submenu
using it closes. An empty lazy menu remains exported, but its state action
does not count as a command for hiding the local bar. Entries with `hidden-when="action-missing"` or
`hidden-when="action-disabled"` are omitted from the exported tree while
the condition holds. The local bar stays visible for empty command trees,
unsupported submenu actions and unresolved commands. Automatic hiding requires a KWin appmenu
binding and a registrar advertising GetMenuForWindow. The module retries
the initial check up to six times per registrar owner to allow for delayed
object registration. After that it watches for name ownership changes.
If the initial checks fail, the local bar stays visible.
KWin does not confirm that a panel or decoration has displayed the menu.
If rendering fails while the registrar remains available, the local bar
can stay hidden. Set `APPMENU4_HIDE=0`
to keep the local bar visible while exporting.

**Session bus access.** Enable this module only on a trusted session bus.
Clients with permission to call the exported DBusMenu object can read menu
entries and invoke actions as the application. The registrar check only
controls local visibility. It does not authenticate the panel or identify
the caller of each action. Plasma decorations and panel widgets can use
different D-Bus connections from the registrar. For a sensitive application,
launch a new process with `APPMENU4_DISABLE=1` to prevent export entirely.

### Installing the GTK4 module

After building with CMake, run `sudo cmake --install build4`. The default
prefix is `/usr`. CMake installs `libappmenu4.so` under
`<libdir>/gtk-4.0/<gtk_binary_version>/immodules/`. For a custom prefix,
make sure the installation directory matches the GTK4 library in use.

Restart GTK4 applications to load the module. No Plasma startup script or
changes to `GTK_PATH` or `GTK_IM_MODULE` are needed for a standard installation.
GTK4 can load the module on other desktops too. Menu export requires Wayland.
Set `APPMENU4_DISABLE=1` to disable the module for an application.

If you installed the old `appmenu-gtk4.sh`, remove it from
`plasma-workspace/env` and sign out and back in to clear the old search path.
