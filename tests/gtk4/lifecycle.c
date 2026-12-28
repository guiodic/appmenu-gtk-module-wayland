#include <gtk/gtk.h>
#include <gdk/wayland/gdkwayland.h>
#include <wayland-client.h>

static void global(void *data, struct wl_registry *registry, uint32_t name,
                   const char *interface, uint32_t version)
{
    if (g_str_equal(interface, "org_kde_kwin_appmenu_manager"))
        *(gboolean *)data = TRUE;
}

static void removed(void *data, struct wl_registry *registry, uint32_t name) {}

static gboolean has_appmenu(void)
{
    GdkDisplay *display = gdk_display_get_default();
    if (!GDK_IS_WAYLAND_DISPLAY(display)) return FALSE;
    struct wl_display *wl = gdk_wayland_display_get_wl_display(display);
    struct wl_registry *registry = wl_display_get_registry(wl);
    static const struct wl_registry_listener listener = {global, removed};
    gboolean found = FALSE;
    wl_registry_add_listener(registry, &listener, &found);
    int status = wl_display_roundtrip(wl);
    wl_registry_destroy(registry);
    g_assert_cmpint(status, >=, 0);
    return found;
}

/* Run only on an isolated test bus. When the compositor implements the
 * appmenu protocol the registrar also exercises the hidden-bar path. */
static gboolean stop_loop(gpointer data)
{
    g_main_loop_quit(data);
    return G_SOURCE_REMOVE;
}

static void drain(guint ms)
{
    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    g_timeout_add(ms, stop_loop, loop);
    g_main_loop_run(loop);
}

static void expect_visible(GtkWidget *bar, gboolean visible)
{
    for (int i = 0; i < 200 && gtk_widget_get_visible(bar) != visible; i++)
        drain(10);
    g_assert_cmpint(gtk_widget_get_visible(bar), ==, visible);
}

static GtkWidget *present(GtkApplication *app, GMenu *model, GtkWindow **window)
{
    *window = GTK_WINDOW(gtk_application_window_new(app));
    GtkWidget *bar = gtk_popover_menu_bar_new_from_model(G_MENU_MODEL(model));
    gtk_window_set_child(*window, bar);
    gtk_window_present(*window);
    return bar;
}

int main(int argc, char **argv)
{
    g_set_prgname("appmenu4-lifecycle");
    gtk_init();
    g_autoptr(GSettings) settings = g_settings_new("org.appmenu.gtk4-module.wayland");
    gboolean blocked = argc > 1 && g_str_equal(argv[1], "--blacklist");
    const char *names[] = {blocked ? g_get_prgname() : "other-program", NULL};
    g_assert_true(g_settings_set_strv(settings, "blacklist", names));
    gboolean hiding = argc > 1 && g_str_equal(argv[1], "--hiding");
    if (hiding && !has_appmenu()) return 77;
    g_autoptr(GtkApplication) app = gtk_application_new(NULL, G_APPLICATION_NON_UNIQUE);
    g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
    GDBusConnection *bus = g_application_get_dbus_connection(G_APPLICATION(app));
    guint registration = 0;
    guint owner = hiding ? g_bus_own_name_on_connection(bus,
        "com.canonical.AppMenu.Registrar", G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE,
        NULL, NULL, NULL, NULL) : 0;
    g_autoptr(GSimpleAction) action = g_simple_action_new("test", NULL);
    g_action_map_add_action(G_ACTION_MAP(app), G_ACTION(action));
    g_autoptr(GMenu) model = g_menu_new();
    g_autoptr(GMenu) sub = g_menu_new();
    g_menu_append(sub, "Test", "app.test");
    g_menu_append_submenu(model, "Menu", G_MENU_MODEL(sub));

    GtkWindow *first, *second;
    GtkWidget *bar = present(app, model, &first);
    if (blocked) {
        g_assert_null(g_object_get_data(G_OBJECT(first), "appmenu4-export"));
        g_assert_true(gtk_widget_get_visible(bar));
        gtk_window_destroy(first);
        return 0;
    }
    g_assert_nonnull(g_object_get_data(G_OBJECT(first), "appmenu4-export"));
    GtkWidget *other = present(app, model, &second);
    g_assert_nonnull(g_object_get_data(G_OBJECT(second), "appmenu4-export"));
    if (hiding) {
        /* Owning the name without the registrar interface must not hide a bar. */
        drain(1000); /* Beyond the original 750 ms retry window. */
        g_assert_true(gtk_widget_get_visible(bar));
        g_autoptr(GDBusNodeInfo) api = g_dbus_node_info_new_for_xml(
            "<node><interface name='com.canonical.AppMenu.Registrar'>"
            "<method name='GetMenuForWindow'><arg type='u' direction='in'/>"
            "<arg type='s' direction='out'/><arg type='o' direction='out'/>"
            "</method></interface></node>", NULL);
        registration = g_dbus_connection_register_object(bus, "/com/canonical/AppMenu/Registrar",
            api->interfaces[0], NULL, NULL, NULL, NULL);
        g_assert_cmpuint(registration, !=, 0);
    }
    expect_visible(bar, !hiding);
    if (hiding) {
        expect_visible(other, FALSE);
        gpointer original = g_object_get_data(G_OBJECT(first), "appmenu4-export");
        g_assert_true(g_settings_set_boolean(settings, "always-show-inner-menu", TRUE));
        expect_visible(bar, TRUE);
        expect_visible(other, TRUE);
        g_assert_true(g_object_get_data(G_OBJECT(first), "appmenu4-export") == original);
        g_settings_reset(settings, "always-show-inner-menu");
        expect_visible(bar, FALSE);
        expect_visible(other, FALSE);
    }
    g_menu_append(sub, "Another", "app.test");
    drain(100);
    /* A controller observer can keep the detached controller alive. */
    gpointer export = g_object_get_data(G_OBJECT(first), "appmenu4-export");
    g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(GTK_WIDGET(first));
    g_autoptr(GtkEventController) keys = NULL;
    gulong handler = 0;
    for (guint i = 0; i < g_list_model_get_n_items(controllers); i++) {
        g_autoptr(GtkEventController) controller = g_list_model_get_item(controllers, i);
        if (!GTK_IS_EVENT_CONTROLLER_KEY(controller)) continue;
        handler = g_signal_handler_find(controller, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, export);
        if (handler) {
            keys = g_steal_pointer(&controller);
            break;
        }
    }
    g_assert_nonnull(keys);
    gtk_widget_set_visible(GTK_WIDGET(first), FALSE);
    g_assert_null(gtk_event_controller_get_widget(keys));
    g_assert_false(g_signal_handler_is_connected(keys, handler));
    g_assert_null(g_object_get_data(G_OBJECT(first), "appmenu4-export"));
    g_assert_true(gtk_widget_get_visible(bar));
    g_assert_nonnull(g_object_get_data(G_OBJECT(second), "appmenu4-export"));
    gtk_window_present(first);
    drain(150);
    g_assert_nonnull(g_object_get_data(G_OBJECT(first), "appmenu4-export"));
    expect_visible(bar, !hiding);
    if (hiding) {
        g_menu_append(sub, "Late", "extra.test");
        g_menu_append(sub, "Late", "extra.choice::blue");
        g_menu_append(sub, "Late", "extra.choice::green");
        expect_visible(bar, TRUE);
        g_autoptr(GSimpleActionGroup) extra = g_simple_action_group_new();
        g_action_map_add_action(G_ACTION_MAP(extra), G_ACTION(action));
        gtk_widget_insert_action_group(GTK_WIDGET(first), "extra", G_ACTION_GROUP(extra));
        drain(80);
        expect_visible(bar, TRUE);
        g_autoptr(GSimpleAction) choice = g_simple_action_new("choice", G_VARIANT_TYPE_STRING);
        g_simple_action_set_enabled(choice, FALSE);
        g_action_map_add_action(G_ACTION_MAP(extra), G_ACTION(choice));
        expect_visible(bar, FALSE);
        g_action_map_remove_action(G_ACTION_MAP(extra), "choice");
        expect_visible(bar, TRUE);
        g_simple_action_set_enabled(choice, TRUE);
        g_action_map_add_action(G_ACTION_MAP(extra), G_ACTION(choice));
        expect_visible(bar, FALSE);
        gtk_widget_insert_action_group(GTK_WIDGET(first), "extra", NULL);
        expect_visible(bar, TRUE);
        g_menu_remove(sub, 4);
        g_menu_remove(sub, 3);
        g_menu_remove(sub, 2);
        expect_visible(bar, FALSE);
        g_menu_remove_all(sub);
        expect_visible(bar, TRUE);
        g_menu_append(sub, "Test", "app.test");
        expect_visible(bar, FALSE);
        g_autoptr(GSimpleAction) lazy = g_simple_action_new_stateful(
            "lazy", NULL, g_variant_new_boolean(FALSE));
        g_action_map_add_action(G_ACTION_MAP(app), G_ACTION(lazy));
        g_autoptr(GMenu) empty = g_menu_new();
        g_autoptr(GMenuItem) item = g_menu_item_new_submenu("Lazy", G_MENU_MODEL(empty));
        g_menu_item_set_attribute(item, "submenu-action", "s", "app.lazy");
        g_menu_append_item(model, item);
        expect_visible(bar, FALSE);
        g_menu_remove_all(sub);
        expect_visible(bar, TRUE);
        g_menu_append(empty, "Loaded", "app.test");
        expect_visible(bar, FALSE);
        g_menu_remove_all(empty);
        expect_visible(bar, TRUE);
        g_menu_append(sub, "Test", "app.test");
        expect_visible(bar, FALSE);
        g_action_map_remove_action(G_ACTION_MAP(app), "lazy");
        expect_visible(bar, TRUE);
        g_menu_remove(model, 1);
        g_menu_append(sub, "Another", "app.test");
        expect_visible(bar, FALSE);
    }
    if (owner) g_bus_unown_name(owner);
    if (registration) g_dbus_connection_unregister_object(bus, registration);
    expect_visible(bar, TRUE);
    gtk_window_destroy(first);
    gtk_window_destroy(second);

    /* The second bar stays mapped when the active one is removed. */
    GtkWindow *multi = GTK_WINDOW(gtk_application_window_new(app));
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_window_set_child(multi, box);
    GtkWidget *a = gtk_popover_menu_bar_new_from_model(G_MENU_MODEL(model));
    GtkWidget *b = gtk_popover_menu_bar_new_from_model(G_MENU_MODEL(model));
    gtk_box_append(GTK_BOX(box), a);
    gtk_window_present(multi);
    gtk_box_append(GTK_BOX(box), b);
    g_assert_true(gtk_widget_get_mapped(b));
    g_assert_nonnull(g_object_get_data(G_OBJECT(a), "appmenu4-export"));
    g_assert_null(g_object_get_data(G_OBJECT(b), "appmenu4-export"));
    gtk_box_remove(GTK_BOX(box), a);
    drain(100);
    g_assert_nonnull(g_object_get_data(G_OBJECT(b), "appmenu4-export"));
    gtk_window_destroy(multi);

    /* Close with pending registration, model rebuild and action signals. */
    for (int i = 0; i < 20; i++) {
        GtkWindow *window;
        present(app, model, &window);
        g_assert_nonnull(g_object_get_data(G_OBJECT(window), "appmenu4-export"));
        g_object_add_weak_pointer(G_OBJECT(window), (gpointer *)&window);
        g_menu_remove(sub, 1);
        g_menu_append(sub, "Replacement", "app.test");
        gtk_window_destroy(window);
        g_simple_action_set_enabled(action, i % 2);
        drain(10);
        g_assert_null(window);
    }
    drain(100);
}
