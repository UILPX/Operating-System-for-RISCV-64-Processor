#include "testsuite_1.h"
#include "error.h"
#include "console.h"
#include "dev/ramdisk.h"
#include "filesys.h"
#include "thread.h"
#include "elf.h"
#include "device.h"
#include "ktfs.h"

#define DEVMNTNAME "dev"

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

    retval = storage_open(hd);
    if (retval != 0) {
        kprintf("failed to open storage\n");
        return -1;
    } else {
        kprintf("opened storage\n");
    }

    char buf[512];

    retval = storage_fetch(hd, 0, buf, 512);
    if (retval != 512) {
        kprintf("failed to fetch from storage\n");
        return -1;
    } else {
        kprintf("fetched from storage %d bytes\n", retval);
    }
    for (int i = 0; i < 512; ++i) {
        kprintf("buf[%d] = %x\n", i, buf[i]);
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
    kprintf("ramdisk attached\n");

    if (open_file(DEVMNTNAME, "ramdisk0", &ruio) != 0) {
        kprintf("open ramdisk failed\n");
        return -ENOENT;
    }
    kprintf("ramdisk0 opened\n");

    if (open_file(DEVMNTNAME, "uart1", &termio) != 0) {
        kprintf("open uart1 failed\n");
        return -ENOENT;
    }
    kprintf("uart1 opened\n");

    disk = find_storage("ramdisk", 0);
    if (disk == NULL) {
        kprintf("find_storage failed\n");
        return -ENOENT;
    }
    kprintf("storage found\n");

    storage_open(disk);
    kprintf("storage opened\n");

    if (create_cache(disk, &cptr) != 0) {
        kprintf("create_cache failed\n");
        return -EIO;
    }
    kprintf("cache created\n");

    int err = mount_ktfs("cd", cptr);
<<<<<<< HEAD
    if (err) {
        kprintf("mount_ktfs err %d\n", err);
        return err;
    }
    kprintf("ktfs mounted at 'cd'\n");

    const char *file_name = "trek";
    struct uio *uio_trek;
    err = open_file("c", file_name, &uio_trek);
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

int test_ktfs_vioblk(){
    struct storage* disk;
    struct uio* ruio;
    struct cache* cptr;
    struct uio* termio;
    int retval;

    if (open_file(DEVMNTNAME, "vioblk0", &ruio) != 0) {
        kprintf("open vioblk failed\n");
        return -ENOENT;
    }
    kprintf("vioblk0 opened\n");

    if (open_file(DEVMNTNAME, "uart1", &termio) != 0) {
        kprintf("open uart1 failed\n");
        return -ENOENT;
    }
    kprintf("uart1 opened\n");

    disk = find_storage("vioblk", 0);
    if (disk == NULL) {
        kprintf("find_storage failed\n");
        return -ENOENT;
    }
    kprintf("storage found\n");

    storage_open(disk);
    kprintf("storage opened\n");

    if (create_cache(disk, &cptr) != 0) {
        kprintf("create_cache failed\n");
        return -EIO;
    }
    kprintf("cache created\n");

    int err = mount_ktfs("c", cptr);
=======
>>>>>>> afa13d2 (test sry)
    if (err) {
        kprintf("mount_ktfs err %d\n", err);
        return err;
    }
    kprintf("ktfs mounted at 'cd'\n");

    const char *file_name = "trek";
    struct uio *uio_trek;
    err = open_file("c", file_name, &uio_trek);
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

int test_ktfs_vioblk(){
    struct storage* disk;
    struct uio* ruio;
    struct cache* cptr;
    struct uio* termio;
    int retval;

    if (open_file(DEVMNTNAME, "vioblk0", &ruio) != 0) {
        kprintf("open vioblk failed\n");
        return -ENOENT;
    }
    kprintf("vioblk0 opened\n");

    if (open_file(DEVMNTNAME, "uart1", &termio) != 0) {
        kprintf("open uart1 failed\n");
        return -ENOENT;
    }
    kprintf("uart1 opened\n");

    disk = find_storage("vioblk", 0);
    if (disk == NULL) {
        kprintf("find_storage failed\n");
        return -ENOENT;
    }
    kprintf("storage found\n");

    storage_open(disk);
    kprintf("storage opened\n");

    if (create_cache(disk, &cptr) != 0) {
        kprintf("create_cache failed\n");
        return -EIO;
    }
    kprintf("cache created\n");

    int err = mount_ktfs("cdrive", cptr);
    if (err) {
        kprintf("mount_ktfs err %d\n", err);
        return err;
    }
    kprintf("ktfs mounted at 'cdrive'\n");

    const char *file_name = "trek";
    struct uio *uio_trek;
    if (open_file("c", file_name, &uio_trek) != 0) {
        kprintf("open_file failed for %s\n", file_name);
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

// Add args, structs, includes, defines
void run_testsuite_1() {
    int retval = -EINVAL;
    char * test_output;

    kprintf("\n!!!!!!!!!!!!\n");

<<<<<<< HEAD
    retval = test_ktfs_vioblk();
=======
    retval = test_ktfs_ramdisk();
>>>>>>> afa13d2 (test sry)
    test_output = (retval == 0) ? "test1 passed!" : "test1 failed!"; 
    kprintf("\n%s\n", test_output);
}