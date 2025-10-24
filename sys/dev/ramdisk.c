/*! @file ramdisk.c‌‌‍‍‌‍⁠‌‌​‌‌‌⁠‍‌‌​⁠‍‌‌‌‍​⁠‍‌‌‍⁠​‌‌‍‌​⁠​‍‌‌‌‌‌⁠‍‍‌​⁠⁠‌‌‌​‌​‌‍‌‍‌‍‌‌‍‍​⁠​⁠‌​‍‍‌⁠‌‍‌‍‌​‌‌‍​‌​​‍‌‍‌‍‌​⁠‌‌‍‍‍‌‌‌‌​⁠⁠‌
    @brief Memory-backed storage implementation
    @copyright Copyright (c) 2024-2025 University of Illinois

*/

#ifdef RAMDISK_DEBUG
#define DEBUG
#endif

#ifdef RAMDISK_TRACE
#define TRACE
#endif

#include <stddef.h>

#include "console.h"
#include "devimpl.h"
#include "error.h"
#include "heap.h"
#include "misc.h"
#include "string.h"
#include "uio.h"

#ifndef RAMDISK_NAME
#define RAMDISK_NAME "ramdisk"
#endif

// INTERNAL TYPE DEFINITIONS
//

/**
 * @brief Storage device backed by a block of memory. Allows modification of the backing memory
 * block.
 */
struct ramdisk {
    struct storage storage;  ///< Storage struct of memory storage
    void *buf;               ///< Block of memory
    size_t size;             ///< Size of memory block
};

// INTERNAL FUNCTION DECLARATIONS
//

static int ramdisk_open(struct storage *sto);
static void ramdisk_close(struct storage *sto);
static long ramdisk_fetch(struct storage *sto, unsigned long long pos, void *buf,
                          unsigned long bytecnt);
static int ramdisk_cntl(struct storage *sto, int cmd, void *arg);

// INTERNAL GLOBAL CONSTANTS
//

static const struct storage_intf ramdisk_intf = {
    .blksz = 1,
    .open = &ramdisk_open,
    .close = &ramdisk_close,
    .fetch = &ramdisk_fetch,
    .store = NULL,  // Read-only storage (blob data in .rodata)
    .cntl = &ramdisk_cntl};

// EXPORTED FUNCTION DEFINITIONS
//

/**
 * @brief Creates and registers a memory-backed storage device
 * @return None
 */
void ramdisk_attach() {
    // External symbols from linker script for embedded blob data
    extern char _kimg_blob_start[], _kimg_blob_end[];

    // FIXME
    // allocate the ramdisk
    struct ramdisk* rd = kcalloc(1, sizeof(struct ramdisk));

    // buffer is just the blob, size is 1 defined in storage interface
    rd->buf = _kimg_blob_start;
    rd->size = _kimg_blob_end - _kimg_blob_start;

    // initialize the storage
    storage_init(&rd->storage, &ramdisk_intf, rd->size);
    // register the device
    register_device(RAMDISK_NAME, DEV_STORAGE, rd);
}

// INTERNAL FUNCTION DEFINITIONS
//

/**
 * @brief Opens the _ramdisk_ device.
 * @param sto Storage struct pointer for memory storage
 * @return 0 on success
 */
static int ramdisk_open(struct storage *sto) {
    // FIXME
    if(sto == NULL){
        return -EINVAL;
    }
    return 0;
}

/**
 * @brief Closes the _ramdisk_ device.
 * @param sto Storage struct pointer for memory storage
 */
static void ramdisk_close(struct storage *sto) {
    // FIXME
    if(sto == NULL){
        return;
    }
    struct ramdisk * rd = (struct ramdisk *)sto;
    kfree(rd);
    return;
}

/**
 * @brief Reads bytecnt number of bytes from the disk and writes them to buf.
 * @details Performs proper bounds checks, then copies data from memory block to passed buffer
 * @param sto Storage struct pointer for memory storage
 * @param pos Position in storage to read from
 * @param buf Buffer to copy data from memory to
 * @param bytecnt Number of bytes to read from memory
 * @return Number of bytes successfully read
 */
static long ramdisk_fetch(struct storage *sto, unsigned long long pos, void *buf,
                          unsigned long bytecnt) {
    // FIXME
    // check if sto is NULL
    if(sto == NULL){
        return -EINVAL;
    }
    struct ramdisk * rd = (struct ramdisk *)sto;
    // check if pos is out of index
    if(pos > rd->size){
        return -EINVAL;
    }
    // check if reading 0 bytes
    if(bytecnt == 0){
        return 0;
    }
    /*
        README:
        This function will read as much data as possible. i.e. if bytecnt + pos is out of
        boundary, it will read until the end and stop. It's the caller's responsibility
        to make sure they get what they want
    */
    char * curr = rd->buf + pos;
    char * end = rd->buf + rd->size;
    //kprintf("buf: %x\n", rd->buf);
    //kprintf("size: %d\n", rd->size);
    //kprintf("curr: %x\n", curr);
    //kprintf("end: %x\n", end);
    int count = 0;

    while(curr != end && count < bytecnt){
        ((char*)buf)[count] = *curr;
        curr ++;
        count ++;
    }
    
    return count;
}

/**
 * @brief _cntl_ functions for memory storage.
 * @details Memory storage supports basic control operations
 * @details Any commands such as FCNTL_GETEND should pass back through the arg variable. Do not
 * directly return the value.
 * @details FCNTL_GETEND should return the capacity of the VirtIO block device in bytes.
 * @param sto Storage struct pointer for memory storage
 * @param cmd command to execute. ramdisk should support FCNTL_GETEND.
 * @param arg Argument for commands
 * @return 0 on success, error on failure or unsupported command
 */
static int ramdisk_cntl(struct storage *sto, int cmd, void *arg) {
    // FIXME
    // check if sto is NULL
    if(sto == NULL){
        return -EINVAL;
    }
    // check if arg is NULL
    if(arg == NULL){
        return -EINVAL;
    }
    // check if the cmd is not supported
    if(cmd != 0){
        return -ENOTSUP;
    }

    // write the size of the ramdisk into arg
    struct ramdisk * rd = (struct ramdisk *)sto;
    *((size_t*)arg) = rd->size;

    return 0;
}
