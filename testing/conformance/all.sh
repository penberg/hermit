#!/usr/bin/env bash
#
# Lit-like conformance test runner for Hermit.
#
# Supported directives in test files:
#   // RUN:   command to execute
#   // CHECK: expected output line (matched in-order)
#   // UNSUPPORTED: systems to skip the test on, as lowercase `uname -s`
#                   names separated by spaces (for example: darwin)
#
# Placeholders:
#   %s   test source file path
#   %S   test source directory
#   %t   temporary executable/output path
#   %T   temporary directory path
#   %hc  path to the hc compiler binary

set -euo pipefail

if [ -t 1 ] && [ -z "${NO_COLOR:-}" ]; then
	RED='\033[31m'
	GREEN='\033[32m'
	YELLOW='\033[33m'
	BLUE='\033[34m'
	BOLD='\033[1m'
	RESET='\033[0m'
else
	RED=''
	GREEN=''
	YELLOW=''
	BLUE=''
	BOLD=''
	RESET=''
fi

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_ROOT="$(dirname "$(dirname "$SCRIPT_DIR")")"
HC="${HC:-$PROJECT_ROOT/hc/hc}"
HOST_SYSTEM="$(uname -s | tr '[:upper:]' '[:lower:]')"

PASSED=0
FAILED=0
SKIPPED=0
TOTAL=0

find_tests() {
	find "$SCRIPT_DIR" -type f -name "*.hm" | sort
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
	text="${text//%hc/$HC}"
	printf "%s" "$text"
}

run_test() {
	local test_file="$1"
	local display_path="${test_file#$SCRIPT_DIR/}"
	display_path="${display_path%.hm}"

	local run_lines
	run_lines="$(extract_directives "$test_file" "RUN")"
	local check_lines
	check_lines="$(extract_directives "$test_file" "CHECK")"

	if [ -z "$run_lines" ]; then
		printf "%bSKIP%b %s (no RUN directives)\n" "$YELLOW" "$RESET" "$display_path"
		SKIPPED=$((SKIPPED + 1))
		return
	fi

	local unsupported
	unsupported="$(extract_directives "$test_file" "UNSUPPORTED")"
	local system
	for system in $unsupported; do
		if [ "$system" = "$HOST_SYSTEM" ]; then
			printf "%bSKIP%b %s (unsupported on %s)\n" "$YELLOW" "$RESET" "$display_path" "$HOST_SYSTEM"
			SKIPPED=$((SKIPPED + 1))
			return
		fi
	done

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
			printf "%bFAIL%b %s\n" "$RED" "$RESET" "$display_path"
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
				printf "%bFAIL%b %s\n" "$RED" "$RESET" "$display_path"
				echo "  Missing CHECK line: $expected"
				echo "  Full output:"
				echo "$combined_output" | sed 's/^/    /'
				rm -rf "$temp_dir"
				FAILED=$((FAILED + 1))
				return
			fi
		done <<< "$check_lines"
	fi

	printf "%bPASS%b %s\n" "$GREEN" "$RESET" "$display_path"
	PASSED=$((PASSED + 1))
	rm -rf "$temp_dir"
}

# Build hc once before running tests.
make -s -C "$PROJECT_ROOT/hc"

TEST_FILES=()
while IFS= read -r test_file; do
	TEST_FILES+=("$test_file")
done < <(find_tests)
TOTAL=${#TEST_FILES[@]}
printf "%b============================================================%b\n" "${BOLD}${BLUE}" "$RESET"
printf "%b>>> CONFORMANCE (%d tests) <<<%b\n" "${BOLD}${BLUE}" "$TOTAL" "$RESET"
printf "%b============================================================%b\n\n" "${BOLD}${BLUE}" "$RESET"
for test_file in "${TEST_FILES[@]}"; do
	run_test "$test_file"
done

echo
if [ "$FAILED" -gt 0 ]; then
	printf "%bFAIL%b %d passed, %d failed, %d skipped\n" "${BOLD}${RED}" "$RESET" "$PASSED" "$FAILED" "$SKIPPED"
	exit 1
fi
printf "%bOK%b %d passed, %d failed, %d skipped\n" "${BOLD}${GREEN}" "$RESET" "$PASSED" "$FAILED" "$SKIPPED"
