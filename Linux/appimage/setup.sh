#!/bin/sh
# Runs install.sh as root. Root cannot read a mounted AppImage, so a copy is made first.
# The AppImage itself is installed as the settings window, so that the menu entry does not depend on the downloaded file.
set -eu
HERE=$(dirname "$(readlink -f "$0")")
COPY=$(mktemp -d "${TMPDIR:-/tmp}/lgtv-companion.XXXXXX")
trap 'rm -r "$COPY"' EXIT
mkdir "$COPY/build"
cp "$HERE/install.sh" "$COPY/"
cp -r "$HERE/packaging" "$COPY/"
if [ "${1:-}" != --uninstall ]; then
	[ -n "${APPIMAGE:-}" ] || { echo "This only works from the AppImage." >&2; exit 1; }
	cp "$HERE/../../bin/lgtv-companiond" "$HERE/../../bin/lgtvcli" "$COPY/build/"
	cp "$APPIMAGE" "$COPY/build/lgtv-companion"
	chmod 755 "$COPY"/build/*
fi
pkexec /bin/bash "$COPY/install.sh" "$@"
