# SimpleSmartLoader

A custom 32-bit ELF loader in C implementing demand paging and memory metrics tracking.

Submitted by Tarun Tanwar 2025514 and Parth Sugandh 2025367

## Prerequisites

```bash
sudo apt update
sudo apt install build-essential gcc-multilib libc6-dev-i386

```

## Compile & Run

Run the default test:

```bash
make run

```

Run specific test files:

```bash
make run TEST_FILE=./test/mergesort
make run TEST_FILE=./test/fib
make run TEST_FILE=./test/sum

```

## Sample Output

```text
User _start return value = 3
Total page faults        = 1
Total page allocations   = 1
Total internal fragmentation = 3.89 KB

```

## Project Structure

* `loader/` - Core loader logic and memory handler
* `launcher/` - Execution wrapper
* `test/` - Test programs (`fib.c`, `sum.c`, `mergesort.c`)