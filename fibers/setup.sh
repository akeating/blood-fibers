#!/bin/sh
# Makes the parts that are missing, from the source of Blood 0.0.25:
#   std           a copy of the standard library in which `fork` can start fibers (std.patch and std-added)
#   blood-fibers  a compiler that adds checks to loops, so that long calculations take turns, and looks up a
#                 thread's data afresh each time, so that they can go on in another thread (compiler.patch)
# The installed `blood` does the building and is not changed. Give this script a folder with Blood's git
# repository, which it copies, or it downloads that version from GitHub.
set -e
cd "$(dirname "$0")"
[ ! -e std ] || [ ! -e blood-fibers ] || { echo "std and blood-fibers exist already. Remove one to make it again."; exit 1; }
here=$PWD
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
source=$work/blood
if [ -n "$1" ]; then git -c advice.detachedHead=false clone --quiet --branch v0.0.25 "$1" "$source"
else git -c advice.detachedHead=false clone --quiet --depth 1 --branch v0.0.25 https://github.com/anomalyco/blood.git "$source"; fi
patch --quiet -d "$source/std" -p1 < std.patch
cp std-added/rt/fiber.blood "$source/std/rt/fiber.blood"
[ -e std ] || cp -R "$source/std" std
if [ ! -e blood-fibers ]; then
  (cd "$source" && git apply "$here/compiler.patch" && blood build blood.drive.main --dev -o "$here/blood-fibers")
fi
# The compiler has a cache of its own, so it downloads the packages that `server` uses once more.
./with-checks.sh pkg fetch
echo "Ready. Run: ./with-checks.sh test tests/demo tests/long"
