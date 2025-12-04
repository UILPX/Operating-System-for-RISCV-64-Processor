//A program that creates empty files with the specified names in the filesystem.
#include "syscall.h"
#include "string.h"

void main(int argc, char* argv[]){
    if(argc < 2){
        printf("touch: missing file operand\n");
        printf("Try 'touch --help' for more information.\n"); //just for fun, there is no help, but could be something to impliment
        return;
    }
    for(int i = 1; i < argc; i++){
        int err = _fscreate(argv[i]);
        if(err){
            printf("Err creating file %s, err %d\n", argv[i], err);
        }
    }
    return;
}