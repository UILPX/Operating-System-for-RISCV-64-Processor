/*
Aprogramthatreads from the first command line argument file and writes its contents to STDOUT.
*/
#include "syscall.h"
#include "string.h"

#define STDOUT 1
#define NEW_FD -1
#define BUFSZ 512

void main(int argc, char * argv[]){//需要管几个吗
    if(argc != 2){printf("cat: invalid argument\n"); return;}
    int fd = _open(NEW_FD, argv[1]);
    if(fd < 0){printf("Bad FD\n"); return;}
    char buf[BUFSZ];
    while(1){
        long bytes_read = _read(fd, buf, BUFSZ);
        if(bytes_read == 0) break;
        if(bytes_read < 0){printf("Read Err code %d\n", (int)bytes_read); return;}
        long bytes_write = _write(STDOUT, buf, bytes_read);
        if(bytes_write != bytes_read){printf("Write Err\n"); return;}
    }
    return;
}