/*! @file ktfs.c
    @brief KTFS Implementation.
    @copyright Copyright (c) 2024-2025 University of Illinois

*/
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

//listing
struct ktfs_listing_uio {
    struct uio base;
    struct ktfs_fs * kfs;
    uint32_t index;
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

//new helper
static int read_dentry(struct ktfs_fs * kfs, uint32_t idx, struct ktfs_dir_entry * out);
static int write_dentry(struct ktfs_fs * kfs, uint32_t idx, struct ktfs_dir_entry * in);
static int remove_dentry(struct ktfs_fs * kfs, const char * name);

static int ktfs_grow_file(struct ktfs_file * file, uint32_t new_size);//每个新的block都应该
static int ktfs_grow_dentry(struct ktfs_fs * kfs, uint32_t root_inum, uint32_t idx);

static int get_data_block_num(struct ktfs_fs * kfs, const struct ktfs_inode * inode, uint32_t i, uint32_t * blknum_out);

//this will set bitmap, so no need to set bitmap
static int getemptyblock(struct ktfs_fs * kfs, uint32_t * blknum);
static int getemptyinode(struct ktfs_fs * kfs, uint32_t * blknum);

static int ktfs_bitmap_update(struct ktfs_fs * kfs, uint32_t base_blk, uint32_t bitnum, int set_bit);
//inline function to help setup offset and set
static inline int clear_data_bitmap(struct ktfs_fs * kfs, uint32_t blknum){
    blknum += kfs->datablock_offset;//turn to global offset
    if(blknum == 0){kprintf("try delete superblock"); return -EINVAL;}
    return ktfs_bitmap_update(kfs, kfs->bitmapblock_offset, blknum, 0);}
static inline int clear_inode_bitmap(struct ktfs_fs * kfs, uint32_t inode_num){
    return ktfs_bitmap_update(kfs, 1, inode_num, 0);}
/*maybe i dont need this
static inline int set_data_bitmap(struct ktfs_fs * kfs, uint32_t blknum){
    blknum += kfs->datablock_offset;
    return ktfs_bitmap_update(kfs, kfs->bitmapblock_offset, blknum, 1);}
static inline int set_inode_bitmap(struct ktfs_fs * kfs, uint32_t inode_num){
    return ktfs_bitmap_update(kfs, 1, inode_num, 1);}
*/

//UIO interface
static const struct uio_intf ktfs_file_intf = {
    .close = &ktfs_close,
    .cntl = &ktfs_cntl,
    .read = &ktfs_fetch,
    .write = &ktfs_store
};

static const struct uio_intf ktfs_listing_intf = {
    .close = &ktfs_listing_close,
    .read = &ktfs_listing_read
};

//static struct ktfs_superblock sb;

//global varible
static const uint32_t blksz = KTFS_BLKSZ;
static const uint32_t indirect_num = KTFS_INDIRECT;
static const uint32_t indirectsquare = KTFS_INDIRECT_SQARE;

static const uint32_t inum = KTFS_INUM;

static unsigned long long blk2pos(uint32_t blk){
    return ((unsigned long long)blk * (unsigned long long)blksz);
}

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
    size_t len = strlen(name);
    if(len == 0 || len > KTFS_MAX_FILENAME_LEN) return -EINVAL;
    //struct ktfs_fs * kfs = (struct ktfs_fs *)fs; //for direct fs pointer
    struct ktfs_fs * kfs = (struct ktfs_fs*)fs;//gkfs;

    if(strcmp(name, "\\") == 0){
        struct ktfs_listing_uio * ls;
        ls = kcalloc(1,sizeof(struct ktfs_listing_uio));
        if(ls == NULL) return -ENOMEM;
        ls->index = 0;
        ls->kfs = kfs;
        uio_init1(&ls->base, &ktfs_listing_intf);
        *uioptr = &ls->base;
        return 0;
    }

    //check if already in list
    struct ktfs_file * curr = kfs->files;
    
    while(curr != NULL){//check existing file
        if(strcmp(name, curr->dentry.name) == 0){
            //我这里应该busy or return the same
            // curr->opened = 1;
            // *uioptr = &curr->base;
            // return 0;
            return -EBUSY;
        }
        curr = curr->next;
        
    }

    //not open before read dentries from disk
    uint32_t iblk = kfs->sb.root_directory_inode / inum;
    uint32_t iidx = kfs->sb.root_directory_inode % inum;
    //get first inode block, 1+K+B
    uint32_t root_inode_block_pos = kfs->inodeblock_offset + iblk;
    //open inode table
    void * block;
    int err = cache_get_block(kfs->cache, blk2pos(root_inode_block_pos), &block);
    if(err != 0) return err;
    struct ktfs_inode_block * inode_block = (struct ktfs_inode_block *)block;
    struct ktfs_inode root_inode = inode_block->inodes[iidx];
    cache_release_block(kfs->cache, block, 0);

    //calculate number of files
    uint32_t num_dentries = (root_inode.size / KTFS_DENSZ); //-1 removed

    int i = 0;  
    struct ktfs_dir_entry dentry;

    while(1){
        if(i >= num_dentries) return -ENOENT;//remove a >=
        err = read_dentry(kfs, i, &dentry);
        if(err) return err;
        //if(i > -1) kprintf("the %d's file name is:%s\n",i,dentry.name);
        if(strcmp(dentry.name, name) == 0) break;
        i++;
    }


    //get inode number,store in linked list
    //get to the newest file
    struct ktfs_file * new = kcalloc(1,sizeof(struct ktfs_file));
    if(new == NULL) return -ENOMEM;
    
    //initializ uio
    uio_init1(&new->base, &ktfs_file_intf);

    new->dentry = dentry;
    new->fs = kfs;
    new->opened = 1;
    new->pos = 0;
    // -------------------------------------------need to get size for new
    uint32_t iblk_num = new->dentry.inode / inum;
    uint32_t iblk_idx = new->dentry.inode % inum;
    err = cache_get_block(kfs->cache, 
        blk2pos(kfs->inodeblock_offset + iblk_num), &block);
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
    struct ktfs_file * file = (struct ktfs_file *)uio;
    struct ktfs_fs * kfs = file->fs;
    file->opened = 0;//close file

    if(kfs->files == NULL) return;//no file open

    if(kfs->files == file){//remove the first
        struct ktfs_file * del = kfs->files;
        kfs->files = del->next;
        if (kfs->files == NULL) kfs->files_tail = NULL;
        kfree(del);
        return;
    }

    struct ktfs_file * curr = kfs->files;
    while(curr->next != NULL && curr->next != file) curr = curr->next;
    if(curr->next == file){//remove middle
        struct ktfs_file * del = curr->next;
        curr->next = del->next;
        if(curr->next == NULL) kfs->files_tail = curr;
        kfree(del);
    }
    return;
}

/**
 * @brief Reads data from file attached to uio into provided argument buffer
 * @param uio uio of file to be read
 * @param buf Buffer to be filled
 * @param len Number of bytes to read
 * @return Number of bytes read if successful, negative error code if error
 */
long ktfs_fetch(struct uio* uio, void* buf, unsigned long len) {
    if(uio == NULL || buf == NULL || len == 0) return -EINVAL;

    struct ktfs_file * file = (struct ktfs_file *)uio;//match uio pointer to file
    if(file->opened != 1){kprintf("File not open"); return -EINVAL; }

    struct ktfs_fs * kfs = file->fs;//get filesystem pointer from backward pointer

    // cut to right length
    if(file->pos >= file->size) return 0;
    unsigned long max_can_read = file->size - file->pos;
    if(len > max_can_read) len = max_can_read;
    if(len == 0) return 0;

    //calculate inode
    uint32_t inode_num = file->dentry.inode / inum;
    uint32_t inode_idx = file->dentry.inode % inum;
    //read inode block
    void * block;
    int err = cache_get_block(kfs->cache,
        blk2pos(kfs->inodeblock_offset + inode_num), &block);
    if(err != 0) return err;
    //set inode value
    struct ktfs_inode_block * inode_block = (struct ktfs_inode_block *)block;
    struct ktfs_inode inode = inode_block->inodes[inode_idx];
    cache_release_block(kfs->cache, block, 0);
    //calculate datablock to read
    uint32_t block_start = (uint32_t)(file->pos / blksz);
    uint32_t block_start_byte = (uint32_t)(file->pos % blksz);
    uint32_t blocks_needed = (uint32_t)((file->pos + len - 1) / blksz);
    uint32_t first_block = 1;
    unsigned long copy_size;
    long bytes_read = 0;
    
    //loop to read all datablock
    for(uint32_t i = block_start; i <= blocks_needed; i++){
        uint32_t block_num;
        //call helper
        err = get_data_block_num(kfs, &inode, i, &block_num);
        if(err) return err;

        err = cache_get_block(kfs->cache, blk2pos(block_num + kfs->datablock_offset), &block);
        if(err != 0) return err;

        struct ktfs_data_block * db = (struct ktfs_data_block *)block;

        copy_size = 0;
        //read first bllock
        if(first_block){
            if(len > (blksz - block_start_byte)){
                copy_size = (uint32_t)(blksz - block_start_byte);
            }else{
                copy_size = (uint32_t)len;
            }
            memcpy((uint8_t*)buf, db->data + block_start_byte, copy_size);
            bytes_read += copy_size;
            file->pos += copy_size;
            first_block = 0;
        }else{//read rest block
            if(len - bytes_read > blksz){
                copy_size = (uint32_t)blksz;
            }else{
                copy_size = (uint32_t)(len - bytes_read);
            }
            memcpy((uint8_t*)buf + bytes_read, db->data, copy_size);
            bytes_read += copy_size;
            file->pos += copy_size;
        }

        //realse datablock
        cache_release_block(kfs->cache, block, 0);
    }

    return bytes_read;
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
    if(uio == NULL || buf == NULL || len == 0) return -EINVAL;

    struct ktfs_file * file = (struct ktfs_file *)uio;//match uio pointer to file
    struct ktfs_fs * kfs = file->fs;
    //check file open
    if(file->opened != 1){kprintf("File not open"); return -EINVAL;}

    //call helper to grow when need
    if(file->size < file->pos + len){
    int err = ktfs_grow_file(file, file->pos + len);
    if(err) return err;
    }
    //read inode now to get the newest
    uint32_t inode_num = file->dentry.inode / inum;
    uint32_t inode_idx = file->dentry.inode % inum;
    void * block;
    int err;

    err = cache_get_block(kfs->cache, blk2pos(kfs->inodeblock_offset + inode_num), &block);
    if(err) return err;
    struct ktfs_inode_block * inode_block = (struct ktfs_inode_block *)block;
    struct ktfs_inode inode = inode_block->inodes[inode_idx];
    cache_release_block(kfs->cache, block, 0);

    //loop to write all data
    
    //cauculate data bock position
    uint32_t block_start = (uint32_t)(file->pos / blksz);
    uint32_t block_start_byte = (uint32_t)(file->pos % blksz);
    uint32_t blocks_needed = (uint32_t)((file->pos + len - 1) / blksz);
    uint32_t first_block = 1;
    uint32_t copy_size;

    long bytes_store = 0;

    for(uint32_t i = block_start; i <= blocks_needed; i++){
        uint32_t block_num;
        
        //call helper
        err = get_data_block_num(kfs, &inode, i, &block_num);
        if(err) return err;

        err = cache_get_block(kfs->cache, blk2pos(block_num + kfs->datablock_offset), &block);
        if(err != 0) return err;

        struct ktfs_data_block * db = (struct ktfs_data_block *)block;

        copy_size = 0;
        //read first bllock
        if(first_block){
            if(len > (blksz - block_start_byte)){
                copy_size = (uint32_t)(blksz - block_start_byte);
            }else{
                copy_size = (uint32_t)len;
            }
            memcpy(db->data + block_start_byte, (uint8_t*)buf, copy_size);
            bytes_store += copy_size;
            file->pos += copy_size;
            first_block = 0;
        }else{//read rest block
            if(len - bytes_store > blksz){
                copy_size = (uint32_t)blksz;
            }else{
                copy_size = (uint32_t)(len - bytes_store);
            }
            memcpy(db->data, (uint8_t*)buf + bytes_store, copy_size);
            bytes_store += copy_size;
            file->pos += copy_size;
        }

        cache_release_block(kfs->cache, block, 1);

    }

    if (file->pos > file->size) {
        file->size = (uint32_t)file->pos;
    }

    //
    err = cache_get_block(kfs->cache,
                          blk2pos(kfs->inodeblock_offset + inode_num),
                          &block);
    if (err) return err;
    inode_block = (struct ktfs_inode_block *)block;
    inode_block->inodes[inode_idx].size = file->size;
    cache_release_block(kfs->cache, block, 1);

    cache_flush(kfs->cache);
    if(err) return err;

    return bytes_store;
}

/**
 * @brief Create a new file in the file system
 * @param fs The file system in which to create the file
 * @param name The name of the file
 * @return 0 if successful, negative error code if error
 */
int ktfs_create(struct filesystem* fs, const char* name) {
    // FIXME
    if(fs == NULL || name == NULL) return -EINVAL;
    //convert fs to kfs
    struct ktfs_fs * kfs = (struct ktfs_fs *)fs;
    int err;

    //search if file exist
    //smart way: call ktfs open to search if file already exist
    struct uio * uio = NULL;
    err = ktfs_open(fs, name, &uio);
    if(err == 0){ktfs_close(uio); return -EEXIST;}
    if(err != -ENOENT){return err;}//file exist, return
    
    //get new inode
    uint32_t inode_num;
    err = getemptyinode(kfs, &inode_num);
    if(err) return err;
    
    //setup inode
    uint32_t iblk = inode_num / inum;
    uint32_t iidx = inode_num % inum;
    void * block;
    err = cache_get_block(kfs->cache, blk2pos(iblk + kfs->inodeblock_offset), &block);
    if(err) return err;
    struct ktfs_inode_block * inode_blk = (struct ktfs_inode_block *)block;
    struct ktfs_inode * inode = &inode_blk->inodes[iidx];

    memset(inode, 0, sizeof(struct ktfs_inode));//zero the inode

    cache_release_block(kfs->cache, block, 1);

    //set size = 0;

    //get root inode
    iblk = kfs->sb.root_directory_inode / inum;
    iidx = kfs->sb.root_directory_inode % inum;

    //get block to read the current size
    err = cache_get_block(kfs->cache, blk2pos(iblk + kfs->inodeblock_offset), &block);
    if(err) return err;
    inode_blk = (struct ktfs_inode_block *)block;
    inode = &inode_blk->inodes[iidx];

    uint32_t densz = KTFS_DENSZ;

    //set new size
    uint32_t old_count = inode->size / densz;//no round here becasue it should always be devidable
    uint32_t root_inum = kfs->sb.root_directory_inode;

    cache_release_block(kfs->cache, block, 0);//free before grow dentry

    err = ktfs_grow_dentry(kfs, root_inum, old_count + 1);//increase dentry file
    if(err) return err;

    //get root to write dentry
    err = cache_get_block(kfs->cache, blk2pos(iblk + kfs->inodeblock_offset), &block);
    if(err) return err;
    inode_blk = (struct ktfs_inode_block *)block;
    inode = &inode_blk->inodes[iidx];
    
    //write file name
    struct ktfs_dir_entry new_dir;
    new_dir.inode = inode_num;

    if(strlen(name) > KTFS_MAX_FILENAME_LEN){
        kprintf("exceeding max file name len");
        return -EINVAL;
    }
    
    // uint32_t i = 0;
    // while(i < KTFS_MAX_FILENAME_LEN && name[i] != '\0'){
    //     new_dir.name[i] = name[i];
    //     i++;
    // }
    // new_dir.name[i] = '\0';


    strncpy(new_dir.name, name, KTFS_MAX_FILENAME_LEN);//------------------------------!!!change to helper

    //kprintf("inode num = %d file name = %s\n",new_dir.inode, new_dir.name);

    //call dentry helper
    err = write_dentry(kfs, old_count, &new_dir);
    if(err){
        cache_release_block(kfs->cache, block, 0);
        return err;
    }

    cache_release_block(kfs->cache, block, 1);

    cache_flush(kfs->cache);
    if(err) return err;

    return 0;
}


/**
 * @brief Deletes a certain file from the file system with the given name
 * @param fs The file system to delete the file from
 * @param name The name of the file to be deleted
 * @return 0 if successful, negative error code if error
 */
int ktfs_delete(struct filesystem* fs, const char* name) {
    // FIXME
    if(fs == NULL || name == NULL) return -EINVAL;
    //convert pointer
    struct ktfs_fs * kfs = (struct ktfs_fs*)fs;
    struct uio * uio;
    int err;

    //check if file is open

    struct ktfs_file * curr = kfs->files;
    
    while(curr != NULL){//check existing file
        if(strcmp(name, curr->dentry.name) == 0){
            kprintf("try to delete opened file");
            return -EBUSY;
        }
        curr = curr->next;
    }

    //open the file first
    err = ktfs_open(fs, name, &uio);
    if(err != 0) return err;
    struct ktfs_file * file = (struct ktfs_file *)uio;

    uint32_t inode_num = file->dentry.inode;
    uint32_t iblk = inode_num / inum;
    uint32_t iidx = inode_num % inum;
    void * block;

    err = cache_get_block(kfs->cache, blk2pos(kfs->inodeblock_offset + iblk), &block);
    if(err){ktfs_close(uio); return err;}

    struct ktfs_inode_block * inode_block = (struct ktfs_inode_block *)block;
    struct ktfs_inode inode = inode_block->inodes[iidx];
    cache_release_block(kfs->cache, block, 0);

    uint32_t total_blk = ROUND_UP(inode.size, blksz) / blksz;

    //loop to remove all bitmap for data
    for(int i = 0; i < total_blk; i++){
        uint32_t blknum = 0;

        if(i < KTFS_NUM_DIRECT_DATA_BLOCKS){
            blknum = inode.block[i];
        }else if(i < KTFS_NUM_DIRECT_DATA_BLOCKS + indirect_num){
            uint32_t j = i - KTFS_NUM_DIRECT_DATA_BLOCKS;
            void * iblock;
            err = cache_get_block(kfs->cache,
                                  blk2pos(inode.indirect + kfs->datablock_offset),
                                  &iblock);
            if(err){ktfs_close(uio); return err;}
            struct ktfs_indirect_data_block * indirect_blk = (struct ktfs_indirect_data_block *)iblock;
            blknum = indirect_blk->data_block[j];
            cache_release_block(kfs->cache, iblock, 0);
        }else{
            uint32_t j = i - (KTFS_NUM_DIRECT_DATA_BLOCKS + indirect_num);
            uint32_t d_idx = j / indirectsquare;
            uint32_t block_idx = j % indirectsquare;
            uint32_t i1 = block_idx / indirect_num;
            uint32_t i2 = block_idx % indirect_num;

            void * d1blk;
            err = cache_get_block(kfs->cache,
                                  blk2pos(inode.dindirect[d_idx] + kfs->datablock_offset),
                                  &d1blk);
            if(err){ktfs_close(uio); return err;}

            struct ktfs_indirect_data_block * dindirect1 = (struct ktfs_indirect_data_block *)d1blk;

            void * d2blk;
            err = cache_get_block(kfs->cache,
                                  blk2pos(dindirect1->data_block[i1] + kfs->datablock_offset),
                                  &d2blk);
            if(err){
                cache_release_block(kfs->cache, d1blk, 0);
                ktfs_close(uio);
                return err;
            }

            struct ktfs_indirect_data_block * dindirect2 =(struct ktfs_indirect_data_block *)d2blk;
            blknum = dindirect2->data_block[i2];

            cache_release_block(kfs->cache, d2blk, 0);
            cache_release_block(kfs->cache, d1blk, 0);
        }
        //call helper
        if(blknum){
            err = clear_data_bitmap(kfs, blknum);
            if(err){ktfs_close(uio); return err;}
        }
        
    }
    //becarefule not to delte sb
    if(inode.indirect != 0){
        err = clear_data_bitmap(kfs,inode.indirect);//release indirect
        if(err){ktfs_close(uio); return err;}
    }
    //relase indirect in dindirect
    for(int j = 0; j < KTFS_NUM_DINDIRECT_BLOCKS; j++){
        if(inode.dindirect[j] == 0) break;
        err = cache_get_block(kfs->cache,
                              blk2pos(inode.dindirect[j] + kfs->datablock_offset),
                              &block);
        if(err){ktfs_close(uio); return err;}
        struct ktfs_indirect_data_block * indirect = (struct ktfs_indirect_data_block *)block;

        for(int i = 0; i < indirect_num; i++){
            if(indirect->data_block[i] == 0) break;//finish cleaning
            err = clear_data_bitmap(kfs, indirect->data_block[i]);
            if(err){cache_release_block(kfs->cache, block, 0); ktfs_close(uio); return err;}
        }
        cache_release_block(kfs->cache, block, 0);
        err = clear_data_bitmap(kfs,inode.dindirect[j]);
        if(err){ktfs_close(uio); return err;}
    }

    //clear inode bitmap
    err = clear_inode_bitmap(kfs, inode_num);
    if(err){ktfs_close(uio); return err;}

    //remove dentry, !!!change dentry size, must continus, err becasue dentry size is increaseing in write
    err = remove_dentry(kfs, name);
    if(err){ktfs_close(uio); return err;}
    
    //store all changes (cache bug fixed)
    // cache_flush(kfs->cache);
    // if(err) return err;

    //call close to close the file
    ktfs_close(uio);
    return 0;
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

    if(file->opened == 0) return -EACCESS;//check if file opened

    switch (cmd){
        case FCNTL_GETEND:
        *(uint32_t*)arg = file->size;
        return 0;

        case FCNTL_SETEND:{
        //set value in link list and in inode
        //check current size, calculate size needed
        uint32_t new_size = *(uint32_t*)arg;
        return ktfs_grow_file(file, new_size);
        }
        
        case FCNTL_GETPOS:{
        *(unsigned long*)arg = file->pos;
        return 0;
        }

        case FCNTL_SETPOS:{
        unsigned long pos = *(unsigned long*)arg;
        //if(pos > file->size) return -EINVAL;
        if(pos > KTFS_MAX_FILE_SIZE) return -EINVAL;
        file->pos = pos;
        return 0;
        }
        default: return -ENOTSUP;
    }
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
    // FIXME not sure if thats all
    if(uio == NULL) return;
    struct ktfs_listing_uio * ls = (struct ktfs_listing_uio *)uio;
    kfree(ls);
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
    // FIXME //check if bufsz is less than max file name length
    if(uio == NULL || buf == NULL /*|| bufsz < KTFS_MAX_FILENAME_LEN*/) return -EINVAL;
    //setup pointer
    struct ktfs_listing_uio * ls = (struct ktfs_listing_uio *)uio;
    struct ktfs_dir_entry dentry;
    void * block;
    int err;
    size_t len;
    
    uint32_t iblk = ls->kfs->sb.root_directory_inode / inum;
    uint32_t iidx = ls->kfs->sb.root_directory_inode % inum;

    //read inode to get total number of file
    err = cache_get_block(ls->kfs->cache, blk2pos(iblk + ls->kfs->inodeblock_offset), &block);
    if(err) return err;
    struct ktfs_inode_block * inode_block = (struct ktfs_inode_block *)block;
    struct ktfs_inode inode = inode_block->inodes[iidx];
    cache_release_block(ls->kfs->cache, block, 0);
    //calculate total file num
    uint32_t densz = KTFS_DENSZ;
    size_t num_file = inode.size / densz;
    //read the name
    if(ls->index < num_file){//should be <= or <
        err = read_dentry(ls->kfs,ls->index,&dentry);
        if(err) return err;
        strncpy(buf, dentry.name, bufsz);
        len = strlen(dentry.name);
        ls->index++;
        return (len < bufsz) ? len : bufsz;
    }else{
        return 0;
    }
}



//helper functions

//read_dentry at the index location passed in
static int read_dentry(struct ktfs_fs * kfs, uint32_t idx, struct ktfs_dir_entry *out) {
    void *block;
    int err;

    //read root
    uint32_t iblk = kfs->sb.root_directory_inode / inum;
    uint32_t iidx = kfs->sb.root_directory_inode % inum;

    err = cache_get_block(kfs->cache,
                          blk2pos(kfs->inodeblock_offset + iblk),
                          &block);
    if(err) return err;

    struct ktfs_inode_block * inode_block = (struct ktfs_inode_block *)block;
    struct ktfs_inode root_inode = inode_block->inodes[iidx];
    cache_release_block(kfs->cache, block, 0);

    //calculate block number
    uint32_t dnum = KTFS_DNUM;
    uint32_t block_idx = idx / dnum;
    uint32_t entry_idx = idx % dnum;

    //call helper
    uint32_t blknum;
    err = get_data_block_num(kfs, &root_inode, block_idx, &blknum);
    if(err) return err;

    //kprintf("reading the %u dentry, index blknum = %u\n",idx,blknum);

    //read block to get dentry
    err = cache_get_block(kfs->cache, blk2pos(blknum + kfs->datablock_offset), &block);
    if(err) return err;

    struct ktfs_dentry_block * dentry_block = (struct ktfs_dentry_block *)block;
    *out = dentry_block->dentries[entry_idx];
    

    cache_release_block(kfs->cache, block, 0);
    return 0;
}

//write the dentry passin to the passin index location
static int write_dentry(struct ktfs_fs *kfs, uint32_t idx, struct ktfs_dir_entry *in) {
    void *iblock;
    int err;

    uint32_t iblk = kfs->sb.root_directory_inode / inum;
    uint32_t iidx = kfs->sb.root_directory_inode % inum;

    //get root
    err = cache_get_block(kfs->cache,
                          blk2pos(kfs->inodeblock_offset + iblk),
                          &iblock);
    if(err != 0) return err;

    struct ktfs_inode_block * inode_block = (struct ktfs_inode_block *)iblock;
    struct ktfs_inode * root_inode = &inode_block->inodes[iidx];

    //calculate
    uint32_t dnum = KTFS_DNUM;
    uint32_t block_idx = idx / dnum;
    uint32_t entry_idx = idx % dnum;
    uint32_t densz = KTFS_DENSZ;
    uint32_t curr_dentry_num = root_inode->size / densz;

    //helper to get right block
    uint32_t blknum;
    err = get_data_block_num(kfs, root_inode, block_idx, &blknum);
    if(err){
        cache_release_block(kfs->cache, iblock, 0);
        return err;
    }

    //write dentry
    void *block;
    err = cache_get_block(kfs->cache, blk2pos(blknum + kfs->datablock_offset), &block);
    if(err){
        cache_release_block(kfs->cache, iblock, 0);
        return err;
    }

    struct ktfs_dentry_block * dentry_block = (struct ktfs_dentry_block *)block;
    dentry_block->dentries[entry_idx] = *in;

    //kprintf("inode = %u, filename = %s\n",dentry_block->dentries[entry_idx].inode,dentry_block->dentries[entry_idx].name);

    cache_release_block(kfs->cache, block, 1);
    //grow dentry
    if(idx == curr_dentry_num){//remove also call this, but dont change densz when remove!!!
        root_inode->size += KTFS_DENSZ;
    }
    cache_release_block(kfs->cache, iblock,1);

    //err = cache_flush(kfs->cache);
    //if(err) return err;
    return 0;
}

//remove a dentry with given name, decrease the size of root inode
static int remove_dentry(struct ktfs_fs * kfs, const char * name){
    //get dentry size
    uint32_t iblk = kfs->sb.root_directory_inode / inum;
    uint32_t iidx = kfs->sb.root_directory_inode % inum;
    //get first inode block, 1+K+B
    uint32_t root_inode_block_pos = kfs->inodeblock_offset + iblk;
    //open inode table
    void * block;

    int err = cache_get_block(kfs->cache, blk2pos(root_inode_block_pos), &block);
    if(err != 0) return err;

    struct ktfs_inode_block * inode_block = (struct ktfs_inode_block *)block;
    struct ktfs_inode root_inode = inode_block->inodes[iidx];
    cache_release_block(kfs->cache, block, 0);
    
    uint32_t densz = KTFS_DENSZ;

    //calculate number of files
    uint32_t num_dentries = (root_inode.size / densz); //-1 removed
    //loop to find dentry
    struct ktfs_dir_entry dentry;
    int found = 0;
    uint32_t i;

    for(i = 0; i < num_dentries; i++){
        err = read_dentry(kfs, i, &dentry);
        if(err) return err;
        if(strcmp(dentry.name, name) == 0){found = 1; break;}
    }
    if(found == 0){kprintf("didn't find file to delete"); return -ENOENT;}//if not fount, just return
    
    struct ktfs_dir_entry last_dentry;

    //check if the last one
    if(i != num_dentries - 1){
        //read the last dentry
        err = read_dentry(kfs, num_dentries - 1, &last_dentry);//remove a -1
        if(err) return err;
    
        //write the last to its pos
        err = write_dentry(kfs, i, &last_dentry);
        if(err) return err;
    }

    //decrease size by 1
    err = cache_get_block(kfs->cache, blk2pos(root_inode_block_pos), &block);
    if(err != 0) return err;

    inode_block = (struct ktfs_inode_block *)block;
    struct ktfs_inode * root_inode_ptr = &inode_block->inodes[iidx];
    root_inode_ptr->size -= KTFS_DENSZ;
    cache_release_block(kfs->cache, block, 1);

    return 0;
}


//change the bitmap bit to input value, only used to clear
static int ktfs_bitmap_update(struct ktfs_fs * kfs, uint32_t base_blk, uint32_t bitnum, int set_bit){
    //use blknum to calculate which bitmap
    uint32_t bitsz = blksz * 8;//8bit/byte
    uint32_t bitmap_num = bitnum / bitsz;
    uint32_t bitmap_idx = bitnum % bitsz;
    uint32_t bitmap_byte = bitmap_idx / 8;
    uint32_t bitmap_bit = bitmap_idx % 8;
    void * block;
    int err;

    err = cache_get_block(kfs->cache, blk2pos(base_blk + bitmap_num), &block);
    if(err) return err;
    struct ktfs_bitmap * bitmap = (struct ktfs_bitmap *)block;
    if(set_bit){//if set, set bitmap to 1
        bitmap->bytes[bitmap_byte] |= (1U << bitmap_bit);
    }else{//clear bitmap
        bitmap->bytes[bitmap_byte] &= ~(1U << bitmap_bit);
    }
    cache_release_block(kfs->cache, block, 1);
    return 0;
}

//read the bitmap and find a empty block,set to used before return, work for both inode and block
static int getempty(struct ktfs_fs * kfs, uint32_t base_blk, uint32_t end_blk, uint32_t * idx){
    void * block;
    int err;
    //search all bitmap
    for(uint32_t j = base_blk; j < end_blk; j++){
        err = cache_get_block(kfs->cache, blk2pos(j), &block);
        if(err != 0) return err;
        struct ktfs_bitmap * bitmap_blk = (struct ktfs_bitmap *)block;
        //search each byte
        for(uint32_t byte_i = 0; byte_i < blksz; byte_i++){
            uint8_t bitmap_byte = bitmap_blk->bytes[byte_i];

            if(bitmap_byte == 0xFF) continue;//if all byte is use

            //search which bit not use
            for(uint32_t bit = 0; bit < 8; bit++){
                if((bitmap_byte & (1U << bit)) == 0){
                    //make that bit 1
                    bitmap_blk->bytes[byte_i] |= (1U << bit);
                    cache_release_block(kfs->cache, block, 1);
                    *idx = bit + byte_i * 8 + (j - base_blk) * blksz * 8;//8 bit in one byte
                    return 0;
                }
            }
        }
        cache_release_block(kfs->cache, block, 0);
    }
    return -1;
}

static int getemptyblock(struct ktfs_fs * kfs, uint32_t * blknum){
    int err = getempty(kfs, kfs->bitmapblock_offset, kfs->inodeblock_offset, blknum);
    if(err) return -ENODATABLKS;
    *blknum -= kfs->datablock_offset;//turn to datablock offset
    return 0;
}


static int getemptyinode(struct ktfs_fs * kfs, uint32_t * blknum){
    int err = getempty(kfs, 1, kfs->bitmapblock_offset, blknum);
    if(err) return -ENOINODEBLKS;
    return 0;
}

//grow the inode block to enough block, also allocate block for indirect and dindirect block
static int ktfs_grow_inode_blocks(struct ktfs_fs * kfs, uint32_t inode_num, uint32_t new_size){
    void * block;
    int err;

    uint32_t inode_blk = inode_num / inum;
    uint32_t inode_idx = inode_num % inum;

    //get the inode need to grow
    err = cache_get_block(kfs->cache,
                          blk2pos(kfs->inodeblock_offset + inode_blk),
                          &block);
    if(err) return err;

    struct ktfs_inode_block * iblk = (struct ktfs_inode_block *)block;
    struct ktfs_inode * inode = &iblk->inodes[inode_idx];

    uint32_t old_size = inode->size;

    if(new_size < old_size){
        cache_release_block(kfs->cache, block, 0);
        return -ENOTSUP;
    }
    if(new_size == old_size){
        cache_release_block(kfs->cache, block, 0);
        return 0;
    }

    //calculate block need
    uint32_t old_blocks = 0;
    uint32_t new_blocks = 0;

    if(old_size > 0){
        old_blocks = ROUND_UP(old_size, blksz) / blksz;
    }
    if(new_size > 0){
        new_blocks = ROUND_UP(new_size, blksz) / blksz;
    }

    uint32_t direct_cnt = KTFS_NUM_DIRECT_DATA_BLOCKS;

    if(new_blocks > old_blocks){
        //first allocate indirect or dindirect block if needed

        //case need allocate indirect
        if(old_blocks <= direct_cnt && new_blocks > direct_cnt){//&& inode->indirect == 0
            uint32_t ind_blk;
            void * ind_block;

            err = getemptyblock(kfs, &ind_blk);
            if(err){
                cache_release_block(kfs->cache, block, 0);
                return err;
            }
            inode->indirect = ind_blk;

            //zero new block
            err = cache_get_block(kfs->cache,
                                  blk2pos(kfs->datablock_offset + ind_blk),
                                  &ind_block);
            if(err != 0){
                cache_release_block(kfs->cache, block, 1);
                return err;
            }
            memset(ind_block, 0, blksz);
            cache_release_block(kfs->cache, ind_block, 1);
        }

        //dindirect in different logic

        uint32_t add_count = new_blocks - old_blocks;

        //then allocate new datablock
        for(uint32_t i = 0; i < add_count; i++){
            uint32_t empty_blk;
            //void * data_block;

            err = getemptyblock(kfs, &empty_blk);
            if(err){
                cache_release_block(kfs->cache, block, 1);
                return err;
            }

            uint32_t cur_blk = old_blocks + i;

            if(cur_blk < direct_cnt){//in direct area
                inode->block[cur_blk] = empty_blk;

            }else if(cur_blk < direct_cnt + indirect_num){//indirect area
                uint32_t idx = cur_blk - direct_cnt;
                void * ind_block;

                //kprintf("inode indirect block %u\n",inode->indirect);
                //kprintf("\nwrite to indirect-------------------!!!\n");
                err = cache_get_block(kfs->cache,
                                      blk2pos(kfs->datablock_offset + inode->indirect),
                                      &ind_block);
                if(err != 0){
                    cache_release_block(kfs->cache, block, 1);
                    return err;
                }
                struct ktfs_indirect_data_block * indirect = (struct ktfs_indirect_data_block *)ind_block;
                //kprintf("block number write to indirect = %u\n",empty_blk);
                indirect->data_block[idx] = empty_blk;
                //kprintf("idx = %u read back %u\n",idx, indirect->data_block[idx]);
                cache_release_block(kfs->cache, ind_block, 1);

                //debug
                /*
                err = cache_get_block(kfs->cache,
                                      blk2pos(kfs->datablock_offset + inode->indirect),
                                      &ind_block);
                if(err != 0){
                    cache_release_block(kfs->cache, block, 1);
                    return err;
                }
                indirect = (struct ktfs_indirect_data_block *)ind_block;
                empty_blk = indirect->data_block[idx];
                //kprintf("read back from getting indirect again = %u---------------------!!!\n",empty_blk);
                cache_release_block(kfs->cache, ind_block, 0);
                */

            }else{//fall in dindirect range
                
                uint32_t j = cur_blk - (direct_cnt + indirect_num);
                uint32_t d_idx = j / indirectsquare;
                uint32_t block_idx = j % indirectsquare;
                uint32_t i1 = block_idx / indirect_num;
                uint32_t i2 = block_idx % indirect_num;

                void * d1blk;
                void * d2blk;

                //check if dindirect need allocate
                if(inode->dindirect[d_idx] == 0){
                    uint32_t new_d1;
                    err = getemptyblock(kfs, &new_d1);
                    if(err){
                        cache_release_block(kfs->cache, block, 1);
                        return err;
                    }
                    inode->dindirect[d_idx] = new_d1;

                    //zero it
                    err = cache_get_block(kfs->cache,
                                          blk2pos(kfs->datablock_offset + new_d1),
                                          &d1blk);
                    if(err){
                        cache_release_block(kfs->cache, block, 1);
                        return err;
                    }
                    memset(d1blk, 0, blksz);
                    cache_release_block(kfs->cache, d1blk, 1);
                }

                //read indirect in dindirect
                err = cache_get_block(kfs->cache,
                                      blk2pos(kfs->datablock_offset + inode->dindirect[d_idx]),
                                      &d1blk);
                if(err){
                    cache_release_block(kfs->cache, block, 1);
                    return err;
                }
                struct ktfs_indirect_data_block * d1 = (struct ktfs_indirect_data_block *)d1blk;

                //if need new indirect block
                if(d1->data_block[i1] == 0){
                    uint32_t new_d2;
                    err = getemptyblock(kfs, &new_d2);
                    if(err){
                        cache_release_block(kfs->cache, d1blk, 0);
                        cache_release_block(kfs->cache, block, 1);
                        return err;
                    }
                    d1->data_block[i1] = new_d2;
                    cache_release_block(kfs->cache, d1blk, 1);

                    //clear block
                    err = cache_get_block(kfs->cache,
                                          blk2pos(kfs->datablock_offset + new_d2),
                                          &d2blk);
                    if(err){
                        cache_release_block(kfs->cache, block, 1);
                        return err;
                    }
                    memset(d2blk, 0, blksz);
                    cache_release_block(kfs->cache, d2blk, 1);
                }else{//relase block if no change needed!!!
                    cache_release_block(kfs->cache, d1blk, 0);
                }

                //write pointer to datablock here
                err = cache_get_block(kfs->cache,
                                      blk2pos(kfs->datablock_offset + inode->dindirect[d_idx]),
                                      &d1blk);
                if(err){
                    cache_release_block(kfs->cache, block, 1);
                    return err;
                }
                d1 = (struct ktfs_indirect_data_block *)d1blk;
                uint32_t d2_idx = d1->data_block[i1];
                cache_release_block(kfs->cache, d1blk, 0);

                err = cache_get_block(kfs->cache,
                                      blk2pos(kfs->datablock_offset + d2_idx),
                                      &d2blk);
                if(err){
                    cache_release_block(kfs->cache, block, 1);
                    return err;
                }
                struct ktfs_indirect_data_block * d2 = (struct ktfs_indirect_data_block *)d2blk;
                d2->data_block[i2] = empty_blk;
                cache_release_block(kfs->cache, d2blk, 1);
            }
            //debug
            

            //end debug

            //zero new block
            //kprintf("zero block %u\n",empty_blk);
            /*
            err = cache_get_block(kfs->cache,
                                  blk2pos(kfs->datablock_offset + empty_blk),
                                  &data_block);
            if(err != 0){
                cache_release_block(kfs->cache, block, 1);
                return err;
            }
            //memset(data_block, 0, blksz);
            cache_release_block(kfs->cache, data_block, 1);
            */
        }
    }

    //updata inode
    //inode->size = new_size;
    cache_release_block(kfs->cache, block, 1);

    return 0;
}


//grow file to the new size, check less than max file size
static int ktfs_grow_file(struct ktfs_file * file, uint32_t new_size){
    struct ktfs_fs * kfs = file->fs;
    uint32_t old_size = file->size;
    int err;

    if(new_size < old_size) return -ENOTSUP;
    if(new_size == old_size) return 0;
    if(new_size > KTFS_MAX_FILE_SIZE) return -EINVAL;

    //call helper
    err = ktfs_grow_inode_blocks(kfs, file->dentry.inode, new_size);
    if(err) return err;

    //set new size in ktfs_file
    file->size = new_size;

    uint32_t iblk = file->dentry.inode / inum;
    uint32_t iidx = file->dentry.inode % inum;
    void * block;

    //set new size in disk
    err = cache_get_block(kfs->cache, blk2pos(iblk + kfs->inodeblock_offset), &block);
    if(err) return err;
    struct ktfs_inode_block * inode_block = (struct ktfs_inode_block *)block;
    struct ktfs_inode * inode = &inode_block->inodes[iidx];
    inode->size = new_size;
    cache_release_block(kfs->cache, block, 1);

    return 0;
}

//grow dentry helper
static int ktfs_grow_dentry(struct ktfs_fs * kfs, uint32_t root_inum, uint32_t new_count){
    uint32_t new_size = new_count * KTFS_DENSZ;
    return ktfs_grow_inode_blocks(kfs, root_inum, new_size);
}
//pass in an inode, get the block number with the right index, works for both root inode(dentry) and file
static int get_data_block_num(struct ktfs_fs * kfs, const struct ktfs_inode * inode, uint32_t i, uint32_t * blknum_out){
    void * block;
    int err;
    uint32_t block_num;
    uint32_t j;

    if(i < KTFS_NUM_DIRECT_DATA_BLOCKS){
        block_num = inode->block[i];
    }else if(i < KTFS_NUM_DIRECT_DATA_BLOCKS + indirect_num){
        //kprintf("indirect number in inode%u\n",inode->indirect);
        err = cache_get_block(kfs->cache,
                blk2pos(inode->indirect + kfs->datablock_offset), &block);
        if (err != 0) return err;
        struct ktfs_indirect_data_block * indirect = (struct ktfs_indirect_data_block *)block;
        block_num = indirect->data_block[i - KTFS_NUM_DIRECT_DATA_BLOCKS];
        //kprintf("block pointer %u in indirect block\n",block_num);
        cache_release_block(kfs->cache, block, 0);
    }else{
        j = i - (KTFS_NUM_DIRECT_DATA_BLOCKS + indirect_num);
            
        //make calculation here
        uint32_t top = j / indirectsquare;
        uint32_t rem = j % indirectsquare;
        uint32_t mid = rem / indirect_num;
        uint32_t low = rem % indirect_num;

        err = cache_get_block(kfs->cache,
            blk2pos(inode->dindirect[top] + kfs->datablock_offset), &block);
        if(err != 0) return err;
        struct ktfs_indirect_data_block * dindirect = (struct ktfs_indirect_data_block *)block;

        uint32_t indirect_blk = dindirect->data_block[mid];
        cache_release_block(kfs->cache, block, 0);

        err = cache_get_block(kfs->cache,
                blk2pos(indirect_blk + kfs->datablock_offset), &block);
        if(err != 0) return err;
        struct ktfs_indirect_data_block * indirect = (struct ktfs_indirect_data_block *)block;
        block_num = indirect->data_block[low];
        cache_release_block(kfs->cache, block, 0);
    }

    //block_num += kfs->datablock_offset;
    *blknum_out = block_num;
    return 0;
    }

/*
function no longer need

//put the empty block to the right position in inode
static int addblockinode(struct ktfs_file * file, uint32_t blknum, uint32_t endblk){
    struct ktfs_fs * kfs = file->fs;
    //read inode block
    uint32_t inode_blk = file->dentry.inode / inum;
    uint32_t inode_idx = file->dentry.inode % inum;
    int err;
    void * block;
    //get inode block
    err = cache_get_block(kfs->cache, blk2pos(kfs->inodeblock_offset + inode_blk), &block);
    if(err) return err;
    struct ktfs_inode_block * iblk = (struct ktfs_inode_block *)block;
    struct ktfs_inode * inode = &iblk->inodes[inode_idx];

    //uint32_t endblk = ROUND_UP(size, blksz) / blksz;

    //direct block
    if(endblk < KTFS_NUM_DIRECT_DATA_BLOCKS){
        inode->block[endblk] = blknum;
        cache_release_block(kfs->cache, block, 1);
        return 0;
    }
    
    endblk -= KTFS_NUM_DIRECT_DATA_BLOCKS;
    //indirect block
    if(endblk < indirect_num){
        void * indirect_block;

        //write to indirect
        err = cache_get_block(kfs->cache, blk2pos(kfs->datablock_offset + inode->indirect), &indirect_block);
        if(err){cache_release_block(kfs->cache, block, 1); return err;}
        struct ktfs_indirect_data_block * indirect = (struct ktfs_indirect_data_block *)indirect_block;
        indirect->data_block[endblk] = blknum;
        cache_release_block(kfs->cache, block, 1);
        cache_release_block(kfs->cache, indirect_block, 1);
        return 0;
    }

    endblk -= indirect_num;
    //dindirect block

    return 0;
}

static int prealloc_inode_nodes(struct ktfs_file * file, uint32_t old_blocks, uint32_t new_blocks){
    struct ktfs_fs * kfs = file->fs;
    uint32_t direct_cnt = KTFS_NUM_DIRECT_DATA_BLOCKS;
    int err;
    void * block;

    uint32_t inode_blk = file->dentry.inode / inum;
    uint32_t inode_idx = file->dentry.inode % inum;

    err = cache_get_block(kfs->cache, blk2pos(kfs->inodeblock_offset + inode_blk), &block);
    if(err != 0) return err;
    struct ktfs_inode_block * iblk = (struct ktfs_inode_block *)block;
    struct ktfs_inode * inode = &iblk->inodes[inode_idx];

    //allocate indirect if need
    if(old_blocks <= direct_cnt && new_blocks > direct_cnt && inode->indirect == 0){
        uint32_t ind_blk;
        void * indirect_block;

        err = getemptyblock(kfs, &ind_blk);
        if(err != 0){
            cache_release_block(kfs->cache, block, 0);
            return err;
        }

        inode->indirect = ind_blk;

        err = cache_get_block(kfs->cache, blk2pos(kfs->datablock_offset + ind_blk), &indirect_block);
        if(err != 0){
            cache_release_block(kfs->cache, block, 1);
            return err;
        }
        memset(indirect_block, 0, blksz);
        cache_release_block(kfs->cache, indirect_block, 1);
    }

    cache_release_block(kfs->cache, block, 1);
    return 0;
}
//data block的前面的区域bitmap都是1吗，如果inode都没占用的时候或者data block都没占用的时候这个区域不会标记为没有占用吧
static int ktfs_grow_dentry(){
}

uint32_t old_blocks = 0;
    if(old_size > 0){//avoid size 0
        old_blocks = (old_size + blksz - 1) / blksz;
    }

    //new block num
    uint32_t new_blocks = 0;
    if(new_size > 0){
        new_blocks = (new_size + blksz - 1) / blksz;
    }

    //if need new block
    if(new_blocks > old_blocks){
        //helper to set up new inode block if needed
        err = prealloc_inode_nodes(file, old_blocks, new_blocks);
        if(err != 0) return err;

        //number of new blocks needed
        uint32_t new_block_need = new_blocks - old_blocks;

        //loop for all block
        for(uint32_t i = 0; i < new_block_need; i++){
            uint32_t empty_blk;
            void * data_block;

            //helper to get block num
            err = getemptyblock(kfs, &empty_blk);
            if(err != 0) return err;
            
            //helper to position of this block
            uint32_t endblk = old_blocks + i;

            //helper to put block num to inode
            err = addblockinode(file, empty_blk, endblk);
            if(err != 0) return err;

            //zero it
            err = cache_get_block(kfs->cache, blk2pos(kfs->datablock_offset + empty_blk), &data_block);
            if(err != 0) return err;
            memset(data_block, 0, blksz);
            cache_release_block(kfs->cache, data_block, 1);
        }
    }

    //set new size to disk,记得检查size是否是真实文件size而不是block的大小
    {
        uint32_t inode_blk = file->dentry.inode / inum;
        uint32_t inode_idx = file->dentry.inode % inum;
        void * block;

        //get inode block
        err = cache_get_block(kfs->cache, blk2pos(kfs->inodeblock_offset + inode_blk), &block);
        if(err != 0) return err;
        struct ktfs_inode_block * iblk = (struct ktfs_inode_block *)block;
        struct ktfs_inode * inode = &iblk->inodes[inode_idx];
        //set size
        inode->size = new_size;
        cache_release_block(kfs->cache, block, 1);
    }

*/
