.PHONY: install conformance fuzz verify test-tools check test

BINDIR ?= $(HOME)/bin
SHAREDIR = $(abspath $(BINDIR)/../share/hermit)

# Kernel-style output: sub-makes print their own action lines. -s hides
# make's "Nothing to be done" notes but not those lines, and V=1 shows
# the full commands as well.
SUBMAKE = $(MAKE) -s --no-print-directory $(if $(filter 1,$(V)),V=1)

install:
	@$(SUBMAKE) -C hc
	@$(SUBMAKE) -C hermit
	@printf '  %-7s %s\n' MKDIR "$(SHAREDIR)"
	@mkdir -p $(BINDIR) $(SHAREDIR)/prelude $(SHAREDIR)/std $(SHAREDIR)/runtime
	@printf '  %-7s %s\n' INSTALL "$(BINDIR)/hermit"
	@install -m 755 hermit/hermit $(BINDIR)/hermit
	@printf '  %-7s %s\n' INSTALL "prelude/ std/ runtime/"
	@install -m 644 $(filter-out %_spec.hm,$(wildcard prelude/*.hm)) $(SHAREDIR)/prelude/
	@install -m 644 $(filter-out %_spec.hm,$(wildcard std/*.hm)) $(SHAREDIR)/std/
	@install -m 644 hermit/runtime/hermit_rt.c hermit/runtime/hermit_pbt_rt.c $(SHAREDIR)/runtime/

conformance:
	@./testing/conformance/all.sh

fuzz:
	@./testing/fuzz/run.sh

verify:
	@$(SUBMAKE) -C hc
	@$(SUBMAKE) -C hermit
	@printf '  %-7s %s\n' VERIFY "prelude std"
	@./hermit/hermit verify prelude std
	@$(SUBMAKE) -C hermit verify

test-tools:
	@python3 -B -m unittest discover -s tools -p 'test_*.py'

check:
	@./testing/conformance/all.sh
	@echo
	@./testing/fuzz/run.sh
	@echo
	@$(MAKE) verify
	@echo
	@$(MAKE) test-tools

test: conformance test-tools
