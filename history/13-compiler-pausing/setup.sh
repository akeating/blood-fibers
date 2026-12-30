#!/bin/sh
# Builds `blood-pausing`, Blood 0.0.25's compiler with `pausing.patch`, and makes `std`, its standard
# library with the same patch. The installed `blood` does the building and is not changed.
# Give it a folder with Blood's source, which it copies, or it downloads that version from GitHub.
set -e
cd "$(dirname "$0")"
[ ! -e std ] && [ ! -e blood-pausing ] || { echo "std or blood-pausing exists already. Remove both to start again."; exit 1; }
here=$PWD
work=$(mktemp -d)
trap 'rm -rf "${work:?}"' EXIT
source=$work/blood
if [ -n "$1" ]; then git -c advice.detachedHead=false clone --quiet --branch v0.0.25 "$1" "$source"
else git -c advice.detachedHead=false clone --quiet --depth 1 --branch v0.0.25 https://github.com/anomalyco/blood.git "$source"; fi
cd "$source"
git apply "$here/pausing.patch"
blood build blood.drive.main --dev -o "$here/blood-pausing"
cp -R std "$here/std"
echo "Ready. Run ./run.sh or ./check.sh"
