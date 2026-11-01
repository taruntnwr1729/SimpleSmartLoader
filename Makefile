CC = gcc
CFLAGS = -m32 -Wall -Wextra -Iloader

# Target binary output path
TARGET = bin/launcher

# Default test file to run if none is specified
TEST_FILE ?= ./test/fib

all: dir test_bin $(TARGET)

# Ensure the bin directory exists
dir:
	mkdir -p bin

# Build all test programs inside the test/ directory
test_bin:
	$(MAKE) -C test

# Build the main launcher/loader executable
$(TARGET): launcher/launch.c loader/loader.c loader/loader.h
	$(CC) $(CFLAGS) launcher/launch.c loader/loader.c -o $(TARGET)
	@echo "Build successful!"

# Run any test file you want! 
# Example usage: make run TEST_FILE=./test/your_test_name
run: all
	@echo "Running: $(TEST_FILE)"
	@./$(TARGET) $(TEST_FILE)

# Clean all built artifacts across directories
clean:
	rm -rf bin
	$(MAKE) -C test clean
	@echo "Cleaned successfully."

.PHONY: all dir test_bin run clean
