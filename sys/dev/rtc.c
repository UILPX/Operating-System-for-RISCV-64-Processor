// rtc.c - Goldfish RTC driver
// 
// Copyright (c) 2024-2025 University of Illinois
// SPDX-License-identifier: NCSA
//

#ifdef RTC_TRACE
#define TRACE
#endif

#ifdef RTC_DEBUG
#define DEBUG
#endif

#include "rtc.h"
#include "conf.h"
#include "misc.h"
#include "devimpl.h"
#include "console.h"
#include "string.h"
#include "heap.h"

#include "error.h"

#include <stdint.h>

// INTERNAL TYPE DEFINITIONS
// 

struct rtc_regs {
    uint32_t time_low;  // read first, latches time_high
    uint32_t time_high; //
};

struct rtc_device {
    struct serial base; // must be first
    volatile struct rtc_regs * regs;
};

// INTERNAL FUNCTION DEFINITIONS
//

static int rtc_open(struct serial * ser);
static void rtc_close(struct serial * ser);
static int rtc_recv(struct serial * ser, void * buf, unsigned int bufsz);

static uint64_t read_real_time(volatile struct rtc_regs * regs);

// INTERNAL GLOBAL VARIABLES AND CONSTANTS
//

static const struct serial_intf rtc_serial_intf = {
    .blksz = 8,
    .open = &rtc_open,
    .close = &rtc_close,
    .recv = &rtc_recv
};

// EXPORTED FUNCTION DEFINITIONS
// 

/*
void rtc_attach(void * mmio_base)
Inputs: void * mmio_base
Outpust: no return
Description: register the device with system, initialize serial device interface and memory mapped reg.
Side Effects: change the linked list of device, allocate space in memory.
*/
void rtc_attach(void * mmio_base) {
    //register the device, initilize serial interface and mm reg. pointer to base reg of rtc
    struct rtc_device * rtc;
    rtc = kcalloc(1, sizeof(struct rtc_device));//allocate space in mem
    rtc->regs = mmio_base;

    serial_init(&rtc->base, &rtc_serial_intf);  //setup device struct by add device to standard
    register_device("rtc", DEV_SERIAL, rtc);    //register
}

int rtc_open(struct serial * ser) {
    trace("%s()", __func__);
    return 0;
}

void rtc_close(struct serial * ser) {
    trace("%s()", __func__);
}
/*
int rtc_recv(struct serial * ser, void * buf, unsigned int bufsz)
Inputs: struct serial * ser
        void * buf
        unsigned int bufsz
Outpust: return the size of data write to buf
Description: get the current real time clock and copy to the provided buffer
Side Effects: change the value of buf
*/
int rtc_recv(struct serial * ser, void * buf, unsigned int bufsz) {
    uint64_t time;
    struct rtc_device * const rtc = (void*) ser - offsetof(struct rtc_device, base);

    trace("%s(bufsz=%ld)", __func__, bufsz);
    //check buffer size
    if (bufsz == 0)
        return 0;
    //call read func to get time
    time = read_real_time(rtc->regs);
    //mem copy time to given address
    memcpy(buf, &time, sizeof(uint64_t));
    return sizeof(uint64_t);
}
/*
uint64_t read_real_time(volatile struct rtc_regs * regs)
Inputs: volatile struct rtc_regs * regs
Outpust: return the 64bit rtc value
Description: read the timestamp by reading low bits then latch high bits
Side Effects: read low bits will latch high bits
*/
uint64_t read_real_time(volatile struct rtc_regs * regs) {
    uint32_t lo, hi;
    //get low bits first then high bits
    lo = regs->time_low;
    hi = regs->time_high;
    //return 64 bit data
    return ((uint64_t)hi<<32) | lo;
}