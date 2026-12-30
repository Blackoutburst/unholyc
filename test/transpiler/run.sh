#!/usr/bin/env bash
set -euo pipefail

UHC=$(command -v unholyc || echo "$HOME/.local/bin/unholyc")
TESTS_DIR="$(cd "$(dirname "$0")" && pwd)"
PASS=0
FAIL=0
ERRORS=()

run_test() {
    local name="$1"
    local dir="$TESTS_DIR/$name"
    local bin="$dir/_bin"

    printf "%-20s " "$name"

    if ! "$UHC" "$dir" -o "$bin" 2>"$dir/_compile.log"; then
        echo "COMPILE FAIL"
        ERRORS+=("$name: compile failed")
        cat "$dir/_compile.log" >&2
        FAIL=$((FAIL + 1))
        return
    fi

    if ! "$bin" >"$dir/_run.log" 2>&1; then
        echo "RUNTIME FAIL"
        ERRORS+=("$name: runtime failed")
        cat "$dir/_run.log" >&2
        FAIL=$((FAIL + 1))
        rm -f "$bin"
        return
    fi

    echo "PASS"
    PASS=$((PASS + 1))
    rm -f "$bin"
}

run_test self
run_test unused
run_test semicolons
run_test lambda
run_test swizzle
run_test percent_t
run_test operators
run_test templates
run_test self_vs_it
run_test semicolons_edge
run_test lambda_edge
run_test lambda_nested
run_test loop_refs
run_test rewrites
run_test stdlib
run_test brace_styles
run_test classes
run_test class_string
run_test class_ifdef
run_test inherit
run_test headerless
run_test mixed

# Transpile-only into the source directory, twice: the second run sees the first
# run's .cc / .hh next to the sources and must neither crash nor copy them.
printf "%-20s " "same_dir_output"
SAME_DIR=$(mktemp -d)
cp "$TESTS_DIR/brace_styles/"*.uh[ch] "$SAME_DIR/"
if "$UHC" "$SAME_DIR" "$SAME_DIR" >/dev/null 2>&1 &&
   "$UHC" "$SAME_DIR" "$SAME_DIR" >/dev/null 2>&1 &&
   [ -s "$SAME_DIR/main.cc" ] && [ -s "$SAME_DIR/helpers.hh" ]; then
    echo "PASS"
    PASS=$((PASS + 1))
else
    echo "FAIL"
    ERRORS+=("same_dir_output: unholyc <dir> <same dir> failed on re-run")
    FAIL=$((FAIL + 1))
fi
rm -rf "$SAME_DIR"

# UHC_STABLE_HEADERS=1: a line added to a function body rewrites that .cc but no header;
# a new field still rewrites types.hh. Without the variable, #line stays exact.
printf "%-20s " "stable_headers"
SH_IN=$(mktemp -d); SH_OUT=$(mktemp -d)
cp "$TESTS_DIR/headerless/"* "$SH_IN/"
sh_headers() { (cd "$SH_OUT" && find . -name '*.hh' | LC_ALL=C sort | xargs cat | cksum); }
sh_edit() { sed "$1" "$SH_IN/a_shape.uhc" > "$SH_IN/tmp" && mv "$SH_IN/tmp" "$SH_IN/a_shape.uhc"; }
sh_ok=1
"$UHC" "$SH_IN" "$SH_OUT" >/dev/null 2>&1 || sh_ok=0
SH_H0=$(sh_headers); SH_C0=$(cksum < "$SH_OUT/a_shape.cc")
sh_edit 's/^        s.sides = sides$/        s.sides = 0;\
        s.sides = sides/'
UHC_STABLE_HEADERS=1 "$UHC" "$SH_IN" "$SH_OUT" >/dev/null 2>&1 || sh_ok=0
[ "$(sh_headers)" = "$SH_H0" ] || sh_ok=0
[ "$(cksum < "$SH_OUT/a_shape.cc")" != "$SH_C0" ] || sh_ok=0
"$UHC" "$SH_IN" "$SH_OUT" >/dev/null 2>&1 || sh_ok=0
[ "$(sh_headers)" != "$SH_H0" ] || sh_ok=0
sh_edit 's/^        I32 sides$/        I32 sides; I32 extra/'
UHC_STABLE_HEADERS=1 "$UHC" "$SH_IN" "$SH_OUT" >/dev/null 2>&1 || sh_ok=0
grep -q 'int extra' "$SH_OUT/__uhc/types.hh" || sh_ok=0
if [ $sh_ok = 1 ]; then
    echo "PASS"
    PASS=$((PASS + 1))
else
    echo "FAIL"
    ERRORS+=("stable_headers: wrong headers rewritten with UHC_STABLE_HEADERS=1")
    FAIL=$((FAIL + 1))
fi
rm -rf "$SH_IN" "$SH_OUT"

# -ffreestanding: the generated code (self, auto toString, swizzle, trailing lambda,
# user toString) must compile with no libc / C++ standard library headers at all.
printf "%-20s " "freestanding"
FS_DIR=$(mktemp -d)
if "$UHC" "$TESTS_DIR/freestanding" "$FS_DIR" -ffreestanding >/dev/null 2>&1 &&
   ${CXX:-c++} -std=c++17 -ffreestanding -nostdinc -nostdinc++ -fno-exceptions -fno-rtti \
       -fsyntax-only "$FS_DIR/main.cc" 2>"$TESTS_DIR/freestanding/_compile.log"; then
    echo "PASS"
    PASS=$((PASS + 1))
else
    echo "FAIL"
    ERRORS+=("freestanding: generated code needs hosted headers")
    cat "$TESTS_DIR/freestanding/_compile.log" >&2
    FAIL=$((FAIL + 1))
fi
rm -rf "$FS_DIR"

echo ""
echo "Results: $PASS passed, $FAIL failed"

if [ ${#ERRORS[@]} -gt 0 ]; then
    echo "Failed tests:"
    for e in "${ERRORS[@]}"; do
        echo "  - $e"
    done
    exit 1
fi
