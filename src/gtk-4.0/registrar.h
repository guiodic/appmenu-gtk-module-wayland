#pragma once

#include <gio/gio.h>

typedef struct Registrar Registrar;
typedef void (*RegistrarChanged)(GCancellable *token);

/* All subscribers on one bus share the same notification function. */
Registrar *registrar_watch(GDBusConnection *bus, GCancellable *token, RegistrarChanged changed);
void registrar_unwatch(Registrar *registrar, GCancellable *token);
gboolean registrar_is_ready(Registrar *registrar);
