#include "registrar.h"

#define REGISTRAR_KEY "appmenu4-registrar"

struct Registrar {
    RegistrarChanged changed;
    GDBusConnection *bus; /* Borrowed from the subscribed exports. */
    GPtrArray *subscribers;
    GCancellable *probe;
    char *owner;
    guint watch, timer, attempts;
    gboolean ready;
};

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
    RegistrarChanged changed = r->changed;
    for (guint i = 0; i < tokens->len; i++)
        changed(tokens->pdata[i]);
}

static void clear_registrar(Registrar *r)
{
    if (r->probe) {
        g_object_set_data(G_OBJECT(r->probe), REGISTRAR_KEY, NULL);
        g_cancellable_cancel(r->probe);
        g_clear_object(&r->probe);
    }
    if (r->timer) g_source_remove(r->timer);
    r->timer = r->attempts = 0;
    g_clear_pointer(&r->owner, g_free);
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
    Registrar *r = g_object_get_data(G_OBJECT(token), REGISTRAR_KEY);
    if (!r) return;
    gboolean available = reply && registrar_has_api(reply);
    /* Plasma acquires the name before registering the object. Retry only
     * during startup, then rely on the name watch for owner changes. */
    if (!available && r->attempts < 6)
        r->timer = g_timeout_add(50u << r->attempts++, probe_registrar, r);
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
    g_object_set_data(G_OBJECT(r->probe), REGISTRAR_KEY, r);
    probe_registrar(r);
    registrar_status(r, FALSE);
}

static void vanished(GDBusConnection *bus, const char *name, gpointer data)
{
    Registrar *r = data;
    clear_registrar(r);
    registrar_status(r, FALSE);
}

Registrar *registrar_watch(GDBusConnection *bus, GCancellable *token, RegistrarChanged changed)
{
    Registrar *r = g_object_get_data(G_OBJECT(bus), REGISTRAR_KEY);
    if (!r) {
        r = g_new0(Registrar, 1);
        r->bus = bus;
        r->changed = changed;
        r->subscribers = g_ptr_array_new();
        g_object_set_data(G_OBJECT(r->bus), REGISTRAR_KEY, r);
        r->watch = g_bus_watch_name_on_connection(r->bus, REGISTRAR,
            G_BUS_NAME_WATCHER_FLAGS_NONE, appeared, vanished, r, NULL);
    }
    g_ptr_array_add(r->subscribers, token);
    return r;
}

gboolean registrar_is_ready(Registrar *r)
{
    return r && r->ready;
}

void registrar_unwatch(Registrar *r, GCancellable *token)
{
    if (!r) return;
    g_ptr_array_remove_fast(r->subscribers, token);
    if (r->subscribers->len) return;
    g_object_set_data(G_OBJECT(r->bus), REGISTRAR_KEY, NULL);
    g_bus_unwatch_name(r->watch);
    clear_registrar(r);
    g_ptr_array_unref(r->subscribers);
    g_free(r);
}
