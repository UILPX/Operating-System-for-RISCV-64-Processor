/*
Aprogram that reads from the first command line argument file and outputs the number of lines,
words, and bytes in the file to STDOUT, separated by tabs. If no file is specified, it should read from
STDIN.
*/
#include "syscall.h"
#include "string.h"

#define STDIN 0
#define STDOUT 1
#define NEW_FD -1
#define BUFSZ 512

void main(int argc, char * argv[]){
    int fd;
    if(argc == 1){//STDIN
        fd = STDIN;
    }else if(argc == 2){//from file
        fd = _open(NEW_FD, argv[1]);
        if(fd < 3){printf("Bad FD"); return;}
    }else{//err
        printf("wc: invalid argument");
        return;
    }
    char * buf[BUFSZ];
}