#!/usr/bin/env bash
#
# Lit-like conformance test runner for Emerald.
#
# Supported directives in test files:
#   // RUN:   command to execute
#   // CHECK: expected output line (matched in-order)
#
# Placeholders:
#   %s   test source file path
#   %S   test source directory
#   %t   temporary executable/output path
#   %T   temporary directory path
#   %ec  path to the ec compiler binary

set -euo pipefail

RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
NC='\033[0m'

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_ROOT="$(dirname "$(dirname "$SCRIPT_DIR")")"
EC="${EC:-$PROJECT_ROOT/ec/ec}"

PASSED=0
FAILED=0
SKIPPED=0
TOTAL=0

find_tests() {
	find "$SCRIPT_DIR" -type f \( -name "*.💎" -o -name "*.em" \) | sort
}

extract_directives() {
	local file="$1"
	local directive="$2"
	grep -E "^[[:space:]]*(//|#)[[:space:]]*${directive}:" "$file" 2>/dev/null | \
		sed -E "s/^[[:space:]]*(\/\/|#)[[:space:]]*${directive}:[[:space:]]?//" || true
}

substitute_placeholders() {
	local text="$1"
	local source="$2"
	local source_dir="$3"
	local temp_path="$4"
	local temp_dir="$5"

	text="${text//%s/$source}"
	text="${text//%S/$source_dir}"
	text="${text//%t/$temp_path}"
	text="${text//%T/$temp_dir}"
	text="${text//%ec/$EC}"
	printf "%s" "$text"
}

run_test() {
	local test_file="$1"
	local rel_path="${test_file#$PROJECT_ROOT/}"

	TOTAL=$((TOTAL + 1))

	local run_lines
	run_lines="$(extract_directives "$test_file" "RUN")"
	local check_lines
	check_lines="$(extract_directives "$test_file" "CHECK")"

	if [ -z "$run_lines" ]; then
		echo -e "${YELLOW}SKIP${NC} $rel_path (no RUN directives)"
		SKIPPED=$((SKIPPED + 1))
		return
	fi

	local temp_dir
	temp_dir="$(mktemp -d)"
	local temp_path="$temp_dir/test-out"
	local source_dir
	source_dir="$(dirname "$test_file")"

	local combined_output=""
	local cmd
	while IFS= read -r cmd; do
		[ -z "$cmd" ] && continue
		cmd="$(substitute_placeholders "$cmd" "$test_file" "$source_dir" "$temp_path" "$temp_dir")"

		set +e
		local run_output
		run_output="$(bash -o pipefail -c "$cmd" 2>&1)"
		local status=$?
		set -e

		if [ -n "$combined_output" ]; then
			combined_output+=$'\n'
		fi
		combined_output+="$run_output"

		if [ $status -ne 0 ]; then
			echo -e "${RED}FAIL${NC} $rel_path"
			echo "  Command failed: $cmd"
			echo "  Output:"
			echo "$run_output" | sed 's/^/    /'
			rm -rf "$temp_dir"
			FAILED=$((FAILED + 1))
			return
		fi
	done <<< "$run_lines"

	if [ -n "$check_lines" ]; then
		local actual_lines=()
		while IFS= read -r line; do
			actual_lines+=("$line")
		done <<< "$combined_output"
		local expected
		local next_index=0

		while IFS= read -r expected; do
			[ -z "$expected" ] && continue
			local found=0
			local i
			for ((i = next_index; i < ${#actual_lines[@]}; i++)); do
				if [[ "${actual_lines[$i]}" == *"$expected"* ]]; then
					found=1
					next_index=$((i + 1))
					break
				fi
			done

			if [ $found -eq 0 ]; then
				echo -e "${RED}FAIL${NC} $rel_path"
				echo "  Missing CHECK line: $expected"
				echo "  Full output:"
				echo "$combined_output" | sed 's/^/    /'
				rm -rf "$temp_dir"
				FAILED=$((FAILED + 1))
				return
			fi
		done <<< "$check_lines"
	fi

	echo -e "${GREEN}PASS${NC} $rel_path"
	PASSED=$((PASSED + 1))
	rm -rf "$temp_dir"
}

# Build ec once before running tests.
make -s -C "$PROJECT_ROOT/ec"

while IFS= read -r test_file; do
	run_test "$test_file"
done < <(find_tests)

echo
printf "Total: %d  |  " "$TOTAL"
printf "${GREEN}Passed: %d${NC}  |  " "$PASSED"
printf "${YELLOW}Skipped: %d${NC}  |  " "$SKIPPED"
if [ $FAILED -gt 0 ]; then
	printf "${RED}Failed: %d${NC}\n" "$FAILED"
	exit 1
fi
printf "Failed: %d\n" "$FAILED"
