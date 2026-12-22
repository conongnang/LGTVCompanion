#!/bin/sh
# Inside the build container: private bus as the system bus, then the tests given as arguments (default: all)
cd "$(dirname "$0")" && exec dbus-run-session -- sh -c 'DBUS_SYSTEM_BUS_ADDRESS=$DBUS_SESSION_BUS_ADDRESS exec python3 test_daemon.py "$@"' sh "$@"
