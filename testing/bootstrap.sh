#!/usr/bin/env bash
#
# Self-hosting check for the hermit compiler.
#
# hc, the bootstrap compiler written in C, builds hermit from its Hermit
# sources (stage 1). This script has stage 1 build itself (stage 2), and
# stage 2 build itself again (stage 3), and checks that:
#
#   - hc and every stage generate byte-identical C for the hermit sources,
#     so the port and the bootstrap compiler agree on a large program, and
#   - stages 2 and 3 are the same, so the compiler has reached a fixed point.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_ROOT="$(dirname "$SCRIPT_DIR")"
MAIN="$PROJECT_ROOT/hermit/main.hm"

make -s -C "$PROJECT_ROOT" hermit

tmpdir="$(mktemp -d)"
trap 'rm -rf "$tmpdir"' EXIT

export HERMIT_PRELUDE="$PROJECT_ROOT/prelude"
export HERMIT_STD="$PROJECT_ROOT/std"

"$PROJECT_ROOT/hc/hc" -E "$MAIN" > "$tmpdir/stage0.c"
"$PROJECT_ROOT/hermit/hermit" build -E "$MAIN" > "$tmpdir/stage1.c"
"$PROJECT_ROOT/hermit/hermit" build "$MAIN" -o "$tmpdir/hermit2"
"$tmpdir/hermit2" build -E "$MAIN" > "$tmpdir/stage2.c"
"$tmpdir/hermit2" build "$MAIN" -o "$tmpdir/hermit3"
"$tmpdir/hermit3" build -E "$MAIN" > "$tmpdir/stage3.c"

fail() {
	echo "FAIL bootstrap: $1" >&2
	exit 1
}

cmp -s "$tmpdir/stage0.c" "$tmpdir/stage1.c" || fail "hc and hermit generate different C for the hermit sources"
cmp -s "$tmpdir/stage1.c" "$tmpdir/stage2.c" || fail "stage 1 and stage 2 generate different C"
cmp -s "$tmpdir/stage2.c" "$tmpdir/stage3.c" || fail "stage 2 and stage 3 generate different C"
cmp -s "$tmpdir/hermit2" "$tmpdir/hermit3" || fail "stage 2 and stage 3 binaries differ"

lines="$(wc -l < "$tmpdir/stage1.c" | tr -d '[:space:]')"
echo "OK bootstrap: hermit compiles itself to a fixed point ($lines lines of C)"
