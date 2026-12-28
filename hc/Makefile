PROGRAM = hc

CFLAGS = -O3 -g -Wall -Wextra -std=c17 -D_XOPEN_SOURCE=700

OBJS = ast.o check.o cimport.o generic.o ir.o main.o parse.o stream.o target-c.o

all: $(PROGRAM)

%.o: %.c hc.h
	$(CC) $(CFLAGS) -c $< -o $@

$(PROGRAM): $(OBJS)
	$(CC) -o $@ $(OBJS)

clean:
	rm -f $(PROGRAM) $(OBJS)

.PHONY: all clean
