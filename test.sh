#!/bin/sh
# Nested test inside your current desktop - no logout needed.
# (Run from the project folder after building: ./test.sh)
#
WD="./"
[ -d "$1" ] && WD="$1"

Xephyr :2 -screen 1560x720 &
sleep 1
DISPLAY=:2 "${WD}/build/BeMore"
kill %1
