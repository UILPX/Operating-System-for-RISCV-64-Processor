/*! @file elf.c‌‌‍‍‌‍⁠‌‌​‌‌‌⁠‍‌‌​⁠‍‌‌‌‍​⁠‍‌‌‍⁠​‌‌‍‌​⁠​‍‌‌‌‌‌⁠‍‍‌​⁠⁠‌‌‌​‌​‌‍‌‍‌‍‌‌‍‍​⁠​⁠‌​‍‍‌⁠‌‍‌‍‌​‌‌‍​‌​​‍‌‍‌‍‌​⁠‌‌‍‍‍‌‌‌‌​⁠⁠‌
    @brief ELF file loader
    @copyright Copyright (c) 2024-2025 University of Illinois
    @license SPDX-License-identifier: NCSA

*/

#ifdef ELF_TRACE
#define TRACE
#endif

#ifdef ELF_DEBUG
#define DEBUG
#endif

#include "elf.h"

#include <stdint.h>

#include "conf.h"
#include "error.h"
#include "memory.h"
#include "misc.h"
#include "string.h"
#include "uio.h"

// Offsets into e_ident

#define EI_CLASS 4
#define EI_DATA 5
#define EI_VERSION 6
#define EI_OSABI 7
#define EI_ABIVERSION 8
#define EI_PAD 9

// ELF header e_ident[EI_CLASS] values

#define ELFCLASSNONE 0
#define ELFCLASS32 1
#define ELFCLASS64 2

// ELF header e_ident[EI_DATA] values

#define ELFDATANONE 0
#define ELFDATA2LSB 1
#define ELFDATA2MSB 2

// ELF header e_ident[EI_VERSION] values

#define EV_NONE 0
#define EV_CURRENT 1

// ELF header e_type values
/*
    e_type classification:
    ET_NONE: An unknown type.
    ET_REL: A relocatable file.
    ET_EXEC: An executable file.
    ET_DYN: A shared object.
    ET_CORE: A core file.
*/
enum elf_et { ET_NONE = 0, ET_REL, ET_EXEC, ET_DYN, ET_CORE };

/*! @struct elf64_ehdr
    @brief ELF header struct
*/
struct elf64_ehdr {
    unsigned char e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
};

/*! @enum elf_pt
    @brief Program header p_type values
*/
enum elf_pt { PT_NULL = 0, PT_LOAD, PT_DYNAMIC, PT_INTERP, PT_NOTE, PT_SHLIB, PT_PHDR, PT_TLS };

// Program header p_flags bits

#define PF_X 0x1
#define PF_W 0x2
#define PF_R 0x4

// Program Load Area
#define LOAD_START 0x0C0000000UL
#define LOAD_END 0x100000000UL

/*! @struct elf64_phdr
    @brief Program header struct
*/
struct elf64_phdr {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
};

// ELF header e_machine values (short list)

#define EM_RISCV 243
/**
 * \brief Validates and loads an ELF file into memory.
 *
 * This function validates an ELF file, then loads its contents into memory,
 * returning the start of the entry point through \p eptr.
 *
 * The loader processes only program header entries of type `PT_LOAD`. The layouts
 * of structures and magic values can be found in the Linux ELF header file
 * `<uapi/linux/elf.h>`
 * The implementation should ensure that all loaded sections of the program are
 * mapped within the memory range `0x80100000` to `0x81000000`.
 *
 * Let's do some reading! The following documentation will be very helpful!
 * [Helpful doc](https://linux.die.net/man/5/elf)
 * Good luck!
 * [Educational video](https://www.youtube.com/watch?v=dQw4w9WgXcQ)
 *
 * \param[in]  uio  Pointer to an user I/O corresponding to the ELF file.
 * \param[out] eptr   Double pointer used to return the ELF file's entry point.
 *
 * \return 0 on success, or a negative error code on failure.
 */
int elf_load(struct uio* uio, void (**eptr)(void)) {
    // FIXME
    trace("%s()", __func__);
    // NULL checking for pointers
    if(uio == NULL || eptr == NULL) return -EINVAL;

    // CHECK ELF HEADER
    // load elf header into struct for easier access
    struct elf64_ehdr elf_header;
    long phoff = 0;
    // set start to 0
    long readcheck = uio_cntl(uio, FCNTL_SETPOS, &phoff);
    if(readcheck < 0) return -EIO;
    readcheck = uio_read(uio, &elf_header, sizeof(struct elf64_ehdr));
    // header is not long enough, invalid file
    if(readcheck != sizeof(struct elf64_ehdr)) return -EIO;
    if(elf_header.e_ehsize != sizeof(struct elf64_ehdr)) return -EIO;

    // check e_ident
    // check MAG
    if(elf_header.e_ident[0] != 0x7f) return -EINVAL;
    if(elf_header.e_ident[1] != 'E') return -EINVAL;
    if(elf_header.e_ident[2] != 'L') return -EINVAL;
    if(elf_header.e_ident[3] != 'F') return -EINVAL;

    // check class
    if(elf_header.e_ident[EI_CLASS] != ELFCLASS64) return -EINVAL;
    // check data
    if(elf_header.e_ident[EI_DATA] != ELFDATA2LSB) return -EINVAL;
    // check version
    if(elf_header.e_ident[EI_VERSION] != EV_CURRENT) return -EINVAL;
    // check OS and ABI
    if(elf_header.e_ident[EI_OSABI] > 1) return -EINVAL;
    // check ABI version to be 0
    if(elf_header.e_ident[EI_ABIVERSION] != 0) return -EINVAL;
    // check if paddings are 0
    for(int i = EI_PAD; i < 16; i++){
        if(elf_header.e_ident[i] != 0) return -EINVAL;
    }

    // check if e_type is in range
    if(elf_header.e_type == ET_NONE) return -EINVAL;
    if(elf_header.e_type == ET_CORE) return -EINVAL;

    // check e_machine
    if(elf_header.e_machine != EM_RISCV) return -EINVAL;

    // check e_version
    if(elf_header.e_version == 0) return -EINVAL;

    // e_entry will loaded
    *eptr = (void (*)(void))elf_header.e_entry;

    // e_phoff: programer header table offset
    if(elf_header.e_phoff == 0) return 0;
    // e_shoff: section header table offset

    // e_flags don't need to be checked
    // e_ehsize: elf header size

    // e_phentsize: program header size in byte
    if(elf_header.e_phentsize != sizeof(struct elf64_phdr)) return -EINVAL;
    // e_phnum: # of program header

    // e_shentsize: section header size in byte
    // e_shnum: # of section header

    // e_shstrndx: section header table index of the entry associated with the section name string table

    // CHECK PROGRAM HEADER
    // load program header into struct for easier access
    struct elf64_phdr program_header;
    for(int ph_num = 0; ph_num < elf_header.e_phnum; ph_num++){
        // setup the start point to the offset
        phoff = elf_header.e_phoff + ph_num*elf_header.e_phentsize;
        readcheck = uio_cntl(uio, FCNTL_SETPOS, &phoff);
        if(readcheck < 0) return -EIO;
        // read program header out
        readcheck = uio_read(uio, &program_header, sizeof(struct elf64_phdr));
        // length not matched
        if(readcheck != sizeof(struct elf64_phdr)) return -EIO;

        // check the type of the program, only load program with type PT_LOAD
        // if it's not load type, we skip it
        if(program_header.p_type != PT_LOAD) continue;
        // we won't bother about flags now
        // check if the file is empty
        if(program_header.p_filesz == 0) continue;
        // check if the file size is <= memory size
        if(program_header.p_filesz > program_header.p_memsz) continue;

        // check if virtual address is in range
        if(program_header.p_vaddr < LOAD_START) continue;
        if(program_header.p_vaddr + program_header.p_memsz > LOAD_END) continue;

        // check p_align
        if(program_header.p_align != 0 && program_header.p_align != 1){
            if(program_header.p_align <= 0) continue;
            if(program_header.p_vaddr % program_header.p_align != program_header.p_offset % program_header.p_align)
                continue;
        }

        // all check passed, begin to load the program
        // set up offset
        phoff = program_header.p_offset;
        readcheck = uio_cntl(uio, FCNTL_SETPOS, &phoff);
        if(readcheck < 0) return -EIO;
        // allocate and map the user range memory for the program
        // calculate flags
        int rwxug_flags = PTE_R | PTE_W;
        void * vp = alloc_and_map_range(program_header.p_vaddr, program_header.p_memsz, rwxug_flags);
        //void* pp = alloc_phys_pages(ROUND_UP(program_header.p_memsz, PAGE_SIZE)/PAGE_SIZE);
        //map_range(program_header.p_vaddr, program_header.p_memsz, pp, rwxug_flags);
        // load the program
        readcheck = uio_read(uio, vp, program_header.p_filesz);
        if(readcheck != program_header.p_filesz) return -EIO;
        // zero initialize the rest area
        memset((void *)((uintptr_t)vp + program_header.p_filesz), 0, program_header.p_memsz - program_header.p_filesz);

        // set flags
        rwxug_flags = PTE_U;
        if(program_header.p_flags & PF_R) rwxug_flags |= PTE_R;
        if(program_header.p_flags & PF_W) rwxug_flags |= PTE_W;
        if(program_header.p_flags & PF_X) rwxug_flags |= PTE_X;
        set_range_flags(vp, program_header.p_memsz, rwxug_flags);
    }
    
    return 0;
}