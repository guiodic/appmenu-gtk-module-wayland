#include <gtk/gtk.h>
void watch_initial_edits(void);
void export_bar(GtkWindow *window, GtkWidget *bar);

static void report(const char *source, GtkWindow *window, GMenuModel *model)
{
    if (model && g_getenv("APPMENU4_DEBUG"))
        g_printerr("appmenu4 %s window=%p model=%p items=%d\n",
                   source, (void *)window, (void *)model,
                   g_menu_model_get_n_items(model));
}

static gboolean mapped(GSignalInvocationHint *hint, guint n,
                       const GValue *values, gpointer data)
{
    GtkWidget *widget = g_value_get_object(values);
    if (GTK_IS_WINDOW(widget)) {
        GtkWindow *window = GTK_WINDOW(widget);
        GtkApplication *app = gtk_window_get_application(window);
        if (g_getenv("APPMENU4_DEBUG")) g_printerr("appmenu4 window=%p\n", (void *)window);
        if (app)
            report("application", window, gtk_application_get_menubar(app));
    } else if (GTK_IS_POPOVER_MENU_BAR(widget)) {
        GtkRoot *root = gtk_widget_get_root(widget);
        if (GTK_IS_WINDOW(root)) export_bar(GTK_WINDOW(root), widget);
        if (GTK_IS_WINDOW(root))
            report("bar", GTK_WINDOW(root),
                   gtk_popover_menu_bar_get_menu_model(GTK_POPOVER_MENU_BAR(widget)));
    }
    return TRUE;
}

G_MODULE_EXPORT void g_io_module_load(GIOModule *module)
{
    if (g_strcmp0(g_getenv("APPMENU4_DISABLE"), "1") == 0) return;
    static gsize initialized;
    if (g_once_init_enter(&initialized)) {
        /* GIO releases its scan reference. Keep the hook's code alive. */
        g_type_module_use(G_TYPE_MODULE(module));
        gpointer klass = g_type_class_ref(GTK_TYPE_WIDGET);
        g_signal_add_emission_hook(g_signal_lookup("map", GTK_TYPE_WIDGET),
                                   0, mapped, NULL, NULL);
        g_type_class_unref(klass);
        watch_initial_edits();
        if (g_getenv("APPMENU4_DEBUG")) g_printerr("appmenu4 loaded\n");
        g_once_init_leave(&initialized, 1);
    }
}

G_MODULE_EXPORT void g_io_module_unload(GIOModule *module) {}
