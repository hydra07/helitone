#!/bin/sh
cd "$(dirname "$0")" || exit 1

mkdir -p /mnt/SDCARD/Music
./helitone.elf "$@" >"${LOGS_PATH:-/tmp}/helitone.txt" 2>&1
status=$?

# What it changes in the device nx-bridge puts back, also when the app has died. This one is its own.
[ $status -eq 0 ] || ./helitone.elf --tidy-up
exit $status
