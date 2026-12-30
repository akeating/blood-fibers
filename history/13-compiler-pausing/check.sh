#!/bin/bash
# Builds each program in `cases` and compares the outcome with its first line, `// expect: TEXT`.
# TEXT must appear in the compiler's message, or in what the program prints. Three run at a time.
cd "$(dirname "$0")" || exit 1
[ -x blood-pausing ] || { echo "Run ./setup.sh first."; exit 1; }
work=$(mktemp -d)
one() {
  name=$(basename "$1" .blood); dir=$work/$name; mkdir -p "$dir/demo"
  cp -Rc std "$dir/std" 2>/dev/null || cp -R std "$dir/std"
  cp workspace.blood "$dir/"
  printf 'Package {\n    name: "demo"\n    entry: "demo.main"\n}\n' > "$dir/demo/package.blood"
  cat "$1" cases/main.txt > "$dir/demo/main.blood"
  want=$(sed -n '1s|^// expect: ||p' "$1")
  got=$(tool=$PWD/with-cache.sh; cd "$dir" && "$tool" build demo.main "$mode" -o ./p 2>&1 && ./p 2>&1)
  case "$got" in *"$want"*) echo "ok    $name: $want" ;; *) echo "WRONG $name: expected '$want', got:"; echo "$got" | head -5; echo "$name" >> "$work/wrong" ;; esac
}
mode=${1:---release}
for c in cases/*.blood; do
  while [ "$(jobs -rp | wc -l)" -ge 3 ]; do sleep 0.1; done
  one "$c" &
done
wait
[ ! -e "$work/wrong" ]
