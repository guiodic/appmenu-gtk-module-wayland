#pragma once

#include <gtk/gtk.h>
#include <libdbusmenu-glib/menuitem.h>

typedef struct {
    GtkWindow *window; /* Borrowed from the owning export. */
    void (*schedule)(gpointer);
    gpointer data;
    GPtrArray *items, *filters;
    GObject *watch;
} EditState;

gboolean editing_action(const char *name);
GtkWidget *edit_target(GtkWindow *window, const char *name);
gboolean edit_enabled(GtkWidget *widget, const char *name);

void edit_add(EditState *state, DbusmenuMenuitem *item, const char *name);
gboolean edit_filter(EditState *state, const char *name, gboolean disabled);
void edit_watch(EditState *state);
void edit_clear(EditState *state);
