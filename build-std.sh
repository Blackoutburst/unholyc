#!/bin/bash
set -e

cd "$(dirname "$0")"

OUT="out_std"
DIST="dist"

rm -rf "$OUT"
dist/bin/unholyc uhcstd "$OUT"

# Every generated .cc compiles on its own: includes are relative to each file.
mkdir -p "$OUT/obj"
find "$OUT" -name "*.cc" | while read f; do
    obj="$OUT/obj/$(echo "${f#$OUT/}" | tr '/' '_').o"
    c++ -std=c++17 -O2 -Wall -fno-exceptions -fno-rtti -c "$f" -o "$obj"
done

mkdir -p "$DIST/lib"
rm -f "$DIST/lib/libuhc.a"
ar rcs "$DIST/lib/libuhc.a" "$OUT/obj/"*.o

# Headers keep their tree: facades (uhcstd.hh, uhcio.hh, ...) at the top, the
# generated headers under uhc/ and __uhc/.
rm -rf "$DIST/include"
mkdir -p "$DIST/include"
(cd "$OUT" && find . -name "*.hh") | while read f; do
    mkdir -p "$DIST/include/$(dirname "$f")"
    cp "$OUT/$f" "$DIST/include/$f"
done

# UHC sources of the stdlib, for the language server (completion, hover and
# go-to-definition show UHC signatures and /// docs instead of generated C++)
rm -rf "$DIST/share/unholyc/src"
(cd uhcstd && find . -name "*.uhh" -o -name "*.uhc") | while read f; do
    mkdir -p "$DIST/share/unholyc/src/$(dirname "$f")"
    cp "uhcstd/$f" "$DIST/share/unholyc/src/$f"
done

rm -rf "$OUT"
echo "uhcstd -> $DIST"
