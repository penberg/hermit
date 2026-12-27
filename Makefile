.PHONY: all hc hermit bootstrap install conformance fuzz verify test-tools check test clean

BINDIR ?= $(HOME)/bin

HC_SOURCES := $(wildcard hc/*.c hc/*.h hc/Makefile)
HERMIT_SOURCES := $(wildcard hermit/*.hm hermit/*/*.hm prelude/*.hm std/*.hm)

all: hermit

# hc is the bootstrap compiler, written in C.
hc:
	@$(MAKE) -s -C hc

# hermit is the compiler written in Hermit. hc builds it.
hermit: hermit/hermit

hermit/hermit: $(HERMIT_SOURCES) $(HC_SOURCES) | hc
	@hc/hc hermit/main.hm -o hermit/hermit

# Checks that hermit compiles itself, and that the result is a fixed point.
bootstrap: hermit
	@./testing/bootstrap.sh

install: hermit
	@mkdir -p $(BINDIR) $(BINDIR)/../share/hermit/prelude $(BINDIR)/../share/hermit/std
	@install -m 755 hc/hc $(BINDIR)/hc
	@install -m 755 hermit/hermit $(BINDIR)/hermit
	@install -m 644 prelude/*.hm $(BINDIR)/../share/hermit/prelude/
	@install -m 644 std/*.hm $(BINDIR)/../share/hermit/std/
	@echo "Installed hc and hermit to $(BINDIR)"

# The conformance suite runs against both compilers.
conformance: hermit
	@./testing/conformance/all.sh
	@echo
	@HC="$(CURDIR)/hermit/hermit build" ./testing/conformance/all.sh

fuzz: hermit
	@./testing/fuzz/run.sh
	@echo
	@HC="$(CURDIR)/hermit/hermit build" ./testing/fuzz/run.sh

verify:
	@$(MAKE) -s -C hc
	@./tools/hermit-verify prelude/*.hm std/*.hm
	@./tools/hermit-verify --all --contracted hermit/main.hm

test-tools:
	@python3 -B -m unittest discover -s tools -p 'test_*.py'

check: conformance bootstrap fuzz verify test-tools

test: conformance test-tools

clean:
	@$(MAKE) -s -C hc clean
	@rm -f hermit/hermit
