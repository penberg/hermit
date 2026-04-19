#!/usr/bin/env bash
#
# fuzz runner:
#   Generates random Emerald programs and checks they compile+run via ec.
#
# Usage:
#   ./testing/fuzz/run.sh [iterations]
#   ./testing/fuzz/run.sh [iterations] [seed]
#
# Environment overrides:
#   ITERATIONS, SEED

set -euo pipefail

if [ -t 1 ] && [ -z "${NO_COLOR:-}" ]; then
	RED='\033[31m'
	GREEN='\033[32m'
	BLUE='\033[34m'
	BOLD='\033[1m'
	RESET='\033[0m'
else
	RED=''
	GREEN=''
	BLUE=''
	BOLD=''
	RESET=''
fi

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_ROOT="$(dirname "$(dirname "$SCRIPT_DIR")")"

ITERATIONS="${1:-${ITERATIONS:-100}}"
SEED="${2:-${SEED:-}}"

EC="$PROJECT_ROOT/ec/ec"
FUZZGEN="$SCRIPT_DIR/fuzz.py"

if ! command -v python3 >/dev/null 2>&1; then
	echo "error: python3 is required for fuzz" >&2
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

printf "%b============================================================%b\n" "${BOLD}${BLUE}" "$RESET"
printf "%b>>> FUZZ (%s iterations, seed %s) <<<%b\n" "${BOLD}${BLUE}" "$ITERATIONS" "$SEED" "$RESET"
printf "%b============================================================%b\n\n" "${BOLD}${BLUE}" "$RESET"

for i in $(seq 0 $((ITERATIONS - 1))); do
	case_seed=$((SEED + i))
	src="$tmpdir/case_$i.em"
	exe="$tmpdir/case_$i.out"
	case_max_functions="$(derive_max_functions "$case_seed")"
	case_max_statements="$(derive_max_statements "$case_seed")"

	python3 "$FUZZGEN" \
		--seed "$case_seed" \
		--max-functions "$case_max_functions" \
		--max-statements "$case_max_statements" \
		-o "$src"

	if ! "$EC" --build "$src" -o "$exe" >/dev/null 2>&1; then
		printf "%bFAIL%b compile error at iteration=%d seed=%d\n" "${BOLD}${RED}" "$RESET" "$i" "$case_seed"
		echo "Reproduce:"
		echo "  python3 testing/fuzz/fuzz.py --seed $case_seed --max-functions $case_max_functions --max-statements $case_max_statements -o /tmp/repro.em"
		echo "  ec/ec --build /tmp/repro.em -o /tmp/repro.out"
		echo "Failing source: $src"
		cat "$src"
		exit 1
	fi

	if ! "$exe" >/dev/null 2>&1; then
		printf "%bFAIL%b runtime error at iteration=%d seed=%d\n" "${BOLD}${RED}" "$RESET" "$i" "$case_seed"
		echo "Reproduce:"
		echo "  python3 testing/fuzz/fuzz.py --seed $case_seed --max-functions $case_max_functions --max-statements $case_max_statements -o /tmp/repro.em"
		echo "  ec/ec --build /tmp/repro.em -o /tmp/repro.out"
		echo "  /tmp/repro.out"
		echo "Failing source: $src"
		cat "$src"
		exit 1
	fi

	printf "%bPASS%b %d/%d seed=%d\r" "$GREEN" "$RESET" "$((i + 1))" "$ITERATIONS" "$case_seed"
done

echo
echo
printf "%bOK%b %s passed, 0 failed\n" "${BOLD}${GREEN}" "$RESET" "$ITERATIONS"
