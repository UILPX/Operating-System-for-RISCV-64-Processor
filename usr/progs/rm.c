//A program that deletes the specified files from the filesystem.
#include "syscall.h"
#include "string.h"

void main(int argc, char* argv[]){//should it be int return or void return
    if(argc < 2){
        printf("rm: missing operand\n");
        return;
    }
    for(int i = 1; i < argc; i++){//start from 1 so dont delete "rm"
        int err = _fsdelete(argv[i]);
        if(err){
            printf("Err deleting file %s, err %d\n", argv[i], err);
        }
    }
    return;
}