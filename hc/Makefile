PROGRAM = hc

CFLAGS = -O3 -g -Wall -Wextra -std=c17 -D_XOPEN_SOURCE=700

OBJS = ast.o check.o cimport.o generic.o ir.o main.o parse.o stream.o target-c.o

# Kernel-style output: only the action lines are printed, and V=1 shows
# the full commands as well.
ifeq ($(V),1)
Q =
else
Q = @
endif

all: $(PROGRAM)

%.o: %.c hc.h
	$(Q)printf '  CC      %s\n' "$<"
	$(Q)$(CC) $(CFLAGS) -c $< -o $@

$(PROGRAM): $(OBJS)
	$(Q)printf '  LINK    %s\n' "$@"
	$(Q)$(CC) -o $@ $(OBJS)

clean:
	$(Q)rm -f $(PROGRAM) $(OBJS)

.PHONY: all clean
