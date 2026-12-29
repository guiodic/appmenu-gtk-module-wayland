/* Exercise private export state without requiring a KWin appmenu binding. */
#include <gio/gio.h>
#include <glib/gstdio.h>

/* Pause only the selected request, after the worker has opened its stream.
 * Keep this synchronization out of the installed module. */
typedef struct {
    GAsyncQueue *started;
    GAsyncQueue *resume;
} LoadGate;

static GInputStream *test_icon_load(GLoadableIcon *icon, int size, char **type,
                                    GCancellable *cancel, GError **error)
{
    GInputStream *stream = g_loadable_icon_load(icon, size, type, cancel, error);
    LoadGate *gate = g_object_get_data(G_OBJECT(cancel), "load-gate");
    gint *count = g_object_get_data(G_OBJECT(cancel), "load-count");
    if (count) g_atomic_int_inc(count);
    if (gate) {
        g_assert_nonnull(stream);
        g_async_queue_push(gate->started, gate);
        g_async_queue_pop(gate->resume);
    }
    return stream;
}

#define g_loadable_icon_load test_icon_load
#include "../../src/gtk-4.0/icons.c"
#undef g_loadable_icon_load
#include "../../src/gtk-4.0/export.c"
#include "../../src/gtk-4.0/probe.c"
#include "pixels.h"

static void wait_for_idle(void)
{
    while (g_main_context_iteration(NULL, FALSE)) {}
}

static void shown(DbusmenuMenuitem *item, guint time, gpointer data)
{
    *(DbusmenuMenuitem **)data = item;
}

static gboolean is_open(GAction *action)
{
    g_autoptr(GVariant) state = g_action_get_state(action);
    return g_variant_get_boolean(state);
}

static void count_activation(GSimpleAction *action, GVariant *parameter, guint *count)
{
    (*count)++;
}

static void check_text_actions(void)
{
    g_autoptr(GtkWidget) text = g_object_ref_sink(gtk_text_new());
    GtkEditable *field = GTK_EDITABLE(text);
    gtk_editable_set_enable_undo(field, TRUE);
    g_assert_true(edit_enabled(text, "text.undo"));
    g_assert_true(edit_enabled(text, "text.redo"));
    gtk_editable_set_enable_undo(field, FALSE);
    g_assert_false(edit_enabled(text, "text.undo"));
    gtk_editable_set_enable_undo(field, TRUE);
    gtk_editable_set_editable(field, FALSE);
    g_assert_false(edit_enabled(text, "text.redo"));
    gtk_editable_set_editable(field, TRUE);
    gtk_text_set_visibility(GTK_TEXT(text), FALSE);
    g_assert_false(edit_enabled(text, "text.undo"));
}

static void check_edit_focus(void)
{
    GtkWindow *window = GTK_WINDOW(gtk_window_new());
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *text = gtk_text_new();
    GtkWidget *view = gtk_text_view_new();
    gtk_window_set_child(window, box);
    gtk_box_append(GTK_BOX(box), text);
    gtk_box_append(GTK_BOX(box), view);
    gtk_window_present(window);
    gtk_editable_set_text(GTK_EDITABLE(text), "sample");
    gtk_window_set_focus(window, text);

    EditState edits = { .window = window };
    DbusmenuMenuitem *item = dbusmenu_menuitem_new();
    edit_add(&edits, item, "selection.select-all");
    edit_watch(&edits);
    g_assert_true(dbusmenu_menuitem_property_get_bool(item, "enabled"));
    gtk_window_set_focus(window, view);
    g_assert_false(dbusmenu_menuitem_property_get_bool(item, "enabled"));
    g_autoptr(GtkTextBuffer) buffer = gtk_text_buffer_new(NULL);
    gtk_text_view_set_buffer(GTK_TEXT_VIEW(view), buffer);
    gtk_text_buffer_set_text(buffer, "new buffer", -1);
    g_assert_true(dbusmenu_menuitem_property_get_bool(item, "enabled"));
    edit_clear(&edits);
    gtk_text_buffer_set_text(buffer, "", -1);
    g_assert_true(dbusmenu_menuitem_property_get_bool(item, "enabled"));
    g_object_unref(item);
    gtk_window_destroy(window);
}

/* Use the module's map hook and simulate only the KWin-dependent hide. */
static void check_page_switch(void)
{
    GtkWindow *window = GTK_WINDOW(gtk_window_new());
    guint signal = g_signal_lookup("map", GTK_TYPE_WIDGET);
    gulong hook = g_signal_add_emission_hook(signal, 0, mapped, NULL, NULL);
    GtkStack *stack = GTK_STACK(gtk_stack_new());
    gtk_window_set_child(window, GTK_WIDGET(stack));
    g_autoptr(GMenu) model = g_menu_new();
    GtkWidget *pages[2], *bars[2];
    for (int i = 0; i < 2; i++) {
        pages[i] = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        bars[i] = gtk_popover_menu_bar_new_from_model(G_MENU_MODEL(model));
        gtk_box_append(GTK_BOX(pages[i]), bars[i]);
        gtk_stack_add_child(stack, pages[i]);
    }
    gtk_window_present(window);
    for (int i = 0; i < 2; i++) {
        Export *e = g_object_get_data(G_OBJECT(window), KEY);
        g_assert_nonnull(e);
        g_assert_true(e->bar == bars[i]);
        while (!e->root) g_main_context_iteration(NULL, TRUE);
        e->hidden = TRUE;
        gtk_widget_set_visible(bars[i], FALSE);
        gtk_stack_set_visible_child(stack, pages[1-i]);
        wait_for_idle();
        g_assert_true(gtk_widget_get_visible(bars[i]));
    }
    Export *e = g_object_get_data(G_OBJECT(window), KEY);
    g_assert_nonnull(e);
    /* The application shows the bar, then hides it on entering fullscreen. */
    g_assert_true(e->bar == bars[0]);
    e->hidden = TRUE;
    gtk_widget_set_visible(bars[0], FALSE);
    gtk_widget_set_visible(bars[0], TRUE);
    gtk_window_fullscreen(window);
    gtk_widget_set_visible(bars[0], FALSE);
    wait_for_idle();
    g_assert_null(g_object_get_data(G_OBJECT(window), KEY));
    g_assert_false(gtk_widget_get_visible(bars[0]));
    gtk_window_destroy(window);
    g_signal_remove_emission_hook(signal, hook);
}

static void check_unresolved_shortcut(void)
{
    GtkWidget *window = gtk_window_new();
    GtkEventController *keys = gtk_shortcut_controller_new();
    gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys),
        gtk_shortcut_new(gtk_keyval_trigger_new(GDK_KEY_s, GDK_CONTROL_MASK),
                         gtk_named_action_new("win.save")));
    gtk_widget_add_controller(window, keys);
    g_autoptr(GMenu) model = g_menu_new();
    g_autoptr(GMenu) file = g_menu_new();
    g_menu_append(file, "Save", "win.save");
    g_menu_append_submenu(model, "File", G_MENU_MODEL(file));
    GtkWidget *bar = gtk_popover_menu_bar_new_from_model(G_MENU_MODEL(model));
    gtk_window_set_child(GTK_WINDOW(window), bar);
    gtk_window_present(GTK_WINDOW(window));
    export_bar(GTK_WINDOW(window), bar);
    Export *e = g_object_get_data(G_OBJECT(window), KEY);
    g_assert_nonnull(e);
    while (!e->root) g_main_context_iteration(NULL, TRUE);
    DbusmenuMenuitem *heading = dbusmenu_menuitem_get_children(e->root)->data;
    DbusmenuMenuitem *save = dbusmenu_menuitem_get_children(heading)->data;
    g_assert_nonnull(dbusmenu_menuitem_property_get_variant(save, "shortcut"));
    g_assert_false(dbusmenu_menuitem_property_get_bool(save, "enabled"));
    g_assert_false(e->complete);
    gtk_window_destroy(GTK_WINDOW(window));
}

static void icons_drained(gpointer data, GObject *object)
{
    gint *done = data;
    g_atomic_int_set(done, TRUE);
    g_main_context_wakeup(NULL);
}

/* Tasks retain the layout token through delivery on the main context. */
static void drain_icons(IconLayout *layout)
{
    g_clear_pointer(&layout->pending, g_hash_table_unref);
    GCancellable *cancel = g_steal_pointer(&layout->cancel);
    gint done = FALSE;
    g_object_weak_ref(G_OBJECT(cancel), icons_drained, &done);
    g_object_unref(cancel);
    while (!g_atomic_int_get(&done)) g_main_context_iteration(NULL, TRUE);
}

static void check_icon_limits(GtkWidget *bar)
{
    IconLayout layout = { .cancel = g_cancellable_new() };
    DbusmenuMenuitem *item = dbusmenu_menuitem_new();
    g_autoptr(GBytes) bytes = g_bytes_new_take(g_malloc0(MAX_ICON_BYTES + 1), MAX_ICON_BYTES + 1);
    g_autoptr(GIcon) icon = g_bytes_icon_new(bytes);
    g_autoptr(GVariant) oversized = g_icon_serialize(icon);
    export_icon(bar, item, oversized, 1, &layout);
    g_assert_cmpuint(layout.requests, ==, 0);

    g_autoptr(GBytes) part = g_bytes_new_from_bytes(bytes, 0, MAX_ICON_BYTES);
    g_autoptr(GIcon) valid_size = g_bytes_icon_new(part);
    g_autoptr(GVariant) serialized = g_icon_serialize(valid_size);
    for (guint i = 0; i <= MAX_LAYOUT_ICON_BYTES / MAX_ICON_BYTES; i++)
        export_icon(bar, item, serialized, 1, &layout);
    g_assert_cmpuint(layout.embedded_bytes, ==, MAX_LAYOUT_ICON_BYTES);
    g_assert_cmpuint(layout.requests, ==, MAX_LAYOUT_ICON_BYTES / MAX_ICON_BYTES);
    g_cancellable_cancel(layout.cancel);
    drain_icons(&layout);

    layout = (IconLayout){ .cancel = g_cancellable_new() };
    g_autoptr(GdkPixbuf) pixel = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 1, 1);
    gdk_pixbuf_fill(pixel, 0x123456ff);
    g_autoptr(GVariant) small = g_icon_serialize(G_ICON(pixel));
    for (guint i = 0; i < MAX_ICON_REQUESTS; i++)
        export_icon(bar, item, small, 1, &layout);
    g_assert_cmpuint(layout.requests, ==, MAX_ICON_REQUESTS);
    DbusmenuMenuitem *extra = dbusmenu_menuitem_new();
    export_icon(bar, extra, small, 1, &layout);
    drain_icons(&layout);
    g_assert_nonnull(dbusmenu_menuitem_property_get_variant(item, "icon-data"));
    g_assert_null(dbusmenu_menuitem_property_get_variant(extra, "icon-data"));
    g_object_unref(extra);
    g_object_unref(item);
}

static GdkPixbuf *decode_icon(DbusmenuMenuitem *item)
{
    GVariant *data = dbusmenu_menuitem_property_get_variant(item, "icon-data");
    g_assert_nonnull(data);
    g_assert_true(g_variant_is_of_type(data, G_VARIANT_TYPE("ay")));
    g_autoptr(GBytes) bytes = g_variant_get_data_as_bytes(data);
    g_autoptr(GInputStream) stream = g_memory_input_stream_new_from_bytes(bytes);
    GdkPixbuf *result = gdk_pixbuf_new_from_stream(stream, NULL, NULL);
    g_assert_nonnull(result);
    return result;
}

static void check_resource_icon(GtkWidget *bar, const char *dir)
{
    g_autofree char *xml = g_build_filename(dir, "test.xml", NULL);
    g_autofree char *bundle = g_build_filename(dir, "test.gresource", NULL);
    g_assert_true(g_file_set_contents(xml,
        "<gresources><gresource prefix='/appmenu-test'>"
        "<file>appmenu-test.png</file></gresource></gresources>", -1, NULL));
    char *args[] = { "glib-compile-resources", "test.xml", NULL };
    int status;
    g_assert_true(g_spawn_sync(dir, args, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL,
                               NULL, NULL, &status, NULL));
    g_assert_cmpint(status, ==, 0);
    g_autoptr(GResource) resource = g_resource_load(bundle, NULL);
    g_assert_nonnull(resource);
    g_resources_register(resource);
    for (int local = 0; local < 2; local++) {
        g_autoptr(GFile) file = local
            ? g_file_new_build_filename(dir, "appmenu-test.png", NULL)
            : g_file_new_for_uri("resource:///appmenu-test/appmenu-test.png");
        g_autoptr(GIcon) icon = g_file_icon_new(file);
        g_autoptr(GVariant) serialized = g_icon_serialize(icon);
        DbusmenuMenuitem *item = dbusmenu_menuitem_new();
        IconLayout layout = { .cancel = g_cancellable_new() };
        export_icon(bar, item, serialized, 1, &layout);
        drain_icons(&layout);
        if (local) {
            g_assert_cmpuint(layout.requests, ==, 0);
            g_assert_null(dbusmenu_menuitem_property_get_variant(item, "icon-data"));
        } else {
            g_autoptr(GdkPixbuf) result = decode_icon(item);
            const guint8 blue[] = {0x35, 0x84, 0xe4};
            assert_pixel_channels(result, 0, blue, sizeof blue);
        }
        g_object_unref(item);
    }
    g_resources_unregister(resource);
    g_assert_cmpint(g_remove(bundle), ==, 0);
    g_assert_cmpint(g_remove(xml), ==, 0);
}

static void check_theme_icons(GtkWidget *bar)
{
    g_autofree char *dir = g_dir_make_tmp("appmenu-theme-XXXXXX", NULL);
    g_assert_nonnull(dir);
    g_autofree char *theme_dir = g_build_filename(dir, "hicolor", NULL);
    g_autofree char *actions = g_build_filename(theme_dir, "actions", NULL);
    g_assert_cmpint(g_mkdir_with_parents(actions, 0700), ==, 0);
    g_autofree char *index_path = g_build_filename(theme_dir, "index.theme", NULL);
    g_assert_true(g_file_set_contents(index_path,
        "[Icon Theme]\nName=Hicolor\nDirectories=actions\n[actions]\nSize=16\nType=Fixed\n", -1, NULL));
    g_autofree char *path = g_build_filename(actions, "appmenu-test-symbolic.symbolic.png", NULL);
    g_autoptr(GdkPixbuf) mask = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 16, 16);
    gdk_pixbuf_fill(mask, 0x00000080);
    g_assert_true(gdk_pixbuf_save(mask, path, "png", NULL, NULL));

    g_autofree char *regular = g_build_filename(actions, "appmenu-test.png", NULL);
    gdk_pixbuf_fill(mask, 0x3584e4ff);
    g_assert_true(gdk_pixbuf_save(mask, regular, "png", NULL, NULL));

    check_resource_icon(bar, actions);
    g_autofree char *ltr = g_build_filename(actions, "arrow-ltr.png", NULL);
    g_autofree char *rtl = g_build_filename(actions, "arrow-rtl.png", NULL);
    g_assert_true(gdk_pixbuf_save(mask, ltr, "png", NULL, NULL));
    gdk_pixbuf_fill(mask, 0xff8000ff);
    g_assert_true(gdk_pixbuf_save(mask, rtl, "png", NULL, NULL));

    g_autofree char *palette = g_build_filename(actions, "palette.svg", NULL);
    g_assert_true(g_file_set_contents(palette,
        "<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16'>"
        "<style id='current-color-scheme'>.ColorScheme-Text {color:#232629}</style>"
        "<rect class='ColorScheme-Text' width='16' height='16' fill='currentColor'/></svg>",
        -1, NULL));
    g_autoptr(GtkIconTheme) theme = gtk_icon_theme_new();
    gtk_icon_theme_set_theme_name(theme, "hicolor");
    gtk_icon_theme_set_search_path(theme, (const char *[]){dir, NULL});
    g_assert_true(gtk_icon_theme_has_icon(theme, "appmenu-test-symbolic"));
    int scale = gtk_widget_get_scale_factor(bar);
    const struct {
        const char *name;
        const char *fallback;
        gboolean expect_png;
    } cases[] = {
        { "appmenu-test", NULL, TRUE },
        { "appmenu-missing", NULL, FALSE },
        { "appmenu-test-symbolic", NULL, FALSE },
        { "appmenu-missing", "appmenu-test-symbolic", FALSE },
        { "appmenu-missing-symbolic", "appmenu-test", FALSE },
    };
    for (guint i = 0; i < G_N_ELEMENTS(cases); i++) {
        g_autoptr(GIcon) icon = g_themed_icon_new(cases[i].name);
        if (cases[i].fallback)
            g_themed_icon_append_name(G_THEMED_ICON(icon), cases[i].fallback);
        g_autoptr(GVariant) serialized = g_icon_serialize(icon);
        DbusmenuMenuitem *item = dbusmenu_menuitem_new();
        IconLayout layout = { .cancel = g_cancellable_new(), .theme = theme };
        export_icon(bar, item, serialized, scale, &layout);
        drain_icons(&layout);
        g_assert_cmpstr(dbusmenu_menuitem_property_get(item, "icon-name"), ==, cases[i].name);
        g_assert_true(dbusmenu_menuitem_property_get_bool(item, "icon-visible"));
        if (!cases[i].expect_png) {
            g_assert_cmpuint(layout.requests, ==, 0);
            g_assert_null(dbusmenu_menuitem_property_get_variant(item, "icon-data"));
        } else {
            g_autoptr(GdkPixbuf) result = decode_icon(item);
            g_assert_cmpint(gdk_pixbuf_get_width(result), ==, 16 * scale);
            const guint8 blue[] = {0x35, 0x84, 0xe4};
            assert_pixel_channels(result, 0, blue, sizeof blue);
        }
        g_object_unref(item);
    }
    g_autoptr(GIcon) arrow = g_themed_icon_new("arrow");
    g_autoptr(GVariant) serialized = g_icon_serialize(arrow);
    g_autoptr(GtkWidget) widget = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0));
    const guint8 colors[][3] = {{0x35, 0x84, 0xe4}, {0xff, 0x80, 0}};
    for (int i = 0; i < 2; i++) {
        gtk_widget_set_direction(widget, i ? GTK_TEXT_DIR_RTL : GTK_TEXT_DIR_LTR);
        DbusmenuMenuitem *item = dbusmenu_menuitem_new();
        IconLayout layout = { .cancel = g_cancellable_new(), .theme = theme };
        export_icon(widget, item, serialized, scale, &layout);
        drain_icons(&layout);
        g_autoptr(GdkPixbuf) result = decode_icon(item);
        assert_pixel_channels(result, 0, colors[i], sizeof colors[i]);
        g_object_unref(item);
    }
    if (gtk_icon_theme_has_icon(theme, "palette")) {
        g_autoptr(GIcon) icon = g_themed_icon_new("palette");
        g_autoptr(GVariant) value = g_icon_serialize(icon);
        DbusmenuMenuitem *item = dbusmenu_menuitem_new();
        IconLayout layout = { .cancel = g_cancellable_new(), .theme = theme };
        export_icon(bar, item, value, scale, &layout);
        drain_icons(&layout);
        g_assert_cmpuint(layout.requests, ==, 1);
        g_assert_cmpstr(dbusmenu_menuitem_property_get(item, "icon-name"), ==, "palette");
        g_assert_null(dbusmenu_menuitem_property_get_variant(item, "icon-data"));
        g_object_unref(item);
    }
    g_assert_cmpint(g_remove(palette), ==, 0);
    g_assert_cmpint(g_remove(ltr), ==, 0);
    g_assert_cmpint(g_remove(rtl), ==, 0);
    g_assert_cmpint(g_remove(regular), ==, 0);
    g_assert_cmpint(g_remove(path), ==, 0);
    g_assert_cmpint(g_remove(index_path), ==, 0);
    g_assert_cmpint(g_rmdir(actions), ==, 0);
    g_assert_cmpint(g_rmdir(theme_dir), ==, 0);
    g_assert_cmpint(g_rmdir(dir), ==, 0);
}

static void check_icons(GtkWidget *bar, int scale)
{
    g_autoptr(GdkPixbuf) source = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 64, 32);
    gdk_pixbuf_fill(source, 0x12345680);
    g_autoptr(GVariant) embedded = g_icon_serialize(G_ICON(source));
    DbusmenuMenuitem *item = dbusmenu_menuitem_new();
    IconLayout layout = { .cancel = g_cancellable_new() };
    LoadGate gate = { g_async_queue_new(), g_async_queue_new() };
    g_object_set_data(G_OBJECT(layout.cancel), "load-gate", &gate);
    export_icon(bar, item, embedded, scale, &layout);
    g_assert_true(g_async_queue_timeout_pop(gate.started, 5 * G_USEC_PER_SEC) == &gate);
    g_cancellable_cancel(layout.cancel);
    g_async_queue_push(gate.resume, &gate);
    drain_icons(&layout);
    g_async_queue_unref(gate.started);
    g_async_queue_unref(gate.resume);
    g_assert_null(dbusmenu_menuitem_property_get_variant(item, "icon-data"));

    layout = (IconLayout){ .cancel = g_cancellable_new() };
    gint loads = 0;
    g_object_set_data(G_OBJECT(layout.cancel), "load-count", &loads);
    DbusmenuMenuitem *removed = dbusmenu_menuitem_new();
    GWeakRef weak;
    g_weak_ref_init(&weak, removed);
    export_icon(bar, removed, embedded, scale, &layout);
    g_object_unref(removed);
    /* A strong task reference would keep the row alive until dispatch. */
    g_assert_null(g_weak_ref_get(&weak));
    export_icon(bar, item, embedded, scale, &layout);
    DbusmenuMenuitem *copy = dbusmenu_menuitem_new();
    export_icon(bar, copy, embedded, scale, &layout);
    g_assert_null(dbusmenu_menuitem_property_get_variant(item, "icon-data"));
    drain_icons(&layout);
    g_assert_cmpint(g_atomic_int_get(&loads), ==, 1);
    g_assert_true(g_variant_equal(dbusmenu_menuitem_property_get_variant(item, "icon-data"),
                                  dbusmenu_menuitem_property_get_variant(copy, "icon-data")));
    g_object_unref(copy);
    g_assert_null(g_weak_ref_get(&weak));
    g_weak_ref_clear(&weak);
    g_autoptr(GdkPixbuf) result = decode_icon(item);
    g_assert_cmpint(gdk_pixbuf_get_width(result), ==, 16 * scale);
    g_assert_cmpint(gdk_pixbuf_get_height(result), ==, 8 * scale);
    g_assert_true(gdk_pixbuf_get_has_alpha(result));
    const guint8 alpha = 0x80;
    assert_pixel_channels(result, 3, &alpha, sizeof alpha);
    g_object_unref(item);
}

int main(void)
{
    /* Focus tests need no asynchronous Wayland input method. */
    g_setenv("GTK_IM_MODULE", "simple", TRUE);
    gtk_init();
    check_text_actions();
    check_edit_focus();
    check_page_switch();
    check_unresolved_shortcut();
    g_autoptr(GtkApplication) app = gtk_application_new(NULL, G_APPLICATION_NON_UNIQUE);
    g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
    g_autoptr(GSimpleAction) lazy = g_simple_action_new_stateful(
        "lazy", NULL, g_variant_new_boolean(FALSE));
    g_action_map_add_action(G_ACTION_MAP(app), G_ACTION(lazy));
    g_autoptr(GMenu) model = g_menu_new();
    g_autoptr(GMenu) empty = g_menu_new();
    g_autoptr(GMenuItem) item = g_menu_item_new_submenu("_File", G_MENU_MODEL(empty));
    g_menu_item_set_attribute(item, "submenu-action", "s", "app.lazy");
    g_menu_append_item(model, item);
    g_menu_append_submenu(model, "_Format", G_MENU_MODEL(empty));

    Export *exports[2];
    for (int i = 0; i < 2; i++) {
        GtkWindow *window = GTK_WINDOW(gtk_application_window_new(app));
        GtkWidget *bar = gtk_popover_menu_bar_new_from_model(G_MENU_MODEL(model));
        gtk_window_set_child(window, bar);
        gtk_window_present(window);
        export_bar(window, bar);
        Export *e = exports[i] = g_object_get_data(G_OBJECT(window), KEY);
        g_assert_nonnull(e);
        while (!e->root) g_main_context_iteration(NULL, TRUE);
        g_assert_false(e->complete);
        DbusmenuMenuitem *heading = dbusmenu_menuitem_get_children(e->root)->data;
        about_to_show(heading, G_OBJECT(e->pending));
        submenu_event(heading, "opened", NULL, 0, G_OBJECT(e->pending));
        g_assert_true(is_open(G_ACTION(lazy)));
    }

    g_autoptr(GSimpleAction) test = g_simple_action_new("test", NULL);
    g_action_map_add_action(G_ACTION_MAP(app), G_ACTION(test));
    gtk_application_set_accels_for_action(app, "app.test", (const char *[]){ "<Control>s", NULL });
    g_menu_append(empty, "Loaded", "app.test");
    wait_for_idle();
    Export *e = exports[0];
    while (!e->registrar || !exports[1]->registrar) g_main_context_iteration(NULL, TRUE);
    g_assert_true(e->registrar == exports[1]->registrar);
    const char *keys[] = { "s", "j", NULL, "p" };
    int shortcut_id = 0;
    for (guint i = 0; i < G_N_ELEMENTS(keys); i++) {
        if (i) {
            g_autofree char *accel = keys[i] ? g_strconcat("<Control>", keys[i], NULL) : NULL;
            gtk_application_set_accels_for_action(app, "app.test", (const char *[]){ accel, NULL });
            wait_for_idle();
        }
        DbusmenuMenuitem *file = dbusmenu_menuitem_get_children(e->root)->data;
        DbusmenuMenuitem *loaded = dbusmenu_menuitem_get_children(file)->data;
        if (!i) shortcut_id = dbusmenu_menuitem_get_id(loaded);
        g_assert_cmpint(dbusmenu_menuitem_get_id(loaded), ==, shortcut_id);
        GVariant *shortcut = dbusmenu_menuitem_property_get_variant(loaded, "shortcut");
        if (keys[i]) {
            g_assert_nonnull(shortcut);
            g_autoptr(GVariant) chord = g_variant_get_child_value(shortcut, 0);
            g_auto(GStrv) parts = g_variant_dup_strv(chord, NULL);
            const char *expected[] = { "Control", keys[i], NULL };
            g_assert_cmpstrv(parts, expected);
        } else {
            g_assert_null(shortcut);
        }
    }

    /* Unrelated actions must preserve the exported tree and item IDs. */
    DbusmenuMenuitem *original = g_object_ref(e->root);
    g_autoptr(GSimpleAction) other = g_simple_action_new("other", NULL);
    GActionMap *maps[] = {G_ACTION_MAP(app), G_ACTION_MAP(e->window)};
    for (guint i = 0; i < G_N_ELEMENTS(maps); i++) {
        g_action_map_add_action(maps[i], G_ACTION(other));
        wait_for_idle();
        g_assert_true(e->root == original);
        g_action_map_remove_action(maps[i], "other");
        wait_for_idle();
        g_assert_true(e->root == original);
    }
    g_object_unref(original);
    check_theme_icons(e->bar);
    check_icon_limits(e->bar);
    int scale = gtk_widget_get_scale_factor(e->bar);
    check_icons(e->bar, scale);
    if (scale != 1) check_icons(e->bar, 1);
    if (scale != 2) check_icons(e->bar, 2);
    g_assert_true(e->complete);

    GList *headings = dbusmenu_menuitem_get_children(e->root);
    DbusmenuMenuitem *selected = NULL;
    for (GList *l = headings; l; l = l->next)
        g_signal_connect(l->data, "show-to-user", G_CALLBACK(shown), &selected);
    e->hidden = TRUE;
    for (int i = 0; i < 3; i++) {
        selected = NULL;
        g_assert_true(mnemonic(GTK_EVENT_CONTROLLER_KEY(e->keys), GDK_KEY_f, 0, GDK_ALT_MASK, e));
        g_assert_true(selected == g_list_nth_data(headings, i % 2));
    }
    e->hidden = FALSE;
    submenu_event(headings->data, "closed", NULL, 0, G_OBJECT(e->pending));
    g_assert_true(is_open(G_ACTION(lazy)));
    g_autoptr(GSimpleAction) scoped = g_simple_action_new_stateful(
        "lazy", NULL, g_variant_new_boolean(FALSE));
    guint activations = 0;
    g_signal_connect(scoped, "activate", G_CALLBACK(count_activation), &activations);
    g_autoptr(GSimpleActionGroup) scoped_group = g_simple_action_group_new();
    g_action_map_add_action(G_ACTION_MAP(scoped_group), G_ACTION(scoped));
    gtk_widget_insert_action_group(e->bar, "app", G_ACTION_GROUP(scoped_group));
    wait_for_idle();
    DbusmenuMenuitem *shadow = dbusmenu_menuitem_get_children(e->root)->data;
    about_to_show(shadow, G_OBJECT(e->pending));
    g_assert_true(is_open(G_ACTION(scoped)));
    g_assert_true(is_open(G_ACTION(lazy)));
    gtk_window_destroy(exports[1]->window);
    g_assert_false(is_open(G_ACTION(lazy)));
    g_assert_true(is_open(G_ACTION(scoped)));
    submenu_event(shadow, "closed", NULL, 0, G_OBJECT(e->pending));
    g_assert_false(is_open(G_ACTION(scoped)));
    g_assert_cmpuint(activations, ==, 0);
    gtk_widget_insert_action_group(e->bar, "app", NULL);
    /* Identical sibling headings must keep separate IDs and open states.
     * Remove the first heading with either the first or the second open. */
    g_menu_remove_all(model);
    g_menu_append_item(model, item);
    wait_for_idle();
    g_action_map_remove_action(G_ACTION_MAP(app), "test");
    wait_for_idle();
    g_assert_false(e->complete);
    g_action_map_add_action(G_ACTION_MAP(app), G_ACTION(test));
    wait_for_idle();
    g_assert_true(e->complete);
    g_action_map_remove_action(G_ACTION_MAP(app), "lazy");
    wait_for_idle();
    g_assert_false(e->complete);
    g_action_map_add_action(G_ACTION_MAP(app), G_ACTION(lazy));
    wait_for_idle();
    g_assert_true(e->complete);
    for (int open = 0; open < 2; open++) {
        GList *before = dbusmenu_menuitem_get_children(e->root);
        int survivor = dbusmenu_menuitem_get_id(before->data);
        g_menu_prepend_item(model, item);
        wait_for_idle();
        GList *pair = dbusmenu_menuitem_get_children(e->root);
        g_assert_cmpint(dbusmenu_menuitem_get_id(pair->next->data), ==, survivor);
        about_to_show(g_list_nth_data(pair, open), G_OBJECT(e->pending));
        g_assert_true(is_open(G_ACTION(lazy)));
        g_menu_remove(model, 0);
        if (open) {
            submenu_event(pair->next->data, "closed", NULL, 0, G_OBJECT(e->pending));
            about_to_show(pair->data, G_OBJECT(e->pending));
            g_assert_false(is_open(G_ACTION(lazy)));
            about_to_show(pair->next->data, G_OBJECT(e->pending));
        }
        wait_for_idle();
        DbusmenuMenuitem *remaining = dbusmenu_menuitem_get_children(e->root)->data;
        g_assert_cmpint(dbusmenu_menuitem_get_id(remaining), ==, survivor);
        g_assert_cmpint(is_open(G_ACTION(lazy)), ==, open == 1);
        submenu_event(remaining, "closed", NULL, 0, G_OBJECT(e->pending));
        g_assert_false(is_open(G_ACTION(lazy)));
    }
    /* Both edits arrive before the idle rebuild. The replacement is new. */
    DbusmenuMenuitem *old = dbusmenu_menuitem_get_children(e->root)->data;
    int old_id = dbusmenu_menuitem_get_id(old);
    about_to_show(old, G_OBJECT(e->pending));
    g_assert_true(is_open(G_ACTION(lazy)));
    g_menu_remove(model, 0);
    g_menu_append_item(model, item);
    wait_for_idle();
    DbusmenuMenuitem *replacement = dbusmenu_menuitem_get_children(e->root)->data;
    g_assert_cmpint(dbusmenu_menuitem_get_id(replacement), !=, old_id);
    g_assert_false(is_open(G_ACTION(lazy)));
    guint calls = 0;
    g_signal_connect(test, "activate", G_CALLBACK(count_activation), &calls);
    DbusmenuMenuitem *command = g_object_ref(dbusmenu_menuitem_get_children(replacement)->data);
    g_signal_emit_by_name(command, "item-activated", 0u);
    g_assert_cmpuint(calls, ==, 1);
    g_menu_prepend(empty, "Unrelated", "app.test");
    g_signal_emit_by_name(command, "item-activated", 0u);
    g_assert_cmpuint(calls, ==, 2);
    g_menu_remove_all(empty);
    /* The action still exists, but its menu item is already gone. */
    g_signal_emit_by_name(command, "item-activated", 0u);
    g_assert_cmpuint(calls, ==, 2);
    g_menu_append(empty, "Loaded", "app.test");
    wait_for_idle();
    g_signal_emit_by_name(command, "item-activated", 0u);
    g_assert_cmpuint(calls, ==, 2);
    g_object_unref(command);

    /* Changing sensitivity alone must preserve both command IDs. */
    g_autoptr(GSimpleActionGroup) group = g_simple_action_group_new();
    g_autoptr(GSimpleAction) local = g_simple_action_new("local", NULL);
    g_action_map_add_action(G_ACTION_MAP(group), G_ACTION(local));
    gtk_widget_insert_action_group(GTK_WIDGET(e->window), "tools", G_ACTION_GROUP(group));
    g_menu_append(empty, "Local", "tools.local");
    wait_for_idle();
    DbusmenuMenuitem *heading = dbusmenu_menuitem_get_children(e->root)->data;
    GList *children = dbusmenu_menuitem_get_children(heading);
    int loaded_id = dbusmenu_menuitem_get_id(children->data);
    int local_id = dbusmenu_menuitem_get_id(children->next->data);
    for (int enabled = 0; enabled <= 1; enabled++) {
        g_simple_action_set_enabled(local, enabled);
        wait_for_idle();
        g_assert_nonnull(dbusmenu_menuitem_find_id(e->root, loaded_id));
        DbusmenuMenuitem *row = dbusmenu_menuitem_find_id(e->root, local_id);
        g_assert_nonnull(row);
        g_assert_cmpint(dbusmenu_menuitem_property_get_bool(row, "enabled"), ==, enabled);
    }

    /* The bar shadows the window action with the same detailed name. */
    g_autoptr(GSimpleAction) outer = g_simple_action_new_stateful(
        "flag", NULL, g_variant_new_boolean(FALSE));
    g_autoptr(GSimpleAction) inner = g_simple_action_new_stateful(
        "flag", NULL, g_variant_new_boolean(TRUE));
    g_simple_action_set_enabled(outer, FALSE);
    g_action_map_add_action(G_ACTION_MAP(e->window), G_ACTION(outer));
    g_action_map_add_action(G_ACTION_MAP(group), G_ACTION(inner));
    gtk_widget_insert_action_group(e->bar, "win", G_ACTION_GROUP(group));
    g_menu_append(empty, "Flag", "win.flag");
    wait_for_idle();
    heading = dbusmenu_menuitem_get_children(e->root)->data;
    DbusmenuMenuitem *flag = g_list_last(dbusmenu_menuitem_get_children(heading))->data;
    g_assert_true(dbusmenu_menuitem_property_get_bool(flag, "enabled"));
    g_assert_cmpint(dbusmenu_menuitem_property_get_int(flag, "toggle-state"), ==, 1);
    g_signal_emit_by_name(flag, "item-activated", 0u);
    g_assert_false(is_open(G_ACTION(inner)));
    g_assert_cmpint(dbusmenu_menuitem_property_get_int(flag, "toggle-state"), ==, 0);

    /* Both links flatten to the same parent and share the same inner row. */
    g_autoptr(GMenu) section = g_menu_new();
    g_menu_append_item(section, item);
    g_menu_remove_all(model);
    g_menu_append_section(model, NULL, G_MENU_MODEL(section));
    wait_for_idle();
    for (int open = 0; open < 2; open++) {
        g_menu_prepend_section(model, NULL, G_MENU_MODEL(section));
        wait_for_idle();
        GList *pair = dbusmenu_menuitem_get_children(e->root);
        DbusmenuMenuitem *last = g_list_last(pair)->data;
        int survivor = dbusmenu_menuitem_get_id(last);
        about_to_show(open ? last : pair->data, G_OBJECT(e->pending));
        g_assert_true(is_open(G_ACTION(lazy)));
        g_menu_remove(model, 0);
        wait_for_idle();
        DbusmenuMenuitem *remaining = dbusmenu_menuitem_get_children(e->root)->data;
        g_assert_cmpint(dbusmenu_menuitem_get_id(remaining), ==, survivor);
        g_assert_cmpint(is_open(G_ACTION(lazy)), ==, open == 1);
        submenu_event(remaining, "closed", NULL, 0, G_OBJECT(e->pending));
        g_assert_false(is_open(G_ACTION(lazy)));
    }
    gtk_window_destroy(e->window);
    return 0;
}
