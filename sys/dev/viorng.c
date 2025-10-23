// viorng.c - VirtIO rng device
// 
// Copyright (c) 2024-2025 University of Illinois
// SPDX-License-identifier: NCSA
//

#include "virtio.h"
#include "intr.h"
#include "heap.h"
#include "error.h"
#include "string.h"
#include "thread.h"
#include "devimpl.h"
#include "misc.h"
#include "conf.h"
#include "intr.h"
#include "console.h"

// INTERNAL CONSTANT DEFINITIONS
//

#ifndef VIORNG_BUFSZ
#define VIORNG_BUFSZ 256
#endif

#ifndef VIORNG_NAME
#define VIORNG_NAME "viorng"
#endif

#ifndef VIORNG_IRQ_PRIO
#define VIORNG_IRQ_PRIO 1
#endif

// INTERNAL TYPE DEFINITIONS
//


struct viorng_serial {
    // FIXME your code goes here
    struct serial base;//base serial struct

    volatile struct virtio_mmio_regs *regs;//virtio regs
    int irqno;
    char opened;

    struct condition dataready;//wait condition when data ready

    struct virtq_desc *desc;//descriptor table
    struct virtq_avail *avail;//avail ring
    struct virtq_used  *used;//used ring
    uint16_t used_idx;//keep index
};

// INTERNAL FUNCTION DECLARATIONS
//

static int viorng_serial_open(struct serial * ser);

static void viorng_serial_close(struct serial * ser);
static int viorng_serial_recv(struct serial * ser, void * buf, unsigned int bufsz);

static void viorng_isr(int irqno, void * aux);

// INTERNAL GLOBAL VARIABLES
//

static const struct serial_intf viorng_serial_intf = {
    .blksz = 1,
    .open = &viorng_serial_open,
    .close = &viorng_serial_close,
    .recv = &viorng_serial_recv
};

// EXPORTED FUNCTION DEFINITIONS
//

// Attaches a VirtIO rng device. Declared and called directly from virtio.c.


/*
void viorng_attach(volatile struct virtio_mmio_regs * regs, int irqno)
Inputs: volatile struct virtio_mmio_regs * regs
        int irqno
Outpust: no return
Description: initialize the vrng device, allocate mem for queue, attach queue, 
            initialize condition varible
Side Effects: allocate space in mem, chagne regs, change linked likst of device
*/
void viorng_attach(volatile struct virtio_mmio_regs * regs, int irqno) {
    virtio_featset_t enabled_features, wanted_features, needed_features;
    struct viorng_serial * vrng;
    int result;
    
    assert (regs->device_id == VIRTIO_ID_RNG);

    // Signal device that we found a driver

    regs->status |= VIRTIO_STAT_DRIVER;
    // fence o,io
    __sync_synchronize();

    virtio_featset_init(needed_features);
    virtio_featset_init(wanted_features);
    result = virtio_negotiate_features(regs,
        enabled_features, wanted_features, needed_features);

    if (result != 0) {
        kprintf("%p: virtio feature negotiation failed\n", regs);
        return;
    }

    // Allocate and initialize device struct

    // FIXME your code goes here
    //set up vrng struct, allocate mem
    vrng = kcalloc(1, sizeof(*vrng));
    vrng->regs = regs;
    vrng->irqno = irqno;
    vrng->opened = 0;//close

    //initialize with kcalloc becasue of varible size
    vrng->desc = kcalloc(1, sizeof(struct virtq_desc));
    vrng->avail = kcalloc(1, VIRTQ_AVAIL_SIZE(1));//queue size 1
    vrng->used = kcalloc(1, VIRTQ_USED_SIZE(1));//queue size 1

    //set up the queue and set enable
    virtio_attach_virtq(regs, 0, 1, (uint64_t)vrng->desc,//queue size 1
                        (uint64_t)vrng->used, (uint64_t)vrng->avail);
    virtio_enable_virtq(regs, 0);

    vrng->used_idx = 0;
    
    //initialize condition variables
    condition_init(&vrng->dataready,"viorng.dataready");

    //register divice
    serial_init(&vrng->base, &viorng_serial_intf);
    register_device(VIORNG_NAME, DEV_SERIAL, vrng);

    //End of fixme

    regs->status |= VIRTIO_STAT_DRIVER_OK; //set the driver to OK
    // fence o,oi
    __sync_synchronize();

    // FIXME your code goes here
}


/*
int viorng_serial_open(struct serial * ser)
Inputs: struct serial * ser
Outpust:return 0 when opened
                -EBUSY when already open
Description: enable interrupts for viorng, set open flag
Side Effects: changed opened reg, enable interrupts, changed PLIC
*/
int viorng_serial_open(struct serial * ser) {
    // FIXME your code goes here
    struct viorng_serial * const vrng =
        (void*)ser - offsetof(struct viorng_serial, base);

    if (vrng->opened){
        return -EBUSY;
    }
    // Enable device interrupt source in the PLIC, register ISR
    enable_intr_source(vrng->irqno, VIORNG_IRQ_PRIO, viorng_isr, vrng);

    vrng->opened = 1;
    return 0;
}

/*
void viorng_serial_close(struct serial * ser)
Inputs: struct serial * ser
Outpust: no return
Description: close the viorng serial device(disable interrupts)
Side Effects:chagne vrng regs, change PLIC
*/
void viorng_serial_close(struct serial * ser) {
    // FIXME your code goes here
    struct viorng_serial * const vrng =
        (void*)ser - offsetof(struct viorng_serial, base);

    if (!vrng->opened){
        return;//return when already closed
    }
    //disable interrupts to close divice
    disable_intr_source(vrng->irqno);
    //set opened to 0
    vrng->opened = 0;
}

/*
int viorng_serial_recv(struct serial * ser, void * buf, unsigned int bufsz)
Inputs: struct serial * ser
        void * buf
        unsigned int bufsz
Outpust: return number of bytes read
                -EINVAL when not opened
Description: read bufsz bytes of data from vrng device to given buf
Side Effects: change vrng queues, chagne value in buf
*/
int viorng_serial_recv(struct serial * ser, void * buf, unsigned int bufsz) {
    // FIXME your code goes here
    struct viorng_serial * const vrng =
        (void*)ser - offsetof(struct viorng_serial, base);

    if (!vrng->opened){
        return -EINVAL;
    }

    if (bufsz == 0){
        return 0;
    }

    int bytes_read = 0;
    //read bufsz bytes of data
    while (bytes_read < bufsz) {
        int nreq = bufsz - bytes_read;//calculate bytes still need

        //setup request
        vrng->desc[0].addr = (uint64_t)(buf + bytes_read);
        vrng->desc[0].len = nreq;// ^ address for this read
        vrng->desc[0].flags = VIRTQ_DESC_F_WRITE;
        vrng->desc[0].next = 0;

        //submit descriptor to avail ring
        vrng->avail->ring[0] = 0;//%1 always 0
        vrng->avail->idx += 1;

        //notify avail
        virtio_notify_avail(vrng->regs, 0);

        //spin wait for random number to be there
        int pie = disable_interrupts();//avoid race
        while (vrng->used_idx == vrng->used->idx){
            condition_wait(&vrng->dataready);
        }
        restore_interrupts(pie);

        //get length read
        int len = vrng->used->ring[0].len;//%1 always 0
        vrng->used_idx++;//mark read by index +1

        //updata bytes read
        bytes_read += len;
    }

    return bytes_read;
}
/*
void viorng_isr(int irqno, void * aux)
Inputs: int irqno
        void * aux
Outpust: no return
Description: interrupt service routine for vrng device, set device regs
            wake thread up, broadcast condition
Side Effects: chagne vrng regs
*/
void viorng_isr(int irqno, void * aux) {
    // FIXME your code goes here
    struct viorng_serial * const vrng = aux;

    //read and acknowledge device interrupt
    uint32_t istat = vrng->regs->interrupt_status;
    if (istat != 0) {
        vrng->regs->interrupt_ack = istat;
        condition_broadcast(&vrng->dataready);
    }
}