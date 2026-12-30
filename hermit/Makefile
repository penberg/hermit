HC ?= ../hc/hc
VERIFY ?= ../tools/hermit-verify
HCFLAGS ?=

.PHONY: all test verify clean

all: hermit

# The compiler, built with itself. This is the one installed by
# "make install": the optimized, stripped binary that "hermit build"
# produces.
hermit: hermit0 main.hm cmd/*.hm compiler/*.hm verify/*.hm
	./hermit0 build main.hm -o hermit

# The bootstrap compiler, built with hc. Named hermit0 so the
# self-hosted one can take the plain "hermit" name.
hermit0: main.hm cmd/*.hm compiler/*.hm verify/*.hm
	$(HC) $(HCFLAGS) main.hm -o hermit0

test: hermit0
	$(HC) $(HCFLAGS) test_compiler.hm -o test_compiler
	./test_compiler
	@rm -f test_compiler

verify:
	$(VERIFY) --all main.hm

clean:
	rm -f hermit hermit0 test_compiler
