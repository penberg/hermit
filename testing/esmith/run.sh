#!/usr/bin/env bash
#
# esmith fuzz runner:
#   Generates random Emerald programs and checks they compile+run via ec.
#
# Usage:
#   ./testing/esmith/run.sh [iterations]
#   ./testing/esmith/run.sh [iterations] [seed]
#
# Environment overrides:
#   ITERATIONS, SEED

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_ROOT="$(dirname "$(dirname "$SCRIPT_DIR")")"

ITERATIONS="${1:-${ITERATIONS:-100}}"
SEED="${2:-${SEED:-}}"

EC="$PROJECT_ROOT/ec/ec"
ESMITH="$SCRIPT_DIR/esmith.py"

if ! command -v python3 >/dev/null 2>&1; then
	echo "error: python3 is required for esmith" >&2
	exit 1
fi

make -s -C "$PROJECT_ROOT/ec"

# If no seed is provided, pick a random one and print it for reproducibility.
if [ -z "$SEED" ]; then
	if [ -r /dev/urandom ]; then
		SEED="$(od -An -N4 -tu4 /dev/urandom | tr -d '[:space:]')"
	else
		SEED="$(( ($(date +%s) ^ $$ ^ (RANDOM << 16) ^ RANDOM) & 0x7fffffff ))"
	fi
fi

derive_max_functions() {
	local seed="$1"
	local mixed=$(( (seed * 1103515245 + 12345) & 0x7fffffff ))
	# 1..8 helper functions
	echo $(( 1 + (mixed % 8) ))
}

derive_max_statements() {
	local seed="$1"
	local mixed=$(( (seed * 1664525 + 1013904223) & 0x7fffffff ))
	# 1..20 statements per function
	echo $(( 1 + ((mixed >> 5) % 20) ))
}

tmpdir="$(mktemp -d)"
trap 'rm -rf "$tmpdir"' EXIT

echo "esmith: iterations=$ITERATIONS seed=$SEED (all generation knobs derived from seed)"

for i in $(seq 0 $((ITERATIONS - 1))); do
	case_seed=$((SEED + i))
	src="$tmpdir/case_$i.em"
	exe="$tmpdir/case_$i.out"
	case_max_functions="$(derive_max_functions "$case_seed")"
	case_max_statements="$(derive_max_statements "$case_seed")"

	python3 "$ESMITH" \
		--seed "$case_seed" \
		--max-functions "$case_max_functions" \
		--max-statements "$case_max_statements" \
		-o "$src"

	if ! "$EC" --build "$src" -o "$exe" >/dev/null 2>&1; then
		echo "FAIL: compile error at iteration=$i seed=$case_seed"
		echo "Reproduce:"
		echo "  python3 testing/esmith/esmith.py --seed $case_seed --max-functions $case_max_functions --max-statements $case_max_statements -o /tmp/repro.em"
		echo "  ec/ec --build /tmp/repro.em -o /tmp/repro.out"
		echo "Failing source: $src"
		cat "$src"
		exit 1
	fi

	if ! "$exe" >/dev/null 2>&1; then
		echo "FAIL: runtime error at iteration=$i seed=$case_seed"
		echo "Reproduce:"
		echo "  python3 testing/esmith/esmith.py --seed $case_seed --max-functions $case_max_functions --max-statements $case_max_statements -o /tmp/repro.em"
		echo "  ec/ec --build /tmp/repro.em -o /tmp/repro.out"
		echo "  /tmp/repro.out"
		echo "Failing source: $src"
		cat "$src"
		exit 1
	fi

	printf "PASS %d/%d seed=%d\r" "$((i + 1))" "$ITERATIONS" "$case_seed"
done

echo
echo "PASS: all $ITERATIONS esmith iterations"
