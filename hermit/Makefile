HC ?= ../hc/hc
HCFLAGS ?=
HERMIT_SRCS := main.hm $(filter-out %_spec.hm,$(wildcard cmd/*.hm compiler/*.hm verify/*.hm))

.PHONY: all test verify clean

all: hermit

# The compiler, built with itself. This is the one installed by
# "make install": the optimized, stripped binary that "hermit build"
# produces.
hermit: hermit0 $(HERMIT_SRCS)
	./hermit0 build main.hm -o hermit

# The bootstrap compiler, built with hc. Named hermit0 so the
# self-hosted one can take the plain "hermit" name.
hermit0: $(HERMIT_SRCS)
	$(HC) $(HCFLAGS) main.hm -o hermit0

test: hermit0
	$(HC) $(HCFLAGS) test_compiler.hm -o test_compiler
	./test_compiler
	@rm -f test_compiler

verify: hermit
	./hermit verify .

clean:
	rm -f hermit hermit0 test_compiler
