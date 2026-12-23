#!/bin/sh
# Pobiera Wren 0.4.0 (przypięty commit) i buduje cache/wren/libwren.a.
# Nic z Wrena nie leży w repozytorium hpm — zero third_party.
set -eu
cd "$(dirname "$0")/.."
PIN=4a18fc489f9ea3d253b20dd40f4cdad0d6bb40eb
DIR=cache/wren
[ -f "$DIR/libwren.a" ] && [ "$(cat "$DIR/.pin" 2>/dev/null)" = "$PIN" ] && exit 0
rm -rf "$DIR"
mkdir -p "$DIR/obj"
git -c advice.detachedHead=false clone -q --depth 1 --branch 0.4.0 https://github.com/wren-lang/wren.git "$DIR/src-tree"
[ "$(git -C "$DIR/src-tree" rev-parse HEAD)" = "$PIN" ] || { echo "fetch-wren: unexpected commit" >&2; exit 1; }
mv "$DIR/src-tree/src" "$DIR/src"
rm -rf "$DIR/src-tree"
for f in "$DIR"/src/vm/*.c; do
    ${CC:-cc} -O2 -w -std=gnu11 -DWREN_OPT_META=0 -DWREN_OPT_RANDOM=0 \
        -I"$DIR/src/include" -I"$DIR/src/vm" -I"$DIR/src/optional" \
        -c "$f" -o "$DIR/obj/$(basename "$f" .c).o"
done
${AR:-ar} rcs "$DIR/libwren.a" "$DIR"/obj/*.o
echo "$PIN" > "$DIR/.pin"
