#!/bin/sh
# Builds `shop`, `site` and `chat` in the three versions that the scripts here compare:
#   standard  Blood 0.0.25 as released, in versions/standard
#   raised    the same with a limit of 4096 tasks at once instead of 256 (raised-limit.patch), in versions/raised
#   modified  the `std` and the compiler of ../.., in ../shop/rel, ../site/rel and ../chat/rel
# Run ../../setup.sh first. The installed `blood` must be 0.0.25 and is not changed. Give this script a folder with Blood's
# git repository, or it downloads that version from GitHub. The copy goes to a temporary folder, which it does not remove.
set -e
cd "$(dirname "$0")"
[ ! -e versions ] || { echo "The folder versions exists already. Remove it to make it again."; exit 1; }
[ -x ../../blood-fibers ] || { echo "Run ../../setup.sh first."; exit 1; }
source=$(mktemp -d)/blood
if [ -n "$1" ]; then git -c advice.detachedHead=false clone --quiet --branch v0.0.25 "$1" "$source"
else git -c advice.detachedHead=false clone --quiet --depth 1 --branch v0.0.25 https://github.com/anomalyco/blood.git "$source"; fi
for v in standard raised; do
  mkdir -p versions/$v/shop versions/$v/site versions/$v/chat versions/$v/act
  cp ../act/*.blood versions/$v/act/
  members='"shop", "site", "act", "chat"'
  if [ $v = raised ]; then
    cp -R "$source/std" versions/raised/std
    patch --quiet -d versions/raised/std -p1 < raised-limit.patch
    members='"std", "shop", "site", "act", "chat"'
  fi
  sed "s/members: .*/members: [$members]/" ../../workspace.blood > versions/$v/workspace.blood
  cp ../../package.lock versions/$v/
  for p in shop site chat; do
    cp ../$p/package.blood versions/$v/$p/
    if [ $p = site ]; then cp ../site/pages.blood ../site/outside.blood versions/$v/site/; fi
    if [ $p = chat ]; then cp ../chat/protocol.blood ../chat/actors.blood ../chat/event_loop.blood ../chat/shared.blood versions/$v/chat/; fi
    # The released `std` has no FiberTasks. These versions are always started with `pool`, `site` also with `split`, or `chat` with `loop` or `shared-pool`.
    sed 's/std\.tasks\.FiberTasks/std.tasks.PoolTasks/' ../$p/main.blood > versions/$v/$p/main.blood
  done
  (cd versions/$v && blood pkg fetch && for p in shop site chat; do blood build $p.main --release -o ./$p/rel; done)
done
(cd ../.. && for p in shop site chat; do ./with-checks.sh build $p.main --release -o ./benchmarks/$p/rel; done)
echo "Ready. For one run: python3 site.py typical modified one 1000 8 2 1000"
