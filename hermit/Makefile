HC ?= ../hc/hc
VERIFY ?= ../tools/hermit-verify
HCFLAGS ?=

.PHONY: all test bootstrap verify clean

all: hermit

hermit: main.hm cmd/build.hm compiler/*.hm
	$(HC) $(HCFLAGS) main.hm -o hermit

test: hermit
	$(HC) $(HCFLAGS) test_compiler.hm -o test_compiler
	./test_compiler
	@rm -f test_compiler

bootstrap: hermit
	./hermit build --emit-llvm main.hm -o .bootstrap-stage1.ll
	./hermit build main.hm -o .bootstrap-stage2
	./.bootstrap-stage2 build --emit-llvm main.hm -o .bootstrap-stage2.ll
	./.bootstrap-stage2 build main.hm -o .bootstrap-stage3
	./.bootstrap-stage3 build --emit-llvm main.hm -o .bootstrap-stage3.ll
	cmp .bootstrap-stage1.ll .bootstrap-stage2.ll
	cmp .bootstrap-stage2.ll .bootstrap-stage3.ll
	@rm -f .bootstrap-stage1.ll .bootstrap-stage2 .bootstrap-stage2.ll .bootstrap-stage3 .bootstrap-stage3.ll

verify:
	$(VERIFY) --all main.hm

clean:
	rm -f hermit test_compiler .bootstrap-stage1.ll .bootstrap-stage2 .bootstrap-stage2.ll .bootstrap-stage3 .bootstrap-stage3.ll
