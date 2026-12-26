#include <gtk/gtk.h>
#include <gdk/wayland/gdkwayland.h>
#include <libdbusmenu-glib/server.h>
#include "appmenu.h"

#define KEY "appmenu4-export"
typedef struct {
    GtkWidget *bar;
    GtkWindow *window;
    DbusmenuServer *server;
    GDBusConnection *bus;
    char *path;
    GPtrArray *models;
    guint verify, idle, watch, global;
    gboolean registrar, hidden, complete;
    struct wl_registry *registry;
    struct org_kde_kwin_appmenu *menu;
} Export;

typedef struct {
    GWeakRef widget;
    char *name;
    GVariant *target;
} Action;

static void free_action(gpointer data, GClosure *closure)
{
    Action *a = data;
    g_weak_ref_clear(&a->widget);
    g_free(a->name);
    g_clear_pointer(&a->target, g_variant_unref);
    g_free(a);
}

static void activate(DbusmenuMenuitem *item, guint time, Action *a)
{
    g_autoptr(GtkWidget) widget = g_weak_ref_get(&a->widget);
    if (widget && g_object_get_data(G_OBJECT(widget), KEY))
        gtk_widget_activate_action_variant(widget, a->name, a->target);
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

static void disconnect_models(Export *e)
{
    for (guint i = 0; i < e->models->len; i++)
        g_signal_handlers_disconnect_by_data(e->models->pdata[i], e);
    g_ptr_array_set_size(e->models, 0);
}

static void bind_action(Export *e, DbusmenuMenuitem *item, GMenuModel *model,
                        int index, char *name)
{
    Action *a = g_new0(Action, 1);
    g_weak_ref_init(&a->widget, e->bar);
    a->name = name;
    a->target = g_menu_model_get_item_attribute_value(model, index, "target", NULL);
    g_signal_connect_data(item, "item-activated", G_CALLBACK(activate), a, free_action, 0);

    gpointer group = NULL;
    if (g_str_has_prefix(name, "win."))
        group = e->window;
    if (g_str_has_prefix(name, "app."))
        group = gtk_window_get_application(e->window);
    if (!G_IS_ACTION_GROUP(group) || !g_action_group_has_action(group, name + 4)) {
        e->complete = FALSE;
        return;
    }
    dbusmenu_menuitem_property_set_bool(item, "enabled",
        g_action_group_get_action_enabled(group, name + 4));
    g_autoptr(GVariant) state = g_action_group_get_action_state(group, name + 4);
    if (state && (a->target || g_variant_is_of_type(state, G_VARIANT_TYPE_BOOLEAN))) {
        gboolean active = a->target ? g_variant_equal(state, a->target)
                                    : g_variant_get_boolean(state);
        dbusmenu_menuitem_property_set(item, "toggle-type", a->target ? "radio" : "checkmark");
        dbusmenu_menuitem_property_set_int(item, "toggle-state", active);
    }
}

static void append_model(Export *e, DbusmenuMenuitem *parent, GMenuModel *model,
                         guint depth)
{
    if (depth > 32) {
        e->complete = FALSE;
        return;
    }
    observe(e, G_OBJECT(model), "items-changed");
    gboolean after_section = FALSE;
    for (int i = 0; i < g_menu_model_get_n_items(model); i++) {
        g_autoptr(GMenuModel) section = g_menu_model_get_item_link(model, i, "section");
        if (section && !g_menu_model_get_n_items(section)) {
            observe(e, G_OBJECT(section), "items-changed");
            continue;
        }
        if ((section || after_section) && dbusmenu_menuitem_get_children(parent)) {
            DbusmenuMenuitem *sep = dbusmenu_menuitem_new();
            dbusmenu_menuitem_property_set(sep, "type", "separator");
            dbusmenu_menuitem_child_append(parent, sep);
            g_object_unref(sep);
        }
        after_section = section != NULL;
        if (section) {
            append_model(e, parent, section, depth + 1);
            continue;
        }
        g_autofree char *label = NULL;
        if (!g_menu_model_get_item_attribute(model, i, "label", "s", &label)) {
            e->complete = FALSE;
            continue;
        }
        DbusmenuMenuitem *item = dbusmenu_menuitem_new();
        dbusmenu_menuitem_property_set(item, "label", label);
        g_autoptr(GVariant) serialized =
            g_menu_model_get_item_attribute_value(model, i, G_MENU_ATTRIBUTE_ICON, NULL);
        if (serialized) {
            g_autoptr(GIcon) icon = g_icon_deserialize(serialized);
            if (G_IS_THEMED_ICON(icon)) {
                const char *const *names = g_themed_icon_get_names(G_THEMED_ICON(icon));
                if (names && names[0])
                    dbusmenu_menuitem_property_set(item, "icon-name", names[0]);
            }
        }
        g_autoptr(GMenuModel) sub = g_menu_model_get_item_link(model, i, "submenu");
        char *name = NULL;
        if (sub) {
            dbusmenu_menuitem_property_set(item, "children-display", "submenu");
            append_model(e, item, sub, depth + 1);
        } else if (g_menu_model_get_item_attribute(model, i, "action", "s", &name)) {
            bind_action(e, item, model, i, name);
        } else {
            e->complete = FALSE;
            dbusmenu_menuitem_property_set_bool(item, "enabled", FALSE);
        }
        dbusmenu_menuitem_child_append(parent, item);
        g_object_unref(item);
    }
}

static void visibility(Export *e)
{
    gboolean hide = e->menu && e->registrar && e->complete &&
                    g_strcmp0(g_getenv("APPMENU4_HIDE"), "1") == 0;
    if (hide != e->hidden) {
        e->hidden = hide;
        gtk_widget_set_visible(e->bar, !hide);
    }
}

static gboolean rebuild(gpointer data)
{
    Export *e = data;
    e->idle = 0;
    disconnect_models(e);
    gpointer groups[] = {e->window, gtk_window_get_application(e->window)};
    for (guint i = 0; i < G_N_ELEMENTS(groups); i++) {
        if (!G_IS_ACTION_GROUP(groups[i])) continue;
        observe(e, groups[i], "action-enabled-changed");
        observe(e, groups[i], "action-state-changed");
        observe(e, groups[i], "action-added");
        observe(e, groups[i], "action-removed");
    }
    GMenuModel *model = gtk_popover_menu_bar_get_menu_model(GTK_POPOVER_MENU_BAR(e->bar));
    e->complete = model && g_menu_model_get_n_items(model);
    DbusmenuMenuitem *root = dbusmenu_menuitem_new();
    if (model) append_model(e, root, model, 0);
    dbusmenu_server_set_root(e->server, root);
    g_object_unref(root);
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

static void appeared(GDBusConnection *bus, const char *name, const char *owner, gpointer data)
{
    Export *e = data;
    e->registrar = TRUE;
    visibility(e);
}

static void vanished(GDBusConnection *bus, const char *name, gpointer data)
{
    Export *e = data;
    e->registrar = FALSE;
    visibility(e);
}

/* Check that libdbusmenu has registered its object before telling KWin. */
static void ready(GObject *bus, GAsyncResult *result, gpointer data)
{
    GWeakRef *ref = data;
    g_autoptr(GObject) server = g_weak_ref_get(ref);
    g_weak_ref_clear(ref);
    g_free(ref);
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(bus), result, &error);
    if (error) g_debug("appmenu4: %s", error->message);
    Export *e = server ? g_object_get_data(server, KEY) : NULL;
    if (!e || !reply || e->registry) return;
    GdkDisplay *display = gtk_widget_get_display(e->bar);
    if (!GDK_IS_WAYLAND_DISPLAY(display)) return;
    e->registry = wl_display_get_registry(gdk_wayland_display_get_wl_display(display));
    wl_registry_add_listener(e->registry, &listener, e);
    e->watch = g_bus_watch_name_on_connection(e->bus, "com.canonical.AppMenu.Registrar",
        G_BUS_NAME_WATCHER_FLAGS_NONE, appeared, vanished, e, NULL);
}

static void cleanup(gpointer data)
{
    Export *e = data;
    if (e->verify) g_source_remove(e->verify);
    if (e->idle) g_source_remove(e->idle);
    if (e->watch) g_bus_unwatch_name(e->watch);
    if (e->menu) org_kde_kwin_appmenu_release(e->menu);
    if (e->registry) wl_registry_destroy(e->registry);
    g_signal_handlers_disconnect_by_data(e->window, e);
    g_signal_handlers_disconnect_by_data(e->bar, e);
    disconnect_models(e);
    g_ptr_array_unref(e->models);
    g_object_set_data(G_OBJECT(e->server), KEY, NULL);
    g_object_set_data(G_OBJECT(e->window), KEY, NULL);
    g_object_unref(e->server);
    g_object_unref(e->bus);
    g_free(e->path);
    g_free(e);
}

static void detach(GtkWidget *widget, Export *e)
{
    if (widget == e->bar && e->hidden) return;
    GtkWidget *bar = e->bar;
    gboolean restore = e->hidden;
    g_object_set_data(G_OBJECT(bar), KEY, NULL);
    if (restore) gtk_widget_set_visible(bar, TRUE);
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
    GWeakRef *ref = g_new0(GWeakRef, 1);
    g_weak_ref_init(ref, e->server);
    g_dbus_connection_call(e->bus, name, e->path, "com.canonical.dbusmenu", "GetLayout",
        g_variant_new("(ii@as)", 0, 0, g_variant_new_strv(NULL, 0)), NULL,
        G_DBUS_CALL_FLAGS_NONE, 2000, NULL, ready, ref);
    return G_SOURCE_REMOVE;
}

void export_bar(GtkWindow *window, GtkWidget *bar)
{
    static guint serial;
    if (g_object_get_data(G_OBJECT(window), KEY)) return;
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!bus) return;
    Export *e = g_new0(Export, 1);
    e->bus = bus;
    e->bar = bar;
    e->window = window;
    e->path = g_strdup_printf("/org/appmenu/gtk4/window%u", ++serial);
    e->server = dbusmenu_server_new(e->path);
    e->models = g_ptr_array_new_with_free_func(g_object_unref);
    g_object_set_data(G_OBJECT(window), KEY, e);
    g_object_set_data(G_OBJECT(e->server), KEY, e);
    g_object_set_data_full(G_OBJECT(bar), KEY, e, cleanup);
    g_signal_connect_swapped(bar, "notify::root", G_CALLBACK(root_changed), e);
    g_signal_connect(window, "unmap", G_CALLBACK(detach), e);
    g_signal_connect(bar, "unmap", G_CALLBACK(detach), e);
    g_signal_connect_swapped(bar, "notify::menu-model", G_CALLBACK(schedule), e);
    rebuild(e);
    const char *name = g_dbus_connection_get_unique_name(bus);
    g_printerr("appmenu4 bus %s %s\n", name, e->path);
    e->verify = g_idle_add(verify, e);
}
