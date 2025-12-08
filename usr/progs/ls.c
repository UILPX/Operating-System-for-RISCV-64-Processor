/*
A program that lists all files in the specified “directory” ("c" for ktfs, "dev" for devices, or "/"
for root) to STDOUT, one per line.
*/
#include "syscall.h"
#include "string.h"
#include <string.h>

#define STDIN 0
#define STDOUT 1
#define CONSOLEOUT 2
#define NEW_FD -1
#define MAX_FILENAME_LEN 13

void main(int argc, char * argv[]){
    //if(argc < 2){printf("ls: missing path\n"); return;}
    char filename[MAX_FILENAME_LEN];
    if (argc == 1){
        const char * path = "/";

        int fd = _open(NEW_FD, path);
        if(fd < 0){printf("%d err when open root\n", fd); return;}

        while(1){
            long bytes_read = _read(fd, filename, MAX_FILENAME_LEN);
            if(bytes_read == 0) break;
            if(bytes_read < 0){printf("fail read root"); break;}
            if(bytes_read > 0 && filename[bytes_read - 1] == '\0') bytes_read--;
            long bytes_write = _write(STDOUT, filename, bytes_read);
            if(bytes_write < bytes_read){printf("err writing to stdout\n"); break;}

            _write(STDOUT, "\r\n", 2);
        }
        _close(fd);
        return;
    }
    for(int i = 1; i < argc; i++){
        const char * path = argv[i];
        //setup right path for ls c, ls dev and root no change
        if(strcmp(argv[i],"c") == 0){
            path = "c/\\";
        }
        //open listing object
        int fd = _open(NEW_FD, path);
        if(fd < 0){printf("%d err when open %s\n", fd, argv[i]); continue;}
        //print the current path
        //printf("%s:\n", argv[i]);
        //print all the file under that path
        while(1){
            long bytes_read = _read(fd, filename, MAX_FILENAME_LEN);
            if(bytes_read == 0) break;
            if(bytes_read < 0){printf("read err with %s, err %d, prev file is %s\n", argv[i], bytes_read, filename); break;};
            if(bytes_read > 0 && filename[bytes_read - 1] == '\0') bytes_read--;
            long bytes_write = _write(STDOUT, filename, bytes_read);
            if(bytes_write < bytes_read){printf("err writing to stdout\n"); break;}

            _write(STDOUT, "\r\n", 2);
        }
        _close(fd);
    }
    return;
}