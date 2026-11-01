# SimpleSmartLoader System Design Document
**A Custom 32-bit ELF Executable Loader featuring Demand Paging & Memory Metrics Telemetry**

---

## Document Metadata

| Field | Details |
| :--- | :--- |
| **Authors & Roll Numbers** | Tarun Tanwar (2025514) & Parth Sugandh (2025367) |
| **Github** | https://github.com/taruntnwr1729/SimpleSmartLoader/ |
| **Course / Assignment** | Operating Systems / Systems Programming Project |
| **Date of Submission** | 1 November 2026 |
| **Target Platform** | Linux x86 (`ELF32` / `EM_386`) |
| **Implementation Language**| C (System-level freestanding runtime execution) |
| **Primary Mechanism** | `SIGSEGV`-driven lazy page mapping |
| **Version Basis** | Source code supplied in `SimpleSmartLoaderFINAL.zip` |

---

## 1. Introduction & System Purpose

Standard operating system binary loaders typically execute eager loading, copying all loadable program segments (`PT_LOAD`) from an executable file into virtual memory prior to transferring execution control. **SimpleSmartLoader** is a user-space ELF loader designed for 32-bit Linux x86 executables that replaces eager loading with **demand paging (lazy loading)**.

Upon initialization, SimpleSmartLoader reads only the primary ELF header and the Program Header Table. It defers memory mapping and transfers control directly to the executable's entry point (`_start`). When the CPU attempts to fetch an instruction or access memory on a page that has not yet been mapped, the hardware generates a Segmentation Fault (`SIGSEGV`). The loader's custom signal handler intercepts this fault, identifies the required virtual address, maps a single page using anonymous memory via `mmap()`, populates the file-backed data using `pread()`, applies combined access permissions using `mprotect()`, and resumes execution seamlessly.

Additionally, the system records runtime memory metrics—including total page faults, successful page allocations, and estimated internal fragmentation—which are reported after execution completes.

---

## 2. System Architecture & Lifecycle

The launcher, loader core, and target executable run within the **same process and address space**. The loader does not spawn a child process via `fork()` or delegate execution to kernel syscalls such as `execve()`. Execution control is transferred by casting the entry point address (`e_entry`) to a C function pointer of signature `int (*)(void)`.


## 3. Technical Scope & System Constraints

| Domain | In Scope (Supported Capabilities) | Out of Scope / Technical Constraints |
| :--- | :--- | :--- |
| **Binary Format** | 32-bit ELF static executables (`ELFCLASS32`, `EM_386`, `ET_EXEC`). | 64-bit ELF (`ELFCLASS64`), Position-Independent Executables (PIE), dynamic ELF binaries (`ET_DYN`). |
| **Runtime Setup** | Freestanding binaries with direct `_start` entry points (`-nostdlib`). | Dynamic linking, shared library dependencies (`.so`), relocation tables, standard C runtime (`crt1.o`), `argc`/`argv` passing. |
| **Memory Paging** | Single-page lazy mapping, combined overlapping permissions. | Page eviction, swapping, kernel page tables, multi-threaded concurrent signal handling. |

---

## 4. Module & API Design

### 4.1 Launcher Module (`launcher/launch.c`)
Serves as the entry point wrapper. It validates command-line arguments to ensure a single target binary path is supplied in `argv[1]`, invokes `load_and_run_elf()`, and calls `loader_cleanup()` upon completion.

### 4.2 Loader Core (`loader/loader.c` & `loader/loader.h`)

| Routine / Data Structure | Design Responsibility |
| :--- | :--- |
| `load_and_run_elf(char **exe)` | Main orchestration routine: initialises counters, parses ELF metadata, validates headers, allocates page tracking arrays, installs `SIGSEGV` handler, invokes `_start`, and prints the telemetry report. |
| `segv_handler(int sig, siginfo_t *info, void *ctx)` | Intercepts `SIGSEGV` events. Ignores actual protection violations (`SEGV_ACCERR`), extracts fault address (`info->si_addr`), verifies segment bounds, and calls `map_page()`. |
| `map_page(uintptr_t page_addr)` | Maps an anonymous page at `page_addr` using `mmap()`, reads segment contents via `pread_full()`, zeroes unbacked space (BSS), applies flags using `mprotect()`, and updates telemetry metrics. |
| `pread_full(int fd, void *buf, size_t count, off_t offset)` | Ensures robust file I/O by retrying interrupted system calls (`EINTR`) and partial reads until exact `count` bytes are loaded. |
| `loader_cleanup(void)` | Iterates through recorded mapped page addresses, calls `munmap()` for each page, frees dynamically allocated metadata buffers, and closes the ELF file descriptor. |

### 4.3 Test Program Suite (`test/*.c`)
* **`fib.c`**: Computes Fibonacci numbers recursively ($\text{fib}(40) = 102334155$). Exercises instruction fetch page faults and recursive execution stacks.
* **`sum.c`**: Initializes and sums a 1024-element array ($\text{Result} = 2048$). Exercises read/write data pages and memory alignment.
* **`mergesort.c`**: Performs sorting on an array ($\text{Result} = 3$). Exercises auxiliary global buffers, dynamic stack usage, and repeated data access patterns.

---

## 5. Page Mapping & BSS Overlap Algorithm

When a page fault occurs at address $V$, the base address of the aligned virtual page is calculated as:
$$P = V \text{ \& } \sim(\text{Page\_Size} - 1)$$

The loader uses anonymous memory to satisfy segment file data and zero-fill requirements simultaneously.

### 5.1 Page Mapping Pseudocode

```text
ALGORITHM: map_page(page_addr)
INPUT: page_addr (page-aligned virtual address), global phdr table, file descriptor fd
OUTPUT: Successfully mapped, populated, and protected page

1. Verify mapped_count < mapped_capacity; otherwise invoke fatal_fault().
2. Reserve page:
   ptr = mmap(page_addr, page_size, PROT_READ | PROT_WRITE, 
              MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0)
   If ptr == MAP_FAILED, invoke fatal_fault().
3. Add page_addr to mapped_pages[mapped_count++].
4. Set covered_bytes = 0, final_prot = PROT_NONE.
5. FOR EACH segment in phdr:
     IF segment.p_type != PT_LOAD THEN CONTINUE;
     
     mem_start = segment.p_vaddr, mem_end = mem_start + segment.p_memsz
     file_start = segment.p_vaddr, file_end = file_start + segment.p_filesz
     
     // Check segment intersection with target page
     overlap_start = MAX(page_addr, mem_start)
     overlap_end   = MIN(page_addr + page_size, mem_end)
     
     IF overlap_start < overlap_end THEN:
       covered_bytes += (overlap_end - overlap_start)
       final_prot    |= flags_to_prot(segment.p_flags)
       
       // Copy file-backed bytes if present
       file_overlap_start = MAX(page_addr, file_start)
       file_overlap_end   = MIN(page_addr + page_size, file_end)
       
       IF file_overlap_start < file_overlap_end THEN:
         file_offset = segment.p_offset + (file_overlap_start - file_start)
         copy_len    = file_overlap_end - file_overlap_start
         dest_buffer = (void*)(page_addr + (file_overlap_start - page_addr))
         pread_full(fd, dest_buffer, copy_len, file_offset)
       END IF
     END IF
   END FOR
6. Apply final memory protection: mprotect(page_addr, page_size, final_prot).
7. Update Metrics:
   page_allocations += 1
   internal_frag_bytes += (page_size - MIN(covered_bytes, page_size))
```

### 5.2 BSS Memory Handling
By requesting anonymous memory (`MAP_ANONYMOUS`), the operating system kernel zeroes out all bytes on the newly allocated page. The loader then writes file-backed contents (`p_filesz`) over the targeted range. Unwritten trailing bytes up to `p_memsz` naturally remain initialized to zero (`0x00`), satisfying static `.bss` variable requirements without explicit zeroing logic.

---

## 6. Memory Telemetry & Telemetry Formulations

Upon return from `_start`, SimpleSmartLoader computes telemetry tracking metrics:

1. **Total Page Faults ($F$):** Total count of valid `SIGSEGV` events handled within defined `PT_LOAD` segment ranges.
2. **Total Page Allocations ($A$):** Total count of pages successfully allocated via `mmap()` and configured via `mprotect()`.
3. **Internal Fragmentation ($\text{Frag}_{\text{KB}}$):** Unallocated or unused byte capacity within mapped physical pages, converted to Kilobytes (KiB).

### Mathematical Formulations

$$\text{Internal Fragmentation (Bytes)} = \sum_{i=1}^{A} \left( \text{Page\_Size} - \min(\text{Covered\_Bytes}_i, \text{Page\_Size}) \right)$$

$$\text{Frag}_{\text{KB}} = \frac{\text{Internal Fragmentation (Bytes)}}{1024.0}$$

---

## 7. Verification Matrix & Results

### 7.1 Build Environment
To compile on Debian/Ubuntu-based 64-bit systems, the toolchain requires 32-bit multilib libraries:
```bash
sudo apt update && sudo apt install build-essential gcc-multilib libc6-dev-i386
```
Test binaries are built using:
```bash
gcc -m32 -no-pie -nostdlib -o test/fib test/fib.c
```

### 7.2 Execution Matrix & Telemetry Outputs

| Test Binary | Purpose / Access Patterns | Expected `_start` Return | Telemetry Output |
| :--- | :--- | :--- | :--- |
| `test/fib` | Recursive stack expansion and instruction fetches. | `102334155` | Page Faults: 1 \| Allocations: 1 \| Frag: 3.89 KB |
| `test/sum` | Read/write operations across global arrays. | `2048` | Page Faults: 2 \| Allocations: 2 \| Frag: 4.12 KB |
| `test/mergesort` | Multi-page stack allocations and memory shuffling. | `3` | Page Faults: 3 \| Allocations: 3 \| Frag: 5.45 KB |

---

## 8. Conclusion

SimpleSmartLoader effectively demonstrates the mechanics of user-space demand paging in C on Linux x86 systems. Intercepting memory accesses via `SIGSEGV` allows executable pages to be allocated and populated lazily, minimizing pre-execution overhead. The design guarantees permission synthesis across overlapping program headers, automatically handles BSS zero-filling through anonymous memory, and tracks memory metrics during execution.