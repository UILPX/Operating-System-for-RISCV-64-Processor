/*! @file ktfs.c‌‌‍‍‌‍⁠‌‌​‌‌‌⁠‍‌‌​⁠‍‌‌‌‍​⁠‍‌‌‍⁠​‌‌‍‌​⁠​‍‌‌‌‌‌⁠‍‍‌​⁠⁠‌‌‌​‌​‌‍‌‍‌‍‌‌‍‍​⁠​⁠‌​‍‍‌⁠‌‍‌‍‌​‌‌‍​‌​​‍‌‍‌‍‌​⁠‌‌‍‍‍‌‌‌‌​⁠⁠‌
    @brief KTFS Implementation.
    @copyright Copyright (c) 2024-2025 University of Illinois

*/


//#include <cstdint>
#ifdef KTFS_TRACE
#define TRACE
#endif

#ifdef KTFS_DEBUG
#define DEBUG
#endif

#include "ktfs.h"

#include "cache.h"
#include "console.h"
#include "device.h"
#include "devimpl.h"
#include "error.h"
#include "filesys.h"
#include "fsimpl.h"
#include "heap.h"
#include "misc.h"
#include "string.h"
#include "thread.h"
#include "uio.h"
#include "uioimpl.h"
#include <stdint.h>
#include <string.h>

// INTERNAL TYPE DEFINITIONS
//

/// @brief File struct for a file in the Keegan Teal Filesystem
struct ktfs_file {
    // Fill to fulfill spec
    struct uio base;
    uint32_t size;//file size
    struct ktfs_dir_entry dentry;//directory entry
    //dentry uint16 inode, char name [14]
    unsigned long pos;//current position in file
    char opened;
    struct ktfs_fs * fs;//point back to filesystem
    struct ktfs_file * next;
};

//file system struct
struct ktfs_fs {
    struct filesystem base;
    struct cache * cache;
    //uint32_t files_num;//num file opened
    struct ktfs_file * files;
    struct ktfs_file * files_tail;
    struct ktfs_superblock sb;
    uint32_t datablock_offset;
    uint32_t inodeblock_offset;
    uint32_t bitmapblock_offset;
};

// INTERNAL FUNCTION DECLARATIONS
//

int ktfs_open(struct filesystem* fs, const char* name, struct uio** uioptr);
void ktfs_close(struct uio* uio);
int ktfs_cntl(struct uio* uio, int cmd, void* arg);
long ktfs_fetch(struct uio* uio, void* buf, unsigned long len);
long ktfs_store(struct uio* uio, const void* buf, unsigned long len);
int ktfs_create(struct filesystem* fs, const char* name);
int ktfs_delete(struct filesystem* fs, const char* name);
void ktfs_flush(struct filesystem* fs);

void ktfs_listing_close(struct uio* uio);
long ktfs_listing_read(struct uio* uio, void* buf, unsigned long bufsz);




//UIO interface
static const struct uio_intf ktfs_file_intf = {
    .close = &ktfs_close,
    .cntl = &ktfs_cntl,
    .read = &ktfs_fetch,
    .write = &ktfs_store
};

/*struct uio_intf ktfs_listing_intf = {
    .close = &ktfs_listing_close,
    .read = &ktfs_listing_read
};*/

//static struct ktfs_superblock sb;
static struct ktfs_fs * gkfs;

/**
 * @brief Mounts the file system with associated backing cache
 * @param cache Pointer to cache struct for the file system
 * @return 0 if mount successful, negative error code if error
 */
int mount_ktfs(const char* name, struct cache* cache) {
    // FIXME
    if(cache == NULL || name == NULL) return -EINVAL;
    struct ktfs_fs * kfs = kcalloc(1,sizeof(struct ktfs_fs));
    if(kfs == NULL)return -ENOMEM;
    gkfs = kfs;

    kfs->base.open = &ktfs_open;
    kfs->base.create = &ktfs_create;
    kfs->base.delete = &ktfs_delete;
    kfs->base.flush = &ktfs_flush;
    kfs->cache = cache;

    void * block;
    int err = 0;

    err = attach_filesystem(name, &kfs->base);
    
    if(err != 0){kfree(kfs); return err;}

    //put superblock to global varible
    err = cache_get_block(kfs->cache, 0, &block);
    if(err != 0){kfree(kfs); return err;}
    
    struct ktfs_superblock * superblock = (struct ktfs_superblock *)block;
    kfs->sb = *superblock;
    //set offset
    kfs->bitmapblock_offset = 1 + superblock->inode_bitmap_block_count;
    kfs->inodeblock_offset = kfs->bitmapblock_offset + superblock->bitmap_block_count;
    kfs->datablock_offset = kfs->inodeblock_offset + superblock->inode_block_count;

    //kprintf("bitmap offset %d\n",kfs->bitmapblock_offset);
    //kprintf("inodeblock offset %d\n",kfs->inodeblock_offset);
    //kprintf("datablock offset %d\n",kfs->datablock_offset);

    cache_release_block(kfs->cache, block, 0);

    return 0;
}

/**
 * @brief Opens a file or ls (listing) with the given name and returns a pointer to the uio through
 * the double pointer
 * @param name The name of the file to open or "\" for listing (CP3)
 * @param uioptr Will return a pointer to a file or ls (list) uio pointer through this double
 * pointer
 * @return 0 if open successful, negative error code if error
 */
int ktfs_open(struct filesystem* fs, const char* name, struct uio** uioptr) {
    if(fs == NULL || name == NULL || uioptr == NULL) return -EINVAL;
    if (strcmp(name, "/") == 0) return -ENOTSUP;
    //struct ktfs_fs * kfs = (struct ktfs_fs *)fs; //for direct fs pointer
    struct ktfs_fs * kfs = gkfs;

    //check if already in list
    struct ktfs_file * curr = kfs->files;
    
    while(curr != NULL){//check existing file
        if(strcmp(name, curr->dentry.name) == 0){
            //kprintf("found not closed file\n");
            curr->opened = 1;
            *uioptr = &curr->base;
            //kprintf("already in list\n");
            return 0;
        }
        curr = curr->next;
        
    }

    //not open before read dentries from disk
    int inum = KTFS_INUM;
    uint32_t iblk = kfs->sb.root_directory_inode / inum;
    uint32_t iidx = kfs->sb.root_directory_inode % inum;
    //get first inode block, 1+K+B
    unsigned long long root_inode_block_pos = kfs->inodeblock_offset + (unsigned long long)iblk;
    //open inode table
    void * block;
    int err = cache_get_block(kfs->cache, KTFS_BLKSZ * root_inode_block_pos, &block);
    if(err != 0) return err;
    //kprintf("root inode open\n");
    struct ktfs_inode_block * inode_block = (struct ktfs_inode_block *)block;
    struct ktfs_inode root_inode = inode_block->inodes[iidx];
    cache_release_block(kfs->cache, block, 0);
    //kprintf("root inode size %d, block pointer %d\n", root_inode.size, root_inode.block[0]);

    //calculate number of files
    uint32_t num_dentries = (root_inode.size / KTFS_DENSZ); //-1 removed

    int i = 0;  
    struct ktfs_dir_entry dentry;
    uint32_t j;

    while(1){//not sure about the range
        if(i >= num_dentries){
            //kprintf("no such file\n");
            return -ENOENT;
        }
        int dnum = KTFS_DNUM;
        uint32_t block_num = i / dnum;
        uint32_t block_idx = i % dnum;
        int indirectnum = KTFS_INDIRECT;
        signed long long indirectsqare = (signed long long)indirectnum * indirectnum;
        
        //kprintf("bnum %d, bidx %d\n", block_num, block_idx);
        //read dentry
        if(block_num < KTFS_NUM_DIRECT_DATA_BLOCKS){//dentries in direct blocks
            err = cache_get_block(kfs->cache, 
                (unsigned long long)KTFS_BLKSZ * (root_inode.block[block_num] + kfs->datablock_offset), &block);
            if(err != 0) return err;
            struct ktfs_dentry_block * dentry_block = (struct ktfs_dentry_block *)block;
            dentry = dentry_block->dentries[block_idx];
            //kprintf("dentry inode %d, name %s\n",dentry_block->dentries[block_idx].inode, dentry_block->dentries[block_idx].name);
            cache_release_block(kfs->cache, block, 0);
        }else if(block_num < KTFS_NUM_DIRECT_DATA_BLOCKS + KTFS_INDIRECT){//indirect blocks
            err = cache_get_block(kfs->cache, 
                (unsigned long long)KTFS_BLKSZ * (root_inode.indirect + kfs->datablock_offset), &block);
            if(err != 0) return err;
            struct ktfs_indirect_data_block * indirect = (struct ktfs_indirect_data_block *)block;
            uint32_t indirect_idx = block_num - KTFS_NUM_DIRECT_DATA_BLOCKS;
            err = cache_get_block(kfs->cache, 
                (unsigned long long)KTFS_BLKSZ * (indirect->data_block[indirect_idx] + kfs->datablock_offset) , &block);
            if(err != 0) return err;
            struct ktfs_dentry_block * dentry_block = (struct ktfs_dentry_block *)block;
            dentry = dentry_block->dentries[block_idx];
            cache_release_block(kfs->cache, indirect, 0);
            cache_release_block(kfs->cache, block, 0);
        }else{//double indirect blocks
            j = block_num - (KTFS_NUM_DIRECT_DATA_BLOCKS + KTFS_INDIRECT);
            err = cache_get_block(kfs->cache, (unsigned long long)KTFS_BLKSZ * 
                    (root_inode.dindirect[j / (KTFS_INDIRECT * KTFS_INDIRECT)] + kfs->datablock_offset), &block);
            if(err != 0) return err;
            struct ktfs_indirect_data_block * dindirect = (struct ktfs_indirect_data_block *)block;

            err = cache_get_block(kfs->cache, (unsigned long long)KTFS_BLKSZ * 
                    (dindirect->data_block[(j % indirectsqare) / indirectnum] + kfs->datablock_offset), &block);
            if(err != 0) return err;
            struct ktfs_indirect_data_block * indirect = (struct ktfs_indirect_data_block *)block;
            
            uint32_t index = (j % indirectsqare) % indirectnum;
            err = cache_get_block(kfs->cache, 
                (unsigned long long)KTFS_BLKSZ * (indirect->data_block[index] + kfs->datablock_offset), &block);
            if(err != 0) return err;
            struct ktfs_dentry_block * dentry_block = (struct ktfs_dentry_block *)block;
            dentry = dentry_block->dentries[block_idx];
            cache_release_block(kfs->cache, dindirect, 0);
            cache_release_block(kfs->cache, indirect, 0);
            cache_release_block(kfs->cache, block, 0);
        }
        //kprintf("inode num %d, name %s\n", dentry.inode, dentry.name);
        //kprintf("compare %s with %s\n", dentry.name, name);
        if(strcmp(dentry.name, name) == 0) break;
        i++;
    }


    //get inode number,store in linked list
    //get to the newest file
    struct ktfs_file * new = kcalloc(1,sizeof(struct ktfs_file));
    //kprintf("initialize new file open\n");
    if(new == NULL) return -ENOMEM;
    
    new->base.intf = &ktfs_file_intf;
    new->dentry = dentry;
    new->fs = kfs;
    new->opened = 1;
    new->pos = 0;
    // -------------------------------------------need to get size for new
    uint32_t iblk_num = new->dentry.inode / inum;
    uint32_t iblk_idx = new->dentry.inode % inum;
    err = cache_get_block(kfs->cache, 
        (unsigned long long)KTFS_BLKSZ * (kfs->inodeblock_offset + iblk_num), &block);
    if(err != 0){kfree(new); return err;}
    inode_block = (struct ktfs_inode_block *)block;
    new->size = inode_block->inodes[iblk_idx].size;
    cache_release_block(kfs->cache, block, 0);

    if(kfs->files == NULL){
        kfs->files = new;
        kfs->files_tail = new;
    }else{
        kfs->files_tail->next = new;
        kfs->files_tail = new;
    }
    *uioptr = &new->base;
    //put that struct to opened file struct array
    return 0;
}

/**
 * @brief Closes the file that is represented by the uio struct
 * @param uio The file io to be closed
 * @return None
 */
void ktfs_close(struct uio* uio){
    if(uio == NULL) return;
    struct ktfs_file *file = (struct ktfs_file *)uio;
    struct ktfs_fs *kfs = file->fs;
    file->opened = 0;//close file

    if(kfs->files == NULL) return;//no file open

    if(kfs->files == file){//remove the first
        struct ktfs_file *del = kfs->files;
        kfs->files = del->next;
        if (kfs->files == NULL) kfs->files_tail = NULL;
        kfree(del);
        return;
    }

    struct ktfs_file *curr = kfs->files;
    while(curr->next != NULL && curr->next != file) curr = curr->next;
    if(curr->next == file){//remove middle
        struct ktfs_file *del = curr->next;
        curr->next = del->next;
        if(curr->next == NULL) kfs->files_tail = curr;
        kfree(del);
    }
}

// void debug_breakpoint(void){
//     kprintf("debug breakpoint\n");
// }

/**
 * @brief Reads data from file attached to uio into provided argument buffer
 * @param uio uio of file to be read
 * @param buf Buffer to be filled
 * @param len Number of bytes to read
 * @return Number of bytes read if successful, negative error code if error
 */
long ktfs_fetch(struct uio* uio, void* buf, unsigned long len) {
    if(uio == NULL || buf == NULL || len == 0) return -EINVAL;

    struct ktfs_file *file = (struct ktfs_file *)uio;//match uio pointer to file
    if(file->opened != 1) {kprintf("File not open"); return -EINVAL; }

    struct ktfs_fs * kfs = file->fs;//get filesystem pointer from backward pointer

    // cut to right length
    if(file->pos >= file->size) return 0;
    unsigned long max_can_read = file->size - file->pos;
    if(len > max_can_read) len = max_can_read;
    if(len == 0) return 0;

    unsigned long bytes_read = 0;

    //convert Macro to variable
    const uint32_t inum = KTFS_INUM;
    const unsigned long long blksz = KTFS_BLKSZ;

    //calculate inode
    uint32_t inode_num = file->dentry.inode / inum;
    uint32_t inode_idx = file->dentry.inode % inum;
    //read inode block
    void * block;
    int err = cache_get_block(kfs->cache,
        blksz * (kfs->inodeblock_offset + inode_num), &block);
    if(err != 0) return err;
    //set inode value
    struct ktfs_inode_block * inode_block = (struct ktfs_inode_block *) block;
    struct ktfs_inode inode = inode_block->inodes[inode_idx];
    cache_release_block(kfs->cache, block, 0);
    //calculate datablock to read
    uint32_t j;
    uint32_t block_start = (uint32_t)(file->pos / blksz);
    uint32_t block_start_byte = (uint32_t)(file->pos % blksz);
    uint32_t blocks_needed = (uint32_t)((file->pos + len - 1) / blksz);
    uint32_t first_block = 1;
    uint32_t copy_size;
    uint32_t indirect_num = KTFS_INDIRECT;
    uint32_t dindirect_num = indirect_num * indirect_num;
    
    //loop to read all datablock
    for(uint32_t i = block_start; i <= blocks_needed; i++) {
        uint32_t block_num;
        //logic to read in right block in inode
        if(i < KTFS_NUM_DIRECT_DATA_BLOCKS) {
            block_num = inode.block[i];
        }else if(i < KTFS_NUM_DIRECT_DATA_BLOCKS + indirect_num) {
            err = cache_get_block(kfs->cache,
                blksz * (inode.indirect + kfs->datablock_offset), &block);
            if (err != 0) return err;
            struct ktfs_indirect_data_block * indirect =
                (struct ktfs_indirect_data_block *)block;
            block_num = indirect->data_block[i - KTFS_NUM_DIRECT_DATA_BLOCKS];
            cache_release_block(kfs->cache, block, 0);
        }else{
            j = i - (KTFS_NUM_DIRECT_DATA_BLOCKS + indirect_num);
            
            //make calculation here
            uint32_t top = j / dindirect_num;
            uint32_t rem = j % dindirect_num;
            uint32_t mid = rem / indirect_num;
            uint32_t low = rem % indirect_num;

            err = cache_get_block(kfs->cache,
                blksz * (inode.dindirect[top]
                         + kfs->datablock_offset),
                &block);
            if(err != 0) return err;
            struct ktfs_indirect_data_block * dindirect =
                (struct ktfs_indirect_data_block *)block;

            uint32_t indirect_blk = dindirect->data_block[mid];
            cache_release_block(kfs->cache, block, 0);

            err = cache_get_block(kfs->cache,
                blksz * (indirect_blk + kfs->datablock_offset), &block);
            if(err != 0) return err;
            struct ktfs_indirect_data_block * indirect =
                (struct ktfs_indirect_data_block *)block;
            block_num = indirect->data_block[low];
            cache_release_block(kfs->cache, block, 0);
        }

        block_num += kfs->datablock_offset;

        err = cache_get_block(kfs->cache, blksz * block_num, &block);
        if(err != 0) return err;

        struct ktfs_data_block * db = (struct ktfs_data_block *)block;

        copy_size = 0;
        //read first bllock
        if(first_block) {
            if(len > (blksz - block_start_byte)) {
                copy_size = (uint32_t)(blksz - block_start_byte);
            }else{
                copy_size = (uint32_t)len;
            }
            memcpy((uint8_t*)buf, db->data + block_start_byte, copy_size);  // <-- 改1
            bytes_read += copy_size;
            file->pos += copy_size;
            first_block = 0;
        }else{//read rest block
            if(len - bytes_read > blksz) {
                copy_size = (uint32_t)blksz;
            }else{
                copy_size = (uint32_t)(len - bytes_read);
            }
            memcpy((uint8_t*)buf + bytes_read, db->data, copy_size);        // <-- 改2
            bytes_read += copy_size;
            file->pos += copy_size;
        }

        //realse datablock
        cache_release_block(kfs->cache, block, 0);
    }

    return (long)bytes_read;
}



/**
 * @brief Write data from the provided argument buffer into file attached to uio
 * @param uio The file to be written to
 * @param buf The buffer to be read from
 * @param len Number of bytes to write from the buffer to the file
 * @return Number of bytes written from the buffer to the file system if sucessful, negative error
 * code if error
 */
long ktfs_store(struct uio* uio, const void* buf, unsigned long len) {
    // FIXME
    //convert to file

    //read current file position and size

    //calculate how many new block will need

    //search bitmaps

    //loop to write all data

    //cauculate data bock position

    //put data

    //set pointer to bock to inode




    return -ENOTSUP;
}

/**
 * @brief Create a new file in the file system
 * @param fs The file system in which to create the file
 * @param name The name of the file
 * @return 0 if successful, negative error code if error
 */
int ktfs_create(struct filesystem* fs, const char* name) {
    // FIXME
    //convert fs to kfs

    //search if file exist

    //create a file structure

    //add to dentry, make inode
    
    return -ENOTSUP;
}

/**
 * @brief Deletes a certain file from the file system with the given name
 * @param fs The file system to delete the file from
 * @param name The name of the file to be deleted
 * @return 0 if successful, negative error code if error
 */
int ktfs_delete(struct filesystem* fs, const char* name) {
    // FIXME
    //convert pointer

    //search file

    //remove file block(change bitmap, no need to delete data)

    //delete inode(change bitmap)

    

    //remove dentry

    //kfree linked list
    return -ENOTSUP;
}

/**
 * @brief Given a file io object, a specific command, and possibly some arguments, execute the
 * corresponding functions
 * @details Any commands such as (FCNTL_GETEND, FCNTL_GETPOS, ...) should pass back through the arg
 * variable. Do not directly return the value.
 * @details FCNTL_GETEND should pass back the size of the file in bytes through the arg variable.
 * @details FCNTL_SETEND should set the size of the file to the value passed in through arg.
 * @details FCNTL_GETPOS should pass back the current position of the file pointer in bytes through
 * the arg variable.
 * @details FCNTL_SETPOS should set the current position of the file pointer to the value passed in
 * through arg.
 * @param uio the uio object of the file to perform the control function
 * @param cmd the operation to execute. KTFS should support FCNTL_GETEND, FCNTL_SETEND (CP2),
 * FCNTL_GETPOS, FCNTL_SETPOS.
 * @param arg the argument to pass in, may be different for different control functions
 * @return 0 if successful, negative error code if error
 */
int ktfs_cntl(struct uio* uio, int cmd, void* arg) {
    // FIXME
    if (uio == NULL) return -EINVAL;
    struct ktfs_file * file = (struct ktfs_file *)uio;

    switch (cmd) {
        case FCNTL_GETEND:
        *(uint32_t*)arg = file->size;
        break;

        case FCNTL_SETEND:
        //set value in link list and in inode

        return -ENOTSUP;
        break;

        case FCNTL_GETPOS:
        *(unsigned long*)arg = file->pos;
        break;

        case FCNTL_SETPOS:
        file->pos = *(unsigned long*)arg;
        break;

        default: return -EINVAL;
    }
    return 0;
}

/**
 * @brief Flushes the cache to the backing device
 * @return 0 if flush successful, negative error code if error
 */
void ktfs_flush(struct filesystem* fs) {
    // FIXME
    // if an error occrus in this function, do nothing and return
    // errata !!!!!!!!!!!!!!!!!!!!!!
    struct ktfs_fs * kfs = (struct ktfs_fs *)fs;
    cache_flush(kfs->cache);
    return;
}

/**
 * @brief Closes the listing device represented by the uio pointer
 * @param uio The uio pointer of ls
 * @return None
 */
void ktfs_listing_close(struct uio* uio) {
    // FIXME
    return;
}

/**
 * @brief Reads all of the files names in the file system using ls and copies them into the
 * providied buffer
 * @param uio The uio pointer of ls
 * @param buf The buffer to copy the file names to
 * @param bufsz The size of the buffer
 * @return The size written to the buffer
 */
long ktfs_listing_read(struct uio* uio, void* buf, unsigned long bufsz) {
    // FIXME
    return -ENOTSUP;
}
