.PHONY: conformance esmith check test

conformance:
	./testing/conformance/all.sh

esmith:
	./testing/esmith/run.sh

check: conformance esmith

test: conformance
