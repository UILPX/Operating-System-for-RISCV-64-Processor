/*! @file process.c
    @brief user process
    @copyright Copyright (c) 2024-2025 University of Illinois
    @license SPDX-License-identifier: NCSA

*/

/*!
 * @brief Enables trace messages for process.c
 */
#ifdef PROCESS_TRACE
#define TRACE
#endif

/*!
 * @brief Enables debug messages for process.c
 */
#ifdef PROCESS_DEBUG
#define DEBUG
#endif

#include "process.h"

#include "conf.h"
#include "elf.h"
#include "error.h"
#include "filesys.h"
#include "heap.h"
#include "memory.h"
#include "misc.h"
#include "riscv.h"
#include "string.h"
#include "thread.h"
#include "trap.h"
#include "uio.h"

// COMPILE-TIME PARAMETERS
//

/*!
 * @brief Maximum number of processes
 */
#ifndef NPROC
#define NPROC 16
#endif

// INTERNAL FUNCTION DECLARATIONS
//

static int build_stack(void* stack, int argc, char** argv);

static void fork_func(struct condition* forked, struct trap_frame* tfr);

// INTERNAL GLOBAL VARIABLES
//

// creating static allocation arrays -- UNUSED for cp3
static struct process proc_storage[NPROC];
static struct trap_frame tfr_storage[NPROC];

/*!
 * @brief The main user process struct
 */
static struct process main_proc;

struct process* proctab[NPROC] = {&main_proc};

// EXPORTED GLOBAL VARIABLES
//

char procmgr_initialized = 0;

// EXPORTED FUNCTION DEFINITIONS
//

void procmgr_init(void) {
    assert(memory_initialized && heap_initialized);
    assert(!procmgr_initialized);

    main_proc.tid = running_thread();
    main_proc.mtag = active_mspace();
    thread_set_process(main_proc.tid, &main_proc);
    procmgr_initialized = 1;
}

int process_exec(struct uio* exefile, int argc, char** argv) {
    // FIXME
    // clear currently running process memory/stack, replace with new executable
    // currently all user processes share the same memory space
    assert(procmgr_initialized);
    //struct process* proc = proctab[0]; // pid 0 = main_proc

    //build new stack
    void* phys_page = alloc_phys_page();
    int stack_size = build_stack(phys_page, argc, argv);
    uintptr_t* user_argv = (uintptr_t*)(UMEM_END_VMA - stack_size);
    if (stack_size < 0) return stack_size;

    void* stack_page = (void*)(UMEM_END_VMA - PAGE_SIZE); //umem_end_vma = top of user virt memory 
    reset_active_mspace();
    map_page((uintptr_t)stack_page, phys_page, PTE_R | PTE_W | PTE_U);

    // load elf
    void (*entry)(void); // function pointer bc that's what elf_load takes
    int ret = elf_load(exefile, &entry);
    uio_close(exefile);
    if (ret < 0) return ret;

    // jump to user mode by using trap
    struct trap_frame tfr;
    memset(&tfr, 0, sizeof(tfr));
    tfr.sp = (void*)(UMEM_END_VMA - stack_size); // top of stack we built
    tfr.sepc = (void*)entry;
    tfr.a0 = (long)argc;
    tfr.a1 = (long)user_argv; // a1 should be pointer to argv calculated in build_stack
    tfr.sstatus = csrr_sstatus();
    // MUST set spp/spie before sret
    tfr.sstatus |= RISCV_SSTATUS_SPIE; // enable intrs in user mode
    tfr.sstatus &= ~RISCV_SSTATUS_SPP; // set SPP = 0 
    trap_frame_jump(&tfr,  running_thread_stack_base()); // sscratch gets kernel stack anchor in case of trap

    return 0;
}

int process_fork(const struct trap_frame* tfr) { // tfr belongs to parent process
    // FIXME
    // fork child process
    // create new struct for child, copy parent i/o objs, spawn new thread for child (except,for cp2, there's only one kernel thread)
    // use parent's trap frame to return to u mode (tell parent it's done w/ trap frame)
    assert(procmgr_initialized);
    struct process * parent = running_thread_process();// changed for cp3
    
    int slot = -1;
    for (int i = 0; i < NPROC; i++){
        if (!proctab[i]) {
            slot = i;
            break;
        }
    } // check for empty slots
    if (slot < 0) return -EMPROC;
    
    struct process * child = kcalloc(1, sizeof(struct process)); // no more static allocation
    if (!child) return -ENOMEM;
    child->pid = slot;
    child->mtag = clone_active_mspace(); // changed for cp3
    if (!child->mtag){
        kfree(child); // child can't run 
        return -ENOMEM;
    }

    for(int i = 0; i < PROCESS_UIOMAX; i++){ // duplicate parent's file descriptors
        if (parent->uiotab[i]) { // quick check
            child->uiotab[i] = parent->uiotab[i]; 
            uio_addref(child->uiotab[i]); // increment refcnt to avoid dangling pointer
        }
    }

    // copy trap frame
    struct trap_frame * child_tfr = kmalloc(sizeof(struct trap_frame)); // changed for cp3
    if (!child_tfr) {
        kfree(child);
        return -ENOMEM;
    } 
    *child_tfr = *tfr;
    child_tfr->a0 = 0; // return 0 to child

    proctab[slot] = child; // add child to process table

    //spawn a new thread for the child -- fork_func is the entry point
    struct condition fork_done;
    condition_init(&fork_done, "fork_done");
    // pass a FUNCTION POINTER, don't call the actual fork_func function
    int child_tid = spawn_thread("child", (void(*)(void))fork_func, &fork_done, child_tfr); // arguments are passed as a0 and a1 when thread created
    if (child_tid < 0){
        proctab[slot] = NULL;
        kfree(child_tfr);
        free_mspace(child->mtag);
        kfree(child);
        return child_tid;
    }
    thread_set_process(child_tid, child); // link them together
    child->tid = child_tid;

    //condition_wait(&fork_done); // not needed??
    return child->tid; // return tid to the parent
}

/** \brief
 *
 *
 *  Discard memory space, close your associated uio, free the memory you're supposed to free.
 *
 *
 */
void process_exit(void) {
    // FIXME
    // discard memory space, close uio, free memory, exit thread
    // free process struct
    // reminder: everything shares the same memory space for now (main_proc.mtag)

    struct process* proc = proctab[0];
    discard_active_mspace();

    for (int i = 0; i < PROCESS_UIOMAX; i++){
        if (proc->uiotab[i]) { // if uio exists
            uio_close(proc->uiotab[i]);
            proc->uiotab[i] = NULL; // make sure to get pointer too
        }
    }

    proctab[0] = NULL;
    // since we're using static allocated memory, we only clear the slot in proctab
    running_thread_exit();
}

// INTERNAL FUNCTION DEFINITIONS
//

/**
 * \brief Builds the initial user stack for a new process.
 *
 * Builds the stack for a new process, including the argument vector (\p argv)
 * and the strings it points to. Note that \p argv must contain \p argc + 1
 * elements (the last one is a NULL pointer).
 *
 * Remember to round the final stack size up to a multiple of 16 bytes
 * (RISC-V ABI requirement).
 *
 * \param[in,out] stack  Pointer to the stack page (destination buffer).
 * \param[in]     argc   Number of arguments in \p argv.
 * \param[in]     argv   Array of argument pointers; length is \p argc+1 and
 *                       \p argv[argc] must be NULL.
 *
 * \return Size of the stack page on success; negative error code on failure.
 */
int build_stack(void* stack, int argc, char** argv) {
    size_t stksz, argsz;
    uintptr_t* newargv;
    char* p;
    int i;

    // We need to be able to fit argv[] on the initial stack page, so _argc_
    // cannot be too large. Note that argv[] contains argc+1 elements (last one
    // is a NULL pointer).

    if (PAGE_SIZE / sizeof(char*) - 1 < argc) return -ENOMEM;

    stksz = (argc + 1) * sizeof(char*);

    // Add the sizes of the null-terminated strings that argv[] points to.

    for (i = 0; i < argc; i++) {
        argsz = strlen(argv[i]) + 1;
        if (PAGE_SIZE - stksz < argsz) return -ENOMEM;
        stksz += argsz;
    }

    // Round up stksz to a multiple of 16 (RISC-V ABI requirement).

    stksz = ROUND_UP(stksz, 16);
    assert(stksz <= PAGE_SIZE);

    // Set _newargv_ to point to the location of the argument vector on the new
    // stack and set _p_ to point to the stack space after it to which we will
    // copy the strings. Note that the string pointers we write to the new
    // argument vector must point to where the user process will see the stack.
    // The user stack will be at the highest page in user memory, the address of
    // which is `(UMEM_END_VMA - PAGE_SIZE)`. The offset of the _p_ within the
    // stack is given by `p - newargv'.

    newargv = stack + PAGE_SIZE - stksz;
    p = (char*)(newargv + argc + 1);

    for (i = 0; i < argc; i++) {
        newargv[i] = (UMEM_END_VMA - PAGE_SIZE) + ((void*)p - (void*)stack);
        argsz = strlen(argv[i]) + 1;
        memcpy(p, argv[i], argsz);
        p += argsz;
    }

    newargv[argc] = 0;
    return stksz;
}

/**
 * \brief Function to be executed by the child process after fork.
 * This is a very beautiful function.
 * Tell the parent process that it is done with the trap frame, then jumps to user space (hint:
 * which function should we use?)
 *
 * \param[in] done  Pointer to a condition variable to signal parent
 * \param[in] tfr   Pointer to a trap frame
 *
 * \return NONE (very important, this is a hint)
 */
void fork_func(struct condition* done, struct trap_frame* tfr) {
    // FIXME
    if (done != NULL) {
        condition_broadcast(done);  // only signal parent if a cond variable is given
    }
    tfr->a0 = 0;
    trap_frame_jump(tfr,  running_thread_stack_base()); // go to user mode
}