.PHONY: conformance fuzz check test

conformance:
	@./testing/conformance/all.sh

fuzz:
	@./testing/fuzz/run.sh

check: conformance fuzz

test: conformance
