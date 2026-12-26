#include <gtk/gtk.h>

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

static GtkWidget *present(GtkApplication *app, GMenu *model, GtkWindow **window)
{
    *window = GTK_WINDOW(gtk_application_window_new(app));
    GtkWidget *bar = gtk_popover_menu_bar_new_from_model(G_MENU_MODEL(model));
    gtk_window_set_child(*window, bar);
    gtk_window_present(*window);
    g_assert_nonnull(g_object_get_data(G_OBJECT(*window), "appmenu4-export"));
    return bar;
}

int main(void)
{
    gtk_init();
    g_autoptr(GtkApplication) app = gtk_application_new(NULL, G_APPLICATION_NON_UNIQUE);
    g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
    guint owner = g_bus_own_name_on_connection(g_application_get_dbus_connection(G_APPLICATION(app)),
        "com.canonical.AppMenu.Registrar", G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE,
        NULL, NULL, NULL, NULL);
    g_autoptr(GSimpleAction) action = g_simple_action_new("test", NULL);
    g_action_map_add_action(G_ACTION_MAP(app), G_ACTION(action));
    g_autoptr(GMenu) model = g_menu_new();
    g_autoptr(GMenu) sub = g_menu_new();
    g_menu_append(sub, "Test", "app.test");
    g_menu_append_submenu(model, "Menu", G_MENU_MODEL(sub));

    GtkWindow *first, *second;
    GtkWidget *bar = present(app, model, &first);
    present(app, model, &second);
    drain(200);
    gboolean hidden = !gtk_widget_get_visible(bar);
    g_print("Automatic hiding active: %d\n", hidden);
    g_menu_append(sub, "Another", "app.test");
    drain(100);
    gtk_widget_set_visible(GTK_WIDGET(first), FALSE);
    g_assert_null(g_object_get_data(G_OBJECT(first), "appmenu4-export"));
    g_assert_true(gtk_widget_get_visible(bar));
    g_assert_nonnull(g_object_get_data(G_OBJECT(second), "appmenu4-export"));
    gtk_window_present(first);
    drain(150);
    g_assert_nonnull(g_object_get_data(G_OBJECT(first), "appmenu4-export"));
    if (hidden) g_assert_false(gtk_widget_get_visible(bar));
    g_bus_unown_name(owner);
    drain(100);
    g_assert_true(gtk_widget_get_visible(bar));
    gtk_window_destroy(first);
    gtk_window_destroy(second);

    /* Close with pending registration, model rebuild and action signals. */
    for (int i = 0; i < 20; i++) {
        GtkWindow *window;
        present(app, model, &window);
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
