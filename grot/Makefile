HERMIT ?= ../hermit/hermit
UNAME_S := $(shell uname -s)
UNAME_M := $(shell uname -m)

CORE_SRCS := main.hm $(sort $(wildcard app/*.hm view/*.hm model/*.hm)) ui/bridge.hm ui/ui.h
MACOS_SWIFT_SRCS := $(sort $(wildcard ui/macos/Sources/*.swift))
MACOS_HDRS := ui/ui.h ui/macos/BridgingHeader.h

ifeq ($(V),1)
Q =
else
Q = @
endif

.PHONY: all clean

ifeq ($(UNAME_S),Darwin)

all: grot grot.app

build/grot_core.ll: $(CORE_SRCS)
	$(Q)printf '  %-7s %s\n' HERMIT "$@"
	$(Q)mkdir -p build
	$(Q)HERMIT_PRELUDE=../prelude HERMIT_STD=../std HERMIT_MODULE_PATH=../hermit \
	  $(HERMIT) build --emit-llvm main.hm -o $@

MACOS_TARGET := $(UNAME_M)-apple-macosx14.0

build/grot_core.o: build/grot_core.ll
	$(Q)printf '  %-7s %s\n' CC "$@"
	$(Q)clang -Oz -target $(MACOS_TARGET) -Wno-override-module -c $< -o $@

build/hermit_rt.o: ../hermit/runtime/hermit_rt.c
	$(Q)printf '  %-7s %s\n' CC "$@"
	$(Q)mkdir -p build
	$(Q)clang -Oz -target $(MACOS_TARGET) -Wall -Wextra -Werror -c $< -o $@

grot: build/grot_core.o build/hermit_rt.o $(MACOS_SWIFT_SRCS) $(MACOS_HDRS)
	$(Q)printf '  %-7s %s\n' SWIFTC "$@"
	$(Q)mkdir -p build/ModuleCache
	$(Q)swiftc -O -warnings-as-errors -parse-as-library \
	  -target $(MACOS_TARGET) \
	  -module-cache-path build/ModuleCache \
	  -import-objc-header ui/macos/BridgingHeader.h \
	  -I ui \
	  $(MACOS_SWIFT_SRCS) \
	  build/grot_core.o build/hermit_rt.o \
	  -framework AppKit -framework SwiftUI -framework CoreGraphics -framework UniformTypeIdentifiers \
	  -o $@

grot.app: grot ui/macos/Resources/Info.plist
	$(Q)printf '  %-7s %s\n' BUNDLE "$@"
	$(Q)mkdir -p grot.app/Contents/MacOS grot.app/Contents/Resources
	$(Q)cp grot grot.app/Contents/MacOS/grot
	$(Q)cp ui/macos/Resources/Info.plist grot.app/Contents/Info.plist

else

GTK_C_SRCS := $(sort $(wildcard ui/gtk/*.c))
GTK_HDRS := ui/gtk/gtk_internal.h
GROT_SRCS := $(CORE_SRCS) $(GTK_C_SRCS) $(GTK_HDRS)

all: grot

grot: $(GROT_SRCS)
	$(Q)printf '  %-7s %s\n' HERMIT "$@"
	$(Q)HERMIT_PRELUDE=../prelude HERMIT_STD=../std HERMIT_MODULE_PATH=../hermit \
	  $(HERMIT) build main.hm $(GTK_C_SRCS) --pkg-config libadwaita-1 -lm -o grot

endif

clean:
	$(Q)rm -rf grot build grot.app
