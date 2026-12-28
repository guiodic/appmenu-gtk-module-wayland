/*
 * appmenu-gtk-module
 * Copyright 2012 Canonical Ltd.
 * Copyright (C) 2015-2017 Konstantin Pugin <ria.freelander@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 * Authors: Ryan Lortie <desrt@desrt.ca>
 *          William Hua <william.hua@canonical.com>
 *          Konstantin Pugin <ria.freelander@gmail.com>
 *          Lester Carballo Perez <lestcape@gmail.com>
 */

#include <gdk/gdk.h>
#include <gdk/gdkx.h>
#include <gtk/gtk.h>
#include <gdk/gdkwayland.h>

#include "blacklist.h"
#include "consts.h"
#include "support.h"
#include "platform.h"

#if (GTK_MAJOR_VERSION < 3) || defined(GDK_WINDOWING_WAYLAND) || defined(GDK_WINDOWING_X11)
/* The viewer is watched independently and is not counted as a registrar. */
static const char *const WATCHED_NAMES[] = {
	"com.canonical.AppMenu.Registrar",
	"org.kde.KAppMenu",
	"org.kde.kappmenu",
	"org.ayatana.AppMenu.Registrar",
	"org.kde.kappmenuview"
};
enum { REGISTRAR_COUNT = 4, KDE_VIEWER_INDEX = REGISTRAR_COUNT };
static uint watcher_ids[G_N_ELEMENTS(WATCHED_NAMES)] = { 0 };
static bool bus_name_present[G_N_ELEMENTS(WATCHED_NAMES)] = { false };
static GDBusConnection *session_bus;
static bool watcher_request_pending;
static guint watcher_retry_id;
static guint watcher_retry_delay;
#endif

/* Keep source-tree use possible when the optional schema is not installed. */
static void settings_changed(GSettings *settings, const char *key, gpointer unused)
{
	if (g_str_equal(key, INNER_MENU_KEY))
		gtk_module_notify_menu_state();
}

G_GNUC_INTERNAL GSettings *appmenu_settings(void)
{
	static GSettings *settings;
	static gboolean initialized;
	if (!initialized)
	{
		initialized = TRUE;
		GSettingsSchemaSource *source = g_settings_schema_source_get_default();
		GSettingsSchema *schema = source != NULL ?
		    g_settings_schema_source_lookup(source, UNITY_GTK_MODULE_SCHEMA, TRUE) : NULL;
		if (schema != NULL)
		{
			settings = g_settings_new_full(schema, NULL, NULL);
			g_settings_schema_unref(schema);
			g_signal_connect(settings, "changed", G_CALLBACK(settings_changed), NULL);
		}
	}
	return settings;
}

static bool is_true(const char *value)
{
	return value != NULL && value[0] != '\0' && g_ascii_strcasecmp(value, "0") != 0 &&
	       g_ascii_strcasecmp(value, "no") != 0 && g_ascii_strcasecmp(value, "off") != 0 &&
	       g_ascii_strcasecmp(value, "false") != 0;
}

G_GNUC_INTERNAL bool gtk_module_should_run()
{
	const char *proxy          = g_getenv("UBUNTU_MENUPROXY");
	bool is_platform_supported = false;
	bool is_program_supported  = false;
	bool should_run            = false;
	static bool run_once       = true;
#if GTK_MAJOR_VERSION >= 3
	GdkDisplay *display = gdk_display_get_default();
	if (display != NULL && GDK_IS_X11_DISPLAY(display))
		is_platform_supported = true;
	else if (display != NULL && GDK_IS_WAYLAND_DISPLAY(display))
	{
		GSettings *settings = appmenu_settings();
		is_platform_supported = settings == NULL ||
		    g_settings_get_boolean(settings, RUN_ON_WAYLAND);
	}
	else
		is_platform_supported = false;
#else
	is_platform_supported = true;
#endif
	is_program_supported =
	    (proxy == NULL || is_true(proxy)) && !is_blacklisted(g_get_prgname());
	should_run = is_program_supported && is_platform_supported && run_once;
	run_once   = !(is_program_supported && is_platform_supported);
	return should_run;
}

/* KDE only listens for ItemActivationRequested while its viewer is registered.
 * Keep this separate from registrar availability and menubar visibility. */
G_GNUC_INTERNAL bool appmenu_mnemonic_receiver_present(void)
{
#if (GTK_MAJOR_VERSION < 3) || defined(GDK_WINDOWING_WAYLAND) || defined(GDK_WINDOWING_X11)
	return bus_name_present[KDE_VIEWER_INDEX];
#else
	return false;
#endif
}

G_GNUC_INTERNAL bool appmenu_registrar_present(void)
{
#if (GTK_MAJOR_VERSION < 3) || defined(GDK_WINDOWING_WAYLAND) || defined(GDK_WINDOWING_X11)
	for (int i = 0; i < REGISTRAR_COUNT; i++)
		if (bus_name_present[i])
			return true;
#endif
	return false;
}

G_GNUC_INTERNAL bool gtk_widget_shell_shows_menubar(GtkWidget *widget)
{
	GSettings *module_settings = appmenu_settings();
	if (module_settings != NULL && g_settings_get_boolean(module_settings, INNER_MENU_KEY))
		return false;
#if (GTK_MAJOR_VERSION < 3) || defined(GDK_WINDOWING_WAYLAND) || defined(GDK_WINDOWING_X11)
	if (appmenu_registrar_present())
		return true;
#ifdef GDK_WINDOWING_WAYLAND
	if (org_kde_kwin_appmenu_manager != NULL)
		return true;
#endif
#endif
	GtkSettings *settings;
	GParamSpec *pspec;
	gboolean shell_shows_menubar;

	g_return_val_if_fail(GTK_IS_WIDGET(widget), false);

	settings = gtk_widget_get_settings(widget);

	g_return_val_if_fail(GTK_IS_SETTINGS(settings), false);

	pspec =
	    g_object_class_find_property(G_OBJECT_GET_CLASS(settings), "gtk-shell-shows-menubar");

	if (pspec == NULL)
		return false;

	g_return_val_if_fail(pspec->value_type == G_TYPE_BOOLEAN, false);

	g_object_get(settings, "gtk-shell-shows-menubar", &shell_shows_menubar, NULL);

	return shell_shows_menubar;
}
static void gtk_settings_handle_gtk_shell_shows_menubar(GObject *object, GParamSpec *pspec,
                                                        gpointer user_data)
{
	gtk_widget_queue_resize(user_data);
}
G_GNUC_INTERNAL void gtk_widget_connect_settings(GtkWidget *widget)
{
	GtkSettings *settings = gtk_widget_get_settings(widget);
	g_signal_connect(settings,
	                 "notify::gtk-shell-shows-menubar",
	                 G_CALLBACK(gtk_settings_handle_gtk_shell_shows_menubar),
	                 widget);
}

G_GNUC_INTERNAL void gtk_widget_disconnect_settings(GtkWidget *widget)
{
	GtkSettings *settings = gtk_widget_get_settings(widget);
	if (settings != NULL)
		g_signal_handlers_disconnect_by_func(settings, gtk_settings_handle_gtk_shell_shows_menubar, widget);
}

#if (GTK_MAJOR_VERSION < 3) || defined(GDK_WINDOWING_WAYLAND) || defined(GDK_WINDOWING_X11)
static void resize_menu_bar(GtkWidget *widget, gpointer user_data)
{
	(void)user_data;
	if (GTK_IS_MENU_BAR(widget))
		gtk_widget_queue_resize(widget);
	else if (GTK_IS_CONTAINER(widget))
		gtk_container_forall(GTK_CONTAINER(widget), resize_menu_bar, NULL);
}

G_GNUC_INTERNAL void gtk_module_notify_menu_state(void)
{
	/* Keep GTK's own shell setting intact. GtkApplicationWindow otherwise
	 * stops constructing its menubar, removing its mnemonic targets as well.
	 * Our size hooks hide bars using the module's registrar/Wayland state. */
	GList *windows = gtk_window_list_toplevels();
	for (GList *iter = windows; iter != NULL; iter = iter->next)
		resize_menu_bar(iter->data, NULL);
	g_list_free(windows);
}

static void schedule_watcher_retry(void);

G_GNUC_INTERNAL const gchar *appmenu_bus_name(void)
{
	return session_bus != NULL ? g_dbus_connection_get_unique_name(session_bus) : NULL;
}

static void clear_name_watchers(void);

/* A vanished notification is not repeated for names already absent. */
static void on_bus_closed(GDBusConnection *connection, gboolean remote_peer_vanished,
                          GError *error, gpointer unused)
{
	if (connection != session_bus)
		return;
	clear_name_watchers();
	schedule_watcher_retry();
}

static void clear_name_watchers(void)
{
	for (guint i = 0; i < G_N_ELEMENTS(WATCHED_NAMES); i++)
	{
		if (watcher_ids[i] != 0)
			g_bus_unwatch_name(watcher_ids[i]);
		watcher_ids[i] = 0;
		bus_name_present[i] = false;
	}
	g_signal_handlers_disconnect_by_func(session_bus, on_bus_closed, NULL);
	g_clear_object(&session_bus);
	appmenu_bus_changed();
	gtk_module_notify_menu_state();
}

static void on_name_appeared(GDBusConnection *connection, const char *name, const char *name_owner,
                             gpointer user_data)
{
	g_debug("Name %s on the session bus is owned by %s", name, name_owner);

	int index = GPOINTER_TO_INT(user_data);
	bus_name_present[index] = true;
	if (index < REGISTRAR_COUNT)
		gtk_module_notify_menu_state();
}

static void on_name_vanished(GDBusConnection *connection, const char *name, gpointer user_data)
{
	g_debug("Name %s does not exist on the session bus", name);

	int index = GPOINTER_TO_INT(user_data);
	bus_name_present[index] = false;
	if (index < REGISTRAR_COUNT)
		gtk_module_notify_menu_state();
}

static gboolean retry_name_watchers(gpointer unused)
{
	watcher_retry_id = 0;
	watch_registrar_dbus();
	return G_SOURCE_REMOVE;
}

static void schedule_watcher_retry(void)
{
	if (watcher_retry_id == 0)
	{
		guint delay = MAX(watcher_retry_delay, 1);
		watcher_retry_delay = MIN(delay * 2, 30);
		watcher_retry_id = g_timeout_add_seconds(delay, retry_name_watchers, NULL);
	}
}

static void watcher_bus_ready(GObject *source, GAsyncResult *result, gpointer unused)
{
	GError *error = NULL;
	GDBusConnection *connection = g_bus_get_finish(result, &error);
	watcher_request_pending = false;
	/* Skip cached closed connections, then recheck in case closure raced the hookup. */
	if (connection != NULL && !g_dbus_connection_is_closed(connection))
		g_signal_connect(connection, "closed", G_CALLBACK(on_bus_closed), NULL);
	if (connection == NULL || g_dbus_connection_is_closed(connection))
	{
		g_debug("Unable to connect appmenu name watchers: %s",
		        error != NULL ? error->message : "connection closed");
		schedule_watcher_retry();
	}
	else
	{
		watcher_retry_delay = 0;
		for (guint i = 0; i < G_N_ELEMENTS(WATCHED_NAMES); i++)
			watcher_ids[i] = g_bus_watch_name_on_connection(connection, WATCHED_NAMES[i],
			    G_BUS_NAME_WATCHER_FLAGS_NONE, on_name_appeared, on_name_vanished,
			    GUINT_TO_POINTER(i), NULL);
		session_bus = g_steal_pointer(&connection);
		appmenu_bus_changed();
	}
	g_clear_object(&connection);
	g_clear_error(&error);
}
#endif

G_GNUC_INTERNAL void watch_registrar_dbus(void)
{
#if (GTK_MAJOR_VERSION < 3) || defined(GDK_WINDOWING_WAYLAND) || defined(GDK_WINDOWING_X11)
	/* Register only after acquiring a connection: a failed g_bus_watch_name()
	 * lookup can otherwise leave nonzero IDs that never start watching. */
	if (session_bus != NULL || watcher_request_pending || watcher_retry_id != 0)
		return;
	watcher_request_pending = true;
	g_bus_get(G_BUS_TYPE_SESSION, NULL, watcher_bus_ready, NULL);
#endif
}
