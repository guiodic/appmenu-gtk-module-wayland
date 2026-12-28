CFLAGS += -Wall -Wextra -Wno-unused-parameter $(shell pkg-config --cflags gtk4 dbusmenu-glib-0.4 wayland-client)
LDLIBS += $(shell pkg-config --libs gtk4 dbusmenu-glib-0.4 wayland-client)
all: build/immodules/libappmenu4.so build/demo

module_dir := ../../src/gtk-4.0
build/immodules/libappmenu4.so: $(addprefix $(module_dir)/,probe.c editing.c editing.h registrar.c registrar.h export.c icons.c icons.h export.h) ../../wayland/generated/appmenu.c
	mkdir -p $(@D)
	$(CC) $(CFLAGS) -shared -fPIC -I../../wayland/generated $(filter %.c,$^) -o $@ $(LDLIBS)

build/demo: demo.c pixels.h
	mkdir -p $(@D)
	$(CC) $(CFLAGS) $< -o $@ $(LDLIBS)

.PHONY: check
check: all
	@log=$$(APPMENU4_DEBUG=1 GTK_PATH="$(CURDIR)/build$${GTK_PATH:+:$$GTK_PATH}" build/demo --smoke 2>&1) && \
	printf '%s\n' "$$log" && \
	test "$$(echo "$$log" | grep -c '^appmenu4 loaded')" = 1 && \
	test "$$(echo "$$log" | grep -c '^appmenu4 window=')" = 1 && \
	test "$$(echo "$$log" | grep -c '^appmenu4 bar ')" = 1

.PHONY: check-dbus
check-dbus: all
	dbus-run-session -- sh check.sh
