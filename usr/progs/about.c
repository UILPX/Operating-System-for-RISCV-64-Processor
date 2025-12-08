#include "syscall.h"
#include "string.h"

#define STDOUT 1

void main(int argc, char * argv[]){
    const char * s = "This Unix-like system was implemented by 刘修平, 王玄同, and Joanna Li for ECE 391 in Fall 2025.\r\n";
    _write(STDOUT, s, strlen(s));
    return;
}