.PHONY: install conformance fuzz check test

BINDIR ?= $(HOME)/bin

install:
	@$(MAKE) -s -C hc
	@mkdir -p $(BINDIR)
	@install -m 755 hc/hc $(BINDIR)/hc
	@echo "Installed hc to $(BINDIR)/hc"

conformance:
	@./testing/conformance/all.sh

fuzz:
	@./testing/fuzz/run.sh

check:
	@./testing/conformance/all.sh
	@echo
	@./testing/fuzz/run.sh

test: conformance
