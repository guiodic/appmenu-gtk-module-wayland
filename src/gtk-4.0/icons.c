#include "icons.h"

typedef struct {
    GPtrArray *items;
    GIcon *source;
    int pixels;
    gboolean themed;
} IconRequest;

static void free_destination(gpointer data)
{
    g_weak_ref_clear(data);
    g_free(data);
}

static void free_icon_request(gpointer data)
{
    IconRequest *request = data;
    g_ptr_array_unref(request->items);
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

static GInputStream *open_icon(IconRequest *request, GCancellable *cancel)
{
    if (G_IS_FILE_ICON(request->source)) {
        GFile *file = g_file_icon_get_file(G_FILE_ICON(request->source));
        if (!g_file_has_uri_scheme(file, "resource")) {
            g_autofree char *path = g_file_get_path(file);
            if (!path || !g_file_test(path, G_FILE_TEST_IS_REGULAR)) return NULL;
        }
    }
    g_autoptr(GInputStream) stream = g_loadable_icon_load(
        G_LOADABLE_ICON(request->source), request->pixels, NULL, cancel, NULL);
    if (!stream) return NULL;
    if (request->themed) {
        g_autofree char *name = g_file_get_basename(g_file_icon_get_file(G_FILE_ICON(request->source)));
        if (name && g_str_has_suffix(name, ".svg"))
            return theme_svg_stream(stream, cancel);
    }
    return g_steal_pointer(&stream);
}

static GBytes *load_png(IconRequest *request, GCancellable *cancel)
{
    g_autoptr(GInputStream) stream = open_icon(request, cancel);
    if (!stream) return NULL;
    int pixels = request->pixels;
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
    g_autoptr(GVariant) data_png = g_variant_ref_sink(
        g_variant_new_from_bytes(G_VARIANT_TYPE_BYTESTRING, png, TRUE));
    for (guint i = 0; i < request->items->len; i++) {
        g_autoptr(GObject) item = g_weak_ref_get(request->items->pdata[i]);
        if (!item) continue;
        dbusmenu_menuitem_property_set_variant(DBUSMENU_MENUITEM(item), "icon-data", data_png);
        if (!request->themed)
            dbusmenu_menuitem_property_set_bool(DBUSMENU_MENUITEM(item), "icon-visible", TRUE);
    }
}

#define MENU_ICON_SIZE 16

static GIcon *resolve_theme_icon(IconLayout *layout, DbusmenuMenuitem *item, GIcon *icon,
                                 GtkTextDirection direction, int scale)
{
    const char *const *names = g_themed_icon_get_names(G_THEMED_ICON(icon));
    if (!names || !*names) return NULL;
    dbusmenu_menuitem_property_set(item, "icon-name", *names);
    dbusmenu_menuitem_property_set_bool(item, "icon-visible", TRUE);
    if (layout->requests >= MAX_ICON_REQUESTS) return NULL;

    /* GTK may fall back to regular artwork for a symbolic request. */
    if (g_str_has_suffix(*names, "-symbolic") ||
        g_str_has_suffix(*names, "-symbolic-rtl") ||
        g_str_has_suffix(*names, "-symbolic-ltr")) return NULL;

    /* Avoid requesting GTK's placeholder from incomplete themes. */
    GtkIconTheme *theme = layout->theme;
    const char *suffix = direction == GTK_TEXT_DIR_RTL ? "-rtl" : "-ltr";
    for (; *names; names++) {
        if (gtk_icon_theme_has_icon(theme, *names)) break;
        g_autofree char *variant = g_strconcat(*names, suffix, NULL);
        if (gtk_icon_theme_has_icon(theme, variant)) break;
    }
    if (!*names) return NULL;
    g_autoptr(GtkIconPaintable) paintable = gtk_icon_theme_lookup_by_gicon(
        theme, icon, MENU_ICON_SIZE, scale, direction, 0);
    if (gtk_icon_paintable_is_symbolic(paintable)) return NULL;
    g_autoptr(GFile) file = gtk_icon_paintable_get_file(paintable);
    return file ? g_file_icon_new(file) : NULL;
}

void export_icon(GtkWidget *bar, DbusmenuMenuitem *item, GVariant *serialized,
                 int scale, IconLayout *layout)
{
    /* The 1 MiB limit applies to the embedded bytes, excluding the (sv)
     * envelope. Reject other oversized values before deserializing. */
    if (g_variant_get_size(serialized) > MAX_ICON_BYTES) {
        if (!g_variant_is_of_type(serialized, G_VARIANT_TYPE("(sv)"))) return;
        const char *type;
        g_autoptr(GVariant) value = NULL;
        g_variant_get(serialized, "(&sv)", &type, &value);
        if (!g_str_equal(type, "bytes") || g_variant_get_size(value) > MAX_ICON_BYTES) return;
    }
    g_autoptr(GIcon) icon = g_icon_deserialize(serialized);
    gboolean themed = G_IS_THEMED_ICON(icon);
    if (!themed && layout->requests >= MAX_ICON_REQUESTS) return;
    g_autoptr(GIcon) resolved = NULL;
    if (themed) {
        resolved = resolve_theme_icon(layout, item, icon, gtk_widget_get_direction(bar), scale);
        if (!resolved) return;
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
    /* Keep the per-item budgets above. Only share the decoding work. */
    if (!layout->pending)
        layout->pending = g_hash_table_new_full(g_icon_hash, (GEqualFunc)g_icon_equal,
            g_object_unref, (GDestroyNotify)g_ptr_array_unref);
    GPtrArray *items = g_hash_table_lookup(layout->pending, icon);
    GWeakRef *dest = g_new(GWeakRef, 1);
    g_weak_ref_init(dest, item);
    if (items) {
        g_ptr_array_add(items, dest);
        return;
    }
    items = g_ptr_array_new_with_free_func(free_destination);
    g_ptr_array_add(items, dest);
    g_hash_table_insert(layout->pending, g_object_ref(icon), items);
    IconRequest *request = g_new0(IconRequest, 1);
    request->items = g_ptr_array_ref(items);
    request->source = g_object_ref(resolved ? resolved : icon);
    request->pixels = MENU_ICON_SIZE * scale;
    request->themed = themed;
    g_autoptr(GTask) task = g_task_new(NULL, layout->cancel, icon_ready, NULL);
    g_task_set_task_data(task, request, free_icon_request);
    g_task_set_priority(task, G_PRIORITY_LOW);
    g_task_run_in_thread(task, load_icon);
}
