#!/bin/sh
# All of it is read before any of it runs: an update may put another launch.sh in its place meanwhile.

# Every file of the list $3 from the folder $1 to here, and what was here to the folder $2. By renaming, so nothing is written twice; and once more
# from the start if the battery ended in the middle: what is done already is no longer in $1. This script alone is never away, not for a moment, or
# nobody could go on: it is copied.
change() {
	while read -r file; do
		[ -f "$1/$file" ] || continue
		if [ -f "$file" ] && [ ! -f "$2/$file" ]; then
			mkdir -p "$2/$(dirname "$file")"
			if [ "$file" = launch.sh ]; then
				cp "$file" "$2/copy"
				mv "$2/copy" "$2/$file"
			else
				mv "$file" "$2/$file"
			fi
		fi
		mkdir -p "$(dirname "$file")"
		mv "$1/$file" "$file"
	done <"$3"
}

# A newer version that the app has fetched (features/update). What was here stays in .before until the app says that the new one runs.
put_new_in_place() {
	[ -f .next/files ] || return
	mkdir -p .before
	cp .next/version .before/
	cat .next/files >>.before/files # one that was put here and has not been let go yet may have others
	change .next .before .before/files
	rm -rf .next
	sync
}

# It has not got that far: the one before again, and the app says so.
take_back() {
	touch .before/taking
	cp .before/version .refused
	rm -f .refused.said
	change .before .taken .before/files
	rm -f .before/files .before/taking
	rm -rf .before .taken
	sync
}

run() {
	./helitone.elf "$@" >"${LOGS_PATH:-/tmp}/helitone.txt" 2>&1
	status=$?
	# What it changes in the device nx-bridge puts back, also when the app has died. This one is its own.
	[ $status -eq 0 ] || [ $status -eq 75 ] || ./helitone.elf --tidy-up
	return $status
}

main() {
	cd "$(dirname "$0")" || exit 1
	mkdir -p /mnt/SDCARD/Music
	while :; do
		[ ! -f .before/taking ] || take_back # the battery ended meanwhile
		[ -f .before/files ] || rm -rf .before .taken # left of a change that was over
		put_new_in_place
		run "$@"
		status=$?
		if [ $status -eq 75 ]; then # it is to begin again
			continue
		elif [ $status -ne 0 ] && [ -f .before/files ]; then
			take_back
		else
			exit $status
		fi
	done
}

main "$@"
exit
