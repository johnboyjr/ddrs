#!/bin/sh
# build-rt.sh <work folder>  ->  <work folder>/rt.wasm : the runtime (our code only, no part of the game).
# The page translates the player's own program in the browser (web/translate.js) into a second
# WebAssembly module that calls into this one and shares its memory and function table.
set -e
W="$1"; HERE="$(cd "$(dirname "$0")/.." && pwd)"
mkdir -p "$W/rtobj"
CF="--target=wasm32 -O2 -w -fno-builtin-printf -I$HERE/rt -ffreestanding -fno-stack-protector -mbulk-memory -fvisibility=default"
pids=""
for f in "$HERE"/rt/*.c; do
  o="$W/rtobj/$(basename "$f" .c).o"; sig="$W/rtobj/$(basename "$f" .c).sig"
  cat "$f" "$HERE"/rt/*.h > "$sig.new"
  if [ ! -f "$o" ] || ! cmp -s "$sig.new" "$sig"; then (clang $CF -c "$f" -o "$o" && mv "$sig.new" "$sig") & pids="$pids $!"; fi
done
for p in $pids; do wait $p; done
wasm-ld --no-entry --allow-undefined --export-dynamic --export-table --growable-table -z stack-size=8388608 \
  --initial-memory=268435456 --max-memory=1073741824 -o "$W/rt.wasm" "$W"/rtobj/*.o
ls -la "$W/rt.wasm"
