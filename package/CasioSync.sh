#!/bin/sh
# Launcher for CasioSync (App Center). The app lives in the CasioSync folder next to this script.
DIR="$(cd "$(dirname "$0")" && pwd)/CasioSync"
cd "$DIR" || exit 1
chmod +x ./casio-sync 2>/dev/null
./casio-sync > "$DIR/log.txt" 2>&1
sync
