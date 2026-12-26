#!/bin/sh
set -eu
log=$(mktemp)
trap 'cat "$log"; rm -f "$log"' EXIT
module_dir=${1:-"$PWD/build"}
demo=${2:-build/demo}
GTK_PATH="$module_dir${GTK_PATH:+:$GTK_PATH}" APPMENU4_HIDE=1 G_DEBUG=fatal-criticals "$demo" --dbus >"$log" 2>&1 &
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
echo "$layout" | grep -q "'File'"
if echo "$layout" | grep -q Ignored; then exit 1; fi
id=$(echo "$layout" | sed -n "s/.*<(\([0-9]*\), {[^}]*'Example'.*/\1/p")
test -n "$id"
call Event "$id" clicked '<0>' 0
for i in $(seq 1 20); do
    sleep .05
    layout=$(call GetLayout 0 -1 '[]')
    if echo "$layout" | grep -q "'enabled': <false>"; then break; fi
done
echo "$layout" | grep -q "'enabled': <false>"
sleep .3
call GetLayout 0 -1 "[]" | grep -q Added
for i in $(seq 1 70); do
    if [ "$(grep -c "^appmenu4 bus " "$log")" -ge 2 ]; then break; fi
    sleep .05
done
old=$path
path=$(awk "/^appmenu4 bus / {print \$4}" "$log" | tail -1)
test "$path" != "$old"
call GetLayout 0 -1 "[]" | grep -q Added
wait "$pid"
grep -q '^demo activated test' "$log"
