HC ?= ../hc/hc
HCFLAGS ?=
HERMIT_SRCS := main.hm $(filter-out %_spec.hm,$(wildcard cmd/*.hm compiler/*.hm verify/*.hm))

.PHONY: all check-stages verify clean

all: hermit

# The bootstrap compiler, built with hc. Named hermit0 so the
# self-hosted ones can carry the stage numbers.
hermit0: $(HERMIT_SRCS)
	$(HC) $(HCFLAGS) main.hm -o hermit0

# Stage 1 of the self-hosted build: hermit compiled by hermit0.
hermit1: $(HERMIT_SRCS) hermit0
	./hermit0 build main.hm -o hermit1

# Stage 2: hermit compiled by itself.
hermit2: $(HERMIT_SRCS) hermit1
	./hermit1 build main.hm -o hermit2

# Stage gate: compiling the compiler with itself must not change the
# binary. If cmp fails here, install is blocked.
check-stages: hermit1 hermit2
	cmp hermit1 hermit2

# The compiler installed by "make install": the verified stage-2 build.
hermit: check-stages
	cp hermit2 hermit

verify: hermit
	./hermit verify .

clean:
	rm -f hermit hermit0 hermit1 hermit2
