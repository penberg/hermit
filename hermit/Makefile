HC ?= ../hc/hc
HCFLAGS ?=
HERMIT_SRCS := main.hm $(filter-out %_spec.hm,$(wildcard cmd/*.hm compiler/*.hm verify/*.hm))

# Kernel-style output: only the action lines are printed, and V=1 shows
# the full commands as well.
ifeq ($(V),1)
Q =
else
Q = @
endif

.PHONY: all verify clean

all: hermit

# The bootstrap compiler, built with hc. Named hermit0 so the
# self-hosted ones can carry the stage numbers.
hermit0: $(HERMIT_SRCS)
	$(Q)printf '  %-7s %s\n' HERMIT "$@ (bootstrap, $(words $(HERMIT_SRCS)) sources)"
	$(Q)$(HC) $(HCFLAGS) main.hm -o $@

# Stage 1 of the self-hosted build: hermit compiled by hermit0.
# Both stages link to "-o hermit" so Apple ld embeds the same ad-hoc
# code-signature identifier in both binaries.
hermit1: $(HERMIT_SRCS) hermit0
	$(Q)printf '  %-7s %s\n' HERMIT "$@ (stage 1, $(words $(HERMIT_SRCS)) sources)"
	$(Q)./hermit0 build main.hm -o hermit
	$(Q)mv hermit $@

# Stage 2: hermit compiled by itself.
hermit2: $(HERMIT_SRCS) hermit1
	$(Q)printf '  %-7s %s\n' HERMIT "$@ (stage 2, $(words $(HERMIT_SRCS)) sources)"
	$(Q)./hermit1 build main.hm -o hermit
	$(Q)mv hermit $@

# Stage gate: compiling the compiler with itself must not change the
# binary. If cmp fails here, install is blocked.
check-stages: hermit1 hermit2
	$(Q)printf '  %-7s %s\n' CHECK "hermit1 == hermit2"
	$(Q)cmp hermit1 hermit2

# The compiler installed by "make install": the verified stage-2 build.
hermit: hermit2 | check-stages
	$(Q)printf '  %-7s %s\n' CP "hermit <- hermit2 (stage 2)"
	$(Q)cp hermit2 hermit

verify: hermit
	$(Q)printf '  %-7s %s\n' VERIFY "."
	$(Q)./hermit verify .

clean:
	$(Q)rm -f hermit hermit0 hermit1 hermit2
