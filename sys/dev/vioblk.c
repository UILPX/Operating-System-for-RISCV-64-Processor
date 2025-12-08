/*! @file vioblk.c‌‌‍‍‌‍⁠‌‌​‌‌‌⁠‍‌‌​⁠‍‌‌‌‍​⁠‍‌‌‍⁠​‌‌‍‌​⁠​‍‌‌‌‌‌⁠‍‍‌​⁠⁠‌‌‌​‌​‌‍‌‍‌‍‌‌‍‍​⁠​⁠‌​‍‍‌⁠‌‍‌‍‌​‌‌‍​‌​​‍‌‍‌‍‌​⁠‌‌‍‍‍‌‌‌‌​⁠⁠‌
    @brief VirtIO block device
    @copyright Copyright (c) 2024-2025 University of Illinois

*/

#include "devimpl.h"
#ifdef VIOBLK_TRACE
#define TRACE
#endif

#ifdef VIOBLK_DEBUG
#define DEBUG
#endif

#include <limits.h>

#include "conf.h"
#include "console.h"
#include "device.h"
#include "error.h"
#include "heap.h"
#include "intr.h"
#include "misc.h"
#include "string.h"
#include "thread.h"
#include "uio.h"  // FCNTL
#include "virtio.h"

// COMPILE-TIME PARAMETERS
//

#ifndef VIOBLK_INTR_PRIO
#define VIOBLK_INTR_PRIO 1
#endif

#ifndef VIOBLK_NAME
#define VIOBLK_NAME "vioblk"
#endif

// INTERNAL CONSTANT DEFINITIONS
//

// vioblk request types
#define VIRTIO_BLK_T_IN           0 
#define VIRTIO_BLK_T_OUT          1 
#define VIRTIO_BLK_T_FLUSH        4 
#define VIRTIO_BLK_T_GET_ID       8 
#define VIRTIO_BLK_T_GET_LIFETIME 10 
#define VIRTIO_BLK_T_DISCARD      11 
#define VIRTIO_BLK_T_WRITE_ZEROES 13 
#define VIRTIO_BLK_T_SECURE_ERASE   14

// VirtIO block device feature bits (number, *not* mask)

#define VIRTIO_BLK_F_SIZE_MAX 1
#define VIRTIO_BLK_F_SEG_MAX 2
#define VIRTIO_BLK_F_GEOMETRY 4
#define VIRTIO_BLK_F_RO 5
#define VIRTIO_BLK_F_BLK_SIZE 6
#define VIRTIO_BLK_F_FLUSH 9
#define VIRTIO_BLK_F_TOPOLOGY 10
#define VIRTIO_BLK_F_CONFIG_WCE 11
#define VIRTIO_BLK_F_MQ 12
#define VIRTIO_BLK_F_DISCARD 13
#define VIRTIO_BLK_F_WRITE_ZEROES 14


// INTERNAL TYPE DEFINITIONS
//

struct vioblk_storage {
    struct storage base;
    volatile struct virtio_mmio_regs *regs;//virtio regs
    int irqno;

    struct vq { // virtqueue
        struct virtq_desc* desc;
        struct virtq_avail* avail; // avail idx increments when request gets made
        struct virtq_used* used; // device writes here
    } vq;

    char opened; 
    uint16_t last_used;
    struct condition data_ready;
    unsigned int blksz; 
    unsigned long long capacity; // total storage capacity in bytes

    struct lock blk_lock; 
};

// request can be read, write, disard, write zeroes, flush, get  device  ID string command, secure erase
// or get device lifetime
// EDIT FOR PADDING(?)
struct virtio_blk_req {
    uint32_t type;
    uint32_t reserved;
    uint64_t sector;
    uint8_t* data; // buffer
    uint8_t status;
};

// INTERNAL FUNCTION DECLARATIONS
//

/**
 * @brief Sets the virtq avail and virtq used queues such that they are available for use. (Hint,
 * read virtio.h) Enables the interupt line for the virtio device and sets necessary flags in vioblk
 * device.
 * @param sto Storage IO struct for the storage device
 * @return Return 0 on success or negative error code if error. If the given sto is already opened,
 * then return -EBUSY.
 */
static int vioblk_storage_open(struct storage* sto);

/**
 * @brief Resets the virtq avail and virtq used queues and sets necessary flags in vioblk device. If
 * the given sto is not opened, this function does nothing.
 * @param sto Storage IO struct for the storage device
 * @return None
 */
static void vioblk_storage_close(struct storage* sto);

/**
 * @brief Reads bytecnt number of bytes from the disk and writes them to buf. Achieves this by
 * repeatedly setting the appropriate registers to request a block from the disk, waiting until the
 * data has been populated in block buffer cache, and then writes that data out to buf. Thread
 * sleeps while waiting for the disk to service the request.
 * @param sto Storage IO struct for the storage device
 * @param pos The starting position for the read within the VirtIO device
 * @param buf A pointer to the buffer to fill with the read data
 * @param bytecnt The number of bytes to read from the VirtIO device into the buffer
 * @return The number of bytes read from the device, or negative error code if error
 */
static long vioblk_storage_fetch(struct storage* sto, unsigned long long pos, void* buf,
                                 unsigned long bytecnt);

/**
 * @brief Writes bytecnt number of bytes from the parameter buf to the disk. The size of the virtio
 * device should not change. You should only overwrite existing data. Write should also not create
 * any new files. Achieves this by filling up the block buffer cache and then setting the
 * appropriate registers to request the disk write the contents of the cache to the specified block
 * location. Thread sleeps while waiting for the disk to service the request.
 * @param sto Storage IO struct for the storage device
 * @param pos The starting position for the write within the VirtIO device
 * @param buf A pointer to the buffer with the data to write
 * @param bytecnt The number of bytes to write to the VirtIO device from the buffer
 * @return The number of bytes written to the device, or negative error code if error
 */
static long vioblk_storage_store(struct storage* sto, unsigned long long pos, const void* buf,
                                 unsigned long bytecnt);

/**
 * @brief Given a file io object, a specific command, and possibly some arguments, execute the
 * corresponding functions on the VirtIO block device.
 * @details Any commands such as FCNTL_GETEND should pass back through the arg variable. Do not
 * directly return the value.
 * @details FCNTL_GETEND should return the capacity of the VirtIO block device in bytes.
 * @param sto Storage IO struct for the storage device
 * @param op Operation to execute. vioblk should support FCNTL_GETEND.
 * @param arg Argument specific to the operation being performed
 * @return Status code on the operation performed
 */
static int vioblk_storage_cntl(struct storage* sto, int op, void* arg);

/**
 * @brief The interrupt handler for the VirtIO device. When an interrupt occurs, the system will
 * call this function.
 * @param irqno The interrupt request number for the VirtIO device
 * @param aux A generic pointer for auxiliary data.
 * @return None
 */
static void vioblk_isr(int irqno, void* aux);

// INTERNAL GLOBAL VARIABLES
//

static const struct storage_intf vioblk_storage_intf = {
    .blksz = 512, // default
    .open = &vioblk_storage_open,
    .close = &vioblk_storage_close,
    .fetch = &vioblk_storage_fetch,
    .store = &vioblk_storage_store,
    .cntl = &vioblk_storage_cntl
};

// EXPORTED FUNCTION DEFINITIONS
//

// Attaches a VirtIO block device. Declared and called directly from virtio.c.
/**
 * @brief Initializes virtio block device with the necessary IO operation functions and sets the
 * required feature bits.
 * @param regs Memory mapped register of Virtio
 * @param irqno Interrupt request number of the device
 * @return None
 */
void vioblk_attach(volatile struct virtio_mmio_regs* regs, int irqno) {
    virtio_featset_t enabled_features, wanted_features, needed_features;
    struct vioblk_storage* vbd;
    unsigned int blksz;
    int result;

    trace("%s(regs=%p,irqno=%d)", __func__, regs, irqno);

    assert(regs->device_id == VIRTIO_ID_BLOCK);

    // Signal device that we found a driver

    regs->status |= VIRTIO_STAT_DRIVER;
    __sync_synchronize();  // fence o,io

    // Negotiate features. We need:
    //  - VIRTIO_F_RING_RESET and
    //  - VIRTIO_F_INDIRECT_DESC
    // We want:
    //  - VIRTIO_BLK_F_BLK_SIZE and
    //  - VIRTIO_BLK_F_TOPOLOGY.

    virtio_featset_init(needed_features);
    virtio_featset_add(needed_features, VIRTIO_F_RING_RESET);
    virtio_featset_add(needed_features, VIRTIO_F_INDIRECT_DESC);
    virtio_featset_init(wanted_features);
    virtio_featset_add(wanted_features, VIRTIO_BLK_F_BLK_SIZE);
    virtio_featset_add(wanted_features, VIRTIO_BLK_F_TOPOLOGY);
    result = virtio_negotiate_features(regs, enabled_features, wanted_features, needed_features);

    if (result != 0) {
        kprintf("%p: virtio feature negotiation failed\n", regs);
        return;
    }

    // If the device provides a block size, use it. Otherwise, use 512.

    if (virtio_featset_test(enabled_features, VIRTIO_BLK_F_BLK_SIZE))
        blksz = regs->config.blk.blk_size;
    else
        blksz = 512;

    // blksz must be a power of two
    assert(((blksz - 1) & blksz) == 0);

    // FIXME
    regs->status |= VIRTIO_STAT_FEATURES_OK;

    // set up all values
    vbd = kcalloc(1, sizeof(struct vioblk_storage));
    vbd->regs = regs;
    vbd->irqno = irqno;
    vbd->opened = 0;
    vbd->vq.desc = kcalloc(3, sizeof(struct virtq_desc)); // chain 3 descriptors
    vbd->vq.avail = kcalloc(1, VIRTQ_AVAIL_SIZE(3)); // avail and used ring are also size 3
    vbd->vq.used = kcalloc(1, VIRTQ_USED_SIZE(3));
    vbd->last_used = 0;
    vbd->blksz = blksz;
    vbd->capacity = ((unsigned long long)regs->config.blk.capacity) * blksz; // max # of blocks * blksz

    // initialize lock and condition
    lock_init(&vbd->blk_lock);
    condition_init(&vbd->data_ready, "vioblk.used");

    virtio_attach_virtq (regs, 0, 3, (uintptr_t)vbd->vq.desc, 
        (uintptr_t)vbd->vq.used, (uintptr_t)vbd->vq.avail); // attach avail & used ring buffers

    regs->status |= VIRTIO_STAT_DRIVER_OK; //set the driver to OK
    // fence o,oi
    __sync_synchronize();

    // initialize and register device
    storage_init(&vbd->base, &vioblk_storage_intf, vbd->capacity);
    register_device(VIOBLK_NAME, DEV_STORAGE, vbd);

}

static int vioblk_storage_open(struct storage* sto) {
    // FIXME
    struct vioblk_storage * const vbd = (void*)sto - offsetof(struct vioblk_storage, base);

    if(vbd->opened)
        return -EINVAL;

    virtio_enable_virtq(vbd->regs, 0);
    vbd->last_used = vbd->vq.used->idx; // track last used
    enable_intr_source ( // enable interrupts
        vbd->irqno,
        VIOBLK_INTR_PRIO,
        vioblk_isr,
        vbd
    );
    
    vbd->opened = 1;
    return 0;
}

static void vioblk_storage_close(struct storage* sto) {
    // FIXME
    struct vioblk_storage * const vbd = (void*)sto - offsetof(struct vioblk_storage, base);
    if(!vbd->opened) return; // do nothing

    // same as in mp2: close device by resetting virtqueue and disabling interrupts
    virtio_reset_virtq(vbd->regs, 0);
    disable_intr_source(vbd->irqno);
    vbd->opened = 0;
}

static long vioblk_storage_fetch(struct storage* sto, unsigned long long pos, void* buf,
                                 unsigned long bytecnt) {
    // FIXME
    struct vioblk_storage * const vbd = (void*)sto - offsetof(struct vioblk_storage, base);
    struct virtio_blk_req req;
    if (!sto || !buf || !vbd->opened) return -EINVAL;
    if ((pos >= vbd->capacity) || (pos % vbd->blksz != 0)) return 0; // if outside capacity or postition not aligned, doesn't work (storage_fetch also checks)

    bytecnt = (bytecnt / vbd->blksz) * vbd->blksz;  // round down bytecnt to a multiple of blksz
    if (bytecnt == 0) return 0; // anything under 512 gets rounded down to 0
    if (pos + bytecnt > vbd->capacity) { // if we end up trying to write past the device, cut down bytecnt
        bytecnt = ((vbd->capacity - pos)/vbd->blksz) * vbd->blksz; // how many bytes actually fit? then round down
        if (bytecnt == 0) return 0;
    }

    int bytes_done = 0;
    uint8_t temp_buf[vbd->blksz]; // temporary buffer to hold an entire block. do NOT dynamically allocate
    // temp_buf protects against the case where we try to fetch from the middle of a sector (eg. trying to get 100 bytes starting at byte 200 of 512)
    // since vioblk does not allow partial reads, we MUST read the entire thing, then extract what we need
    lock_acquire(&vbd->blk_lock);

    while (bytes_done < bytecnt){ // have we gotten the max number of bytes that we can?
        int bytes_to_copy = bytecnt - bytes_done; // the amount of bytes we will try to get
        int offset = (pos + bytes_done) % vbd->blksz; // where in the sector are we starting?
        int remaining_in_sector = vbd->blksz - offset;
        if (bytes_to_copy > remaining_in_sector) bytes_to_copy = remaining_in_sector;

        memset(temp_buf, 0, vbd->blksz); // clear stale data

        // set up the request
        req.type = VIRTIO_BLK_T_IN;
        req.reserved = 0;
        req.sector = (pos + bytes_done) / vbd->blksz;
        req.status = 0;

        // fill descriptors: header, data, status (vioblk has 3 descriptors vs viorng has 1)
        // descriptor 0: header
        vbd->vq.desc[0].addr = (uintptr_t)&req; 
        vbd->vq.desc[0].len = 16; // header = sizeof(type+reserved+sector) = 16 bytes
        vbd->vq.desc[0].flags = VIRTQ_DESC_F_NEXT;
        vbd->vq.desc[0].next =  1;

        // descriptor 1: data buffer (device writes into it)
        vbd->vq.desc[1].addr = (uintptr_t)temp_buf; 
        vbd->vq.desc[1].len = vbd->blksz; 
        vbd->vq.desc[1].flags = VIRTQ_DESC_F_WRITE | VIRTQ_DESC_F_NEXT;
        vbd->vq.desc[1].next =  2;

        //descriptor 2: status (written by device)
        vbd->vq.desc[2].addr = (uint64_t)&req.status;
        vbd->vq.desc[2].len = 1; 
        vbd->vq.desc[2].flags = VIRTQ_DESC_F_WRITE;
        vbd->vq.desc[2].next = 0;

        //send to device
        vbd->vq.avail->ring[vbd->vq.avail->idx % 3] = 0; // place into avail ring
        __sync_synchronize(); // used to ensure descriptors are visible
        vbd->vq.avail->idx++;
        __sync_synchronize();
        virtio_notify_avail(vbd->regs, 0); // tell device that something is waiting

        int pie = disable_interrupts();
        while (vbd->last_used == vbd->vq.used->idx){
            condition_wait(&vbd->data_ready); // sleep while waiting for data
        }
        restore_interrupts(pie);
        vbd->last_used++;

        memcpy((char*)buf + bytes_done, temp_buf + offset, bytes_to_copy); // copy into the buffer, with an offset of bytes_read to ensure no overlap

        bytes_done += bytes_to_copy; // add on actual number of bytes we fetched
    }

    lock_release(&vbd->blk_lock);
    return bytes_done; // return number of bytes read from the device
}

static long vioblk_storage_store(struct storage* sto, unsigned long long pos, const void* buf,
                                 unsigned long bytecnt) {
    // FIXME
    // basically the same as fetch
    struct vioblk_storage * const vbd = (void*)sto - offsetof(struct vioblk_storage, base);
    struct virtio_blk_req req;
    if (!sto || !buf || !vbd->opened) return -EINVAL;
    if ((pos >= vbd->capacity) || (pos % vbd->blksz != 0)) return 0; // nothing to read/write

    bytecnt = (bytecnt / vbd->blksz) * vbd->blksz;  // round down bytecnt 
    if (bytecnt == 0) return 0;
    if (pos + bytecnt > vbd->capacity) {
        bytecnt = ((vbd->capacity - pos)/vbd->blksz) * vbd->blksz; // how many bytes actually fit? then round down
        if (bytecnt == 0) return 0;
    }
    
    int bytes_done = 0;
    uint8_t temp_buf[vbd->blksz];
    lock_acquire(&vbd->blk_lock);

    while (bytes_done < bytecnt){
        int bytes_to_copy = bytecnt - bytes_done;
        int offset = (pos + bytes_done) % vbd->blksz; // where in the sector are we starting?
        int remaining_in_sector = vbd->blksz - offset;
        if (bytes_to_copy > remaining_in_sector) bytes_to_copy = remaining_in_sector;

        memset(temp_buf, 0, vbd->blksz); 
        memcpy(temp_buf + offset, (char*)buf + bytes_done, bytes_to_copy); // copy into the buffer, with an offset of bytes_read to ensure no overlap

        // set up the request
        req.type = VIRTIO_BLK_T_OUT;
        req.reserved = 0;
        req.sector = (pos + bytes_done) / vbd->blksz;
        req.status = 0;

        // fill descriptors: header, data, status
        // header
        vbd->vq.desc[0].addr = (uintptr_t)&req;
        vbd->vq.desc[0].len = 16; // header = sizeof(type+reserved+sector)
        vbd->vq.desc[0].flags = VIRTQ_DESC_F_NEXT;
        vbd->vq.desc[0].next = 1;

        //data
        vbd->vq.desc[1].addr = (uintptr_t)temp_buf; // no need for memcpy since we copy straight here
        vbd->vq.desc[1].len = vbd->blksz; 
        vbd->vq.desc[1].flags = VIRTQ_DESC_F_NEXT;
        vbd->vq.desc[1].next = 2;

        //status
        vbd->vq.desc[2].addr = (uint64_t)&req.status;
        vbd->vq.desc[2].len = 1; 
        vbd->vq.desc[2].flags = VIRTQ_DESC_F_WRITE;
        vbd->vq.desc[2].next = 0;

        //send to device
        vbd->vq.avail->ring[vbd->vq.avail->idx % 3] = 0;
        __sync_synchronize();
        vbd->vq.avail->idx++;
        __sync_synchronize();
        virtio_notify_avail(vbd->regs, 0);

        int pie = disable_interrupts();
        while (vbd->last_used == vbd->vq.used->idx){
            condition_wait(&vbd->data_ready);
        }
        restore_interrupts(pie);
        vbd->last_used++;

        bytes_done += bytes_to_copy;
    }

    lock_release(&vbd->blk_lock);
    return bytes_done;
}

static int vioblk_storage_cntl(struct storage* sto, int op, void* arg) {
    // FIXME
    if (!sto) return -EINVAL;
    struct vioblk_storage * const vbd = (void*)sto - offsetof(struct vioblk_storage, base);

        switch (op) {
        case FCNTL_GETEND: // only one op we care about -- just getting the capacity
            if (!arg) return -EINVAL;
            *(unsigned long long *)arg = vbd->capacity;
            return 0;

        default:
            return -ENOTSUP;
    }
}

static void vioblk_isr(int irqno, void* aux) {
    // FIXME
    // null checks
    if (!aux) return;
    struct vioblk_storage* vbd = (struct vioblk_storage*)aux;
    if(!vbd->regs) return;

    uint32_t intr_status = vbd->regs->interrupt_status; // get current interrupt status
    if (intr_status != 0){
        vbd->regs->interrupt_ack = intr_status; // set interrupt acknowledge bit for vioblk
        __sync_synchronize();
        condition_broadcast(&vbd->data_ready); // wake up all threads
    }

    return;
}
