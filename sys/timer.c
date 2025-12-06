// timer.c - A timer system
// 
// Copyright (c) 2024-2025 University of Illinois
// SPDX-License-identifier: NCSA
//


#ifdef TIMER_TRACE
#define TRACE
#endif

#ifdef TIMER_DEBUG
#define DEBUG
#endif

#include "timer.h"
#include "thread.h"
#include "riscv.h"
#include "misc.h"
#include "intr.h"
#include "conf.h"
#include "see.h" // for set_stcmp
#include <stddef.h>     // for NULL definition

// EXPORTED GLOBAL VARIABLE DEFINITIONS
// 

char timer_initialized = 0;

// INTERNVAL GLOBAL VARIABLE DEFINITIONS
//

static struct alarm * sleep_list;

#define SWITCH_TIME (TIMER_FREQ / 100)//time one usr thread will run<---------------------------------!!!
static unsigned long long switch_time = SWITCH_TIME;
static unsigned long long next_time;

// INTERNAL FUNCTION DECLARATIONS
//

// EXPORTED FUNCTION DEFINITIONS
//

void timer_init(void) {
    /* Before preempt multitask
    set_stcmp(UINT64_MAX);
    timer_initialized = 1;
    */
    unsigned long long now = rdtime();
    next_time = now + switch_time;
    set_stcmp(next_time);

    timer_initialized = 1;
}
/*
void alarm_init(struct alarm * al, const char * name)
Inputs: struct alarm * al
        const char * name
Outpust: no return
Description: initialize alarm fields
Side Effects: chagng alarm field, init condition
*/
void alarm_init(struct alarm * al, const char * name) {
    // FIXME your code goes here
    //check name, if no set "alarm"
    if(name == NULL)
        name = "alarm";
    condition_init(&al->cond, name);
    al->next = NULL;//next pointer null;
    al->twake = rdtime();//set twake to current time
}

/*
void alarm_sleep(struct alarm * al, unsigned long long tcnt)
Inputs: struct alarm * al
        unsigned long long tcnt
Outpust: no return
Description: have the current thread sleep tcnt ticks
Side Effects: change the sleep list, updata stcmp
*/
void alarm_sleep(struct alarm * al, unsigned long long tcnt) {
    unsigned long long now;
    struct alarm * prev;
    int pie;

    now = rdtime();

    // If the tcnt is so large it wraps around, set it to UINT64_MAX

    if (UINT64_MAX - al->twake < tcnt)
        al->twake = UINT64_MAX;
    else
        al->twake += tcnt;
    
    // If the wake-up time has already passed, return

    if (al->twake < now)
        return;
    
    // FIXME your code goes here
    //disable interrupts
    pie = disable_interrupts();

    //find the right place to put in sleep list
    prev = NULL;
    struct alarm * curr = sleep_list;
    while(curr != NULL && curr->twake < al->twake){
        prev = curr;
        curr = curr->next;
    }
    if(prev != NULL){//insert al after prev
        al->next = prev->next;
        prev->next = al;
    }else{//make al the head
        al->next = sleep_list;
        sleep_list = al;
    }
    /*Before CP3
    //set stcmp to the first alarm
    if(sleep_list != NULL){
        set_stcmp(sleep_list->twake);
    }
    */
    //set alarm based on which is earlier
    if(sleep_list != NULL){
        unsigned long long stcmp_time = sleep_list->twake;
        if(next_time < stcmp_time){
            stcmp_time = next_time;
        }
        set_stcmp(stcmp_time);
    }else{
        set_stcmp(next_time);
    }

    //enable interrupt when add new al
    csrs_sie(RISCV_SIE_STIE);//set STIE

    //restore interrupt
    restore_interrupts(pie);

    //wait to be wake up
    condition_wait(&al->cond);
}

// Resets the alarm so that the next sleep increment is relative to the time
// alarm_reset is called.

void alarm_reset(struct alarm * al) {
    al->twake = rdtime();
}

void alarm_sleep_sec(struct alarm * al, unsigned int sec) {
    alarm_sleep(al, sec * TIMER_FREQ);
}

void alarm_sleep_ms(struct alarm * al, unsigned long ms) {
    alarm_sleep(al, ms * (TIMER_FREQ / 1000));
}

void alarm_sleep_us(struct alarm * al, unsigned long us) {
    alarm_sleep(al, us * (TIMER_FREQ / 1000 / 1000));
}

void sleep_sec(unsigned int sec) {
    sleep_ms(1000UL * sec);
}

void sleep_ms(unsigned long ms) {
    sleep_us(1000UL * ms);
}

void sleep_us(unsigned long us) {
    struct alarm al;

    alarm_init(&al, "sleep");
    alarm_sleep_us(&al, us);
}

/*
void handle_timer_interrupt(void)
Inputs: no inputs
Outpust: no return
Description: ISR for timer, wakeup every ready threads and 
            update the sleep list liked list and mtimecap reg
Side Effects: change sleep list, change mtimecmp reg
*/
void handle_timer_interrupt(void) {
    struct alarm * head = sleep_list;
    struct alarm * next;
    uint64_t now;

    now = rdtime();

    trace("[%lu] %s()", now, __func__);
    debug("[%lu] mtcmp = %lu", now, rdtime());

    // FIXME your code goes here
    //set up head and next pointer
    while(sleep_list != NULL && sleep_list->twake <= now){
        head = sleep_list;//get ealierst alarm
        next = head->next;
        head->next = NULL;//clear next pointer
        sleep_list = next;
        //wake up all that wait on this alarm
        condition_broadcast(&head->cond);
    }
    /*
    //update mtimecmp reg
    if(sleep_list != NULL){//if alarm exist
        set_stcmp(sleep_list->twake);//head is the next alarm
        csrs_sie(RISCV_SIE_STIE);//set STIE
    }else{//if no alarm
        csrc_sie(RISCV_SIE_STIE);//clear STIE
        set_stcmp(UINT64_MAX);//set to max
    }
    */
    //update time
    while(now >= next_time){
        next_time += switch_time;
        now = rdtime();
    }
    //set the new time to wake
    unsigned long long stcmp_time = next_time;
    if(sleep_list != NULL && sleep_list->twake < stcmp_time){
        stcmp_time = sleep_list->twake;
    }
    set_stcmp(stcmp_time);
}