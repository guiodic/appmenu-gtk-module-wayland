#!/bin/sh
set -eu
log=$(mktemp)
trap 'if [ -n "${pid:-}" ]; then kill "$pid" 2>/dev/null || :; fi; cat "$log"; rm -f "$log"' EXIT
module_dir=${1:-"$PWD/build"}
demo=${2:-build/demo}
APPMENU4_DISABLE=0 APPMENU4_DEBUG=1 GTK_PATH="$module_dir${GTK_PATH:+:$GTK_PATH}" APPMENU4_HIDE=1 G_DEBUG=fatal-criticals "$demo" --dbus >"$log" 2>&1 &
pid=$!
for i in $(seq 1 100); do
    if grep -q '^appmenu4 bus ' "$log"; then break; fi
    sleep .05
done
read -r _ _ name path <<END
$(grep -m1 '^appmenu4 bus ' "$log")
END
call() {
    method=$1
    shift
    gdbus call --session -d "$name" -o "$path" -m "com.canonical.dbusmenu.$method" -- "$@"
}
layout=$(call GetLayout 0 -1 '[]')
echo "$layout"
echo "$layout" | grep -q "'_File'"
if echo "$layout" | grep -q Ignored; then exit 1; fi
# State changes must preserve IDs until a structural edit.
item() {
    echo "$layout" | sed -n "s/.*<(\\([0-9]*\\), {[^}]*'label': <'$1'>.*/\\1/p"
}
expect() {
    for i in $(seq 1 30); do
        layout=$(call GetLayout 0 -1 '[]')
        id=$(item "$1")
        if [ -n "$id" ] && call GetProperty "$id" "$2" | grep -Fq "<$3>"; then
            return
        fi
        sleep .03
    done
    echo "Missing $1 $2 $3" >&2
    exit 1
}
absent() {
    for i in $(seq 1 30); do
        layout=$(call GetLayout 0 -1 '[]')
        if [ -z "$(item "$1")" ]; then return; fi
        sleep .03
    done
    echo "Unexpected $1" >&2
    exit 1
}
recent=$(item Recent)
absent Loaded
call AboutToShow "$recent"
expect Loaded enabled true
call Event "$recent" opened '<0>' 0
call GetLayout "$recent" -1 '[]' | grep -q Loaded
call Event "$recent" closed '<0>' 0
absent Loaded
call Event "$recent" opened '<0>' 0
expect Loaded enabled true
call Event "$recent" closed '<0>' 0
absent Loaded
expect Save icon-name "'document-save'"
expect Save icon-visible true
expect "Blue Swatch" icon-visible true
call GetProperty "$(item "Blue Swatch")" icon-data | grep -Fq "[byte 0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a,"
call GetProperty "$(item Save)" shortcut | grep -q "'Control', 's'"
expect Print enabled false
absent Optional
absent "Run Tool"
absent Snap
absent Green
absent "Copy Selection"
if call GetLayout "$(item Commands)" -1 '[]' | grep -q separator; then exit 1; fi
call Event "$(item "Toggle Tools")" clicked '<0>' 0
expect Optional enabled false
expect "Run Tool" enabled true
expect "Tool Shortcut" enabled true
tool_layout=$(call GetLayout "$(item "Run Tool")" 0 "[]")
if echo "$tool_layout" | grep -q toggle-type; then exit 1; fi
expect Snap toggle-type "'checkmark'"
expect Snap toggle-state 0
expect Blue toggle-type "'radio'"
expect Green toggle-type "'radio'"
expect Blue toggle-state 1
expect Green toggle-state 0
snap=$(item Snap)
green=$(item Green)
call Event "$snap" clicked '<0>' 0
expect Snap toggle-state 1
call Event "$green" clicked '<0>' 0
expect Green toggle-state 1
expect Blue toggle-state 0
call Event "$(item "Reset Tools")" clicked '<0>' 0
expect Snap toggle-state 0
expect Blue toggle-state 1
expect Green toggle-state 0
test "$(item Snap)" = "$snap"
test "$(item Green)" = "$green"
call Event "$(item "Run Tool")" clicked '<0>' 0
expect "Run Tool" enabled false
absent "Tool Shortcut"
absent "Quick Print"
call GetLayout "$(item Commands)" -1 '[]' | grep -q separator
call Event "$(item "Toggle Tools")" clicked '<0>' 0
absent Optional
absent "Run Tool"
absent Snap
absent Green
absent "Copy Selection"
expect Print enabled false
call Event "$(item "Toggle Printing")" clicked '<0>' 0
expect "Quick Print" enabled true
call Event "$(item "Toggle Printing")" clicked '<0>' 0
absent "Quick Print"
call Event "$(item Undo)" clicked '<0>' 0
expect Undo enabled false
call Event "$(item Redo)" clicked '<0>' 0
expect Redo enabled false
expect Copy enabled false
expect Cut enabled false
call Event "$(item "Select All")" clicked '<0>' 0
expect Copy enabled true
expect Cut enabled true
expect "Copy Selection" enabled true
call Event "$(item Cut)" clicked '<0>' 0
expect Undo enabled true
expect Redo enabled false
expect "Select All" enabled false
call Event "$(item Undo)" clicked '<0>' 0
expect "Select All" enabled true
expect Redo enabled true
call Event "$(item Redo)" clicked '<0>' 0
expect "Select All" enabled false
call Event "$(item Undo)" clicked '<0>' 0
expect "Select All" enabled true
call Event "$(item "Select All")" clicked '<0>' 0
expect Copy enabled true
expect Grid toggle-type "'checkmark'"
expect Grid toggle-state 1
grid_id=$(item Grid)
call Event "$(item Grid)" clicked '<0>' 0
expect Grid toggle-state 0
test "$(item Grid)" = "$grid_id"
expect Medium toggle-state 1
expect Large toggle-type "'radio'"
call Event "$(item Large)" clicked '<0>' 0
expect Large toggle-state 1
expect Medium toggle-state 0
call Event "$(item Example)" clicked '<0>' 0
expect Example enabled false
expect Added enabled false
# Unmapping must close an open submenu even without a client closed event.
call Event "$(item Recent)" opened '<0>' 0
expect Loaded enabled true
# The demo checks the selection before remapping. CTest is the watchdog.
kill -USR1 "$pid"
for _ in $(seq 1 70); do
    if [ "$(grep -c "^appmenu4 bus " "$log")" -ge 2 ]; then break; fi
    sleep .05
done
old=$path
path=$(awk "/^appmenu4 bus / {print \$4}" "$log" | tail -1)
test "$path" != "$old"
if error=$(LC_ALL=C gdbus call --session -d "$name" -o "$old" \
    -m com.canonical.dbusmenu.GetLayout -- 0 0 '[]' 2>&1); then
    echo "Old menu still exported after remap" >&2
    exit 1
fi
# GLib reports UnknownMethod for an unregistered object as well as a missing method.
case "$error" in
    *GDBus.Error:org.freedesktop.DBus.Error.UnknownObject:* | \
    *GDBus.Error:org.freedesktop.DBus.Error.UnknownMethod:" Object does not exist at path "*"$old"*) ;;
    *) echo "Unexpected error checking old menu: $error" >&2; exit 1 ;;
esac
call GetLayout 0 -1 "[]" | grep -q Added
absent Loaded
# Exercise window destruction from the close callback during teardown.
call Event "$(item Recent)" opened '<0>' 0
expect Loaded enabled true
kill -USR2 "$pid"
wait "$pid"
pid=
grep -q '^demo activated test' "$log"
