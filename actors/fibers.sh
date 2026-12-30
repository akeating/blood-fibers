#!/bin/sh
# Builds this folder on the fibers of ../fibers, in the new folder `fibers`, and runs the tests there.
# The library is the same. Only the name of the task layer in main.blood and in the tests changes.
# Run ../fibers/setup.sh first.
set -e
cd "$(dirname "$0")"
other=../fibers
[ -x $other/blood-fibers ] || { echo "Run $other/setup.sh first."; exit 1; }
[ ! -e fibers ] || { echo "The folder fibers exists already. Remove it to make it again."; exit 1; }
mkdir -p fibers/act
cp -R $other/std fibers/std
printf 'Workspace {\n    members: ["std", "act"]\n}\n' > fibers/workspace.blood
cp package.blood actors.blood fibers/act/
sed 's/else { provide { std\.tasks\.PoolTasks }/else { provide { std.tasks.FiberTasks }/' main.blood > fibers/act/main.blood
sed 's/std\.tasks\.PoolTasks/std.tasks.FiberTasks/' actors_tests.blood > fibers/act/actors_tests.blood
cd fibers
../$other/with-checks.sh build act.main --release -o ./rel
../$other/with-checks.sh test act
echo "Ready: ./fibers/rel waits fibers 1000000 1000 5 1000 4000"
