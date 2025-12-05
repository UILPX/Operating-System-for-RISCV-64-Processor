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

static int is_space(char c){
    return(c == ' ' || c == '\n');
}

void main(int argc, char * argv[]){
    int fd;
    if(argc == 1){//STDIN
        fd = STDIN;
    }else if(argc == 2){//from file
        fd = _open(NEW_FD, argv[1]);
        if(fd < 0){printf("wc: Err open %s\n",argv[1]); return;}
    }else{//err
        printf("wc: invalid argument\n");
        return;
    }
    char buf[BUFSZ];
    long lines = 0;
    long words = 0;
    long bytes = 0;
    int word = 0;//currently in a word

    while(1){
        long bytes_read = _read(fd, buf, BUFSZ);
        if(bytes_read == 0) break;
        if(bytes_read < 0){
            printf("wc: read err\n");
            if(fd != STDIN) _close(fd);
            return;
        }

        bytes += bytes_read;

        for(long i = 0; i < bytes_read; i++){
            char c = buf[i];
            if(c == '\n') lines++;

            if(is_space(c)){
                word = 0;
            }else{
                if(!word){
                    words++;
                    word = 1;
                }
            }
        }
    }
    if(fd != STDIN) _close(fd);
    //printf("%u\t%u\t%u\n", lines, words, bytes);//for testing -------------------------------!!!
    dprintf(STDOUT,"%u\t%u\t%u\n", lines, words, bytes);
    return;
}