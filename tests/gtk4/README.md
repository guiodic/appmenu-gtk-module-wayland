# Experimental GTK4 global menu for Plasma Wayland

Build in this directory with make, pkg-config, a C compiler and development
files for gtk4 (Wayland enabled), wayland-client and dbusmenu-glib-0.4.
On Debian these are build-essential, pkg-config, libgtk-4-dev, libwayland-dev
and libdbusmenu-glib-dev. Keep the repository layout including src/gtk-4.0 and wayland/generated.

In a graphical session run

```sh
make
GDK_BACKEND=wayland make check
GDK_BACKEND=wayland make check-dbus
GTK_PATH="$PWD/build${GTK_PATH:+:$GTK_PATH}" GDK_BACKEND=wayland ./build/demo
```

With no arguments or --interactive the demo stays open until closed.
Use --smoke for the 400 ms test without a text entry. Try these checks in the
local menu and the global menu.

* Commands → New, Open and Save update the status line. Print is disabled.
  The module exports themed icon names. Rendering depends on the client
  and installed theme.
* View → Grid and Guides toggle independently. View → Size offers three
  mutually exclusive choices. Compare the controls in the window and
  menu after changing either one.
* File → Example prints its target, disables itself and adds Edit.
* Ctrl+S activates Save. Alt+F requests File via ItemActivationRequested
  when the bar is hidden. Opening the menu depends on client support.

For a keyboard test run the demo with --check-input and type Ciao42 within
five seconds. check-dbus uses dbus-run-session and gdbus to verify layout,
activation, enabled state, model changes and re-export on remap.
Its isolated bus cannot test the actual Plasma panel.

To try an application, start a fresh process with the same GTK_PATH prefix.
Keep GTK_IM_MODULE unchanged. APPMENU4_DEBUG=1 enables diagnostic logs. Use G_MESSAGES_DEBUG=all to look for
"appmenu4 published" indicating the KWin request was sent. The local bar hides automatically.
Hiding requires successful local GetLayout, a KWin appmenu binding,
an introspectable com.canonical.AppMenu.Registrar with GetMenuForWindow,
and at least one command. A name owner alone is insufficient. Unsupported
submenu-action entries and unresolved commands keep the local bar visible.
KWin gives no acknowledgement that a panel displayed the menu. Set
APPMENU4_HIDE=0 to keep the bar. No global installation is needed.

GTK 4.18.6 scans immodules during initialization. In a private directory
without giomodule.cache, GIO loads the module to discover extensions.
It registers no IM and pins itself for the lifetime of the map hook.
Use the private versioned install directory documented in the root README.

The first mapped GtkPopoverMenuBar per window is exported on the session
bus. Application models without a mapped bar are only logged. GtkMenuButton
is ignored. Action state tracking covers win. and app. groups. Standard
editing actions follow the focused widget. GtkTextView exposes undo/redo
availability via its buffer. Single-line GtkText fields expose whether undo
is enabled but keep the actual history private. If a global Undo or Redo
request produces no change, the module disables that direction until the
field changes. Ordinary edits disable Redo. Replay through the global menu
or the field's GTK undo/redo shortcuts preserves possible redo history.
Undo and Redo start disabled for empty fields with no observed edits.
The module remembers whether a field changed before the first query, so
undoing back to empty can still leave Redo available. History that predates
module loading and the remaining depth after replay cannot be determined.
The module records no text and never performs a speculative edit.

For widget action groups inserted after mapping, GTK resolves each action
name and target in a popover that is never shown. The module watches the
rows for availability and sensitivity changes. Duplicate labels are safe.
This relies on GTK exposing actionable rows in its menu widget hierarchy.
Unresolved commands without a shortcut keep the local bar available.
Command state follows the same GTK lookup as activation, including win.
and app. actions shadowed by a group on the bar. The exporter checks the
row layout and inspects the runtime types of
GTK's internal role and active properties. The check and radio roles follow
notify::active without rebuilding the menu. If the layout or properties are
unrecognized, the local bar stays available. This fallback was tested with
GTK 4.18.6 and should be rechecked when upgrading GTK. Standard action enabled and toggle updates preserve item IDs.
Structural changes rebuild the tree. The first registered GtkApplication
accelerator is exported at build time. Boolean win. and app. submenu-action entries
receive a change-state request on AboutToShow or opened and reset on closed,
removal or teardown. A hidden GtkPopoverMenu routes the request through
the bar’s action groups. This depends on GTK’s submenu button hierarchy.
Windows share an open count for application actions that accept the state
change synchronously. GTK does not expose the identity of actions in inserted
groups, so sharing a single such group across bars is unsupported.
Clients that omit closed may leave the action open until
teardown. Custom widgets are not fully represented.

The demo’s Blue Swatch command carries an embedded icon. The D-Bus test
decodes its PNG from `icon-data`, checks its color and verifies Save’s `icon-name`.
The export-state test checks transparency and dimensions at 1×, 2× and the
current display scale. A temporary theme verifies that regular icons supply
both a name and a PNG. Symbolic requests and symbolic fallback artwork
export only the requested name so a late PNG cannot override the desktop
theme’s colors. The test also covers directional variants and themed SVGs
using KDE’s `current-color-scheme` style. The loader skips themed SVGs
larger than 1 MiB and retains their name.

Each layout queues at most 128 icon loads across all submenus. Embedded
images are limited to 1 MiB each and 8 MiB in total. Over-budget entries
keep their commands and any theme names.
PNG loading runs asynchronously. Replacing the layout or closing the window
cancels outstanding requests. Theme and scale changes refresh the exported images.
For file icons, the test uses `glib-compile-resources` from the GLib
development tools on PATH. It verifies that a PNG embedded in a GResource
is exported while the same PNG referenced by local path is ignored.

The exporter evaluates hidden-when for win. and app. actions and the standard
editing commands. action-missing still shows a disabled action, while
action-disabled hides it. macos-menubar has no effect on Wayland. The same
rules apply to private widget groups through the observed menu rows.

In the demo, open Recent to populate it. Under Commands, Toggle Tools adds or
removes the disabled Optional action and a private group. Run Tool disables
itself and hides Tool Shortcut. Snap is a checkbox and Blue and Green are
radio choices. Reset Tools restores the private action states. Toggle Printing controls Quick Print.
Selecting text makes Copy Selection appear.
Only run with trusted applications on a trusted session bus. Other clients
on that bus can activate exported menu items.

### Builder regression check

With the module active on Plasma Wayland, run
`APPMENU4_DEBUG=1 gtk4-demo --run=builder`. Check that the Builder window
hides its local bar, Save As shows Ctrl+Shift+S and Help → About opens the
dialog. Some other demo commands intentionally display “not implemented”.

Builder inserts a win group on a plain GtkWindow. GTK exposes no public
getter for inserted groups. For parameterless win actions the exporter
recognizes matching named key shortcuts on that window. GTK handles
activation. This fallback cannot track enabled or toggle state directly.
If GTK fails to resolve an activation, the local bar is restored.

### Window lifetime regression

Run `ctest -V -R 'gtk4-(lifecycle|hiding)'` from the CMake build directory with a
graphical display. CTest creates a private bus for the test registrar.
Run both lifecycle and export-state through CTest on isolated buses.
The export-state test covers delayed registrar availability, shared lazy
menus, empty command trees and duplicate mnemonics without requiring KWin.
The test shares a menu between two windows, changes the model, remaps one
window and closes twenty more windows with updates pending. The separate
gtk4-hiding test checks the Wayland registry before starting. It requires the
bar to hide on supported compositors and reports a skip elsewhere.
