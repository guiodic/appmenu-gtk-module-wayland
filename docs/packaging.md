# Packaging GTK global menus

Use the [build options](../README.md#for-distributions) to select modules.
The GTK3 and GTK4 modules can be packaged separately.

Each module installs its own GSettings schema. Include the corresponding
XML file in each package and run the distribution's GLib schema trigger
after installation and removal. CMake compiles schemas for direct installs
and skips compilation under `DESTDIR`. Cross builds need a host
`glib-compile-schemas` executable.

## GTK4 installation

GTK4 uses `org.appmenu.gtk4-module.wayland`. Without the schema, no programs
are excluded and automatic hiding remains enabled by default.

CMake installs `libappmenu4.so` under
`<libdir>/gtk-4.0/<gtk_binary_version>/immodules/`. For a custom prefix,
make sure the installation directory matches the GTK4 library in use.

Restart GTK4 applications to load the module. No Plasma startup script or
changes to `GTK_PATH` or `GTK_IM_MODULE` are needed for a standard installation.
GTK4 can load the module on other desktops too. Menu export requires Wayland.
Set `APPMENU4_DISABLE=1` to disable the module for an application.

If you installed the old `appmenu-gtk4.sh`, remove it from
`plasma-workspace/env` and sign out and back in to clear the old search path.

## GTK3 installation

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

On upgrade, package managers should remove the former Wayland package's old
service and schema files. Do not delete files belonging to an installed X11
package. An enabled old `appmenu-gtk-module.service` must be handled according
to which package owns it.

## GTK3 session setup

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

### GSettings

The GTK3 module uses schema ID `org.appmenu.gtk-module.wayland` and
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

## Meson and cross builds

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
