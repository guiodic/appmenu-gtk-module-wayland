#include "export.h"
#include <gdk/wayland/gdkwayland.h>
#include <libdbusmenu-glib/server.h>
#include "appmenu.h"

#define KEY "appmenu4-export"
typedef struct {
    GDBusConnection *bus; /* Borrowed from the subscribed exports. */
    GPtrArray *subscribers;
    GCancellable *probe;
    char *owner;
    guint watch, timer, attempts;
    gboolean ready;
} Registrar;

/* A single layout can contain many copies of an imported icon. Bound work
 * for the whole traversal, including all submenus, before starting tasks. */
#define MAX_ICON_REQUESTS 128
#define MAX_ICON_BYTES (1024 * 1024)
#define MAX_LAYOUT_ICON_BYTES (8 * MAX_ICON_BYTES)

typedef struct {
    GCancellable *cancel;
    GtkIconTheme *theme; /* Borrowed during layout construction. */
    guint requests;
    gsize embedded_bytes;
} IconLayout;

typedef struct {
    GtkWidget *bar;
    GtkWidget *probe_anchor, *probe_menu, *probe_rows;
    GMenu *probe_model;
    GtkWindow *window;
    DbusmenuServer *server;
    DbusmenuMenuitem *root;
    GtkEventController *keys;
    GDBusConnection *bus;
    GCancellable *pending;
    IconLayout icons;
    Registrar *registrar;
    char *path;
    GPtrArray *models, *edits, *submenus, *previous;
    GObject *edit_watch;
    guint verify, retries, idle, global;
    gboolean hidden, complete;
    GPtrArray *edit_filters;
    guint commands;
    gunichar last_key;
    guint next_match;
    struct wl_registry *registry;
    struct org_kde_kwin_appmenu *menu;
} Export;

/* A command remains usable between a model edit and the idle rebuild
 * only if its source row and every enclosing link survived the edit. */
typedef struct MenuRow {
    struct MenuRow *parent;
    GMenuModel *source;
    int index;
} MenuRow;

static void row_changed(GMenuModel *source, int position, int removed, int added, MenuRow *row)
{
    if (row->index < position) return;
    if (row->index < position + removed)
        row->index = -1;
    else
        row->index += added - removed;
}

static MenuRow *track_row(MenuRow *parent, GMenuModel *source, int index)
{
    MenuRow *row = g_rc_box_new0(MenuRow);
    if (parent) row->parent = g_rc_box_acquire(parent);
    row->source = g_object_ref(source);
    row->index = index;
    g_signal_connect(source, "items-changed", G_CALLBACK(row_changed), row);
    return row;
}

static void row_clear(gpointer data)
{
    MenuRow *row = data;
    g_signal_handlers_disconnect_by_func(row->source, row_changed, row);
    g_object_unref(row->source);
    if (row->parent) g_rc_box_release_full(row->parent, row_clear);
}

static gboolean row_current(Export *e, MenuRow *row)
{
    for (; row->index >= 0; row = row->parent)
        if (!row->parent)
            return row->source == gtk_popover_menu_bar_get_menu_model(GTK_POPOVER_MENU_BAR(e->bar));
    return FALSE;
}

typedef struct {
    MenuRow *row;
    GWeakRef widget;
    char *name;
    GVariant *target;
    gboolean fallback;
} Action;

static void free_action(gpointer data, GClosure *closure)
{
    Action *a = data;
    g_rc_box_release_full(a->row, row_clear);
    g_weak_ref_clear(&a->widget);
    g_free(a->name);
    g_clear_pointer(&a->target, g_variant_unref);
    g_free(a);
}

/* Standard editing actions belong to the focused widget, not the menubar. */
static gboolean editing_action(const char *name)
{
    static const char *const names[] = {
        "text.undo", "text.redo", "clipboard.cut", "clipboard.copy",
        "clipboard.paste", "selection.select-all", NULL
    };
    return g_strv_contains(names, name);
}

static GtkWidget *edit_target(GtkWindow *window, const char *name)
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

/* GtkText exposes no history depths. Track changes even while unfocused. */
typedef struct {
    guint revision;
    gboolean undo_empty, redo_empty, replaying;
} History;

/* GTK can also replay history through the field's own key bindings.
 * Check only the shortcut controller currently dispatching an event. */
static gboolean history_shortcut(GtkText *text)
{
    g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(GTK_WIDGET(text));
    for (guint i = 0; i < g_list_model_get_n_items(controllers); i++) {
        g_autoptr(GtkEventController) controller = g_list_model_get_item(controllers, i);
        if (!GTK_IS_SHORTCUT_CONTROLLER(controller)) continue;
        GdkEvent *event = gtk_event_controller_get_current_event(controller);
        if (!event || gdk_event_get_event_type(event) != GDK_KEY_PRESS) continue;
        GListModel *keys = G_LIST_MODEL(controller);
        for (guint j = 0; j < g_list_model_get_n_items(keys); j++) {
            g_autoptr(GtkShortcut) key = g_list_model_get_item(keys, j);
            GtkShortcutAction *action = gtk_shortcut_get_action(key);
            if (!GTK_IS_NAMED_ACTION(action)) continue;
            const char *name = gtk_named_action_get_action_name(GTK_NAMED_ACTION(action));
            if ((g_str_equal(name, "text.undo") || g_str_equal(name, "text.redo")) &&
                gtk_shortcut_trigger_trigger(gtk_shortcut_get_trigger(key), event, FALSE)
                    == GDK_KEY_MATCH_EXACT)
                return TRUE;
        }
    }
    return FALSE;
}

static void history_reset(GtkText *text, GParamSpec *property, History *history)
{
    history->revision++;
    history->undo_empty = history->redo_empty = TRUE;
}

/* An empty field may already have undo or redo history when focus first
 * reaches it. Remember only whether a change preceded observation. */
static gboolean note_text_change(GSignalInvocationHint *hint, guint n,
                                 const GValue *values, gpointer data)
{
    GObject *field = g_value_get_object(values);
    if (!GTK_IS_TEXT(field)) return TRUE;
    History *history = g_object_get_data(field, KEY "-history");
    if (!history) {
        if (!g_object_get_data(field, KEY "-edited"))
            g_object_set_data(field, KEY "-edited", GINT_TO_POINTER(1));
        return TRUE;
    }
    history->revision++;
    history->undo_empty = FALSE;
    /* Ordinary edits discard the redo stack. Undo/redo themselves also
     * emit changed, possibly more than once for the same operation. */
    history->redo_empty = !history->replaying && !history_shortcut(GTK_TEXT(field));
    return TRUE;
}

void watch_initial_edits(void)
{
    gpointer iface = g_type_default_interface_ref(GTK_TYPE_EDITABLE);
    g_signal_add_emission_hook(g_signal_lookup("changed", GTK_TYPE_EDITABLE),
                               0, note_text_change, NULL, NULL);
    g_type_default_interface_unref(iface);
}

static History *text_history(GtkWidget *text)
{
    History *history = g_object_get_data(G_OBJECT(text), KEY "-history");
    if (!history) {
        history = g_new0(History, 1);
        if (!gtk_text_get_text_length(GTK_TEXT(text)) &&
            !g_object_get_data(G_OBJECT(text), KEY "-edited"))
            history->undo_empty = history->redo_empty = TRUE;
        g_object_set_data_full(G_OBJECT(text), KEY "-history", history, g_free);
        g_signal_connect(text, "notify::enable-undo", G_CALLBACK(history_reset), history);
    }
    return history;
}

/* GtkText keeps its undo stack private. GtkTextView exposes its buffer
 * history, and individual text ranges may override the view's editability. */
static gboolean edit_enabled(GtkWidget *w, const char *name)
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
        if (g_str_has_prefix(name, "text.")) {
            if (!visible || !editable || !gtk_editable_get_enable_undo(field)) return FALSE;
            if (!GTK_IS_TEXT(w)) return TRUE;
            History *history = text_history(w);
            return g_str_equal(name, "text.undo") ? !history->undo_empty : !history->redo_empty;
        }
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

static void refresh_edits(Export *e)
{
    for (guint i = 0; i < e->edits->len; i++) {
        DbusmenuMenuitem *item = e->edits->pdata[i];
        const char *name = g_object_get_data(G_OBJECT(item), "appmenu4-edit");
        dbusmenu_menuitem_property_set_bool(item, "enabled",
            edit_enabled(edit_target(e->window, name), name));
    }
}

static void schedule(Export *e);

typedef struct {
    gboolean disabled, hidden;
    char name[];
} EditFilter;

static gboolean edit_hidden(Export *e, EditFilter *filter)
{
    GtkWidget *widget = edit_target(e->window, filter->name);
    return !widget || (filter->disabled && !edit_enabled(widget, filter->name));
}

/* Typing should only replace the layout when visibility actually changes. */
static void check_edit_filters(Export *e)
{
    for (guint i = 0; i < e->edit_filters->len; i++) {
        EditFilter *filter = e->edit_filters->pdata[i];
        if (filter->hidden != edit_hidden(e, filter)) {
            schedule(e);
            break;
        }
    }
}

static void edits_changed(GObject *watch)
{
    Export *e = g_object_get_data(watch, KEY);
    check_edit_filters(e);
    refresh_edits(e);
}

static void watch_edits(Export *e);

static void editor_changed(Export *e)
{
    check_edit_filters(e);
    watch_edits(e);
}

static void buffer_changed(GObject *watch)
{
    editor_changed(g_object_get_data(watch, KEY));
}

static void watch_edits(Export *e)
{
    /* A single lifetime object disconnects the old widget and buffer without
     * retaining either of them when focus moves to another editor. */
    g_clear_object(&e->edit_watch);
    if (!e->edits->len && !e->edit_filters->len) return;
    GObject *watch = e->edit_watch = g_object_new(G_TYPE_OBJECT, NULL);
    g_object_set_data(watch, KEY, e);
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
            g_signal_connect_object(w, "notify::buffer", G_CALLBACK(buffer_changed), watch, G_CONNECT_SWAPPED);
            const char *changes[] = {"notify::has-selection", "notify::cursor-position",
                "notify::can-undo", "notify::can-redo", "changed", "apply-tag", "remove-tag"};
            for (guint i = 0; i < G_N_ELEMENTS(changes); i++)
                g_signal_connect_object(buffer, changes[i], G_CALLBACK(edits_changed),
                                        watch, G_CONNECT_SWAPPED | G_CONNECT_AFTER);
        }
        break;
    }
    g_signal_connect_object(gtk_widget_get_clipboard(e->bar), "changed",
                            G_CALLBACK(edits_changed), watch, G_CONNECT_SWAPPED);
    refresh_edits(e);
}

static void visibility(Export *e);

static void activate(DbusmenuMenuitem *item, guint time, Action *a)
{
    g_autoptr(GtkWidget) widget = g_weak_ref_get(&a->widget);
    Export *e = widget ? g_object_get_data(G_OBJECT(widget), KEY) : NULL;
    if (!e || !e->root || !row_current(e, a->row)) return;
    DbusmenuMenuitem *root = item;
    while (dbusmenu_menuitem_get_parent(root))
        root = dbusmenu_menuitem_get_parent(root);
    if (root != e->root) return;
    GtkWidget *target = !a->target && editing_action(a->name)
        ? edit_target(e->window, a->name) : widget;
    if (!target || (!a->target && editing_action(a->name) && !edit_enabled(target, a->name))) return;
    if (GTK_IS_TEXT(target) && !a->target && editing_action(a->name) &&
        g_str_has_prefix(a->name, "text.")) {
        g_autoptr(GtkWidget) field = g_object_ref(target);
        History *history = text_history(field);
        guint before = history->revision;
        gboolean undo = g_str_equal(a->name, "text.undo");
        gboolean replaying = history->replaying;
        history->replaying = TRUE;
        gtk_widget_activate_action_variant(field, a->name, NULL);
        history->replaying = replaying;
        if (before == history->revision) {
            if (undo) history->undo_empty = TRUE;
            else history->redo_empty = TRUE;
            e = g_object_get_data(G_OBJECT(widget), KEY);
            if (e && e->edit_watch) edits_changed(e->edit_watch);
        }
        return;
    }
    gboolean fallback = a->fallback;
    if (!gtk_widget_activate_action_variant(target, a->name, a->target) && fallback &&
        g_object_get_data(G_OBJECT(widget), KEY) == e) {
        /* The inserted action group may have gone away. */
        e->complete = FALSE;
        visibility(e);
    }
}

static gboolean rebuild(gpointer data);

static void schedule(Export *e)
{
    if (!e->idle)
        e->idle = g_idle_add(rebuild, e);
}

static void observe(Export *e, GObject *obj, const char *signal)
{
    g_signal_connect_swapped(obj, signal, G_CALLBACK(schedule), e);
    g_ptr_array_add(e->models, g_object_ref(obj));
}

/* A window can also be an observed action group. Keep its unmap handler. */
static void disconnect_models(Export *e)
{
    if (e->icons.cancel) g_cancellable_cancel(e->icons.cancel);
    g_clear_object(&e->icons.cancel);
    for (guint i = 0; i < e->models->len; i++)
        g_signal_handlers_disconnect_by_func(e->models->pdata[i], schedule, e);
    g_ptr_array_set_size(e->models, 0);
    g_clear_object(&e->probe_rows);
    g_clear_pointer(&e->probe_menu, gtk_widget_unparent);
    g_clear_object(&e->probe_anchor);
    g_clear_object(&e->probe_model);
}

static gboolean set_shortcut(DbusmenuMenuitem *item, guint key, GdkModifierType mods)
{
    const char *name = gdk_keyval_name(key);
    if (!name) return FALSE;
    const char *parts[6];
    int n = 0;
    if (mods & GDK_CONTROL_MASK) parts[n++] = "Control";
    if (mods & GDK_ALT_MASK) parts[n++] = "Alt";
    if (mods & GDK_SHIFT_MASK) parts[n++] = "Shift";
    if (mods & (GDK_SUPER_MASK | GDK_META_MASK)) parts[n++] = "Super";
    parts[n++] = name;
    parts[n] = NULL;
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE("aas"));
    g_variant_builder_add_value(&b, g_variant_new_strv(parts, -1));
    dbusmenu_menuitem_property_set_variant(item, "shortcut", g_variant_builder_end(&b));
    return TRUE;
}

static void shortcut(GtkApplication *app, DbusmenuMenuitem *item, Action *a)
{
    if (!app) return;
    g_autofree char *detail = g_action_print_detailed_name(a->name, a->target);
    g_auto(GStrv) accels = gtk_application_get_accels_for_action(app, detail);
    for (int i = 0; accels && accels[i]; i++) {
        guint key;
        GdkModifierType mods;
        if (!gtk_accelerator_parse(accels[i], &key, &mods)) continue;
        if (set_shortcut(item, key, mods)) break;
    }
}

/* A plain GtkWindow may host a "win" group via gtk_widget_insert_action_group.
 * GTK has no public getter for it. Look for an equivalent named shortcut
 * on that window, leaving activation to GTK's normal widget lookup. */
static gboolean window_shortcut(GtkWindow *window, DbusmenuMenuitem *item, Action *a)
{
    if (a->target || !g_str_has_prefix(a->name, "win.") || G_IS_ACTION_GROUP(window))
        return FALSE;
    g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(GTK_WIDGET(window));
    for (guint i = 0; i < g_list_model_get_n_items(controllers); i++) {
        g_autoptr(GObject) controller = g_list_model_get_item(controllers, i);
        if (!GTK_IS_SHORTCUT_CONTROLLER(controller)) continue;
        GListModel *keys = G_LIST_MODEL(controller);
        for (guint j = 0; j < g_list_model_get_n_items(keys); j++) {
            g_autoptr(GtkShortcut) key = g_list_model_get_item(keys, j);
            GtkShortcutAction *action = gtk_shortcut_get_action(key);
            GtkShortcutTrigger *trigger = gtk_shortcut_get_trigger(key);
            if (!GTK_IS_NAMED_ACTION(action) || !GTK_IS_KEYVAL_TRIGGER(trigger) ||
                gtk_shortcut_get_arguments(key) ||
                g_strcmp0(gtk_named_action_get_action_name(GTK_NAMED_ACTION(action)), a->name))
                continue;
            GtkKeyvalTrigger *t = GTK_KEYVAL_TRIGGER(trigger);
            return set_shortcut(item, gtk_keyval_trigger_get_keyval(t),
                                gtk_keyval_trigger_get_modifiers(t));
        }
    }
    return FALSE;
}

/* A private group has no public getter. Let GTK resolve each detailed
 * action in an unmapped popover in the bar's action scope. A permanent
 * pair of rows keeps the container observable even when all actions vanish. */
static GtkWidget *row_container(GtkWidget *widget)
{
    if (GTK_IS_ACTIONABLE(widget)) return gtk_widget_get_parent(widget);
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
         child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *rows = row_container(child);
        if (rows) return rows;
    }
    return NULL;
}

static GtkWidget *probe_action(Export *e, const char *name, GVariant *target)
{
    if (!e->probe_model) {
        /* The bar itself expects only menu headings as direct children. */
        GtkWidget *heading = gtk_widget_get_first_child(e->bar);
        if (!heading) return NULL;
        e->probe_anchor = g_object_ref(heading);
        e->probe_model = g_menu_new();
        g_menu_append(e->probe_model, "Anchor", NULL);
        e->probe_menu = gtk_popover_menu_new_from_model(G_MENU_MODEL(e->probe_model));
        gtk_widget_set_parent(e->probe_menu, heading);
        GtkWidget *rows = row_container(e->probe_menu);
        /* Check that appending a known row adds exactly one sibling before
         * interpreting an unchanged list as an absent action. */
        if (rows) {
            g_autoptr(GtkWidget) first = g_object_ref(gtk_widget_get_first_child(rows));
            g_autoptr(GtkWidget) container = g_object_ref(rows);
            g_menu_append(e->probe_model, "Anchor 2", NULL);
            GtkWidget *second = gtk_widget_get_last_child(rows);
            if (gtk_widget_get_first_child(rows) == first && GTK_IS_ACTIONABLE(second) &&
                gtk_widget_get_prev_sibling(second) == first &&
                gtk_widget_is_ancestor(rows, e->probe_menu))
                e->probe_rows = g_steal_pointer(&container);
        }
    }
    if (!e->probe_rows) {
        e->complete = FALSE;
        return NULL;
    }
    GtkWidget *last = gtk_widget_get_last_child(e->probe_rows);
    g_autoptr(GMenuItem) entry = g_menu_item_new("Action", NULL);
    g_menu_item_set_action_and_target_value(entry, name, target);
    g_menu_item_set_attribute(entry, "hidden-when", "s", "action-missing");
    g_menu_append_item(e->probe_model, entry);
    GtkWidget *row = gtk_widget_get_last_child(e->probe_rows);
    if (!gtk_widget_is_ancestor(e->probe_rows, e->probe_menu) ||
        (row != last && (!GTK_IS_ACTIONABLE(row) || gtk_widget_get_prev_sibling(row) != last))) {
        e->complete = FALSE;
        return NULL;
    }
    if (row == last) return NULL;
    return row;
}

static void probe_sensitive_changed(GtkWidget *row, GParamSpec *spec, DbusmenuMenuitem *item)
{
    dbusmenu_menuitem_property_set_bool(item, "enabled", gtk_widget_get_sensitive(row));
}

static void probe_active_changed(GtkWidget *row, GParamSpec *spec, DbusmenuMenuitem *item)
{
    gboolean active;
    g_object_get(row, "active", &active, NULL);
    dbusmenu_menuitem_property_set_int(item, "toggle-state", active);
}

/* GtkActionable has no state getter. GTK 4.18 exposes role/active on the
 * generated row, but neither property is guaranteed by the interface.
 * Never infer radio state merely from the presence of an action target. */
static void bind_probe_state(Export *e, GtkWidget *row, DbusmenuMenuitem *item)
{
    GObjectClass *klass = G_OBJECT_GET_CLASS(row);
    GParamSpec *role = g_object_class_find_property(klass, "role");
    if (!G_IS_PARAM_SPEC_ENUM(role) || !(role->flags & G_PARAM_READABLE)) {
        e->complete = FALSE;
        return;
    }
    int value;
    g_object_get(row, "role", &value, NULL);
    GEnumValue *entry = g_enum_get_value(G_PARAM_SPEC_ENUM(role)->enum_class, value);
    const char *nick = entry ? entry->value_nick : NULL;
    observe(e, G_OBJECT(row), "notify::role");
    if (g_strcmp0(nick, "normal") == 0) return;
    gboolean radio = g_strcmp0(nick, "radio") == 0;
    GParamSpec *active = g_object_class_find_property(klass, "active");
    if ((!radio && g_strcmp0(nick, "check") != 0) ||
        !G_IS_PARAM_SPEC_BOOLEAN(active) || !(active->flags & G_PARAM_READABLE)) {
        e->complete = FALSE;
        return;
    }
    dbusmenu_menuitem_property_set(item, "toggle-type", radio ? "radio" : "checkmark");
    probe_active_changed(row, active, item);
    g_signal_connect_object(row, "notify::active", G_CALLBACK(probe_active_changed), item, 0);
}

static gpointer action_group(Export *e, const char *name)
{
    if (g_str_has_prefix(name, "win.")) return e->window;
    if (g_str_has_prefix(name, "app.")) return gtk_window_get_application(e->window);
    return NULL;
}

typedef struct {
    MenuRow *row;
    GMenuModel *model;
    GAction *action;
    int id, parent;
    char *name;
    GtkWidget *state_row;
    GObject *opened; /* Shared GAction or the scoped GTK submenu proxy. */
} Submenu;

#define OPEN_COUNT KEY "-open-count"

static void close_submenu(GObject *opened)
{
    if (GTK_IS_POPOVER_MENU(opened)) {
        GtkWidget *menu = GTK_WIDGET(opened);
        GtkWidget *back = g_object_get_data(opened, KEY "-back");
        if (back) gtk_widget_activate(back);
        if (gtk_widget_get_parent(menu)) gtk_widget_unparent(menu);
    } else {
        guint count = GPOINTER_TO_UINT(g_object_get_data(opened, OPEN_COUNT));
        g_return_if_fail(count > 0);
        g_object_set_data(opened, OPEN_COUNT, GUINT_TO_POINTER(count - 1));
        if (count == 1) g_action_change_state(G_ACTION(opened), g_variant_new_boolean(FALSE));
    }
    g_object_unref(opened);
}

/* GTK has no public widget-scoped change_action_state(). Let its native
 * submenu tracker send the request, without showing a popup or invoking
 * the action's (potentially unrelated) activate handler. */
static GObject *open_submenu(GtkWidget *bar, const char *name)
{
    GtkWidget *anchor = gtk_widget_get_first_child(bar);
    if (!anchor) return NULL;
    g_autoptr(GMenu) model = g_menu_new();
    g_autoptr(GMenu) empty = g_menu_new();
    g_autoptr(GMenuItem) entry = g_menu_item_new_submenu("Submenu", G_MENU_MODEL(empty));
    g_menu_item_set_attribute(entry, "submenu-action", "s", name);
    g_menu_append_item(model, entry);
    g_autoptr(GtkWidget) menu = g_object_ref_sink(gtk_popover_menu_new_from_model(G_MENU_MODEL(model)));
    /* A rebuild can replace the heading while the submenu is open.
     * Unparenting the proxy on close releases the parent-child link. */
    g_object_set_data_full(G_OBJECT(menu), KEY "-anchor", g_object_ref(anchor), g_object_unref);
    gtk_widget_set_parent(menu, anchor);
    GtkWidget *rows = row_container(menu);
    GtkWidget *button = rows ? gtk_widget_get_first_child(rows) : NULL;
    GtkWidget *stack = button ? gtk_widget_get_ancestor(button, GTK_TYPE_STACK) : NULL;
    GtkWidget *page = stack ? gtk_stack_get_child_by_name(GTK_STACK(stack), "Submenu") : NULL;
    GtkWidget *back = page ? gtk_widget_get_first_child(page) : NULL;
    if (button) gtk_widget_set_focusable(button, FALSE);
    if (back) gtk_widget_set_focusable(back, FALSE);
    if (!GTK_IS_ACTIONABLE(back) || !gtk_widget_activate(button)) {
        gtk_widget_unparent(menu);
        return NULL;
    }
    g_object_set_data_full(G_OBJECT(menu), KEY "-back", g_object_ref(back), g_object_unref);
    return G_OBJECT(g_steal_pointer(&menu));
}

static void free_submenu(gpointer data)
{
    Submenu *sub = data;
    g_rc_box_release_full(sub->row, row_clear);
    if (sub->opened) close_submenu(sub->opened);
    g_clear_object(&sub->state_row);
    g_free(sub->name);
    g_clear_object(&sub->action);
    g_object_unref(sub->model);
    g_free(sub);
}

static gboolean about_to_show(DbusmenuMenuitem *item, GObject *token)
{
    Export *e = g_object_get_data(token, KEY);
    if (!e) return FALSE;
    for (guint i = 0; i < e->submenus->len; i++) {
        Submenu *sub = e->submenus->pdata[i];
        if (sub->id != dbusmenu_menuitem_get_id(item)) continue;
        if (!row_current(e, sub->row)) return FALSE;
        if (sub->opened || !sub->action) return e->idle != 0;
        g_autoptr(GAction) action = g_object_ref(sub->action);
        guint count = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(action), OPEN_COUNT));
        GObject *opened = NULL;
        /* Another window may have opened the outer action while this
         * bar resolves the same name to a different, closed action. */
        gboolean active = FALSE;
        if (count && sub->state_row) g_object_get(sub->state_row, "active", &active, NULL);
        if (!active) {
            g_autoptr(GVariant) before = g_action_get_state(action);
            opened = open_submenu(e->bar, sub->name);
            e = g_object_get_data(token, KEY);
            if (!opened) {
                if (e) {
                    e->complete = FALSE;
                    visibility(e);
                }
                return FALSE;
            }
            /* Only share an action which actually responded to this request.
             * Otherwise GTK must also resolve the close in the bar's scope. */
            g_autoptr(GVariant) after = g_action_get_state(action);
            if (!g_variant_get_boolean(before) && g_variant_get_boolean(after)) {
                gtk_widget_unparent(GTK_WIDGET(opened));
                g_clear_object(&opened);
            }
        }
        if (!opened) {
            opened = g_object_ref(G_OBJECT(action));
            g_object_set_data(opened, OPEN_COUNT, GUINT_TO_POINTER(count + 1));
        }
        e = g_object_get_data(token, KEY);
        if (!e || !g_ptr_array_find(e->submenus, sub, NULL)) {
            close_submenu(opened);
            return FALSE;
        }
        sub->opened = opened;
        return e->idle != 0;
    }
    return FALSE;
}

static gboolean submenu_event(DbusmenuMenuitem *item, const char *event,
                              GVariant *value, guint time, GObject *token)
{
    if (g_str_equal(event, "opened")) {
        about_to_show(item, token);
        return TRUE;
    }
    Export *e = g_object_get_data(token, KEY);
    if (!e || !g_str_equal(event, "closed")) return FALSE;

    /* Some clients only close the parent. Walk the pre-order list before
     * calling application code, then close descendants first. */
    g_autoptr(GHashTable) closed = g_hash_table_new(NULL, NULL);
    g_autoptr(GPtrArray) actions = g_ptr_array_new();
    int id = dbusmenu_menuitem_get_id(item);
    g_hash_table_add(closed, GINT_TO_POINTER(id));
    for (guint i = 0; i < e->submenus->len; i++) {
        Submenu *sub = e->submenus->pdata[i];
        if (!sub->id) continue; /* Flattened section link. */
        if (sub->id != id && !g_hash_table_contains(closed, GINT_TO_POINTER(sub->parent)))
            continue;
        g_hash_table_add(closed, GINT_TO_POINTER(sub->id));
        if (sub->opened) g_ptr_array_add(actions, g_steal_pointer(&sub->opened));
    }
    for (guint i = actions->len; i > 0; i--)
        close_submenu(actions->pdata[i - 1]);
    return TRUE;
}

/* Keep section occurrences in the same pre-order list as headings.
 * Sections have no D-Bus ID, but their stable addresses distinguish paths
 * through shared models. Old records live until the entire rebuild ends. */
static Submenu *track_link(Export *e, int parent, MenuRow *path, GMenuModel *source,
                           int index, GMenuModel *model, GAction *action, gboolean is_section)
{
    Submenu *sub = NULL;
    for (guint i = 0; i < e->previous->len; i++) {
        Submenu *old = e->previous->pdata[i];
        if (old->parent == parent && old->row->parent == path && (!old->id) == is_section &&
            old->row->source == source && old->row->index == index &&
            old->model == model && old->action == action) {
            sub = g_ptr_array_steal_index(e->previous, i);
            break;
        }
    }
    if (!sub) {
        sub = g_new0(Submenu, 1);
        sub->row = track_row(path, source, index);
        sub->model = g_object_ref(model);
        sub->parent = parent;
        if (action) sub->action = g_object_ref(action);
    }
    g_ptr_array_add(e->submenus, sub);
    return sub;
}

/* Clients keep the original ID from AboutToShow through closed, even
 * when populating a lazy menu causes a complete layout rebuild. */
static DbusmenuMenuitem *submenu_item(Export *e, int parent, MenuRow **path,
                                     GMenuModel *source, int index, GMenuModel *model, const char *name)
{
    GAction *action = NULL;
    if (name) {
        gpointer group = action_group(e, name);
        if (G_IS_ACTION_MAP(group))
            action = g_action_map_lookup_action(group, name + 4);
        const GVariantType *type = action ? g_action_get_state_type(action) : NULL;
        if (!type || !g_variant_type_equal(type, G_VARIANT_TYPE_BOOLEAN)) {
            action = NULL;
            e->complete = FALSE;
        }
    }
    Submenu *sub = track_link(e, parent, *path, source, index, model, action, FALSE);
    if (action) {
        if (!sub->name) sub->name = g_strdup(name);
        GtkWidget *row = probe_action(e, name, NULL);
        if (row && !G_IS_PARAM_SPEC_BOOLEAN(g_object_class_find_property(G_OBJECT_GET_CLASS(row), "active")))
            row = NULL;
        g_set_object(&sub->state_row, row);
        if (!row) e->complete = FALSE;
    }
    *path = sub->row;
    DbusmenuMenuitem *item = sub->id ? dbusmenu_menuitem_new_with_id(sub->id)
                                    : dbusmenu_menuitem_new();
    sub->id = dbusmenu_menuitem_get_id(item);
    if (action)
        g_signal_connect_object(item, "about-to-show", G_CALLBACK(about_to_show), e->pending, 0);
    g_signal_connect_object(item, "event", G_CALLBACK(submenu_event), e->pending, 0);
    return item;
}

static void bind_action(Export *e, DbusmenuMenuitem *item, GMenuModel *model,
                        int index, char *name, GtkWidget *row, MenuRow *path)
{
    Action *a = g_new0(Action, 1);
    a->row = track_row(path, model, index);
    g_weak_ref_init(&a->widget, e->bar);
    a->name = name;
    a->target = g_menu_model_get_item_attribute_value(model, index, "target", NULL);
    g_signal_connect_data(item, "item-activated", G_CALLBACK(activate), a, free_action, 0);

    if (!a->target && editing_action(name)) {
        g_object_set_data_full(G_OBJECT(item), "appmenu4-edit", g_strdup(name), g_free);
        g_ptr_array_add(e->edits, item);
        shortcut(gtk_window_get_application(e->window), item, a);
        return;
    }

    gboolean has_shortcut = window_shortcut(e->window, item, a);
    a->fallback = TRUE;
    if (row) {
        probe_sensitive_changed(row, NULL, item);
        g_signal_connect_object(row, "notify::sensitive", G_CALLBACK(probe_sensitive_changed), item, 0);
        bind_probe_state(e, row, item);
        if (!has_shortcut) shortcut(gtk_window_get_application(e->window), item, a);
    } else if (!has_shortcut) {
        if (g_getenv("APPMENU4_DEBUG")) g_printerr("appmenu4 unresolved %s\n", name);
        g_signal_handlers_disconnect_by_func(item, activate, a);
        dbusmenu_menuitem_property_set_bool(item, "enabled", FALSE);
        e->complete = FALSE;
    }
}

static char *qualified_name(GMenuModel *model, int index, const char *attribute,
                            const char *prefix)
{
    g_autofree char *name = NULL;
    if (!g_menu_model_get_item_attribute(model, index, attribute, "s", &name)) return NULL;
    return prefix ? g_strconcat(prefix, ".", name, NULL) : g_steal_pointer(&name);
}

static gboolean item_hidden(Export *e, GMenuModel *model, int index, const char *name,
                            GtkWidget *row)
{
    g_autofree char *rule = NULL;
    if (!g_menu_model_get_item_attribute(model, index, "hidden-when", "s", &rule))
        return FALSE;
    gboolean disabled = g_str_equal(rule, "action-disabled");
    /* macos-menubar and unknown rules do not apply on Wayland. */
    if (!disabled && !g_str_equal(rule, "action-missing")) return FALSE;
    if (!name) return TRUE;

    g_autoptr(GVariant) target = g_menu_model_get_item_attribute_value(
        model, index, G_MENU_ATTRIBUTE_TARGET, NULL);
    if (editing_action(name) && !target) {
        EditFilter *filter = g_malloc(sizeof *filter + strlen(name) + 1);
        strcpy(filter->name, name);
        filter->disabled = disabled;
        filter->hidden = edit_hidden(e, filter);
        g_ptr_array_add(e->edit_filters, filter);
        return filter->hidden;
    }

    if (row) {
        /* Only action-disabled changes the structure on sensitivity updates.
         * Observe even when the row is currently omitted. */
        if (disabled) observe(e, G_OBJECT(row), "notify::sensitive");
        return disabled && !gtk_widget_get_sensitive(row);
    }
    if (!e->probe_rows) e->complete = FALSE;
    return TRUE;
}

typedef struct {
    guint count;
    gboolean separator;
    MenuRow *path;
} SectionState;

typedef struct {
    GWeakRef item;
    GIcon *source;
    int pixels;
    gboolean themed;
} IconRequest;

static void free_icon_request(gpointer data)
{
    IconRequest *request = data;
    g_weak_ref_clear(&request->item);
    g_object_unref(request->source);
    g_free(request);
}

/* KDE replaces the current-color-scheme style when rendering themed SVGs.
 * A late raster update would overwrite those colors in the desktop menu. */
static GInputStream *theme_svg_stream(GInputStream *stream, GCancellable *cancel)
{
    g_autoptr(GByteArray) svg = g_byte_array_new();
    guint8 chunk[8192];
    for (;;) {
        gssize n = g_input_stream_read(stream, chunk, sizeof chunk, cancel, NULL);
        if (n < 0 || svg->len + n > MAX_ICON_BYTES) return NULL;
        if (!n) break;
        g_byte_array_append(svg, chunk, n);
    }
    if (!svg->len || g_strstr_len((const char *)svg->data, svg->len, "current-color-scheme"))
        return NULL;
    g_autoptr(GBytes) bytes = g_byte_array_free_to_bytes(g_steal_pointer(&svg));
    return g_memory_input_stream_new_from_bytes(bytes);
}

static GBytes *load_png(IconRequest *request, GCancellable *cancel)
{
    if (G_IS_FILE_ICON(request->source)) {
        GFile *file = g_file_icon_get_file(G_FILE_ICON(request->source));
        if (!g_file_has_uri_scheme(file, "resource")) {
            g_autofree char *path = g_file_get_path(file);
            if (!path || !g_file_test(path, G_FILE_TEST_IS_REGULAR)) return NULL;
        }
    }
    int pixels = request->pixels;
    g_autoptr(GInputStream) stream = g_loadable_icon_load(
        G_LOADABLE_ICON(request->source), pixels, NULL, cancel, NULL);
    if (!stream) return NULL;
    if (request->themed) {
        g_autofree char *name = g_file_get_basename(g_file_icon_get_file(G_FILE_ICON(request->source)));
        if (name && g_str_has_suffix(name, ".svg")) {
            GInputStream *svg = theme_svg_stream(stream, cancel);
            if (!svg) return NULL;
            g_object_unref(stream);
            stream = svg;
        }
    }
    g_autoptr(GdkPixbuf) image = gdk_pixbuf_new_from_stream_at_scale(
        stream, pixels, pixels, TRUE, cancel, NULL);
    if (!image || g_cancellable_is_cancelled(cancel)) return NULL;
    char *png = NULL;
    gsize length;
    if (!gdk_pixbuf_save_to_buffer(image, &png, &length, "png", NULL, NULL)) return NULL;
    return g_bytes_new_take(png, length);
}

static void load_icon(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    if (g_task_return_error_if_cancelled(task)) return;
    g_task_return_pointer(task, load_png(data, cancel), (GDestroyNotify)g_bytes_unref);
}

static void icon_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    GTask *task = G_TASK(result);
    g_autoptr(GBytes) png = g_task_propagate_pointer(task, NULL);
    if (!png) return;
    IconRequest *request = g_task_get_task_data(task);
    g_autoptr(GObject) item = g_weak_ref_get(&request->item);
    if (item) {
        dbusmenu_menuitem_property_set_variant(DBUSMENU_MENUITEM(item), "icon-data",
            g_variant_new_from_bytes(G_VARIANT_TYPE_BYTESTRING, png, TRUE));
        dbusmenu_menuitem_property_set_bool(DBUSMENU_MENUITEM(item), "icon-visible", TRUE);
    }
}

static void export_icon(GtkWidget *bar, DbusmenuMenuitem *item, GVariant *serialized,
                        int scale, IconLayout *layout)
{
    /* Allow space for the GIcon variant wrapper. Check the exact payload below. */
    if (g_variant_get_size(serialized) > MAX_ICON_BYTES + 64) return;
    g_autoptr(GIcon) icon = g_icon_deserialize(serialized);
    const int size = 16;
    gboolean themed = G_IS_THEMED_ICON(icon);

    const char *const *names = G_IS_THEMED_ICON(icon)
        ? g_themed_icon_get_names(G_THEMED_ICON(icon)) : NULL;
    if (names && names[0]) {
        dbusmenu_menuitem_property_set(item, "icon-name", names[0]);
        dbusmenu_menuitem_property_set_bool(item, "icon-visible", TRUE);
        /* GTK may fall back to regular artwork for a symbolic request. */
        if (g_str_has_suffix(names[0], "-symbolic") ||
            g_str_has_suffix(names[0], "-symbolic-rtl") ||
            g_str_has_suffix(names[0], "-symbolic-ltr")) return;
    }
    if (layout->requests >= MAX_ICON_REQUESTS) return;
    if (names && names[0]) {
        GtkIconTheme *theme = layout->theme;
        GtkTextDirection direction = gtk_widget_get_direction(bar);
        /* Avoid requesting GTK's placeholder from incomplete themes. */
        const char *suffix = direction == GTK_TEXT_DIR_RTL ? "-rtl" : "-ltr";
        for (; *names; names++) {
            if (gtk_icon_theme_has_icon(theme, *names)) break;
            g_autofree char *variant = g_strconcat(*names, suffix, NULL);
            if (gtk_icon_theme_has_icon(theme, variant)) break;
        }
        if (!*names) return;
        g_autoptr(GtkIconPaintable) paintable = gtk_icon_theme_lookup_by_gicon(
            theme, icon, size, scale, direction, 0);
        /* A late PNG can replace the desktop's themed icon. Only the
         * menu consumer knows the palette for a symbolic mask. */
        if (gtk_icon_paintable_is_symbolic(paintable)) return;
        g_autoptr(GFile) file = gtk_icon_paintable_get_file(paintable);
        if (!file) return;
        g_clear_object(&icon);
        icon = g_file_icon_new(file);
    } else if (G_IS_FILE_ICON(icon)) {
        /* A menu model can be imported. Never open a path supplied by it. */
        GFile *resource = g_file_icon_get_file(G_FILE_ICON(icon));
        if (!g_file_has_uri_scheme(resource, "resource")) return;
    } else if (G_IS_BYTES_ICON(icon)) {
        gsize bytes = g_bytes_get_size(g_bytes_icon_get_bytes(G_BYTES_ICON(icon)));
        if (bytes > MAX_ICON_BYTES || bytes > MAX_LAYOUT_ICON_BYTES - layout->embedded_bytes)
            return;
        layout->embedded_bytes += bytes;
    } else {
        return;
    }

    layout->requests++;
    IconRequest *request = g_new0(IconRequest, 1);
    g_weak_ref_init(&request->item, item);
    request->source = g_steal_pointer(&icon);
    request->pixels = size * scale;
    request->themed = themed;
    g_autoptr(GTask) task = g_task_new(NULL, layout->cancel, icon_ready, NULL);
    g_task_set_task_data(task, request, free_icon_request);
    g_task_set_priority(task, G_PRIORITY_LOW);
    g_task_run_in_thread(task, load_icon);
}

static void append_model(Export *e, DbusmenuMenuitem *parent, GMenuModel *model,
                         guint depth, const char *prefix, int parent_id,
                         SectionState *state)
{
    if (depth > 32) {
        e->complete = FALSE;
        return;
    }
    observe(e, G_OBJECT(model), "items-changed");

    for (int i = 0; i < g_menu_model_get_n_items(model); i++) {
        g_autofree char *ns = qualified_name(model, i, "action-namespace", prefix);
        g_autoptr(GMenuModel) section = g_menu_model_get_item_link(model, i, "section");
        if (section) {
            /* Defer separators until a visible child is actually emitted. */
            SectionState nested = {
                .count = state->count, .separator = TRUE,
                .path = track_link(e, parent_id, state->path, model, i, section, NULL, TRUE)->row
            };
            append_model(e, parent, section, depth + 1, ns ? ns : prefix,
                         parent_id, &nested);
            if (nested.count != state->count) {
                state->count = nested.count;
                state->separator = TRUE;
            }
            continue;
        }
        g_autofree char *name = qualified_name(model, i, "action", prefix);
        GtkWidget *row = NULL;
        if (name && !editing_action(name)) {
            /* Even win. and app. may be shadowed closer to the bar.
             * Let GTK resolve the target and state in the activation scope. */
            g_autoptr(GVariant) target = g_menu_model_get_item_attribute_value(
                model, i, G_MENU_ATTRIBUTE_TARGET, NULL);
            row = probe_action(e, name, target);
        }
        if (item_hidden(e, model, i, name, row)) continue;
        g_autofree char *label = NULL;
        if (!g_menu_model_get_item_attribute(model, i, "label", "s", &label)) {
            if (g_getenv("APPMENU4_DEBUG")) g_printerr("appmenu4 missing label\n");
            e->complete = FALSE;
            continue;
        }
        if (state->separator && state->count) {
            DbusmenuMenuitem *sep = dbusmenu_menuitem_new();
            dbusmenu_menuitem_property_set(sep, "type", "separator");
            dbusmenu_menuitem_child_append(parent, sep);
            g_object_unref(sep);
        }
        state->separator = FALSE;
        state->count++;
        g_autoptr(GMenuModel) sub = g_menu_model_get_item_link(model, i, "submenu");
        g_autofree char *lazy = qualified_name(model, i, "submenu-action", prefix);
        SectionState child = { .path = state->path };
        DbusmenuMenuitem *item = sub
            ? submenu_item(e, parent_id, &child.path, model, i, sub, lazy)
            : dbusmenu_menuitem_new();
        dbusmenu_menuitem_property_set(item, "label", label);
        g_autoptr(GVariant) serialized =
            g_menu_model_get_item_attribute_value(model, i, G_MENU_ATTRIBUTE_ICON, NULL);
        if (serialized)
            export_icon(e->bar, item, serialized, gtk_widget_get_scale_factor(e->bar), &e->icons);
        if (sub) {
            dbusmenu_menuitem_property_set(item, "children-display", "submenu");
            append_model(e, item, sub, depth + 1, ns ? ns : prefix,
                         dbusmenu_menuitem_get_id(item), &child);
        } else if (name) {
            e->commands++;
            bind_action(e, item, model, i, g_steal_pointer(&name), row, state->path);
        } else {
            if (g_getenv("APPMENU4_DEBUG")) g_printerr("appmenu4 no action %s\n", label);
            e->complete = FALSE;
            dbusmenu_menuitem_property_set_bool(item, "enabled", FALSE);
        }
        dbusmenu_menuitem_child_append(parent, item);
        g_object_unref(item);
    }
}

/* GTK handles mnemonics itself while the local bar is visible. */
static gboolean mnemonic(GtkEventControllerKey *keys, guint key, guint code,
                         GdkModifierType state, Export *e)
{
    if (!e->hidden || (state & gtk_accelerator_get_default_mod_mask()) != GDK_ALT_MASK)
        return FALSE;
    gunichar pressed = g_unichar_tolower(gdk_keyval_to_unicode(key));
    if (!pressed) return FALSE;
    if (pressed != e->last_key) e->next_match = 0;
    e->last_key = pressed;
    DbusmenuMenuitem *first = NULL, *selected = NULL;
    guint matches = 0;
    for (GList *l = dbusmenu_menuitem_get_children(e->root); l; l = l->next) {
        const char *label = dbusmenu_menuitem_property_get(l->data, "label");
        if (!label) continue;
        for (const char *p = label; *p; p = g_utf8_next_char(p)) {
            if (*p != '_' || !p[1]) continue;
            if (*++p == '_') continue;
            if (g_unichar_tolower(g_utf8_get_char(p)) == pressed) {
                if (!first) first = l->data;
                if (matches++ == e->next_match) selected = l->data;
            }
            break;
        }
    }
    if (!first) return FALSE;
    if (!selected) e->next_match = 0;
    e->next_match = (e->next_match + 1) % matches;
    guint32 time = gtk_event_controller_get_current_event_time(GTK_EVENT_CONTROLLER(keys));
    dbusmenu_menuitem_show_to_user(selected ? selected : first, time);
    return TRUE;
}

static void visibility(Export *e)
{
    gboolean hide = e->menu && e->registrar && e->registrar->ready && e->complete &&
                    g_strcmp0(g_getenv("APPMENU4_HIDE"), "0") != 0;
    if (hide != e->hidden) {
        e->hidden = hide;
        e->last_key = 0;
        if (g_getenv("APPMENU4_DEBUG"))
            g_printerr("appmenu4 local %s\n", hide ? "hidden" : "visible");
        gtk_widget_set_visible(e->bar, !hide);
    }
}

static gboolean rebuild(gpointer data)
{
    Export *e = data;
    e->idle = 0;
    disconnect_models(e);
    e->icons = (IconLayout){
        .cancel = g_cancellable_new(),
        .theme = gtk_icon_theme_get_for_display(gtk_widget_get_display(e->bar))
    };
    gpointer groups[] = {e->window, gtk_window_get_application(e->window)};
    for (guint i = 0; i < G_N_ELEMENTS(groups); i++) {
        if (!G_IS_ACTION_GROUP(groups[i])) continue;
        observe(e, groups[i], "action-added");
        observe(e, groups[i], "action-removed");
    }
    GMenuModel *model = gtk_popover_menu_bar_get_menu_model(GTK_POPOVER_MENU_BAR(e->bar));
    g_ptr_array_set_size(e->edits, 0);
    g_ptr_array_set_size(e->edit_filters, 0);
    e->commands = 0;
    e->previous = e->submenus;
    e->submenus = g_ptr_array_new_with_free_func(free_submenu);
    e->complete = TRUE;
    DbusmenuMenuitem *root = dbusmenu_menuitem_new();
    observe(e, G_OBJECT(e->icons.theme), "changed");
    if (model) append_model(e, root, model, 0, NULL, 0, &(SectionState){0});
    g_signal_connect_object(root, "event", G_CALLBACK(submenu_event), e->pending, 0);
    /* Start observing after construction to avoid scheduling our own rebuild. */
    if (e->probe_rows) {
        g_autoptr(GListModel) rows = gtk_widget_observe_children(e->probe_rows);
        observe(e, G_OBJECT(rows), "items-changed");
    }
    if (!e->commands) e->complete = FALSE;
    watch_edits(e);
    dbusmenu_server_set_root(e->server, root);
    g_clear_object(&e->root);
    e->root = root;
    g_autoptr(GPtrArray) removed = g_steal_pointer(&e->previous);
    visibility(e);
    return G_SOURCE_REMOVE;
}

static void announced(void *data, struct wl_registry *registry, uint32_t id,
                      const char *interface, uint32_t version)
{
    Export *e = data;
    if (e->menu || strcmp(interface, org_kde_kwin_appmenu_manager_interface.name))
        return;
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(e->window));
    if (!surface) return;
    struct wl_surface *wl = gdk_wayland_surface_get_wl_surface(surface);
    if (!wl) return;
    struct org_kde_kwin_appmenu_manager *manager =
        wl_registry_bind(registry, id, &org_kde_kwin_appmenu_manager_interface, 1);
    e->global = id;
    e->menu = org_kde_kwin_appmenu_manager_create(manager, wl);
    org_kde_kwin_appmenu_set_address(e->menu,
        g_dbus_connection_get_unique_name(e->bus), e->path);
    org_kde_kwin_appmenu_manager_destroy(manager);
    g_debug("appmenu4 published %s to KWin", e->path);
    visibility(e);
}

static void removed(void *data, struct wl_registry *registry, uint32_t id)
{
    Export *e = data;
    if (e->menu && id == e->global) {
        g_clear_pointer(&e->menu, org_kde_kwin_appmenu_release);
        visibility(e);
    }
}

static const struct wl_registry_listener listener = {announced, removed};

#define REGISTRAR "com.canonical.AppMenu.Registrar"

/* One name watch and one probe per session connection. Visibility changes
 * can synchronously destroy any window, including the last subscriber. */
static void registrar_status(Registrar *r, gboolean ready)
{
    if (r->ready == ready) return;
    r->ready = ready;
    g_autoptr(GPtrArray) tokens = g_ptr_array_new_with_free_func(g_object_unref);
    for (guint i = 0; i < r->subscribers->len; i++)
        g_ptr_array_add(tokens, g_object_ref(r->subscribers->pdata[i]));
    for (guint i = 0; i < tokens->len; i++) {
        Export *e = g_object_get_data(tokens->pdata[i], KEY);
        if (e) visibility(e);
    }
}

static void clear_registrar(Registrar *r)
{
    if (r->probe) {
        g_object_set_data(G_OBJECT(r->probe), KEY, NULL);
        g_cancellable_cancel(r->probe);
        g_clear_object(&r->probe);
    }
    if (r->timer) g_source_remove(r->timer);
    r->timer = r->attempts = 0;
    g_clear_pointer(&r->owner, g_free);
}

/* Fast startup retries, then at most one probe every 30 seconds. */
static guint retry_delay(guint *attempt)
{
    if (*attempt >= 10) return 30000;
    return 50u << (*attempt)++;
}

static gboolean probe_registrar(gpointer data);

/* Bound XML parsing on the GTK thread, including the cost of building
 * the introspection tree. The D-Bus reply has already been received. */
#define MAX_REGISTRAR_XML (256u * 1024u)

static gboolean registrar_has_api(GVariant *reply)
{
    g_autoptr(GVariant) value = g_variant_get_child_value(reply, 0);
    gsize length;
    const char *xml = g_variant_get_string(value, &length);
    if (length > MAX_REGISTRAR_XML) return FALSE;
    g_autoptr(GDBusNodeInfo) node = g_dbus_node_info_new_for_xml(xml, NULL);
    GDBusInterfaceInfo *api = node ? g_dbus_node_info_lookup_interface(node, REGISTRAR) : NULL;
    return api && g_dbus_interface_info_lookup_method(api, "GetMenuForWindow");
}

/* Ownership alone is insufficient. Check the unique owner's API without
 * assuming that a Wayland surface has an X11 ID. This is a readiness
 * check, not authentication of other processes on the session bus. */
static void registrar_ready(GObject *bus, GAsyncResult *result, gpointer data)
{
    g_autoptr(GCancellable) token = data;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(bus), result, NULL);
    Registrar *r = g_object_get_data(G_OBJECT(token), KEY);
    if (!r) return;
    gboolean available = reply && registrar_has_api(reply);
    if (available) {
        /* Object registration can disappear without a name-owner change. */
        r->attempts = 0;
        r->timer = g_timeout_add_seconds(10, probe_registrar, r);
    } else {
        r->timer = g_timeout_add(retry_delay(&r->attempts), probe_registrar, r);
    }
    registrar_status(r, available);
}

static gboolean probe_registrar(gpointer data)
{
    Registrar *r = data;
    r->timer = 0;
    g_dbus_connection_call(r->bus, r->owner, "/com/canonical/AppMenu/Registrar",
        "org.freedesktop.DBus.Introspectable", "Introspect", NULL, G_VARIANT_TYPE("(s)"),
        G_DBUS_CALL_FLAGS_NO_AUTO_START, 1000, r->probe, registrar_ready, g_object_ref(r->probe));
    return G_SOURCE_REMOVE;
}

static void appeared(GDBusConnection *bus, const char *name, const char *owner, gpointer data)
{
    Registrar *r = data;
    clear_registrar(r);
    r->owner = g_strdup(owner);
    r->probe = g_cancellable_new();
    g_object_set_data(G_OBJECT(r->probe), KEY, r);
    probe_registrar(r);
    registrar_status(r, FALSE);
}

static void vanished(GDBusConnection *bus, const char *name, gpointer data)
{
    Registrar *r = data;
    clear_registrar(r);
    registrar_status(r, FALSE);
}

static void watch_registrar(Export *e)
{
    Registrar *r = g_object_get_data(G_OBJECT(e->bus), KEY "-registrar");
    if (!r) {
        r = g_new0(Registrar, 1);
        r->bus = e->bus;
        r->subscribers = g_ptr_array_new();
        g_object_set_data(G_OBJECT(r->bus), KEY "-registrar", r);
        r->watch = g_bus_watch_name_on_connection(r->bus, REGISTRAR,
            G_BUS_NAME_WATCHER_FLAGS_NONE, appeared, vanished, r, NULL);
    }
    e->registrar = r;
    g_ptr_array_add(r->subscribers, e->pending);
}

static void unwatch_registrar(Export *e)
{
    Registrar *r = e->registrar;
    if (!r) return;
    e->registrar = NULL;
    g_ptr_array_remove_fast(r->subscribers, e->pending);
    if (r->subscribers->len) return;
    g_object_set_data(G_OBJECT(r->bus), KEY "-registrar", NULL);
    g_bus_unwatch_name(r->watch);
    clear_registrar(r);
    g_ptr_array_unref(r->subscribers);
    g_free(r);
}

static gboolean verify(gpointer data);

static void retry(Export *e, GSourceFunc step, GError *error)
{
    if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        e->verify = g_timeout_add(retry_delay(&e->retries), step, e);
}

/* Each map owns a distinct cancellation token. Late completions cannot
 * reach a destroyed export or a newer export for the same widget. */
static void ready(GObject *bus, GAsyncResult *result, gpointer data)
{
    g_autoptr(GCancellable) token = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(bus), result, &error);
    Export *e = g_object_get_data(G_OBJECT(token), KEY);
    if (!e || e->registry) return;
    if (!reply) {
        retry(e, verify, error);
        return;
    }
    if (g_getenv("APPMENU4_DEBUG"))
        g_printerr("appmenu4 bus %s %s\n", g_dbus_connection_get_unique_name(e->bus), e->path);
    GdkDisplay *display = gtk_widget_get_display(e->bar);
    e->registry = wl_display_get_registry(gdk_wayland_display_get_wl_display(display));
    wl_registry_add_listener(e->registry, &listener, e);
    watch_registrar(e);
}

static void cleanup(gpointer data)
{
    Export *e = data;
    /* Removing a controller does not disconnect it if another owner keeps it. */
    g_signal_handlers_disconnect_by_data(e->keys, e);
    g_object_set_data(G_OBJECT(e->pending), KEY, NULL);
    unwatch_registrar(e);
    g_cancellable_cancel(e->pending);
    g_object_unref(e->pending);
    if (e->verify) g_source_remove(e->verify);
    if (e->idle) g_source_remove(e->idle);
    if (e->menu) org_kde_kwin_appmenu_release(e->menu);
    if (e->registry) wl_registry_destroy(e->registry);
    g_signal_handlers_disconnect_by_data(e->window, e);
    g_signal_handlers_disconnect_by_data(e->bar, e);
    g_clear_object(&e->edit_watch);
    disconnect_models(e);
    g_ptr_array_unref(e->edit_filters);
    g_ptr_array_unref(e->edits);
    g_ptr_array_unref(e->models);
    g_object_set_data(G_OBJECT(e->window), KEY, NULL);
    if (gtk_event_controller_get_widget(e->keys) == GTK_WIDGET(e->window))
        gtk_widget_remove_controller(GTK_WIDGET(e->window), e->keys);
    g_clear_object(&e->keys);
    g_clear_object(&e->root);
    g_clear_object(&e->server);
    g_clear_object(&e->bus);
    /* Closing an open submenu can synchronously run application code.
     * Finish all access to the borrowed window and its controllers first. */
    g_ptr_array_unref(e->submenus);
    g_free(e->path);
    g_free(e);
}

static GtkWidget *mapped_bar(GtkWidget *widget)
{
    if (!gtk_widget_get_mapped(widget)) return NULL;
    if (GTK_IS_POPOVER_MENU_BAR(widget)) return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
         child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *bar = mapped_bar(child);
        if (bar) return bar;
    }
    return NULL;
}

/* Wait for unmap and any reparenting to finish before looking for a bar
 * whose map signal was ignored while the previous export was active. */
static gboolean promote_bar(gpointer window)
{
    if (!g_object_get_data(window, KEY)) {
        GtkWidget *bar = mapped_bar(GTK_WIDGET(window));
        if (bar) export_bar(window, bar);
    }
    return G_SOURCE_REMOVE;
}

static void detach(GtkWidget *widget, Export *e)
{
    if (widget == e->bar && e->hidden) return;
    /* Model and controller observers may release either widget during cleanup. */
    g_autoptr(GtkWindow) window = g_object_ref(e->window);
    g_autoptr(GtkWidget) bar = g_object_ref(e->bar);
    gboolean restore = e->hidden;
    if (gtk_widget_get_mapped(GTK_WIDGET(window)))
        g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, promote_bar, g_object_ref(window), g_object_unref);
    g_object_set_data(G_OBJECT(bar), KEY, NULL);
    if (restore && !g_object_get_data(G_OBJECT(bar), KEY)) gtk_widget_set_visible(bar, TRUE);
}

static void root_changed(Export *e)
{
    if (gtk_widget_get_root(e->bar) != GTK_ROOT(e->window))
        detach(GTK_WIDGET(e->window), e);
}

static gboolean verify(gpointer data)
{
    Export *e = data;
    e->verify = 0;
    const char *name = g_dbus_connection_get_unique_name(e->bus);
    g_dbus_connection_call(e->bus, name, e->path, "com.canonical.dbusmenu", "GetLayout",
        g_variant_new("(ii@as)", 0, 0, g_variant_new_strv(NULL, 0)), NULL,
        G_DBUS_CALL_FLAGS_NONE, 2000, e->pending, ready, g_object_ref(e->pending));
    return G_SOURCE_REMOVE;
}

static gboolean acquire_bus(gpointer data);

static void connected(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GCancellable) token = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GDBusConnection) bus = g_bus_get_finish(result, &error);
    Export *e = g_object_get_data(G_OBJECT(token), KEY);
    if (!e) return;
    if (!bus) {
        retry(e, acquire_bus, error);
        return;
    }
    e->retries = 0;
    e->bus = g_steal_pointer(&bus);
    e->server = dbusmenu_server_new(e->path);
    g_signal_connect_swapped(e->bar, "direction-changed", G_CALLBACK(schedule), e);
    g_signal_connect_swapped(e->bar, "notify::scale-factor", G_CALLBACK(schedule), e);
    g_signal_connect_swapped(e->bar, "notify::menu-model", G_CALLBACK(schedule), e);
    rebuild(e);
    e->verify = g_idle_add(verify, e);
}

static gboolean acquire_bus(gpointer data)
{
    Export *e = data;
    e->verify = 0;
    g_bus_get(G_BUS_TYPE_SESSION, e->pending, connected, g_object_ref(e->pending));
    return G_SOURCE_REMOVE;
}

void export_bar(GtkWindow *window, GtkWidget *bar)
{
    static guint serial;
    if (!GDK_IS_WAYLAND_DISPLAY(gtk_widget_get_display(bar))) return;
    if (g_object_get_data(G_OBJECT(window), KEY)) return;
    Export *e = g_new0(Export, 1);
    e->pending = g_cancellable_new();
    g_object_set_data(G_OBJECT(e->pending), KEY, e);
    e->bar = bar;
    e->window = window;
    e->path = g_strdup_printf("/org/appmenu/gtk4/window%u", ++serial);
    e->keys = gtk_event_controller_key_new();
    g_signal_connect(e->keys, "key-pressed", G_CALLBACK(mnemonic), e);
    gtk_widget_add_controller(GTK_WIDGET(window), g_object_ref(e->keys));
    e->submenus = g_ptr_array_new_with_free_func(free_submenu);
    e->edit_filters = g_ptr_array_new_with_free_func(g_free);
    e->edits = g_ptr_array_new();
    g_signal_connect_swapped(window, "notify::focus-widget", G_CALLBACK(editor_changed), e);
    e->models = g_ptr_array_new_with_free_func(g_object_unref);
    g_object_set_data(G_OBJECT(window), KEY, e);
    g_object_set_data_full(G_OBJECT(bar), KEY, e, cleanup);
    g_signal_connect_swapped(bar, "notify::root", G_CALLBACK(root_changed), e);
    g_signal_connect(window, "unmap", G_CALLBACK(detach), e);
    g_signal_connect(bar, "unmap", G_CALLBACK(detach), e);
    acquire_bus(e);
}
