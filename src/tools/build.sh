#!/bin/sh
# build.sh <DDRSEU executable> <work folder>  ->  <work folder>/ddrs.wasm
# Translates the program (armrecomp.py), adds placeholders for imports not written yet,
# compiles everything with clang for WebAssembly and links it.
set -e
EXE="$1"; W="$2"; HERE="$(cd "$(dirname "$0")/.." && pwd)"
mkdir -p "$W/gen" "$W/obj"
python3 "$HERE/tools/armrecomp.py" "$EXE" "$W/gen"
python3 "$HERE/tools/glgen.py" "$W/gen/imports.h" > "$W/gen/gl_calls.c"
python3 "$HERE/tools/stubs.py" "$W/gen/imports.h" "$HERE/rt" "$W/gen/gl_calls.c" > "$W/gen/stubs.c"
CF="--target=wasm32 -O2 -w -fno-builtin-printf -I$HERE/rt -I$W/gen -ffreestanding -fno-stack-protector -mbulk-memory"
pids=""
for f in "$W"/gen/*.c "$HERE"/rt/*.c; do
  o="$W/obj/$(basename "$f" .c).o"
  # rebuild when the source or a header changed (compared by content: some folders keep no reliable file times)
  sig="$W/obj/$(basename "$f" .c).sig"
  cat "$f" "$HERE"/rt/*.h > "$sig.new"
  if [ ! -f "$o" ] || ! cmp -s "$sig.new" "$sig"; then
    (clang $CF -c "$f" -o "$o" && mv "$sig.new" "$sig") &
    pids="$pids $!"
  fi
done
for p in $pids; do wait $p; done
wasm-ld --no-entry --allow-undefined --export-dynamic -z stack-size=8388608 --initial-memory=268435456 --max-memory=1073741824 \
  -o "$W/ddrs.wasm" "$W"/obj/*.o
ls -la "$W/ddrs.wasm"
