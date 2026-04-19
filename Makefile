.PHONY: conformance fuzz check test

conformance:
	@./testing/conformance/all.sh

fuzz:
	@./testing/fuzz/run.sh

check:
	@./testing/conformance/all.sh
	@echo
	@./testing/fuzz/run.sh

test: conformance
