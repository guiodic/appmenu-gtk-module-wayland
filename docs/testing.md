# Testing and integration

## GTK3 regression tests

Tests require Python 3, D-Bus, Xvfb and xauth in addition to the GTK 3,
libdbusmenu-gtk3, Wayland and X11 development dependencies.

Run these commands from the repository root with CMake and Ninja.

```sh
cmake -S . -B build -G Ninja -DBUILD_TESTS=ON -DBUILD_GTK4=OFF
cmake --build build
ctest --test-dir build --output-on-failure
```

Alternatively, use Meson.

```sh
meson setup build-meson -Dtests=true
meson compile -C build-meson
meson test -C build-meson --print-errorlogs
```

The suite checks mnemonic forwarding, GTK action fallback, menu export lifecycle
and recovery from initial session-bus connection failures without requiring Plasma.
Check actual popup placement separately with Material in a Plasma Wayland session,
using both native Wayland applications and Xwayland applications (`GDK_BACKEND=x11`).

The CMake `settings` test uses the compiled build schema and an isolated memory
backend to check blacklist/whitelist precedence, live inner-menu changes and
X11 startup with Wayland disabled. Native Wayland startup should additionally
be checked in a Wayland session with `run-on-wayland` both enabled and disabled.

### Test environment

The shared Python runner starts a private D-Bus session and Xvfb. It clears
`GTK_MODULES` and `GTK3_MODULES`, isolates the XDG configuration directories,
and writes `gtk-modules=` to a temporary GTK settings file to override the
compiled-in system configuration. `GTK_THEME=Adwaita` prevents an inherited
theme from loading additional modules. This keeps installed modules from
interfering with the hooks installed by the tests.

The suite covers mnemonic forwarding, duplicate mnemonics, GTK action fallback,
viewer availability, export replacement and removal, parser failure, cancellation,
and native GTK menu metadata restoration. The GtkApplicationWindow cases cover
both values of `gtk-shell-shows-menubar` and changes to the menu model.

The runner starts a second target process with `--real-bus-failure` to avoid
GIO's cached session connection. An independent libdbusmenu probe confirms that
an unreachable address causes a real connection failure. The module then has to
recover without reconnecting the menu; a `GetLayout` call checks registration
and menu contents, including changes made while the bus was unavailable.

### Cross-compilation

Python, D-Bus and Xvfb run on the build machine. Only the target test executable,
including the second process described above, uses the emulator.

For CMake, set `CMAKE_CROSSCOMPILING_EMULATOR` to a semicolon-separated command
and argument list. For Meson, configure `exe_wrapper` in the cross file; the
runner honors `MESON_EXE_WRAPPER`. Explicit CMake wrapper arguments take
precedence over that environment variable. Without a required emulator, the
runner exits with status 77 and the test is reported as skipped.

### Recovery and GTK menu ownership

Session-bus acquisition is asynchronous. Failed lookups retry after 1, 2, 4, 8,
16 and at most 30 seconds; success resets the backoff. Menu replacement,
unrealize and window destruction cancel pending requests and retries, and late
callbacks cannot publish obsolete menus. The parsed model is retained until a
session connection is available before constructing DbusmenuServer, because
libdbusmenu does not retry its own failed initial connection. Recovery from a
complete session-bus restart is not supported by this mechanism.

Registrar and viewer name watches also acquire the bus asynchronously and retry
connection failures with bounded backoff. A lost connection clears the old watches
before registering new ones. A missing service name on a healthy connection is
handled by the existing watch, without reconnecting.

The module leaves `gtk-shell-shows-menubar` unchanged. When GTK omits the
GtkApplicationWindow menubar because that setting is true, a private offscreen
bar retains GTK mnemonic registration and `app.`/`win.` action lookup.

For Xwayland windows with a module-owned bar, native GTK menu discovery paths
are withdrawn before map so Plasma's GMenu proxy does not create a competing
export. GTK action metadata stays intact. Removing the last bar restores the
original menu paths at idle; a replacement bar cancels the restoration.

### Checks in Plasma with Material

Leave `gmenudbusmenuproxy` enabled and test applications with both native
Wayland and `GDK_BACKEND=x11`. Test the proxy starting before and after the
application. Use `xprop` to inspect `_KDE_NET_WM_APPMENU_SERVICE_NAME` and
`_KDE_NET_WM_APPMENU_OBJECT_PATH` on Xwayland windows: seeing a menu in the
decoration does not by itself verify mnemonic forwarding.

Check Alt+mnemonic popup placement and action execution, including after menu
replacement or opening another window. Forwarding targets KDE's appmenu viewer
(`org.kde.kappmenuview`); registrar presence alone does not imply a receiver.

## GTK4 regression tests

Install the [GTK4 build dependencies](../README.md#building-from-source)
and make sure `dbus-run-session` and `gdbus` are available. Run these commands
from the repository root in a Wayland session.

```sh
cmake -S . -B build4 -DBUILD_GTK3=OFF -DBUILD_GTK4=ON -DBUILD_TESTS=ON
cmake --build build4
GDK_BACKEND=wayland ctest --test-dir build4 --output-on-failure
GTK_PATH="$PWD/build4/gtk4${GTK_PATH:+:$GTK_PATH}" GDK_BACKEND=wayland \
    ./build4/gtk4/appmenu4-demo
```

The `gtk4-hiding` test requires a compositor that supports KDE AppMenu.
See the [GTK4 test guide](../tests/gtk4/README.md) for manual checks,
menu export behavior and the standalone Makefile targets.
