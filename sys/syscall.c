/*! @file syscall.c
    @brief system call handlers
    @copyright Copyright (c) 2024-2025 University of Illinois
    @license SPDX-License-identifier: NCSA
*/

#ifdef SYSCALL_TRACE
#define TRACE
#endif

#ifdef SYSCALL_DEBUG
#define DEBUG
#endif

#include "conf.h"
#include "console.h"
#include "device.h"
#include "error.h"
#include "filesys.h"
#include "heap.h"
#include "intr.h"
#include "memory.h"
#include "misc.h"
#include "process.h"
#include "scnum.h"
#include "string.h"
#include "thread.h"
#include "timer.h"
#include "uio.h"

// EXPORTED FUNCTION DECLARATIONS
//

extern void handle_syscall(struct trap_frame *tfr);  // called from excp.c

// INTERNAL FUNCTION DECLARATIONS
//

static int64_t syscall(const struct trap_frame *tfr);

static int sysexit(void);
static int sysexec(int fd, int argc, char **argv);
static int sysfork(const struct trap_frame *tfr);
static int syswait(int tid);
static int sysprint(const char *msg);
static int sysusleep(unsigned long us);

static int sysfsdelete(const char *path);
static int sysfscreate(const char *path);

static int sysopen(int fd, const char *path);
static int sysclose(int fd);
static long sysread(int fd, void *buf, size_t bufsz);
static long syswrite(int fd, const void *buf, size_t len);
static int sysfcntl(int fd, int cmd, void *arg);
static int syspipe(int *wfdptr, int *rfdptr);
static int sysuiodup(int oldfd, int newfd);

// EXPORTED FUNCTION DEFINITIONS
//

/**
 * @brief Initiates syscall present in trap frame struct and stores the return address into the sepc
 * @details sepc will be used to return back to program execution after interrupt is handled and
 * sret is called
 * @param tfr pointer to trap frame struct
 * @return void
 */

void handle_syscall(struct trap_frame *tfr) {
    tfr->sepc += 4; 
    int64_t ret = syscall(tfr);   // call dispatcher
    tfr->a0 = ret;                // return value
}

// INTERNAL FUNCTION DEFINITIONS
//

/**
 * @brief Calls specified syscall and passes arguments
 * @details Function uses register a7 to determine syscall number and arguments are passed in from
 * a0-a5 depending on the function
 * @param tfr pointer to trap frame struct
 * @return result of syscall
 */

int64_t syscall(const struct trap_frame *tfr) {
    // in riscv, syscall is stored in a7
    switch (tfr->a7) {
    case SYSCALL_EXIT:
        return sysexit();

    case SYSCALL_EXEC:
        return sysexec(tfr->a0, tfr->a1, (char**)tfr->a2);

    case SYSCALL_FORK:
        return sysfork(tfr);

    case SYSCALL_WAIT:
        return syswait(tfr->a0);

    case SYSCALL_PRINT:
        return sysprint((const char*)tfr->a0);

    case SYSCALL_USLEEP:
        return sysusleep((unsigned long)tfr->a0);

    case SYSCALL_FSCREATE:
        return sysfscreate((const char*)tfr->a0);

    case SYSCALL_FSDELETE:
        return sysfsdelete((const char*)tfr->a0);

    case SYSCALL_OPEN:
        return sysopen(tfr->a0, (const char*)tfr->a1);

    case SYSCALL_CLOSE:
        return sysclose(tfr->a0);

    case SYSCALL_READ:
        return sysread(tfr->a0, (void*)tfr->a1, (size_t)tfr->a2);

    case SYSCALL_WRITE:
        return syswrite(tfr->a0, (const void*)tfr->a1, (size_t)tfr->a2);

    case SYSCALL_FCNTL:
        return sysfcntl(tfr->a0, tfr->a1, (void*)tfr->a2);

    case SYSCALL_PIPE:
        return syspipe((int*)tfr->a0, (int*)tfr->a1);

    case SYSCALL_UIODUP:
        return sysuiodup(tfr->a0, tfr->a1);

    default:
        return -ENOTSUP; 
    }
}

/**
 * @brief Calls process exit
 * @return void
 */

int sysexit(void) { 
    process_exit();
    return 0; 
}

/**
 * @brief Executes new process given a executable and arguments
 * @details Valid fd checks, get current process struct, close fd being executed, finally calls
 * process_exec with arguments and executable io "file"
 * @param fd file descripter idx
 * @param argc number of arguments in argv
 * @param argv array of arguments for multiple args
 * @return result of process_exec, else -EBADFD on invalid file descriptors
 */

int sysexec(int fd, int argc, char **argv) { 
    struct process * proc = running_thread_process(); 
    if (fd < 0 || fd >= PROCESS_UIOMAX || !proc->uiotab[fd]) return -EBADFD;
    return process_exec(proc->uiotab[fd], argc, argv);
}

/**
 * @brief Forks a new child process using process_fork
 * @param tfr pointer to the trap frame
 * @return result of process_fork
 */

int sysfork(const struct trap_frame *tfr) { 
    return process_fork(tfr);
} // cp3

/**
 * @brief Sleeps till a specified child process completes
 * @details Calls thread_join with the thread id the process wishes to wait for
 * @param tid thread_id
 * @return result of thread_join else invalid on invalid thread id
 */

int syswait(int tid) {   
    trace("%s(%d)", __func__, tid);
    if (tid < 0) return -EINVAL;

    int ret = thread_join(tid); // return child thread id of child that exited
   
    if (ret < 0) return -ECHILD;
    return ret;
}

/**
 * @brief Prints to console via kprintf
 * @details Validates that msg string is valid via validate_vstr and pages are mapped, calls kprintf
 * on current running process
 * @param msg string msg in userspace
 * @return 0 on sucess else error from validate_vstr
 */

int sysprint(const char *msg) { 
    int ret = validate_vstr(msg, PTE_R | PTE_U);
    if (ret < 0) return ret;
    kprintf("%s", msg);
    return 0;
}

/**
 * @brief Sleeps process till specificed amount of time has passed
 * @details Creates alarm struct, inits struct with name usleep, which sets the current time via the
 * rd_time() function, taking values from the csr, makes frequency calcuation to determine us has
 * passed before waking process
 * @param us time in us for process to sleep
 * @return 0
 */

int sysusleep(unsigned long us) { 
    if (us == 0) return 0;
    // need to fill out
    struct alarm al;
    alarm_init(&al, "sysusleep");
    alarm_sleep_us(&al, us);
    return 0;
}

/**
 * @brief Creates a new file in the filesystem specified by the path.
 * @details Validates and parses the user provided path for mountpoint name, file name and calls
 * create_file.
 * @param path User provided path string.
 * @return 0 on success, negative error code if error on error.
 */

int sysfscreate(const char *path) { 
    int return_code;

    // validate the current path
    return_code = validate_vstr(path, PTE_R | PTE_U);
    if (return_code < 0) return return_code;

    // copy the path into kernel mem
    size_t len = strlen(path) + 1;
    char* kpath = kmalloc(len);
    if (!kpath) return -ENOMEM;
    memcpy(kpath, path, len);

    
    char* mount_name = NULL;
    char* file_name = NULL;

    // parse for the mountpoint name and file name
    return_code = parse_path(kpath, &mount_name, &file_name);
    if (return_code < 0){
        kfree(kpath);
        return return_code;
    }

    return_code = create_file(mount_name, file_name);
    return return_code;
}

/**
 * @brief Deletes a file in the filesystem specified by the path.
 * @details Validates and parses the user provided path for mountpoint name, file name and calls
 * delete_file.
 * @param path User provided path string.
 * @return 0 on success, negative error code if error on error.
 */

int sysfsdelete(const char *path) { 
    // basically the exact same as sysfscreate tbh
    int return_code;

    // validate the current path
    return_code = validate_vstr(path, PTE_R | PTE_U);
    if (return_code < 0) return return_code;

    // copy the path into kernel mem
    size_t len = strlen(path) + 1;
    char* kpath = kmalloc(len);
    if (!kpath) return -ENOMEM;
    memcpy(kpath, path, len);

    char* mount_name = NULL;
    char* file_name = NULL;

    // parse for the mountpoint name and file name
    return_code = parse_path(kpath, &mount_name, &file_name);
    if (return_code < 0){
        kfree(kpath);
        return return_code;
    }

    return_code = delete_file(mount_name, file_name);
    return return_code;
}

/**
 * @brief Opens a file or device of specified fd for given process
 * @details gets current process, allocates file descriptor (if fd = -1) or uses valid file
 * descriptor given, validates and parses user provided path, calls open_file
 * @param fd file descriptor number
 * @param path User provided path string
 * @return fd number if sucessful else return error that occured -EMFILE or -EBADFD
 */

int sysopen(int fd, const char *path) { 
    //lowk do the same as create and delete to start
    int return_code;
    struct process* proc = running_thread_process();
    if(!proc) return -EINVAL;

    // validate the current path
    return_code = validate_vstr(path, PTE_R | PTE_U);
    if (return_code < 0) return return_code;

    // copy the path into kernel mem
    size_t len = strlen(path) + 1;
    char* kpath = kmalloc(len);
    if (!kpath) return -ENOMEM;
    memcpy(kpath, path, len);

    char* mount_name = NULL;
    char* file_name = NULL;

    // parse for the mountpoint name and file name
    return_code = parse_path(kpath, &mount_name, &file_name);
    if (return_code < 0){
        kfree(kpath);
        return return_code;
    }

    // if fd = -1, allocate file descriptor
    int new_fd = -1;
    if (fd == -1){
        for(int i = 0; i < PROCESS_UIOMAX; i++){
            if (proc->uiotab[i] == NULL){
                new_fd = i; // empty slot found
                break;
            }
        }
        if (new_fd == -1) {
            kfree(kpath);
            return -EMFILE;
        }
    } else new_fd = fd;

    // validate new fd
    if (new_fd == -1 || new_fd >= PROCESS_UIOMAX || proc->uiotab[new_fd] != NULL){
        kfree(kpath);
        return -EBADFD;
    }

    struct uio * u = NULL;
    return_code = open_file(mount_name, file_name, &u);
    if (return_code < 0){
        kfree(kpath);
        return return_code;
    }

    proc->uiotab[new_fd] = u; // store in proc tab
    kfree(kpath);
    return new_fd;

}

/**
 * @brief Closes file or device of specified fd for given process
 * @details gets current process, calls close function of the io, deallocates the file descriptor
 * @param fd file descriptor
 * @return 0 on success, error on invalid file descriptor or empty file descriptor
 */

int sysclose(int fd) { 
    struct process * proc = running_thread_process();
    if (fd < 0 || fd >= PROCESS_UIOMAX) return -EBADFD;
    if (proc->uiotab[fd] == NULL) return -EBADFD;

    struct uio * u = proc->uiotab[fd]; // save before setting invalid fd
    proc->uiotab[fd] = NULL;
    uio_close(u); 

    return 0;
}

/**
 * @brief Calls read function of file io on given buffer
 * @details get current process, valid file descriptor checks, find io struct via file descriptor,
 * validate buffer, call ioread with given buffer
 * @param fd file descriptor number
 * @param buf pointer to buffer
 * @param bufsz number of bytes to be read
 * @return number of bytes read
 */

long sysread(int fd, void *buf, size_t bufsz) { 
    struct process * proc = running_thread_process();
    if (fd < 0 || fd >= PROCESS_UIOMAX) return -EBADFD; // validate file desc
    if (proc->uiotab[fd] == NULL) return -EBADFD;
    if(buf == NULL || bufsz == 0) return -EINVAL;

    // validate buffer
    int return_code = validate_vptr(buf, bufsz, PTE_W | PTE_U); // W because kernel is writing into buffer
    if (return_code < 0) return return_code;
    
    return uio_read(proc->uiotab[fd], buf, bufsz);
}

/**
 * @brief Calls write function of file io on given buffer
 * @details get current process, valid file descriptor checks, find io struct via file descriptor,
 * validate buffer, call iowrite with given buffer
 * @param fd file descriptor number
 * @param buf pointer to buffer
 * @param len number of bytes to be written
 * @return number of bytes written
 */


long syswrite(int fd, const void *buf, size_t len) { 
    struct process * proc = running_thread_process();
    if (fd < 0 || fd >= PROCESS_UIOMAX) return -EBADFD; // validate file desc
    if (proc->uiotab[fd] == NULL) return -EBADFD;
    if(buf == NULL || len == 0) return -EINVAL;

    // validate buffer
    int return_code = validate_vptr(buf, len, PTE_R | PTE_U); // R because kernel reads from buffer
    if (return_code < 0) return return_code;

    return uio_write(proc->uiotab[fd], buf, len);
}

/**
 * @brief Calls device input output commands for a given device instance
 * @details get current process, valid file descriptor checks, find io struct via file descriptor,
 * ensure that fcntl type exists, validate argument pointer, issue fcntl
 * @param fd file descriptor number
 * @param cmd selection of fcntl
 * @param arg pointer to arguments
 * @return number of bytes written
 */

int sysfcntl(int fd, int cmd, void *arg) { 
    struct process * proc = running_thread_process();
    if (fd < 0 || fd >= PROCESS_UIOMAX) return -EBADFD;
    if (proc->uiotab[fd] == NULL) return -EBADFD;

    return uio_cntl(proc->uiotab[fd], cmd, arg);
}

/**
 * @brief Creates a pipe for the current process
 * @details The function retrieves the current process. If either the write or read descriptor
 * pointer stores a negative value, an unused descriptor is assigned. If both file descriptors are
 * unused and valid, the function connects them via create_pipe function.
 * @param wfdptr pointer to write file descriptor
 * @param rfdptr pointer to read file descriptor
 * @return 0 on success. Else, negative error code on invalid file descriptor, or if a file
 * descriptor is already in use, or if no descriptors are found available.
 */
int syspipe(int *wfdptr, int *rfdptr) {
    struct process * proc = running_thread_process();
    if(proc == NULL) return -EINVAL;
    if(wfdptr == NULL || rfdptr == NULL) return -EINVAL;

    //check vptr
    int err = validate_vptr(wfdptr, sizeof(int), PTE_R | PTE_W | PTE_U);
    if(err < 0) return err;
    err = validate_vptr(rfdptr, sizeof(int), PTE_R | PTE_W | PTE_U);
    if(err < 0) return err;

    //setup discreipter, find unused if not giver
    int wfd_req = *wfdptr;
    int rfd_req = *rfdptr;

    int wfd = -1;
    int rfd = -1;

    if(wfd_req < 0){
        for(int i = 0; i < PROCESS_UIOMAX; i++){
            if(proc->uiotab[i] == NULL){
                wfd = i;
                break;
            }
        }
        if(wfd < 0) return -EMFILE;
    }else{
        if(wfd_req >= PROCESS_UIOMAX) return -EBADFD;
        if(proc->uiotab[wfd_req] != NULL) return -EBADFD;
        wfd = wfd_req;
    }

    if(rfd_req < 0){
        for(int i = 0; i < PROCESS_UIOMAX; i++){
            if(proc->uiotab[i] == NULL && i != wfd){
                rfd = i;
                break;
            }
        }
        if(rfd < 0) return -EMFILE;
    }else{
        if(rfd_req >= PROCESS_UIOMAX) return -EBADFD;
        if(proc->uiotab[rfd_req] != NULL) return -EBADFD;
        rfd = rfd_req;
    }

    if(wfd == rfd) return -EBADFD;
    //call pipe
    struct uio *wuio; struct uio *ruio;
    create_pipe(&wuio,&ruio);

    proc->uiotab[wfd] = wuio;
    proc->uiotab[rfd] = ruio;

    *wfdptr = wfd;
    *rfdptr = rfd;

    return 0;
} // cp3

/**
 * @brief Duplicates a file description
 * @details Allocates a new file descriptor that refers to the same open _uio_ as the descriptor
 * _oldfd_. Increments the _refcnt_ if successful.
 * @param oldfd old file descriptor number
 * @param newfd new file descriptor number
 * @return fd number if sucessful else return error on invalid file descriptor or empty file
 * descriptor
 */

int sysuiodup(int oldfd, int newfd) { 
    struct process* proc = running_thread_process();
    if (oldfd < 0 || oldfd >= PROCESS_UIOMAX) return -EBADFD;
    if (newfd < 0 || newfd >= PROCESS_UIOMAX) return -EBADFD;
    if (proc->uiotab[oldfd] == NULL) return -EBADFD;

    if (oldfd == newfd) return newfd;

    if (proc->uiotab[newfd] != NULL) { // make sure to clear if it already exists
        uio_close(proc->uiotab[newfd]);
        proc->uiotab[newfd] = NULL; 
    }
    
    //duplicate fd and increment refcnt
    proc->uiotab[newfd] = proc->uiotab[oldfd];
    uio_addref(proc->uiotab[newfd]);

    return newfd;
}