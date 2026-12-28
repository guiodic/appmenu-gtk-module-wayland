#pragma once

#include <gtk/gtk.h>
#include <libdbusmenu-glib/menuitem.h>

/* A single layout can contain many copies of an imported icon. Bound work
 * for the whole traversal, including all submenus, before starting tasks. */
#define MAX_ICON_REQUESTS 128
#define MAX_ICON_BYTES (1024 * 1024)
#define MAX_LAYOUT_ICON_BYTES (8 * MAX_ICON_BYTES)

typedef struct {
    GCancellable *cancel;
    GtkIconTheme *theme; /* Borrowed during layout construction. */
    GHashTable *pending; /* Shared icon destinations during one traversal. */
    guint requests;
    gsize embedded_bytes;
} IconLayout;

void export_icon(GtkWidget *bar, DbusmenuMenuitem *item, GVariant *serialized,
                 int scale, IconLayout *layout);
