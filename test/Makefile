CC = gcc
CFLAGS = -m32 -no-pie -nostdlib

# Automatically find all .c files in the test directory
SRCS = $(wildcard *.c)
# Generate corresponding binary names (e.g., fib.c -> fib, sum.c -> sum)
BINS = $(SRCS:.c=)

all: $(BINS)

# Generic pattern rule to compile any .c file into its executable
%: %.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(BINS)

.PHONY: all clean
