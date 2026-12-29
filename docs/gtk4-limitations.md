# GTK4 global menu limitations

## Supported menus

The module exports one visible `GtkPopoverMenuBar` per window. It follows
the active menu bar when you switch pages. If several bars are visible
at once, Plasma receives only one of them.

Hamburger menus stay in the application. If a window has only a hamburger
menu, there is no menu bar for the module to export.

## XWayland

The GTK4 module runs only on native Wayland. If you launch an application
with `GDK_BACKEND=x11`, Plasma may still display a global menu through
its own GTK menu proxy. The local menu bar may remain visible as well.
The module’s settings have no effect in this case.

## When the local menu bar stays visible

On native Wayland, the module keeps the local bar available if Plasma’s
global menu is unavailable or if some commands cannot be exported.
This lets you reach those commands even when part of the menu appears
in Plasma.
