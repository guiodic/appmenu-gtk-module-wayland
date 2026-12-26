#include <gtk/gtk.h>

static gboolean finish(gpointer data)
{
    g_main_loop_quit(data);
    return G_SOURCE_REMOVE;
}

static GMenu *make_menu(const char *name)
{
    GMenu *menu = g_menu_new();
    GMenu *submenu = g_menu_new();
    g_menu_append(submenu, "Example", "win.example::test");
    g_menu_append_submenu(menu, name, G_MENU_MODEL(submenu));
    g_object_unref(submenu);
    return menu;
}

static gboolean update(gpointer data)
{
    GMenu *sub = g_menu_new();
    g_menu_append(sub, "Added", "win.example::test");
    g_menu_append_submenu(data, "Edit", G_MENU_MODEL(sub));
    g_object_unref(sub);
    return G_SOURCE_REMOVE;
}

static gboolean remap(gpointer data)
{
    gtk_widget_set_visible(data, FALSE);
    gtk_window_present(data);
    return G_SOURCE_REMOVE;
}

static void example(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    g_printerr("demo activated %s\n", g_variant_get_string(parameter, NULL));
    g_simple_action_set_enabled(action, FALSE);
    g_timeout_add_full(G_PRIORITY_DEFAULT, 150, update, g_object_ref(data), g_object_unref);
}

int main(int argc, char **argv)
{
    gtk_init();
    g_autoptr(GtkApplication) app = gtk_application_new(NULL, G_APPLICATION_NON_UNIQUE);
    if (!g_application_register(G_APPLICATION(app), NULL, NULL)) return 1;
    GtkWidget *window = gtk_application_window_new(app);
    g_autoptr(GSimpleAction) action = g_simple_action_new("example", G_VARIANT_TYPE_STRING);

    g_action_map_add_action(G_ACTION_MAP(window), G_ACTION(action));
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_window_set_child(GTK_WINDOW(window), box);
    gtk_window_set_title(GTK_WINDOW(window), "Appmenu4Demo");
    GMenu *menu = make_menu("File");
    g_signal_connect_object(action, "activate", G_CALLBACK(example), menu, 0);
    gtk_box_append(GTK_BOX(box), gtk_popover_menu_bar_new_from_model(G_MENU_MODEL(menu)));
    g_object_unref(menu);
    GtkWidget *button = gtk_menu_button_new();
    menu = make_menu("Ignored");
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(button), G_MENU_MODEL(menu));
    g_object_unref(menu);
    gtk_box_append(GTK_BOX(box), button);
    GtkWidget *entry = NULL;
    if (argc > 1) {
        entry = gtk_entry_new();
        gtk_box_append(GTK_BOX(box), entry);
        gtk_widget_grab_focus(entry);
    }
    gtk_window_set_hide_on_close(GTK_WINDOW(window), TRUE);
    gtk_window_present(GTK_WINDOW(window));
    if (argc > 1 && g_str_equal(argv[1], "--dbus"))
        g_timeout_add(2500, remap, window);
    GMainLoop *loop = g_main_loop_new(NULL, FALSE);
    guint timeout = entry ? 5000 : 400;
    if (entry && g_str_equal(argv[1], "--interactive")) timeout = 60000;
    g_timeout_add(timeout, finish, loop);
    g_main_loop_run(loop);
    g_main_loop_unref(loop);
    if (entry && g_str_equal(argv[1], "--check-input"))
        g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(entry)), ==, "Ciao42");
    gtk_window_destroy(GTK_WINDOW(window));
}
