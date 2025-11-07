#include "testsuite_1.h"
#include "error.h"
#include "console.h"
#include "dev/ramdisk.h"
#include "filesys.h"
#include "thread.h"
#include "elf.h"
#include "device.h"
#include "ktfs.h"
#include "cache.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>


#define CMNTNAME "c"
#define DEVMNTNAME "dev"
#define CDEVNAME "vioblk"
#define CDEVINST 0

int test_find_storage() {
    struct storage* hd;
    hd = find_storage("vioblk", 0);
    if (hd == NULL) {
        kprintf("Storage device not found\n");
        return -1;
    } else {
        kprintf("Storage device found\n");
    }
    return 0;
}

int test_simple_storage_read() {
    struct storage* hd;
    int retval;
    hd = find_storage("vioblk", 0);
    if (hd == NULL) {
        kprintf("Storage device not found\n");
        return -1;
    } else {
        kprintf("Storage device found\n");
    }

    /*
    retval = storage_open(hd);
    if (retval != 0) {
        kprintf("failed to open storage\n");
        return -1;
    } else {
        kprintf("opened storage\n");
    }
    */

    char buf[512];

    retval = storage_fetch(hd, 0, buf, 512);
    if (retval != 512) {
        kprintf("failed to fetch from storage\n");
        return -1;
    } else {
        kprintf("fetched from storage %d bytes\n", retval);
    }
    for (int i = 0; i < 512; ++i) {
        //kprintf("buf[%d] = %x\n", i, buf[i]);
        kprintf("%c", buf[i]);
    }

    return 0;
}

int test_simple_storage_write() {
    struct storage* hd;
    int retval;
    hd = find_storage("vioblk", 0);
    if (hd == NULL) {
        kprintf("Storage device not found\n");
        return -1;
    } else {
        kprintf("Storage device found\n");
    }

    retval = storage_open(hd);
    if (retval != 0) {
        kprintf("failed to open storage\n");
        return -1;
    } else {
        kprintf("opened storage\n");
    }

    char wdata[512];
    for (int i = 0; i < 512; ++i) {
        wdata[i] = 511 - i;
    }

    retval = storage_store(hd, 0, wdata, 512);
    if (retval != 512 ) {
        kprintf("failed to write to storage\n");
        return -1;
    }

    char rdata[512];

    retval = storage_fetch(hd, 0, rdata, 512);
    if (retval != 512) {
        kprintf("failed to fetch from storage\n");
    } else {
        kprintf("fetched from storage %d bytes\n", retval);
    }
    for (int i = 0; i < 512; ++i) {
        kprintf("rdata[%d] = %d\n", i, rdata[i]);
    }
    return 0;
}

int test_simple_ramdisk_uio_read() {
    struct uio* ruio;
    ramdisk_attach();
    open_file(DEVMNTNAME, "ramdisk0", &ruio);
    char buf[50];
    int retval = uio_read(ruio, buf, 50);
    if (retval != 50) {
        return -1;
    }
    for (int i = 0; i < 50; ++i) {
        kprintf("buf[%d] = %x\n", i, buf[i]);
    }
    return 0;
}

int test_uio_control_ramdisk_read() {
    struct uio* ruio;
    int retval;
    ramdisk_attach();
    open_file(DEVMNTNAME, "ramdisk0", &ruio);
    char buf[50];
    unsigned long long pos = 5;
    retval = uio_cntl(ruio, FCNTL_SETPOS, &pos);
    if (retval != 0) {
        kprintf("Failed to set pos of ramdisk\n");
        return -1;
    }
    unsigned long long disksz;
    retval = uio_cntl(ruio, FCNTL_GETEND, &disksz);
    if (retval != 0) {
        kprintf("Failed to get end of disk\n");
        return -1;
    }
    kprintf("disksz = %u\n", disksz);
    retval = uio_read(ruio, buf, 10);
    for (int i = 0; i < 10; ++i) {
        kprintf("buf[%d] = %x\n", i, buf[i]);
    }

    retval = uio_cntl(ruio, FCNTL_GETPOS, &pos);
    if (retval != 0) {
        kprintf("Failed to get position of ramdisk\n");
        return -1;
    }
    kprintf("Position of ramdisk uio is %u\n", pos);
    return 0;
}

int test_elf_load_with_ramdisk_uio() {
    struct uio* ruio;
    struct uio* termio;
    int retval;
    ramdisk_attach();
    open_file(DEVMNTNAME, "ramdisk0", &ruio);
    open_file(DEVMNTNAME, "uart1", &termio);
    void (*entry_ptr)(struct uio*);
    retval = elf_load(ruio, &entry_ptr);
    if (retval < 0) {
        kprintf("elf load failed with retval %d\n", retval);
        return -1;
    }
    retval = spawn_thread("hellothr", entry_ptr, termio);
    if (retval < 0) {
        kprintf("spawn thread failed with retval %d\n", retval);
        return -1;
    }
    thread_join(retval);
    return 0;
}

int test_cache_get_and_release_block() {
    struct storage* disk;
    struct cache* cptr;
    disk = find_storage(CDEVNAME, CDEVINST);
    storage_open(disk);
    create_cache(disk, &cptr);
    char* buf;
    int check = cache_get_block(cptr, 0*512, &buf);
    if(check != 0){
        kprintf("get block faild: %d",check);
        return -1;
    }

    buf[0] = 97;
    buf[1] = 98;
    buf[2] = 99;

    cache_release_block(cptr, buf, 1);
    for(int i = 1; i < 7; i++){
        int check = cache_get_block(cptr, (int)((i+1)/2)*512, &buf);
        if(check != 0){
            kprintf("get block faild: %d",check);
            return -1;
        }

        cache_release_block(cptr, buf, 0);
    }
    //cache_display(cptr, 0, 10);

    check = cache_get_block(cptr, 4*512, &buf);
    if(check != 0){
        kprintf("get block faild: %d",check);
        return -1;
    }

    cache_release_block(cptr, buf, 0);
    //cache_display(cptr, 0, 10);

    check = cache_flush(cptr);
    if(check != 0){
        kprintf("flush failed: %d",check);
        return -1;
    }
    
    return 0;
}

int test_ktfs_elf(const char* file_name){
    struct storage* disk;
    struct uio* ruio;
    struct cache* cptr;
    struct uio* termio;
    int retval;

    open_file(DEVMNTNAME, "uart1", &termio);

    struct uio *uio_trek;
    int err = open_file("c", file_name, &uio_trek);
    if (err != 0) {
        kprintf("open_file failed for %s, err %d\n", file_name, err);
        return -ENOENT;
    }
    kprintf("opened file: %s\n", file_name);

    void (*entry_ptr)(void);
    kprintf("starting elf_load\n");
    retval = elf_load(uio_trek, &entry_ptr);
    if (retval < 0) {
        kprintf("elf load failed with retval %d\n", retval);
        return retval;
    }
    kprintf("elf loaded successfully\n");

    kprintf("spawning thread\n");
    retval = spawn_thread("hellothr", entry_ptr, termio);
    if (retval < 0) {
        kprintf("spawn thread failed with retval %d\n", retval);
        return retval;
    }
    kprintf("thread spawned, waiting for completion\n");

    thread_join(retval);
    kprintf("thread completed\n");
    return 0;
}

int test_ktfs_long_file(){
    struct uio* ruio;
    struct uio* termio;

    open_file(DEVMNTNAME, "uart1", &termio);
    open_file(DEVMNTNAME, "ramdisk0", &ruio);
    
    const char *file_name = "longfile.txt";
    struct uio *file_uio;
    int check = open_file("c", file_name, &file_uio);
    if (check != 0) {
        kprintf("open_file failed for %s, err %d\n", file_name, check);
        return -ENOENT;
    }
    kprintf("opened file: %s\n", file_name);

    char file_buf[512];
    char ram_buf[512];
    unsigned long offset = 0*512;
    uint32_t end;
    uio_cntl(file_uio, FCNTL_GETEND, &end);
    if(end % 512 != 0){
        end /= 512;
        end += 1;
    }
    else{
        end /= 512;
    }
    //kprintf("%ld\n", end);
    for(int i = 0; i < end; i++){
        offset = i * 512;
        check = uio_cntl(file_uio, FCNTL_SETPOS, &offset);
        if(check < 0) return -EIO;
        check = uio_read(file_uio, file_buf, 512);
        if(check < 0) return -EIO;

        check = uio_cntl(ruio, FCNTL_SETPOS, &offset);
        if(check < 0) return -EIO;
        check = uio_read(ruio, ram_buf, 512);
        if(check < 0) return -EIO;

        for(int j = 0; j < 512; j ++){
            if(file_buf[j] != ram_buf[j]){
                kprintf("fail at block %d", i);
                return -1;
            }
        }
    }

    return 0;
}

void testkprint(){
    struct uio* ruio;
    struct uio* termio;

    open_file(DEVMNTNAME, "uart1", &termio);
    open_file(DEVMNTNAME, "ramdisk0", &ruio);
    
    const char *file_name = "longfile.txt";
    struct uio *file_uio;
    int check = open_file("c", file_name, &file_uio);
    if (check != 0) {
        kprintf("open_file failed for %s, err %d\n", file_name, check);
        return -ENOENT;
    }
    kprintf("opened file: %s\n", file_name);

    char file_buf[512];
    //char ram_buf[512];
    unsigned long offset = 0*512;
    uint32_t end;
    uio_cntl(file_uio, FCNTL_GETEND, &end);
    
    //kprintf("%ld\n", end);
    kprintf("start printing\n");
    unsigned long long pos = 500;
    uio_cntl(file_uio, FCNTL_SETPOS, &pos);
    uio_read(file_uio, file_buf, 512);
    kprintf("%s", file_buf);
    //uio_read(file_uio, file_buf, 512);
    //kprintf("%s", file_buf);
    
    return 0;
}

char* num_str = "";

void ios(int x){
    int cop = x;

    int length = 0;

    if(x == 0){
        length = 1;
    }
    while(cop != 0){
        cop /= 10;
        length ++;
    }

    //char* result[length];
    cop = x;
    for(int i = 0; i < length; i++){
        int dig = cop % 10;
        char digchar = "";
        digchar = (char)(dig + 48);
        cop /= 10;
        num_str[length - i - 1] = digchar;
    }
    num_str[length] = '.';
    num_str[length+1] = 't';
    num_str[length+2] = 'x';
    num_str[length+3] = 't';
}

void test_open100(){
    struct uio* ruio;
    struct uio* termio;

    open_file(DEVMNTNAME, "uart1", &termio);
    open_file(DEVMNTNAME, "ramdisk0", &ruio);

    struct uio uio_array[100];
    

    for(int i = 1; i < 100; i++){
    //int err = sprintf(file_name, "%d.txt", i);
    ios(i);

    int check = open_file("c", num_str, &uio_array[i]);
    if (check != 0) {
        kprintf("open_file failed for %s, err %d\n", num_str, check);
        return -ENOENT;
    }
    kprintf("opened file: %s\n", num_str);
    }

    //open_file("c", 1, &uio_array[0]);
    
    return 0;
}




// ../util/mkfs_ktfs ktfs.raw 1G 6000 testfile/* ../usr/games/trek tests/longfile.txt

// Add args, structs, includes, defines
void run_testsuite_1() {
    //int retval = -EINVAL;
    //char * test_output;

    kprintf("\n!!!!!!!!!!!!\n");
    
    //retval = test_ktfs_elf("trek");
    //retval = test_ktfs_long_file();
    //testkprint();

    test_open100();
    //test_output = (retval == 0) ? "test1 passed!" : "test1 failed!"; 
    //kprintf("\n%s\n", test_output);
}