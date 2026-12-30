#!/bin/sh
# Makes `std`: the standard library from ../13-compiler-pausing with the three files from `std-added`.
# Run ../13-compiler-pausing/setup.sh first. This folder uses the compiler built there.
set -e
cd "$(dirname "$0")"
from=../13-compiler-pausing
[ -x $from/blood-pausing ] && [ -d $from/std ] || { echo "Run $from/setup.sh first."; exit 1; }
[ -e std ] || cp -Rc $from/std std 2>/dev/null || cp -R $from/std std
cp std-added/rt_wait.blood std/rt/pausing_wait.blood
cp std-added/pausing_tasks.blood std/sync/pausing_tasks.blood
cp std-added/pausing_sockets.blood std/sync/pausing_sockets.blood
echo "std is ready. Run ./run.sh"
