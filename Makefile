.PHONY: install conformance fuzz verify test-tools check test

BINDIR ?= $(HOME)/bin

install:
	@$(MAKE) -s -C hc
	@$(MAKE) -s -C hermit
	@mkdir -p $(BINDIR) $(BINDIR)/../share/hermit/prelude $(BINDIR)/../share/hermit/std $(BINDIR)/../share/hermit/runtime
	@echo "  INSTALL $(BINDIR)/hc"
	@install -m 755 hc/hc $(BINDIR)/hc
	@echo "  INSTALL $(BINDIR)/hermit"
	@install -m 755 hermit/hermit $(BINDIR)/hermit
	@install -m 644 $(filter-out %_spec.hm,$(wildcard prelude/*.hm)) $(BINDIR)/../share/hermit/prelude/
	@install -m 644 $(filter-out %_spec.hm,$(wildcard std/*.hm)) $(BINDIR)/../share/hermit/std/
	@install -m 644 hermit/runtime/hermit_rt.c $(BINDIR)/../share/hermit/runtime/
	@install -m 644 hermit/runtime/hermit_rt_linux.c $(BINDIR)/../share/hermit/runtime/
	@install -m 644 hermit/runtime/hermit_rt_darwin.c $(BINDIR)/../share/hermit/runtime/
	@install -m 644 hermit/runtime/libSystem.B.tbd $(BINDIR)/../share/hermit/runtime/
	@install -m 644 hermit/runtime/hermit_pbt_rt.c $(BINDIR)/../share/hermit/runtime/

conformance:
	@./testing/conformance/all.sh

fuzz:
	@./testing/fuzz/run.sh

verify:
	@$(MAKE) -s -C hc
	@$(MAKE) -s -C hermit
	@./hermit/hermit verify prelude std
	@$(MAKE) -s -C hermit verify

test-tools:
	@python3 -B -m unittest discover -s tools -p 'test_*.py'

check:
	@./testing/conformance/all.sh
	@echo
	@./testing/fuzz/run.sh
	@echo
	@$(MAKE) -s verify
	@echo
	@$(MAKE) -s test-tools

test: conformance test-tools
