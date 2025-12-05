/*
A program that outputs its command line arguments to STDOUT, separated by spaces, followed
by anewline. Since you are not required to implement any special shell features (like quotes or escape
characters), you can assume that each argument is separated by a single space.
*/
#include "syscall.h"
#include "string.h"

#define STDOUT 1

void main(int argc, char * argv[]){
    for(int i = 1; i < argc; i++){
        const char * s = argv[i];
        if(s != NULL){
            size_t len = strlen(s);
            if(len > 0){
                _write(STDOUT, s, len);
            }
        }
        if(i != argc - 1){
            _write(STDOUT, " ", 1);
        }
    }
    _write(STDOUT, "\r\n", 2);
    return;
}