#!/bin/sh
set -eu
script=$1
root=$2
export GTK_PATH=/existing GTK_IM_MODULE=fcitx GTK_MODULES=existing
XDG_SESSION_TYPE=x11
. "$script"
test "$GTK_PATH" = /existing
XDG_SESSION_TYPE=wayland
APPMENU4_DISABLE=1
. "$script"
test "$GTK_PATH" = /existing
unset APPMENU4_DISABLE
. "$script"
. "$script"
test "$GTK_PATH" = "$root:/existing"
test "$GTK_IM_MODULE" = fcitx
test "$GTK_MODULES" = existing
unset GTK_PATH
GTK_IM_MODULE=ibus
. "$script"
test "$GTK_PATH" = "$root"
test "$GTK_IM_MODULE" = ibus
