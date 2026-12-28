#include <gtk/gtk.h>
#include <glib-unix.h>
#include "pixels.h"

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
    GtkWidget *entry = data;
    GtkWidget *window = GTK_WIDGET(gtk_widget_get_root(entry));
    int start, end;
    g_assert_true(gtk_editable_get_selection_bounds(GTK_EDITABLE(entry), &start, &end));
    g_assert_cmpint(start, ==, 0);
    g_assert_cmpint(end, ==, 6);
    gtk_widget_set_visible(window, FALSE);
    gtk_window_present(GTK_WINDOW(window));
    return G_SOURCE_REMOVE;
}

static void example(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    g_printerr("demo activated %s\n", g_variant_get_string(parameter, NULL));
    g_simple_action_set_enabled(action, FALSE);
    g_timeout_add_full(G_PRIORITY_DEFAULT, 150, update, g_object_ref(data), g_object_unref);
}

static void command(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    GtkLabel *status = data;
    g_autofree char *message = g_strdup_printf("Last command · %s",
                                              g_variant_get_string(parameter, NULL));
    gtk_label_set_text(status, message);
}

static void icon_item(GMenu *menu, const char *label, const char *name,
                      const char *action)
{
    g_autoptr(GMenuItem) item = g_menu_item_new(label, action);
    g_autoptr(GIcon) icon = g_themed_icon_new(name);
    g_menu_item_set_icon(item, icon);
    g_menu_append_item(menu, item);
}

static void populate(GSimpleAction *action, GVariant *state, GMenu *menu)
{
    g_autoptr(GVariant) current = g_action_get_state(G_ACTION(action));
    if (g_variant_equal(current, state)) return;
    g_simple_action_set_state(action, state);
    if (g_variant_get_boolean(state)) {
        g_assert_cmpint(g_menu_model_get_n_items(G_MENU_MODEL(menu)), ==, 0);
        g_menu_append(menu, "Loaded", "win.command::Loaded");
    } else {
        g_menu_remove_all(menu);
    }
}

static void toggle_print(GSimpleAction *action, GVariant *parameter, GSimpleAction *print)
{
    g_simple_action_set_enabled(print, !g_action_get_enabled(G_ACTION(print)));
}

static void reset_tools(GSimpleAction *action, GVariant *parameter, gpointer group)
{
    g_action_group_change_action_state(group, "snap", g_variant_new_boolean(FALSE));
    g_action_group_change_action_state(group, "color", g_variant_new_string("blue"));
}

static void run_tool(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    g_assert_cmpstr(g_variant_get_string(parameter, NULL), ==, "blue");
    g_simple_action_set_enabled(action, FALSE);
}

static void toggle_tools(GSimpleAction *action, GVariant *parameter, GtkWidget *window)
{
    GActionMap *map = G_ACTION_MAP(window);
    gboolean show = !g_action_map_lookup_action(map, "optional");
    if (show) {
        g_autoptr(GSimpleAction) optional = g_simple_action_new("optional", NULL);
        g_simple_action_set_enabled(optional, FALSE);
        g_action_map_add_action(map, G_ACTION(optional));
        g_autoptr(GSimpleActionGroup) group = g_simple_action_group_new();
        g_autoptr(GSimpleAction) run = g_simple_action_new("run", G_VARIANT_TYPE_STRING);
        g_signal_connect(run, "activate", G_CALLBACK(run_tool), NULL);
        g_action_map_add_action(G_ACTION_MAP(group), G_ACTION(run));
        const GActionEntry entries[] = {
            { .name = "snap", .state = "false" },
            { .name = "color", .parameter_type = "s", .state = "'blue'" },
            { .name = "reset", .activate = reset_tools }
        };
        g_action_map_add_action_entries(G_ACTION_MAP(group), entries, G_N_ELEMENTS(entries), group);
        gtk_widget_insert_action_group(window, "tools", G_ACTION_GROUP(group));
    } else {
        gtk_widget_insert_action_group(window, "tools", NULL);
        g_action_map_remove_action(map, "optional");
    }
}

static void conditional(GMenu *menu, const char *label, const char *action, const char *rule)
{
    g_autoptr(GMenuItem) item = g_menu_item_new(label, action);
    g_menu_item_set_attribute(item, "hidden-when", "s", rule);
    g_menu_append_item(menu, item);
}

static void add_controls(GtkWidget *window, GtkWidget *box, GMenu *menu)
{
    GtkWidget *panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_top(panel, 24);
    gtk_widget_set_margin_bottom(panel, 24);
    gtk_widget_set_margin_start(panel, 24);
    gtk_widget_set_margin_end(panel, 24);
    gtk_box_append(GTK_BOX(box), panel);
    GtkWidget *title = gtk_label_new("GTK4 menu test");
    gtk_widget_add_css_class(title, "title-1");
    gtk_box_append(GTK_BOX(panel), title);
    gtk_box_append(GTK_BOX(panel), gtk_label_new("Change a setting here or in the View menu."));
    GtkWidget *status = gtk_label_new("Try an icon in Commands");
    gtk_widget_add_css_class(status, "dim-label");

    const GActionEntry entries[] = {
        { .name = "command", .activate = command, .parameter_type = "s" },
        { .name = "grid", .state = "true" },
        { .name = "guides", .state = "false" },
        { .name = "size", .parameter_type = "s", .state = "'Medium'" },
        { .name = "print" }
    };
    GActionMap *map = G_ACTION_MAP(window);
    g_action_map_add_action_entries(map, entries, G_N_ELEMENTS(entries), status);
    g_simple_action_set_enabled(G_SIMPLE_ACTION(g_action_map_lookup_action(map, "print")), FALSE);

    g_autoptr(GMenu) dynamic = g_menu_new();
    g_autoptr(GSimpleAction) lazy = g_simple_action_new_stateful(
        "lazy", NULL, g_variant_new_boolean(FALSE));
    g_signal_connect_object(lazy, "change-state", G_CALLBACK(populate), dynamic, 0);
    g_action_map_add_action(map, G_ACTION(lazy));
    g_autoptr(GMenuItem) recent = g_menu_item_new_submenu("Recent", G_MENU_MODEL(dynamic));
    g_menu_item_set_attribute(recent, "submenu-action", "s", "win.lazy");
    g_menu_append_item(menu, recent);

    g_autoptr(GMenu) commands = g_menu_new();
    icon_item(commands, "New", "document-new", "win.command::New");
    icon_item(commands, "Open", "document-open", "win.command::Open");
    icon_item(commands, "Save", "document-save", "win.command::Save");
    icon_item(commands, "Print", "document-print", "win.print");
    g_autoptr(GdkPixbuf) swatch = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 16, 16);
    gdk_pixbuf_fill(swatch, 0x3584e4ff);
    g_autoptr(GMenuItem) blue = g_menu_item_new("Blue Swatch", "win.command::Blue");
    g_menu_item_set_icon(blue, G_ICON(swatch));
    g_menu_append_item(commands, blue);
    g_menu_append(commands, "Undo", "text.undo");
    g_menu_append(commands, "Redo", "text.redo");
    g_menu_append(commands, "Copy", "clipboard.copy");
    g_menu_append(commands, "Cut", "clipboard.cut");
    g_menu_append(commands, "Select All", "selection.select-all");
    g_autoptr(GSimpleAction) tools = g_simple_action_new("tools", NULL);
    g_signal_connect_object(tools, "activate", G_CALLBACK(toggle_tools), window, 0);
    g_action_map_add_action(map, G_ACTION(tools));
    conditional(commands, "Toggle Tools", "win.tools", "macos-menubar");
    g_autoptr(GMenu) extra = g_menu_new();
    conditional(extra, "Copy Selection", "clipboard.copy", "action-disabled");
    conditional(extra, "Snap", "tools.snap", "action-missing");
    conditional(extra, "Blue", "tools.color::blue", "action-missing");
    conditional(extra, "Green", "tools.color::green", "action-missing");
    conditional(extra, "Reset Tools", "tools.reset", "action-missing");
    conditional(extra, "Run Tool", "tools.run::blue", "action-missing");
    conditional(extra, "Tool Shortcut", "tools.run::blue", "action-disabled");
    conditional(extra, "Optional", "win.optional", "action-missing");
    g_autoptr(GSimpleAction) toggle = g_simple_action_new("toggle-print", NULL);
    g_signal_connect_object(toggle, "activate", G_CALLBACK(toggle_print),
                            g_action_map_lookup_action(map, "print"), 0);
    g_action_map_add_action(map, G_ACTION(toggle));
    g_menu_append(commands, "Toggle Printing", "win.toggle-print");
    conditional(extra, "Quick Print", "win.print", "action-disabled");
    g_menu_append_section(commands, NULL, G_MENU_MODEL(extra));
    g_menu_append_submenu(menu, "Commands", G_MENU_MODEL(commands));

    g_autoptr(GMenu) view = g_menu_new();
    g_autoptr(GMenu) options = g_menu_new();
    g_autoptr(GMenu) sizes = g_menu_new();
    const char *labels[] = {"Grid", "Guides", "Small", "Medium", "Large"};
    const char *names[] = {"win.grid", "win.guides", "win.size", "win.size", "win.size"};
    GtkCheckButton *group = NULL;
    GtkWidget *row = NULL;
    for (guint i = 0; i < G_N_ELEMENTS(labels); i++) {
        if (i == 0 || i == 2) {
            row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
            gtk_widget_set_halign(row, GTK_ALIGN_CENTER);
            gtk_box_append(GTK_BOX(panel), row);
        }
        GtkWidget *button = gtk_check_button_new_with_label(labels[i]);
        if (i >= 2) {
            if (group) gtk_check_button_set_group(GTK_CHECK_BUTTON(button), group);
            else group = GTK_CHECK_BUTTON(button);
        }
        g_autoptr(GVariant) target = i >= 2 ? g_variant_new_string(labels[i]) : NULL;
        g_autofree char *detailed = g_action_print_detailed_name(names[i], target);
        gtk_actionable_set_detailed_action_name(GTK_ACTIONABLE(button), detailed);
        gtk_box_append(GTK_BOX(row), button);
        g_menu_append(i < 2 ? options : sizes, labels[i], detailed);
    }
    g_menu_append_section(view, NULL, G_MENU_MODEL(options));
    g_menu_append_submenu(view, "Size", G_MENU_MODEL(sizes));
    g_menu_append_submenu(menu, "View", G_MENU_MODEL(view));
    gtk_box_append(GTK_BOX(panel), status);
}

static void destroy_on_close(GSimpleAction *action, GVariant *state, gpointer data)
{
    GtkWidget **window = data;
    g_assert_false(g_variant_get_boolean(state));
    gboolean detached = !g_object_get_data(G_OBJECT(*window), "appmenu4-export");
    gtk_window_destroy(GTK_WINDOW(*window));
    *window = NULL;
    g_assert_true(detached);
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "--interactive";
    if (argc == 3 && g_str_equal(mode, "--check-icon")) {
        g_autoptr(GVariant) reply = g_variant_parse(G_VARIANT_TYPE("(v)"), argv[2], NULL, NULL, NULL);
        g_assert_nonnull(reply);
        g_autoptr(GVariant) data = NULL;
        g_variant_get(reply, "(v)", &data);
        g_assert_true(g_variant_is_of_type(data, G_VARIANT_TYPE("ay")));
        g_autoptr(GBytes) bytes = g_variant_get_data_as_bytes(data);
        gsize length;
        const guint8 *png = g_bytes_get_data(bytes, &length);
        g_assert_cmpuint(length, >=, 20);
        g_assert_cmpmem(png, 8, "\x89PNG\r\n\x1a\n", 8);
        g_assert_cmpmem(png + length - 8, 4, "IEND", 4);
        g_autoptr(GInputStream) stream = g_memory_input_stream_new_from_bytes(bytes);
        g_autoptr(GdkPixbuf) image = gdk_pixbuf_new_from_stream(stream, NULL, NULL);
        g_assert_nonnull(image);
        const guint8 blue[] = {0x35, 0x84, 0xe4};
        assert_pixel_channels(image, 0, blue, sizeof blue);
        return 0;
    }
    gboolean smoke = g_str_equal(mode, "--smoke");
    gboolean dbus = g_str_equal(mode, "--dbus");
    gboolean check_input = g_str_equal(mode, "--check-input");
    gboolean interactive = g_str_equal(mode, "--interactive");
    if (argc > 2 || !(interactive || smoke || dbus || check_input)) {
        g_printerr("Usage: %s [--interactive|--smoke|--dbus|--check-input]\n", argv[0]);
        return 2;
    }
    gtk_init();
    g_autoptr(GtkApplication) app = gtk_application_new(NULL, G_APPLICATION_NON_UNIQUE);
    if (!g_application_register(G_APPLICATION(app), NULL, NULL)) return 1;
    const char *save_keys[] = {"<Control>s", NULL};
    gtk_application_set_accels_for_action(app, "win.command::Save", save_keys);
    GtkWidget *window = gtk_application_window_new(app);
    g_autoptr(GSimpleAction) action = g_simple_action_new("example", G_VARIANT_TYPE_STRING);

    g_action_map_add_action(G_ACTION_MAP(window), G_ACTION(action));
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_window_set_child(GTK_WINDOW(window), box);
    gtk_window_set_title(GTK_WINDOW(window), "Appmenu4Demo");
    GMenu *menu = make_menu("_File");
    g_signal_connect_object(action, "activate", G_CALLBACK(example), menu, 0);
    gtk_box_append(GTK_BOX(box), gtk_popover_menu_bar_new_from_model(G_MENU_MODEL(menu)));
    add_controls(window, box, menu);
    g_object_unref(menu);
    GtkWidget *button = gtk_menu_button_new();
    menu = make_menu("Ignored");
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(button), G_MENU_MODEL(menu));
    g_object_unref(menu);
    gtk_box_append(GTK_BOX(box), button);
    GtkWidget *entry = NULL;
    if (!smoke) {
        entry = gtk_entry_new();
        gtk_box_append(GTK_BOX(box), entry);
        gtk_widget_grab_focus(entry);
    }
    gtk_window_set_hide_on_close(GTK_WINDOW(window), TRUE);
    gtk_window_present(GTK_WINDOW(window));
    if (dbus) {
        gtk_editable_set_text(GTK_EDITABLE(entry), "sample");
        gtk_editable_set_position(GTK_EDITABLE(entry), -1);
        g_unix_signal_add(SIGUSR1, remap, entry);
    }
    GMainLoop *loop = g_main_loop_new(NULL, FALSE);
    if (interactive)
        g_signal_connect_swapped(window, "hide", G_CALLBACK(g_main_loop_quit), loop);
    else if (dbus)
        g_unix_signal_add(SIGUSR2, finish, loop);
    else
        g_timeout_add(smoke ? 400 : 5000, finish, loop);
    g_main_loop_run(loop);
    g_signal_handlers_disconnect_by_data(window, loop);
    g_main_loop_unref(loop);
    if (check_input)
        g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(entry)), ==, "Ciao42");
    if (dbus) {
        /* Removing the bar closes Recent. The application may destroy its
         * window synchronously from the submenu change-state handler. */
        GAction *lazy = g_action_map_lookup_action(G_ACTION_MAP(window), "lazy");
        g_autoptr(GVariant) open = g_action_get_state(lazy);
        g_assert_true(g_variant_get_boolean(open));
        g_signal_connect(lazy, "change-state", G_CALLBACK(destroy_on_close), &window);
        g_autoptr(GtkWidget) bar = g_object_ref(gtk_widget_get_first_child(box));
        gtk_widget_set_visible(bar, FALSE);
        g_assert_null(window);
    } else {
        gtk_window_destroy(GTK_WINDOW(window));
    }
}
