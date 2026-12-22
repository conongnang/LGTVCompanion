#!/bin/bash
# Builds the Linux version in a container, so that nothing needs to be installed on the (immutable) system.
#   build.sh        build into Linux/build
#   build.sh test   build and run the tests, each in its own container as they need fixed network ports
#   build.sh test-network       build and test a suspend with the real NetworkManager
#   build.sh appimage VERSION   build and package as Linux/build/LGTV_Companion-VERSION-x86_64.AppImage
set -euo pipefail
ROOT=$(dirname "$(dirname "$(realpath "$0")")")
PODMAN=(podman)
[ -n "${CONTAINER_ID:-}" ] && command -v distrobox-host-exec >/dev/null && PODMAN=(distrobox-host-exec podman)
RUN=("${PODMAN[@]}" run --rm --security-opt label=disable -v "$ROOT:/src" -w /src -e PYTHONDONTWRITEBYTECODE=1 lgtvc-build)

"${PODMAN[@]}" build -q -t lgtvc-build -f "$ROOT/Linux/Containerfile" "$ROOT/Linux" >/dev/null
"${RUN[@]}" sh -c 'cmake -S Linux -B Linux/build -G Ninja >/dev/null && ninja -C Linux/build'

if [ "${1:-}" = test ]; then
	export LC_ALL=C
	"${RUN[@]}" python3 Linux/tests/test_daemon.py --list | tr -d '\r' | xargs -P 6 -I{} sh -c \
		'out=$("$@" 2>&1) && echo "ok      {}" || { echo "FAILED  {}"; echo "$out"; exit 1; }' sh "${RUN[@]}" timeout 60 Linux/tests/run.sh {}
fi

if [ "${1:-}" = appimage ]; then
	"${PODMAN[@]}" build -q -t lgtvc-appimage -f "$ROOT/Linux/appimage/Containerfile" "$ROOT/Linux/appimage" >/dev/null
	RUN[-1]=lgtvc-appimage
	"${RUN[@]}" sh Linux/appimage/package.sh "${2:?version}"
fi

if [ "${1:-}" = test-network ]; then
	"${PODMAN[@]}" build -q -t lgtvc-network -f "$ROOT/Linux/tests/network/Containerfile" "$ROOT/Linux/tests/network" >/dev/null
	for persistent in 0 1; do
		(
			name=$("${PODMAN[@]}" run -d --rm --systemd=always --privileged -v "$ROOT:/src:ro" lgtvc-network | tr -d '\r')
			trap '"${PODMAN[@]}" stop -t 2 "$name" >/dev/null' EXIT
			sleep 3
			"${PODMAN[@]}" exec -e PERSISTENT=$persistent -e PYTHONDONTWRITEBYTECODE=1 "$name" timeout 100 python3 /src/Linux/tests/network/test.py 2>&1 | sed "s/^/[connection $persistent] /"
		) &
		jobs+=($!)
	done
	for job in "${jobs[@]}"; do wait "$job"; done
fi
