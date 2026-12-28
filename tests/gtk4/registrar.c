/* Exercise private retry state on an isolated bus without GTK. */
#include "../../src/gtk-4.0/registrar.c"

static void check_registrar_limit(void)
{
    const char *xml = "<node><interface name='" REGISTRAR "'>"
                      "<method name='GetMenuForWindow'/></interface></node>";
    g_autoptr(GString) padded = g_string_new(xml);
    while (padded->len < MAX_REGISTRAR_XML) g_string_append_c(padded, ' ');
    g_autoptr(GVariant) limit = g_variant_ref_sink(g_variant_new("(s)", padded->str));
    g_assert_true(registrar_has_api(limit));
    g_string_append_c(padded, ' ');
    g_autoptr(GVariant) over = g_variant_ref_sink(g_variant_new("(s)", padded->str));
    g_assert_false(registrar_has_api(over));
}

static void changed(GCancellable *token)
{
    g_cancellable_cancel(token);
}

int main(void)
{
    check_registrar_limit();
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    g_assert_nonnull(bus);
    g_autoptr(GCancellable) first = g_cancellable_new();
    g_autoptr(GCancellable) second = g_cancellable_new();
    Registrar *r = registrar_watch(bus, first, changed);
    Registrar *shared = registrar_watch(bus, second, changed);
    g_assert_true(r == shared);

    /* Publish the interface after the initial retries, keeping the same owner.
     * CTest bounds both waits if a regression stops scheduling probes. */
    guint owner = g_bus_own_name_on_connection(bus, REGISTRAR,
        G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE, NULL, NULL, NULL, NULL);
    while (r->attempts < 5) g_main_context_iteration(NULL, TRUE);
    g_assert_false(registrar_is_ready(r));
    g_autoptr(GDBusNodeInfo) api = g_dbus_node_info_new_for_xml(
        "<node><interface name='" REGISTRAR "'><method name='GetMenuForWindow'/>"
        "</interface></node>", NULL);
    guint registration = g_dbus_connection_register_object(bus,
        "/com/canonical/AppMenu/Registrar", api->interfaces[0], NULL, NULL, NULL, NULL);
    g_assert_cmpuint(registration, !=, 0);
    while (!registrar_is_ready(r)) g_main_context_iteration(NULL, TRUE);
    g_assert_cmpuint(r->timer, ==, 0);
    g_assert_true(g_cancellable_is_cancelled(first));
    g_assert_true(g_cancellable_is_cancelled(second));
    registrar_unwatch(r, first);
    g_cancellable_reset(second);
    g_dbus_connection_unregister_object(bus, registration);
    g_bus_unown_name(owner);
    while (registrar_is_ready(r)) g_main_context_iteration(NULL, TRUE);

    g_assert_true(g_cancellable_is_cancelled(second));
    registrar_unwatch(shared, second);
    return 0;
}
