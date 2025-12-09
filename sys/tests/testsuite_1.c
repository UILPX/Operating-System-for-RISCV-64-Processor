#include "testsuite_1.h"
#include "error.h"
#include "console.h"
#include "heap.h"
#include "string.h"
#include "memory.h"
#include "elf.h"
#include "ktfs.h"
#include "cache.h"
#include "filesys.h"
#include "thread.h"
#include "uio.h"
#include "process.h"

#define CMNTNAME "c"
#define DEVMNTNAME "dev"
#define CDEVNAME "vioblk"
#define CDEVINST 0

int test_ktfs_elf(char* filename){
   //struct uio* termio;

   //open_file(DEVMNTNAME, "uart1", &termio);

   struct uio *uio;
   int err = open_file("c", filename, &uio);
   if (err != 0) {
      kprintf("open_file failed for %s, err %d\n", filename, err);
      return -ENOENT;
   }
   kprintf("opened file: %s\n", filename);

   //proctab[0]->uiotab[2] = termio;

   char* argv[1];
   argv[0] = NULL;
   process_exec(uio, 0, argv);

   return 0;
}

// add-symbol-file ../usr/bin/shell 0x00000000c0000000
// readelf -Wl ../usr/bin/hello
//../util/mkfs_ktfs ../sys/ktfs.raw 64M 16  ../usr/games/trek ../usr/bin/*
// Add args, structs, includes, defines
void run_testsuite_1() {
   kprintf("\nrunning test suite 1\n");

   test_ktfs_elf("shell");

   // for(long i = 1; i <= 6*1024*1024/1024; i ++){
   //    void* ptr = kmalloc(1024);
   //    kprintf("i: %ld\n", i);
   //    kfree(ptr);
   // }

   return;
}