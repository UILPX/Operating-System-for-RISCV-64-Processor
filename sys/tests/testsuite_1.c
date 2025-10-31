#include "testsuite_1.h"
#include "error.h"
#include "console.h"
#include "dev/ramdisk.h"
#include "filesys.c"
#include "thread.h"
#include "elf.h"
#include "device.h"
#include "ktfs.c"

#define DEVMNTNAME "dev"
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
    ramdisk_attach();
    disk = find_storage("ramdisk", 0);
    storage_open(disk);
    create_cache(disk, &cptr);
    char* buf;
    cache_get_block(cptr, 512, &buf);
    for (int i = 0; i < 512; ++i) {
        //kprintf("buf[%d] = %c\n", i, buf[i]);
        kprintf("%c", buf[i]);
    }
    cache_release_block(cptr, buf, 0);
    cache_flush(cptr);
    return 0;
}

int test_ktfs_ramdisk(){
    struct storage* disk;
    struct uio* ruio;
    struct cache* cptr;
    struct uio* termio;
    int retval;
    ramdisk_attach();
    open_file(DEVMNTNAME, "ramdisk0", &ruio);
    open_file(DEVMNTNAME, "uart1", &termio);
    disk = find_storage("ramdisk", 0);
    storage_open(disk);
    create_cache(disk, &cptr);

    int err = mount_ktfs("c", cptr);
    if(err){kprintf("mount_ktfs err"); return err;}

    char * file_name = "trek";
    struct uio * uio_trek;
    struct filesystem * fs = getfs("c");
    ktfs_open(fs, file_name, &uio_trek);

    void (*entry_ptr)(struct uio*);
    retval = elf_load(uio_trek, &entry_ptr);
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

int test_ktfs_vioblk(){
    return -ENOTSUP;
}
>>>>>>> 7cffa95b16fbde380eaa7175d6610c7f6edb043d

// Add args, structs, includes, defines
void run_testsuite_1() {
    int retval = -EINVAL;
    char * test_output;

    kprintf("!!!!!!!!!!!!\n");

<<<<<<< HEAD
    retval = test_cache_get_and_release_block_vioblk();
=======
    retval = test_ktfs_ramdisk();
>>>>>>> 7cffa95b16fbde380eaa7175d6610c7f6edb043d
    test_output = (retval == 0) ? "test1 passed!" : "test1 failed!"; 
    kprintf("\n%s\n", test_output);
}
