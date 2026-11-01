#include "loader.h"
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char** argv) 
{
    if (argc != 2) {
        printf("Usage: %s <ELF Executable> \n", argv[0]);
        exit(1);
    }
    
    // Pass argv (char**) to match loader.h and loader.c (which expects exe[1])
    load_and_run_elf(argv);
    
    // Invoke the cleanup routine inside the loader  
    loader_cleanup();
    
    return 0;
}
