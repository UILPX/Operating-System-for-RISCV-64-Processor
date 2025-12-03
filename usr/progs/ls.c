/*
A program that lists all files in the specified “directory” ("c" for ktfs, "dev" for devices, or "/"
for root) to STDOUT, one per line.
*/
#include "syscall.h"
#include "string.h"

#define STDIN 0
#define STDOUT 1
#define CONSOLEOUT 2
#define NEW_FD -1
#define MAX_FILENAME_LEN 13

void main(int argc, char * argv[]){
    if(argc < 2){printf("ls: missing path\n"); return;}//这里的argv会是路径吗，要不要转义,我怎么知道我现在的directory, shell会帮我设置好吗
    for(int i = 1; i < argc; i++){
        int fd = _open(NEW_FD, argv[i]);
        if(fd < 3){printf("fd err when open %s\n", argv[i]); continue;}

        printf("%s:\n", argv[i]);
        char filename[MAX_FILENAME_LEN];
        while(1){
            long bytes_read = _read(fd, filename, MAX_FILENAME_LEN);
            if(bytes_read == 0) break;
            if(bytes_read < 0){printf("read err with %s, err %d, prev file is %s\n", argv[i], bytes_read, filename);};
            long bytes_write = _write(STDOUT, filename, bytes_read);
            if(bytes_write < bytes_read){printf("err writing to stdout\n"); break;}

            _write(STDOUT, "\n", 1);
        }
        _close(fd);
    }
    return;
}