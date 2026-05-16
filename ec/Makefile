PROGRAM = ec

CFLAGS = -g -Wall -Wextra -std=c17

OBJS = ast.o check.o main.o parse.o stream.o target-c.o

all: $(PROGRAM)

%.o: %.c ec.h
	$(CC) $(CFLAGS) -c $< -o $@

$(PROGRAM): $(OBJS)
	$(CC) -o $@ $(OBJS)

clean:
	rm -f $(PROGRAM) $(OBJS)

.PHONY: all clean
