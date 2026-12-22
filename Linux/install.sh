#!/bin/bash
# Installs what build.sh has built. Only uses /usr/local, /etc and /var, which are writable and survive updates on Bazzite.
#   sudo Linux/install.sh [--config FILE]    FILE: config.json of the Windows version, from C:\ProgramData\LGTV Companion
#   sudo Linux/install.sh --uninstall        the configuration in /var/lib/lgtv-companion is kept
set -euo pipefail
DIR=$(dirname "$(realpath "$0")")
DATA=/var/lib/lgtv-companion
HOOK=/etc/NetworkManager/dispatcher.d/pre-down.d/50-lgtv-companion
UNIT=/etc/systemd/system/lgtv-companion.service
BIN=/usr/local/bin
MENU=/usr/local/share/applications/lgtv-companion.desktop
ICON=/usr/local/share/icons/hicolor/64x64/apps/lgtv-companion.png

[ "$(id -u)" = 0 ] || { echo "Run this with sudo." >&2; exit 1; }
[ -z "${CONTAINER_ID:-}" ] || { echo "Run this on the system itself, not in a distrobox." >&2; exit 1; }

if [ "${1:-}" = --uninstall ]; then
	systemctl disable --now lgtv-companion.service || true
	rm -f "$UNIT" "$HOOK" "$BIN/lgtv-companiond" "$BIN/lgtvcli" "$BIN/lgtv-companion" "$MENU" "$ICON"
	systemctl daemon-reload
	echo "Removed. The configuration is still in $DATA."
	exit 0
fi

CONFIG=
if [ "${1:-}" = --config ]; then
	CONFIG=${2:?--config needs a file}
	[ -r "$CONFIG" ] || { echo "Cannot read $CONFIG" >&2; exit 1; }
elif [ $# -gt 0 ]; then
	echo "Unknown option $1" >&2; exit 2
fi
[ -x "$DIR/build/lgtv-companiond" ] && [ -x "$DIR/build/lgtvcli" ] && [ -x "$DIR/build/lgtv-companion" ] || { echo "Run Linux/build.sh first (without sudo)." >&2; exit 1; }

# The group of the user who installs may use the daemon and read the configuration, which holds the pairing key of the TV
GROUP=${SUDO_GID:-0}
[ -z "${PKEXEC_UID:-}" ] || GROUP=$(id -g "$PKEXEC_UID")
install -d -m 2750 -o root -g "$GROUP" "$DATA"
if [ -n "$CONFIG" ]; then
	[ ! -e "$DATA/config.json" ] || cp -p "$DATA/config.json" "$DATA/config.json.bak"
	install -m 0640 -o root -g "$GROUP" "$CONFIG" "$DATA/config.json"
fi

install -d "$BIN" "$(dirname "$HOOK")" "$(dirname "$MENU")" "$(dirname "$ICON")"
install -m 0755 -o root -g root "$DIR/build/lgtv-companiond" "$DIR/build/lgtvcli" "$DIR/build/lgtv-companion" "$BIN"
install -m 0755 -o root -g root "$DIR/packaging/50-lgtv-companion" "$HOOK"
install -m 0644 -o root -g root "$DIR/packaging/lgtv-companion.service" "$UNIT"
install -m 0644 -o root -g root "$DIR/packaging/lgtv-companion.desktop" "$MENU"
install -m 0644 -o root -g root "$DIR/packaging/lgtv-companion.png" "$ICON"
if command -v restorecon >/dev/null; then
	restorecon -RF "$BIN/lgtv-companiond" "$BIN/lgtvcli" "$BIN/lgtv-companion" "$MENU" "$ICON" "$HOOK" "$UNIT" "$DATA" || true
fi
systemctl daemon-reload
systemctl enable lgtv-companion.service
systemctl restart lgtv-companion.service

if [ -e "$DATA/config.json" ]; then
	echo 'Installed. Open "LGTV Companion" from the application menu, or check it with: lgtvcli -status'
else
	echo 'Installed. Now open "LGTV Companion" from the application menu and add your TV.'
fi
