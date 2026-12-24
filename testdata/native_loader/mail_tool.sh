#!/bin/sh
# Stands for the tools of the desktop in the test of mapi32.dll: writes down what it was started with, and what is in the files.
[ "${0##*/}" = gdbus ] && exit 1
log=${0%/*}/mail.log
{
	echo "${0##*/}"
	previous=
	for argument; do
		[ "$previous" = --attach ] && echo "${argument##*/}=$(cat "$argument")" || echo "$argument"
		previous=$argument
	done
	echo end
} >"$log.partial"
mv "$log.partial" "$log"
