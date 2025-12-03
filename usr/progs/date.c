/*
A program that prints the current date and time to STDOUT. You will need to use the rtc device,
which will return the time in nanoseconds since January 1st, 1970 GMT. You will need to convert
this value into a human-readable date and time format (for example, 05 Dec 2025 18:00:00). For
simplicity, you may ignore leap seconds and output the time in GMT. However, you should account
for leap years.
*/
#include "syscall.h"
#include "string.h"
#include <stdint.h>

#define CONSOLEOUT 2
#define RTC_FD 3

struct current_time{
    uint32_t year;
    uint32_t month;
    uint32_t day;
    uint32_t hour;
    uint32_t min;
    uint32_t sec;
};

//helper
static int leap(uint32_t year){
    return ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0);
}

static int num_days(uint32_t year, uint32_t month){
    const uint32_t days[12] = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
    };
    if(month == 2 && leap(year)) return 29;//leap year
    return days[month - 1];//month start from 1;
}

static void current_time(uint64_t time, struct current_time * t){
    uint64_t days = time / 86400; //86400 sec per day
    uint64_t rem = time % 86400;

    t->hour = rem / 3600;//sec per 
    rem %= 3600;//new rem
    t->min = rem / 60;
    t->sec = rem % 60;

    uint32_t year = 1970;
    while(1){
        uint32_t daythisyear = leap(year) ? 366 : 365;
        if(days >= daythisyear){
            days -= daythisyear;
            year++;
        }else{
            break;
        }
    }
    t->year = year;

    uint32_t month = 1;
    while(1){
        uint32_t daythismon = num_days(year, month);
        if(days >= daythismon){
            days -= daythismon;
            month++;
        }else{
            break;
        }
    }
    t->month = month;
    t->day = days + 1;
}

static int rtc_read(uint64_t * out){
    if(out == NULL) return -1;
    int fd = _open(RTC_FD,"dev/rtc");//3 is the fd for rtc
    if(fd != RTC_FD) return -8;//EBADFD
    uint64_t ns;
    long byte_read = _read(RTC_FD, &ns, sizeof(ns));//read 8byte(size of uint64_t)from rtc to buf
    _close(RTC_FD);

    if(byte_read != (long)sizeof(ns)) return -4;//EIO
    *out = ns / 1000000000UL;
    return 0;
}

void main(int argc, char * argv[]){//no arg need
    uint64_t time;
    //_open(CONSOLEOUT, "dev/uart1"); //我需要在这里自己open吗
    int err = rtc_read(&time);
    if(err){printf("date: rtc_read err, code = %d\n", err); return;}
    struct current_time t;
    current_time(time,&t);
    static const char * month_names[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    const char * name = "xxx";
    name = month_names[t.month -1];

    printf("GMT %02u %s %04u %02u:%02u:%02u\n", t.day, name, t.year, t.hour, t.min, t.sec);
    //_close(CONSOLEOUT);
    return;
}