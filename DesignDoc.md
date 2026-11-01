SIMPLESMARTLOADER

System Design Document

BY TARUN TANWAR 2025514 AND PARTH SUGANDH 2025367

A custom 32-bit ELF executable loader with demand paging and
memory-usage metrics

Document information | Details

Project | SimpleSmartLoader

Document type | Software / System Design

Implementation language | C

Target platform | Linux, 32-bit x86 ELF (ELF32 / EM_386)

Primary mechanism | SIGSEGV-driven lazy page mapping

Version basis | Source code supplied in SimpleSmartLoaderFINAL.zip

Date | 1 November 2026

Prepared from the supplied project source code and build files.

DOCUMENT OVERVIEW

1.  Introduction and purpose

2.  Goals, scope and assumptions

3.  System architecture

4.  Module design

5.  ELF loading and demand-paging workflow

6.  Page mapping algorithm

7.  Memory metrics

8.  Error handling and validation

9.  Build, execution and test design

10. Interfaces and data structures

11. Constraints, risks and limitations

12. Future enhancements

13. Conclusion

14. INTRODUCTION AND PURPOSE

SimpleSmartLoader is a small user-space loader for selected 32-bit Linux
ELF executables. Instead of copying every loadable segment into memory
before execution, it initially reads only the ELF header and
program-header table. It then transfers control to the executable’s
entry point. When the CPU accesses an address in a loadable segment
whose page has not yet been mapped, the resulting SIGSEGV is interpreted
by the loader as a demand-page event. The loader maps the required page,
copies the corresponding bytes from the executable, applies the segment
permissions, and returns so the instruction can be retried.

The project also records page faults, successful page allocations, and
estimated internal fragmentation. These metrics are printed after the
executable’s _start function returns.

2. GOALS, SCOPE AND ASSUMPTIONS

2.1 GOALS

Load supported ELF32 executable images lazily rather than eagerly
mapping all PT_LOAD segments.

Handle page faults by mapping only the page containing the faulting
address.

Populate file-backed bytes and preserve zero-filled memory for BSS and
other non-file-backed bytes.

Respect the combined read, write and execute permissions of loadable
segments that overlap a page.

Reject malformed or unsupported executable files before transferring
control.

Report page faults, page allocations and internal fragmentation.

Provide a simple Makefile-based workflow for building and running test
executables.

2.2 IN SCOPE

ELF magic, class, type, machine and program-header validation.

PT_LOAD segment range validation and entry-point validation.

SIGSEGV-based lazy mapping of memory pages.

File reads using pread_full(), page protection using mprotect(), and
cleanup using munmap().

Standalone test programs such as fib, sum and mergesort.

2.3 OUT OF SCOPE / ASSUMPTIONS

Only 32-bit x86 (EM_386), ELFCLASS32, ET_EXEC images are accepted.

The supplied tests are freestanding programs with an _start entry point;
they are compiled without the normal C runtime.

The loader calls the entry point as a C function returning int. It is
not a general-purpose replacement for the Linux kernel ELF loader.

Dynamic linking, shared-library dependency resolution, relocations,
interpreter loading, process creation and normal argc/argv/envp startup
are not implemented.

The design assumes a Linux environment with 32-bit compilation and
execution support.

3. SYSTEM ARCHITECTURE

The implementation is divided into three practical parts:

Component | Responsibility | Main files

Launcher | Validates the command-line shape, invokes the loader, then
requests cleanup. | launcher/launch.c

Loader core | Reads and validates ELF metadata, installs the SIGSEGV
handler, maps pages on demand, executes _start and reports metrics. |
loader/loader.c, loader/loader.h

Test programs | Provide small freestanding ELF32 executables used to
exercise code, data and page access. | test/fib.c, test/sum.c,
test/mergesort.c

3.1 HIGH-LEVEL ARCHITECTURE

User / Terminal | v launcher/launch.c | v load_and_run_elf() |
+————+————-+ | | v v ELF metadata reader SIGSEGV handler - ELF header -
Validate fault address - Program headers - Find PT_LOAD segment -
Segment validation - Map and populate page | | +————+————-+ | v
Executable _start | v Metrics + cleanup

3.2 EXECUTION MODEL

The launcher and the loaded program execute in the same process and
address space. The loader does not create a child process. The
executable’s entry address is cast to a function pointer of type int
(*)(void), and invoked directly. Consequently, the test binary must
follow the project’s simplified entry-point convention.

4. MODULE DESIGN

4.1 LAUNCHER MODULE

The launcher is the program’s command-line entry point. It expects
exactly one argument: the path to an ELF executable. If the argument
count is incorrect, it prints a usage message and exits. Otherwise it
calls load_and_run_elf(argv), then calls loader_cleanup().

int main(int argc, char **argv)

4.2 LOADER CORE

The loader core owns the ELF metadata, file descriptor, mapped-page
bookkeeping, SIGSEGV handler and runtime statistics. Its public
interface is declared in loader.h.

Function / data | Design responsibility

load_and_run_elf(char **exe) | Main orchestration: initialize counters,
inspect file, validate ELF metadata, allocate bookkeeping, install
handler, call _start and print results.

loader_cleanup() | Unmap pages recorded by the loader, free metadata and
bookkeeping, close the executable file.

pread_full() | Read an exact byte count at a specified file offset,
retrying interrupted reads.

find_load_segment() | Find the PT_LOAD segment whose memory interval
contains a virtual address.

flags_to_prot() | Translate ELF PF_R/PF_W/PF_X flags to mmap/mprotect
PROT_* flags.

map_page() | Map one page, populate overlapping PT_LOAD content, apply
permissions and update metrics.

segv_handler() | Classify a SIGSEGV and service valid demand-page
faults.

fatal_fault() | Print a fatal memory-access error, clean up and
terminate.

print_report() | Print page fault, allocation and fragmentation
counters.

4.3 TEST PROGRAMS

Test | What it exercises | Expected _start result

fib | Recursive function calls and instruction/stack/data accesses
within the loader’s supported memory model. | fib(40) = 102334155

sum | Writes and reads a page-aligned global array, exercising writable
data pages. | 2048 (1024 elements × 2)

mergesort | Global auxiliary array, local array, recursive calls and
repeated reads/writes. | 3 (smallest sorted element)

5. ELF LOADING AND DEMAND-PAGING WORKFLOW

5.1 INITIALIZATION AND ELF INSPECTION

Reset page-fault, allocation and fragmentation counters; reset the
mapped-page count.

Determine the operating-system page size using sysconf(_SC_PAGESIZE).

Open the requested executable read-only and determine its file size.

Read the ELF32 header and validate the ELF magic, 32-bit class, ET_EXEC
type and EM_386 machine.

Validate the program-header entry size, count and table bounds, then
read the program-header table.

Validate every PT_LOAD segment: p_memsz must not be smaller than
p_filesz; file-backed bytes must lie within the file; virtual memory
range must fit the 32-bit address space.

Check that the ELF entry point lies inside a PT_LOAD segment.

Calculate an upper bound for page bookkeeping and allocate the
mapped-page address array.

5.2 FIRST INSTRUCTION AND PAGE FAULT

After validation, the loader installs a SIGSEGV handler using
sigaction() with SA_SIGINFO. It casts e_entry to an int-returning
function pointer and invokes it. Because loadable pages have not been
mapped yet, the first instruction fetch from the executable’s entry page
normally faults. The handler checks whether the address belongs to a
PT_LOAD segment and maps the page. When the handler returns, the
processor retries the faulting instruction.

5.3 SUBSEQUENT FAULTS

The same process repeats whenever execution first touches another
unmapped page. If a fault occurs on an already mapped page because the
access violates its protection, si_code == SEGV_ACCERR is treated as a
genuine protection violation. An address outside all PT_LOAD segments is
also fatal.

5.4 COMPLETION

When _start returns, the loader restores the previous SIGSEGV action,
prints the returned integer and memory statistics, and returns to the
launcher. The launcher then invokes loader_cleanup() to unmap pages and
release resources.

6. PAGE MAPPING ALGORITHM

map_page(page_addr) maps exactly one page aligned to the
operating-system page size. It uses anonymous private memory and
MAP_FIXED_NOREPLACE so an existing mapping is not silently overwritten.
The page is initially mapped read/write so file bytes can be copied.

Check that the mapped-page bookkeeping array has capacity.

Call mmap() at the requested page address with MAP_PRIVATE |
MAP_ANONYMOUS | MAP_FIXED_NOREPLACE.

Verify that mmap() returned the exact requested address; record it for
later cleanup.

Iterate through all program headers and consider only PT_LOAD segments
that overlap this page.

For each overlap, add the covered memory-byte count and combine its ELF
permissions into the page’s final protection mask.

Copy the intersection of the page and the segment’s file-backed range
from the executable using pread_full().

Leave bytes not copied from the file untouched; anonymous mappings are
zero-filled, providing the zero-initialized portion needed by BSS.

Apply final permissions with mprotect().

Increment successful page allocations and add page_size - covered_bytes
to internal fragmentation.

6.1 OVERLAPPING SEGMENTS

A page may overlap more than one PT_LOAD segment. The implementation
therefore examines every loadable segment rather than assuming one
segment owns an entire page. File-backed bytes from each overlapping
segment are copied into the relevant address range, and the page
protection mask is the bitwise union of the overlapping segments’
permissions. The covered-byte count is capped at one page before
fragmentation is calculated.

6.2 PAGE MAPPING PSEUDOCODE

map_page(page_addr):reserve one page at page_addr (do not replace
existing mappings)covered = 0; final_protection = NONEfor each program
header: if header is not PT_LOAD: continue overlap = intersection(page,
segment memory) if overlap is empty: continue covered += overlap length
final_protection |= segment permissions copy intersection(page, segment
file bytes) apply final_protection with mprotect() allocations += 1
fragmentation += page_size - min(covered, page_size)

7. MEMORY METRICS

Metric | Meaning in this implementation | Update point

Total page faults | Number of SIGSEGV events accepted as demand-page
faults (the fault address is in a PT_LOAD segment and is not classified
as SEGV_ACCERR). | In segv_handler(), before map_page().

Total page allocations | Number of pages successfully mapped and
populated, after mprotect() succeeds. | At the end of map_page().

Internal fragmentation | For each successfully mapped page, page size
minus the number of bytes covered by PT_LOAD memory ranges; accumulated
in bytes and printed in KB. | At the end of map_page().

The reported fragmentation is a project-specific estimate of unused
bytes within allocated pages. It is not a measurement of total process
memory waste, allocator fragmentation, or physical-memory consumption.
Because a page may contain multiple overlapping segment ranges, covered
bytes are capped at the page size.

fragmentation_KB = internal_frag_bytes / 1024.0

On a system with 4 KiB pages, a page with 4,000 bytes counted as
segment-covered contributes 96 bytes (0.09375 KiB) to this metric.

8. ERROR HANDLING AND VALIDATION

Condition | Handling

Missing executable path / wrong argument count | Launcher prints usage
or loader prints a missing-path error.

File cannot be opened, empty or too small | Print an error and return
after cleanup where resources have been acquired.

Invalid ELF magic, class, type or machine | Reject the file before
execution.

Invalid program-header table | Reject when entry size or table bounds
are invalid.

Invalid PT_LOAD sizes or file offsets | Reject when p_memsz < p_filesz
or file-backed segment bytes exceed file size.

Segment exceeds 32-bit address space | Reject before mapping.

Entry point outside PT_LOAD | Reject before installing execution flow.

Fault outside PT_LOAD | Print invalid-memory-access error, clean up and
exit.

Protection fault (SEGV_ACCERR) | Print memory-protection-violation
error, clean up and exit.

mmap, pread or mprotect failure | Report failure and terminate through
the fatal-fault path when servicing a fault.

The code uses pread() rather than read() for segment contents so page
loading does not depend on a shared mutable file offset. pread_full()
handles EINTR and short reads.

9. BUILD, EXECUTION AND TEST DESIGN

9.1 PREREQUISITES

The supplied README specifies a Linux environment with GCC, 32-bit
multilib support and the 32-bit development libraries. On
Debian/Ubuntu-based systems:

sudo apt updateapt install build-essential gcc-multilib libc6-dev-i386

The project Makefiles compile the launcher/loader with -m32. Test
programs are built with -m32 -no-pie -nostdlib so they produce
freestanding executables with the expected _start entry point.

9.2 BUILD AND RUN

make cleanrunrun TEST_FILE=./test/mergesortrun TEST_FILE=./test/fibrun
TEST_FILE=./test/sum

The root Makefile builds test binaries first and then creates
bin/launcher. The run target executes the launcher with TEST_FILE, which
defaults to ./test/fib. The loader’s output includes the _start return
value and the three memory metrics.

9.3 TEST STRATEGY

Test category | Test / input | Expected verification

Functional | Run fib, sum and mergesort. | Each _start returns the
expected integer; loader reaches normal completion.

Demand paging | Observe counters for programs touching code and data
pages. | Fault count and allocation count reflect pages loaded on first
access.

Writable data | Run sum, which writes and reads a global array. |
Writable data pages are mapped and retain updated values.

Zero-fill | Exercise memory in a PT_LOAD segment beyond p_filesz but
within p_memsz, where present. | Non-file-backed bytes begin as zero due
to anonymous mmap.

Invalid input | Pass a non-ELF file, a 64-bit ELF, or a truncated ELF. |
Loader rejects the file without attempting to execute it.

Invalid address / permissions | Use a deliberately malformed or
incompatible test binary in a controlled environment. | Loader reports
invalid access or protection violation.

9.4 SAMPLE OUTPUT

User _start return value = 3page faults = 1page allocations = 1internal
fragmentation = 3.89 KB

The values above are illustrative output from the project description,
not guaranteed constants. Actual counters depend on the executable’s
segment layout, page size and memory accesses.

10. INTERFACES AND DATA STRUCTURES

10.1 PUBLIC INTERFACE

void load_and_run_elf(char **exe);loader_cleanup(void);

The header also includes standard ELF, file, memory-mapping and C
library declarations used by the implementation. The launcher passes
argv, with argv[1] containing the path.

10.2 CORE STATE

State variable | Purpose

ehdr | Dynamically allocated ELF32 header.

phdr | Dynamically allocated array of ELF32 program headers.

fd | Open file descriptor for the executable.

file_size_bytes | Executable file size used for bounds checking.

page_size | Runtime page size obtained from sysconf().

mapped_pages | Array of page base addresses owned by this loader.

mapped_capacity / mapped_count | Capacity and current number of recorded
mapped pages.

page_faults | Accepted demand-page fault count.

page_allocations | Successful page mapping count.

internal_frag_bytes | Accumulated internal-fragmentation estimate in
bytes.

10.3 KEY SYSTEM CALLS AND APIS

API | Usage

open(), close() | Open and release the executable file.

lseek() | Determine the file size.

pread() | Read ELF metadata and page contents at explicit offsets.

mmap() | Reserve one anonymous page at the target virtual address.

mprotect() | Apply final segment permissions to the populated page.

munmap() | Release mapped pages during cleanup.

sigaction() | Install and restore the SIGSEGV handler.

sysconf() | Query the system page size.

11. CONSTRAINTS, RISKS AND LIMITATIONS

Signal-handler safety: segv_handler() calls functions such as fprintf(),
loader_cleanup(), free(), and exit() through fatal_fault(). These are
not generally async-signal-safe. A production-grade implementation
should minimize handler work and use a safer fault-handling
architecture.

Stack and runtime setup: the loader does not construct a complete
process initial stack, auxiliary vector, TLS, or normal C runtime
environment. Test binaries must be compatible with direct _start
invocation.

Address-space collisions: MAP_FIXED_NOREPLACE intentionally fails if the
requested executable virtual address is already occupied by the loader,
stack, libraries or another mapping. The loader does not relocate
ET_EXEC segments.

Page-level permissions: permissions are applied to an entire page. If
multiple PT_LOAD segments share a page, the implementation unions their
flags, which may grant broader page permissions than each individual
byte range would suggest.

ELF validation depth: the loader validates several important header and
segment bounds, but does not implement every ELF ABI consistency check,
relocation rule or security hardening check.

Signal classification: SIGSEGV is used as a user-space approximation of
a page-fault notification. Correctly distinguishing all possible causes
requires care; not every SIGSEGV is necessarily a missing-page event.

Concurrency: global loader state and counters are designed for a
single-threaded test execution model, not concurrent loading or
multi-threaded fault handling.

Portability: the design depends on Linux-specific facilities and 32-bit
x86 executable conventions.

12. FUTURE ENHANCEMENTS

Use a dedicated, preallocated alternate signal stack (sigaltstack) and
reduce signal-handler operations to async-signal-safe actions.

Add stronger ELF validation, including alignment constraints, segment
ordering/overlap checks, and more comprehensive overflow checks.

Support a controlled address-space reservation strategy to avoid
collisions with the loader and stack.

Track per-page metadata (segment ownership, permissions, file-backed
bytes and load state) to improve diagnostics and metrics.

Add automated tests for malformed ELF headers, truncated files, BSS
zero-fill, page-boundary overlaps and protection violations.

Separate loader state into a context structure rather than global
variables.

Add support for additional ELF types or architectures only after
implementing their relocation, startup and ABI requirements.

Report per-segment and per-page metrics, and distinguish fault attempts
from successful page allocations.

13. CONCLUSION

SimpleSmartLoader demonstrates the central idea of demand paging in a
compact user-space ELF loader. It defers loading PT_LOAD contents until
execution first touches the relevant virtual page, uses SIGSEGV to
detect those first accesses, and maps/populates pages on demand. It also
validates key ELF metadata, applies memory permissions and reports basic
memory metrics. The implementation is suitable as an educational
prototype for studying ELF program headers, virtual memory, page faults,
memory protection and lazy loading. Its simplified startup model and
signal-handler limitations should be addressed before considering it a
general-purpose or production loader.

APPENDIX A – PROJECT DIRECTORY LAYOUT

SimpleSmartLoader/├── launcher/│ ├── launch.c│ └── Makefile├── loader/│
├── loader.c│ ├── loader.h│ └── Makefile├── test/│ ├── fib.c│ ├── sum.c│
├── mergesort.c│ └── Makefile├── bin/└── Makefile

APPENDIX B – IMPORTANT IMPLEMENTATION NOTES

The root Makefile is the build path documented by the supplied README.
The nested loader/Makefile and launcher/Makefile describe a
shared-library build arrangement, but the root Makefile directly
compiles launcher/launch.c together with loader/loader.c. For the
documented workflow, use the root directory’s make and make run targets.

The code’s cleanup routine is called after load_and_run_elf() returns
and is also called on fatal faults. This is intended to release all
recorded mappings and metadata. The implementation assumes a page that
was successfully mmap()ed is recorded before later operations can fail,
allowing cleanup to unmap it.
