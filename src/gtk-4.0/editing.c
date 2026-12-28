#include "editing.h"

#define EDIT_KEY "appmenu4-edit"

/* Standard editing actions belong to the focused widget, not the menubar. */
gboolean editing_action(const char *name)
{
    static const char *const names[] = {
        "text.undo", "text.redo", "clipboard.cut", "clipboard.copy",
        "clipboard.paste", "selection.select-all", NULL
    };
    return g_strv_contains(names, name);
}

GtkWidget *edit_target(GtkWindow *window, const char *name)
{
    for (GtkWidget *w = gtk_window_get_focus(window); w; w = gtk_widget_get_parent(w)) {
        const char *action, *property;
        GType owner;
        const GVariantType *parameter;
        for (guint i = 0; gtk_widget_class_query_action(GTK_WIDGET_GET_CLASS(w), i,
                 &owner, &action, &parameter, &property); i++) {
            if (!parameter && g_str_equal(action, name))
                return gtk_widget_is_sensitive(w) ? w : NULL;
        }
    }
    return NULL;
}

/* GtkText keeps its undo stack private. GtkTextView exposes its buffer
 * history, and individual text ranges may override the view's editability. */
gboolean edit_enabled(GtkWidget *w, const char *name)
{
    if (!w || !gtk_widget_is_sensitive(w)) return FALSE;
    gboolean selection, content, editable, cut, paste;
    if (GTK_IS_TEXT_VIEW(w)) {
        GtkTextView *view = GTK_TEXT_VIEW(w);
        GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);
        editable = gtk_text_view_get_editable(view);
        if (g_str_equal(name, "text.undo"))
            return editable && gtk_text_buffer_get_can_undo(buffer);
        if (g_str_equal(name, "text.redo"))
            return editable && gtk_text_buffer_get_can_redo(buffer);
        GtkTextIter start, end, cursor;
        selection = gtk_text_buffer_get_selection_bounds(buffer, &start, &end);
        content = gtk_text_buffer_get_char_count(buffer) > 0;
        gtk_text_buffer_get_iter_at_mark(buffer, &cursor, gtk_text_buffer_get_insert(buffer));
        paste = gtk_text_iter_can_insert(&cursor, editable);
        cut = FALSE;
        if (g_str_equal(name, "clipboard.cut")) {
            while (gtk_text_iter_compare(&start, &end) < 0) {
                if (gtk_text_iter_editable(&start, editable)) return TRUE;
                if (!gtk_text_iter_forward_to_tag_toggle(&start, NULL)) break;
            }
        }
    } else if (GTK_IS_EDITABLE(w)) {
        GtkEditable *field = GTK_EDITABLE(w);
        editable = gtk_editable_get_editable(field);
        gboolean visible = !GTK_IS_TEXT(w) || gtk_text_get_visibility(GTK_TEXT(w));
        if (g_str_has_prefix(name, "text."))
            return visible && editable && gtk_editable_get_enable_undo(field);
        selection = visible && gtk_editable_get_selection_bounds(field, NULL, NULL);
        content = *gtk_editable_get_text(field) != 0;
        cut = selection && editable;
        paste = editable;
    } else {
        return TRUE;
    }
    if (g_str_equal(name, "clipboard.copy")) return selection;
    if (g_str_equal(name, "clipboard.cut")) return cut;
    if (g_str_equal(name, "selection.select-all")) return content;
    return paste && gdk_content_formats_contain_gtype(
        gdk_clipboard_get_formats(gtk_widget_get_clipboard(w)), G_TYPE_STRING);
}

void edit_add(EditState *e, DbusmenuMenuitem *item, const char *name)
{
    if (!e->items) e->items = g_ptr_array_new();
    g_object_set_data_full(G_OBJECT(item), EDIT_KEY, g_strdup(name), g_free);
    g_ptr_array_add(e->items, item);
}

static void refresh_edits(EditState *e)
{
    if (!e->items) return;
    for (guint i = 0; i < e->items->len; i++) {
        DbusmenuMenuitem *item = e->items->pdata[i];
        const char *name = g_object_get_data(G_OBJECT(item), EDIT_KEY);
        dbusmenu_menuitem_property_set_bool(item, "enabled",
            edit_enabled(edit_target(e->window, name), name));
    }
}

typedef struct {
    gboolean disabled, hidden;
    char name[];
} EditFilter;

static gboolean edit_hidden(EditState *e, EditFilter *filter)
{
    GtkWidget *widget = edit_target(e->window, filter->name);
    return !widget || (filter->disabled && !edit_enabled(widget, filter->name));
}

gboolean edit_filter(EditState *e, const char *name, gboolean disabled)
{
    if (!e->filters) e->filters = g_ptr_array_new_with_free_func(g_free);
    EditFilter *filter = g_malloc(sizeof *filter + strlen(name) + 1);
    strcpy(filter->name, name);
    filter->disabled = disabled;
    filter->hidden = edit_hidden(e, filter);
    g_ptr_array_add(e->filters, filter);
    return filter->hidden;
}

/* Typing should only replace the layout when visibility actually changes. */
static void check_edit_filters(EditState *e)
{
    if (!e->filters) return;
    for (guint i = 0; i < e->filters->len; i++) {
        EditFilter *filter = e->filters->pdata[i];
        if (filter->hidden != edit_hidden(e, filter)) {
            e->schedule(e->data);
            break;
        }
    }
}

static void edits_changed(GObject *watch)
{
    EditState *e = g_object_get_data(watch, EDIT_KEY);
    check_edit_filters(e);
    refresh_edits(e);
}

static void editor_changed(GObject *watch)
{
    EditState *e = g_object_get_data(watch, EDIT_KEY);
    check_edit_filters(e);
    edit_watch(e);
}

void edit_watch(EditState *e)
{
    /* A single lifetime object disconnects the old widget and buffer without
     * retaining either of them when focus moves to another editor. */
    g_clear_object(&e->watch);
    if (!e->items && !e->filters) return;
    GObject *watch = e->watch = g_object_new(G_TYPE_OBJECT, NULL);
    g_object_set_data(watch, EDIT_KEY, e);
    g_signal_connect_object(e->window, "notify::focus-widget", G_CALLBACK(editor_changed),
                            watch, G_CONNECT_SWAPPED);
    for (GtkWidget *w = gtk_window_get_focus(e->window); w; w = gtk_widget_get_parent(w)) {
        if (!GTK_IS_TEXT_VIEW(w) && !GTK_IS_EDITABLE(w)) continue;
        const char *signals[] = {"notify::editable", "state-flags-changed",
            "notify::cursor-position", "notify::selection-bound", "notify::visibility",
            "notify::enable-undo", "notify::text"};
        for (guint i = 0; i < G_N_ELEMENTS(signals); i++)
            g_signal_connect_object(w, signals[i], G_CALLBACK(edits_changed), watch, G_CONNECT_SWAPPED);
        if (GTK_IS_TEXT(w))
            g_signal_connect_object(w, "changed", G_CALLBACK(edits_changed), watch,
                                    G_CONNECT_SWAPPED | G_CONNECT_AFTER);
        if (GTK_IS_TEXT_VIEW(w)) {
            GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(w));
            g_signal_connect_object(w, "notify::buffer", G_CALLBACK(editor_changed), watch, G_CONNECT_SWAPPED);
            const char *changes[] = {"notify::has-selection", "notify::cursor-position",
                "notify::can-undo", "notify::can-redo", "changed", "apply-tag", "remove-tag"};
            for (guint i = 0; i < G_N_ELEMENTS(changes); i++)
                g_signal_connect_object(buffer, changes[i], G_CALLBACK(edits_changed),
                                        watch, G_CONNECT_SWAPPED | G_CONNECT_AFTER);
        }
        break;
    }
    g_signal_connect_object(gtk_widget_get_clipboard(GTK_WIDGET(e->window)), "changed",
                            G_CALLBACK(edits_changed), watch, G_CONNECT_SWAPPED);
    refresh_edits(e);
}

void edit_clear(EditState *e)
{
    g_clear_object(&e->watch);
    g_clear_pointer(&e->filters, g_ptr_array_unref);
    g_clear_pointer(&e->items, g_ptr_array_unref);
}
