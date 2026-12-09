#!/bin/bash
# Lantern Bearer - Knulli port launcher
GAMEDIR="$(cd "$(dirname "$0")/lanternbearer" && pwd)"
cd "$GAMEDIR" || exit 1
chmod +x ./lanternbearer
./lanternbearer > "$GAMEDIR/log.txt" 2>&1
