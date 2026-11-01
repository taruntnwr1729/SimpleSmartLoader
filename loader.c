/*
 * SimpleSmartLoader - a lazy (demand-paged) ELF32 loader.
 *
 * Nothing from the executable is mapped up front. We only read the ELF
 * header and the program header table, install a SIGSEGV handler and jump
 * to the entry point. Every access to a not-yet-mapped page of a PT_LOAD
 * segment raises SIGSEGV; the handler treats it as a page fault, mmap()s
 * exactly ONE page at the faulting (page-aligned) virtual address, fills it
 * from the file, and returns so the faulting instruction is re-executed.
 *
 * Accesses that do not fall inside any PT_LOAD segment (or that violate the
 * permissions of an already mapped page) are real segmentation faults and
 * terminate the program with an error message.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "loader.h"
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

/* Older glibc headers may not define this; kernels < 4.17 ignore it, which
 * is why map_page() also verifies the address mmap() returned. */
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif

/* Global ELF information */
Elf32_Ehdr *ehdr = NULL;
Elf32_Phdr *phdr = NULL;
int fd = -1;

/* Size of the ELF file on disk (used for bounds checks) */
static uint64_t file_size_bytes = 0;

/* System page size (4 KB on x86) */
static size_t page_size = 0;

/*
 * Base addresses of every page we have mmap()ed, so that cleanup can unmap
 * exactly those pages and nothing else. The array is sized once, before the
 * program starts, so no malloc() is needed inside the signal handler.
 */
static uintptr_t *mapped_pages = NULL;
static size_t mapped_capacity = 0;
static volatile size_t mapped_count = 0;

/* Statistics reported after the program finishes */
static volatile unsigned long page_faults = 0;
static volatile unsigned long page_allocations = 0;
static volatile uint64_t internal_frag_bytes = 0;

/*
 * release memory and other cleanups
 */
void loader_cleanup()
{
    if (mapped_pages != NULL)
    {
        for (size_t i = 0; i < mapped_count; i++)
        {
            munmap((void *)mapped_pages[i], page_size);
        }

        free(mapped_pages);
        mapped_pages = NULL;
    }

    mapped_count = 0;
    mapped_capacity = 0;

    free(phdr);
    phdr = NULL;

    free(ehdr);
    ehdr = NULL;

    if (fd != -1)
    {
        close(fd);
        fd = -1;
    }
}

/*
 * Read exactly count bytes from file offset `offset` (does not move the
 * shared file offset, and is safe to call from the signal handler).
 */
static int pread_full(int file_descriptor, void *buffer, size_t count, off_t offset)
{
    size_t total = 0;

    while (total < count)
    {
        ssize_t bytes_read = pread(
            file_descriptor,
            (char *)buffer + total,
            count - total,
            offset + (off_t)total
        );

        if (bytes_read < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            return -1;
        }

        if (bytes_read == 0)
        {
            break;
        }

        total += (size_t)bytes_read;
    }

    return (total == count) ? 0 : -1;
}

/*
 * Return the PT_LOAD segment whose in-memory range [p_vaddr, p_vaddr+p_memsz)
 * contains addr, or NULL if there is none.
 */
static Elf32_Phdr *find_load_segment(uint64_t addr)
{
    for (int i = 0; i < ehdr->e_phnum; i++)
    {
        Elf32_Phdr *current = &phdr[i];

        if (current->p_type != PT_LOAD)
        {
            continue;
        }

        uint64_t start = current->p_vaddr;
        uint64_t end = start + current->p_memsz;

        if (addr >= start && addr < end)
        {
            return current;
        }
    }

    return NULL;
}

/* Convert ELF segment flags (PF_*) to mmap/mprotect protection bits. */
static int flags_to_prot(Elf32_Word flags)
{
    int prot = 0;

    if (flags & PF_R) prot |= PROT_READ;
    if (flags & PF_W) prot |= PROT_WRITE;
    if (flags & PF_X) prot |= PROT_EXEC;

    return prot;
}

/*
 * Allocate and populate ONE page of the program at the page-aligned virtual
 * address page_addr.
 *
 * A page can overlap more than one PT_LOAD segment (e.g. the last page of
 * .text and the first page of .data when they are not page-separated), so
 * every PT_LOAD segment overlapping the page contributes its file bytes.
 * Bytes of the page not backed by the file (.bss, or padding outside any
 * segment) stay zero because anonymous memory is zero-filled.
 *
 * Returns 0 on success, -1 on failure (message already printed).
 */
static int map_page(uint64_t page_addr)
{
    uint64_t page_end = page_addr + page_size;

    if (mapped_count >= mapped_capacity)
    {
        fprintf(stderr, "Error: page bookkeeping table is full\n");
        return -1;
    }

    /*
     * Map writable first so we can copy the contents in. NOREPLACE makes the
     * kernel refuse (EEXIST) instead of silently replacing a mapping that
     * already exists - e.g. one belonging to the loader itself.
     */
    void *page = mmap(
        (void *)(uintptr_t)page_addr,
        page_size,
        PROT_READ | PROT_WRITE,
        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE,
        -1,
        0
    );

    if (page == MAP_FAILED)
    {
        perror("Error mapping page for PT_LOAD segment");
        return -1;
    }

    if ((uint64_t)(uintptr_t)page != page_addr)
    {
        /* Old kernel treated the address as a hint and put it elsewhere */
        munmap(page, page_size);
        fprintf(stderr,
                "Error: could not map page at 0x%llx (address range in use)\n",
                (unsigned long long)page_addr);
        return -1;
    }

    mapped_pages[mapped_count++] = (uintptr_t)page;

    int prot = 0;
    uint64_t covered = 0;   /* bytes of this page that belong to a segment */

    for (int i = 0; i < ehdr->e_phnum; i++)
    {
        Elf32_Phdr *seg = &phdr[i];

        if (seg->p_type != PT_LOAD)
        {
            continue;
        }

        uint64_t seg_start = seg->p_vaddr;
        uint64_t seg_file_end = seg_start + seg->p_filesz;
        uint64_t seg_mem_end = seg_start + seg->p_memsz;

        /* Part of this page covered by the segment's in-memory image */
        uint64_t lo = (page_addr > seg_start) ? page_addr : seg_start;
        uint64_t hi = (page_end < seg_mem_end) ? page_end : seg_mem_end;

        if (lo >= hi)
        {
            continue;
        }

        covered += hi - lo;
        prot |= flags_to_prot(seg->p_flags);

        /* Part of that which is backed by bytes in the file */
        uint64_t file_hi = (page_end < seg_file_end) ? page_end : seg_file_end;

        if (file_hi > lo)
        {
            if (pread_full(fd,
                           (void *)(uintptr_t)lo,
                           (size_t)(file_hi - lo),
                           (off_t)(seg->p_offset + (lo - seg_start))) < 0)
            {
                fprintf(stderr, "Error reading segment data from ELF file\n");
                return -1;
            }
        }
    }

    /* Now that the contents are in place, apply the segment's real permissions */
    if (mprotect(page, page_size, prot) < 0)
    {
        perror("Error setting page protection");
        return -1;
    }

    if (covered > page_size)
    {
        covered = page_size;    /* only possible with overlapping segments */
    }

    page_allocations++;
    internal_frag_bytes += page_size - covered;

    return 0;
}

/* Fatal error from inside the handler: report, clean up and exit. */
static void fatal_fault(const char *reason, uint64_t addr)
{
    fprintf(stderr, "SimpleSmartLoader: %s at address 0x%llx\n",
            reason, (unsigned long long)addr);
    loader_cleanup();
    exit(EXIT_FAILURE);
}

/*
 * SIGSEGV handler = our "page fault handler".
 */
static void segv_handler(int sig, siginfo_t *info, void *ucontext)
{
    (void)sig;
    (void)ucontext;

    uint64_t fault_addr = (uint64_t)(uintptr_t)info->si_addr;

    /* Page exists but the access was not permitted: a genuine bug */
    if (info->si_code == SEGV_ACCERR)
    {
        fatal_fault("memory protection violation", fault_addr);
    }

    /* The address must belong to a PT_LOAD segment to be a lazy-load fault */
    if (find_load_segment(fault_addr) == NULL)
    {
        fatal_fault("invalid memory access (not inside any PT_LOAD segment)",
                    fault_addr);
    }

    page_faults++;

    uint64_t page_addr = fault_addr & ~((uint64_t)page_size - 1);

    if (map_page(page_addr) < 0)
    {
        fatal_fault("failed to service page fault", fault_addr);
    }

    /* Returning re-executes the faulting instruction, now on a mapped page */
}

/* Print the statistics required by the assignment. */
static void print_report(void)
{
    printf("Total page faults        = %lu\n", page_faults);
    printf("Total page allocations   = %lu\n", page_allocations);
    printf("Total internal fragmentation = %.2f KB\n",
           (double)internal_frag_bytes / 1024.0);
}

/*
 * Load and run the ELF executable file
 */
void load_and_run_elf(char **exe)
{
    if (exe == NULL || exe[1] == NULL)
    {
        fprintf(stderr, "Error: executable path is MISSING\n");
        return;
    }

    page_faults = 0;
    page_allocations = 0;
    internal_frag_bytes = 0;
    mapped_count = 0;

    long ps = sysconf(_SC_PAGESIZE);

    if (ps <= 0)
    {
        perror("Error DETERMINE page size");
        return;
    }

    page_size = (size_t)ps;

    /* Open ELF file */
    fd = open(exe[1], O_RDONLY);

    if (fd < 0)
    {
        perror("Error OPENING ELF file");
        return;
    }

    /* Find file size */
    off_t file_size = lseek(fd, 0, SEEK_END);

    if (file_size < 0)
    {
        perror("Error DETERMINE file size");
        loader_cleanup();
        return;
    }

    if (file_size == 0)
    {
        fprintf(stderr, "Error: ELF file is EMPTY\n");
        loader_cleanup();
        return;
    }

    file_size_bytes = (uint64_t)file_size;

    if (file_size_bytes < sizeof(Elf32_Ehdr))
    {
        fprintf(stderr, "Error: file too small to be an ELF file\n");
        loader_cleanup();
        return;
    }

    /* Read ONLY the ELF header - segments are loaded lazily later */
    ehdr = malloc(sizeof(Elf32_Ehdr));

    if (ehdr == NULL)
    {
        perror("Error allocating memory for ELF header");
        loader_cleanup();
        return;
    }

    if (pread_full(fd, ehdr, sizeof(Elf32_Ehdr), 0) < 0)
    {
        fprintf(stderr, "Error reading ELF header\n");
        loader_cleanup();
        return;
    }

    /* Validate ELF magic */
    if (memcmp(ehdr->e_ident, ELFMAG, SELFMAG) != 0)
    {
        fprintf(stderr, "Error: NOT a valid ELF file\n");
        loader_cleanup();
        return;
    }

    /* Validate 32-bit ELF */
    if (ehdr->e_ident[EI_CLASS] != ELFCLASS32)
    {
        fprintf(stderr, "Error: ELF file is NOT 32-bit\n");
        loader_cleanup();
        return;
    }

    /* Validate required ELF type */
    if (ehdr->e_type != ET_EXEC)
    {
        fprintf(stderr, "Error: ELF file is not an executable!! \n");
        loader_cleanup();
        return;
    }

    /* Validate x86 architecture */
    if (ehdr->e_machine != EM_386)
    {
        fprintf(stderr, "Error: ELF file is not for x86 (32-bit)\n");
        loader_cleanup();
        return;
    }

    /* Validate program header information */
    if (ehdr->e_phnum == 0)
    {
        fprintf(stderr, "Error: no program headers found !?\n");
        loader_cleanup();
        return;
    }

    if (ehdr->e_phentsize != sizeof(Elf32_Phdr))
    {
        fprintf(stderr, "Error: invalid program header size\n");
        loader_cleanup();
        return;
    }

    /* Check that program header table lies inside the file */
    uint64_t phdr_size = (uint64_t)ehdr->e_phnum * ehdr->e_phentsize;
    uint64_t phdr_end = (uint64_t)ehdr->e_phoff + phdr_size;

    if (phdr_end > file_size_bytes)
    {
        fprintf(stderr, "Error: invalid program header table\n");
        loader_cleanup();
        return;
    }

    /* Read ONLY the program header table */
    phdr = malloc((size_t)phdr_size);

    if (phdr == NULL)
    {
        perror("Error allocating memory for program headers");
        loader_cleanup();
        return;
    }

    if (pread_full(fd, phdr, (size_t)phdr_size, (off_t)ehdr->e_phoff) < 0)
    {
        fprintf(stderr, "Error reading program header table\n");
        loader_cleanup();
        return;
    }

    /*
     * Validate every PT_LOAD segment (without loading anything) and compute
     * an upper bound on the number of pages the program can ever fault in.
     */
    size_t max_pages = 0;

    for (int i = 0; i < ehdr->e_phnum; i++)
    {
        Elf32_Phdr *current = &phdr[i];

        if (current->p_type != PT_LOAD)
        {
            continue;
        }

        if (current->p_memsz < current->p_filesz)
        {
            fprintf(stderr, "Error: invalid segment sizes\n");
            loader_cleanup();
            return;
        }

        uint64_t segment_file_end =
            (uint64_t)current->p_offset + current->p_filesz;

        if (segment_file_end > file_size_bytes)
        {
            fprintf(stderr, "Error: invalid segment file offset\n");
            loader_cleanup();
            return;
        }

        uint64_t segment_virtual_start = current->p_vaddr;
        uint64_t segment_virtual_end =
            segment_virtual_start + current->p_memsz;

        if (segment_virtual_end > ((uint64_t)1 << 32))
        {
            fprintf(stderr, "Error: segment exceeds 32-bit address space\n");
            loader_cleanup();
            return;
        }

        if (current->p_memsz > 0)
        {
            uint64_t first_page = segment_virtual_start / page_size;
            uint64_t last_page = (segment_virtual_end - 1) / page_size;
            max_pages += (size_t)(last_page - first_page + 1);
        }
    }

    /* The entry point must lie inside a PT_LOAD segment */
    if (find_load_segment((uint64_t)ehdr->e_entry) == NULL)
    {
        fprintf(stderr,
                "Error: could not find PT_LOAD segment containing entry point\n");
        loader_cleanup();
        return;
    }

    mapped_pages = calloc(max_pages, sizeof(uintptr_t));

    if (mapped_pages == NULL)
    {
        perror("Error allocating page bookkeeping table");
        loader_cleanup();
        return;
    }

    mapped_capacity = max_pages;

    /* Install the page-fault (SIGSEGV) handler */
    struct sigaction sa, old_sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = segv_handler;
    sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);

    if (sigaction(SIGSEGV, &sa, &old_sa) < 0)
    {
        perror("Error installing SIGSEGV handler");
        loader_cleanup();
        return;
    }

    /*
     * Treat the entry address directly as the _start function. No memory
     * for it exists yet: the very first instruction fetch faults, and the
     * handler maps the page containing it.
     */
    typedef int (*entry_point_func)(void);

    entry_point_func _start = (entry_point_func)(uintptr_t)ehdr->e_entry;

    /* Execute the loaded program */
    int result = _start();

    /* Back to default behaviour for any later (real) faults in the loader */
    sigaction(SIGSEGV, &old_sa, NULL);

    printf("User _start return value = %d\n", result);
    print_report();
}
