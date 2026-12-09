#!/bin/sh
# Lantern Bearer - stock TrimUI OS launcher (Apps folder)
cd "$(dirname "$0")" || exit 1
export LD_LIBRARY_PATH="/usr/trimui/lib:/usr/lib:$LD_LIBRARY_PATH"
chmod +x ./lanternbearer
./lanternbearer > log.txt 2>&1
