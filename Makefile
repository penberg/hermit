.PHONY: install conformance fuzz check test

BINDIR ?= $(HOME)/bin

install:
	@$(MAKE) -s -C hc
	@mkdir -p $(BINDIR) $(BINDIR)/../share/hermit/prelude $(BINDIR)/../share/hermit/std
	@install -m 755 hc/hc $(BINDIR)/hc
	@install -m 644 prelude/*.hm $(BINDIR)/../share/hermit/prelude/
	@install -m 644 std/*.hm $(BINDIR)/../share/hermit/std/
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
