/*! @file ktfs.c‌‌‍‍‌‍⁠‌‌​‌‌‌⁠‍‌‌​⁠‍‌‌‌‍​⁠‍‌‌‍⁠​‌‌‍‌​⁠​‍‌‌‌‌‌⁠‍‍‌​⁠⁠‌‌‌​‌​‌‍‌‍‌‍‌‌‍‍​⁠​⁠‌​‍‍‌⁠‌‍‌‍‌​‌‌‍​‌​​‍‌‍‌‍‌​⁠‌‌‍‍‍‌‌‌‌​⁠⁠‌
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

//global pointer to the filesystem
                                        //static struct ktfs_fs * gkfs;


static unsigned long long blk2pos(uint32_t blk){
    return ((unsigned long long)blk * (unsigned long long)KTFS_BLKSZ);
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
                                        //gkfs = kfs;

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

//helper to read 
static int read_dentry(struct ktfs_fs * kfs, struct ktfs_inode root_inode, uint32_t idx, struct ktfs_dir_entry * out){
    void * block;
    int err;

    int dnum = KTFS_DNUM;
    uint32_t block_num = idx / dnum;
    uint32_t block_idx = idx % dnum;
    int indirectnum = KTFS_INDIRECT;
    signed long long indirectsqare = (signed long long)indirectnum * indirectnum;

    if(block_num < KTFS_NUM_DIRECT_DATA_BLOCKS){
        // direct
        err = cache_get_block(kfs->cache,
                              blk2pos(root_inode.block[block_num] + kfs->datablock_offset),
                              &block);
        if(err != 0) return err;
        struct ktfs_dentry_block *dentry_block = (struct ktfs_dentry_block *)block;
        *out = dentry_block->dentries[block_idx];
        cache_release_block(kfs->cache, block, 0);

    }else if(block_num < KTFS_NUM_DIRECT_DATA_BLOCKS + KTFS_INDIRECT){
        // single indirect
        err = cache_get_block(kfs->cache,
                              blk2pos(root_inode.indirect + kfs->datablock_offset),
                              &block);
        if(err != 0) return err;
        struct ktfs_indirect_data_block *indirect = (struct ktfs_indirect_data_block *)block;
        uint32_t indirect_idx = block_num - KTFS_NUM_DIRECT_DATA_BLOCKS;

        err = cache_get_block(kfs->cache,
                              blk2pos(indirect->data_block[indirect_idx] + kfs->datablock_offset),
                              &block);
        if(err != 0) {
            cache_release_block(kfs->cache, indirect, 0);
            return err;
        }
        struct ktfs_dentry_block *dentry_block = (struct ktfs_dentry_block *)block;
        *out = dentry_block->dentries[block_idx];
        cache_release_block(kfs->cache, block, 0);
        cache_release_block(kfs->cache, indirect, 0);

    }else{
        // double indirect
        uint32_t j = block_num - (KTFS_NUM_DIRECT_DATA_BLOCKS + KTFS_INDIRECT);

        err = cache_get_block(kfs->cache,
                              blk2pos(root_inode.dindirect[j / (KTFS_INDIRECT * KTFS_INDIRECT)] + kfs->datablock_offset),
                              &block);
        if(err != 0) return err;
        struct ktfs_indirect_data_block *dindirect = (struct ktfs_indirect_data_block *)block;

        err = cache_get_block(kfs->cache,
                              blk2pos(dindirect->data_block[(j % indirectsqare) / indirectnum] + kfs->datablock_offset),
                              &block);
        if(err != 0){
            cache_release_block(kfs->cache, dindirect, 0);
            return err;
        }
        struct ktfs_indirect_data_block *indirect = (struct ktfs_indirect_data_block *)block;

        uint32_t index = (j % indirectsqare) % indirectnum;
        err = cache_get_block(kfs->cache,
                              blk2pos(indirect->data_block[index] + kfs->datablock_offset),
                              &block);
        if(err != 0){
            cache_release_block(kfs->cache, indirect, 0);
            cache_release_block(kfs->cache, dindirect, 0);
            return err;
        }
        struct ktfs_dentry_block *dentry_block = (struct ktfs_dentry_block *)block;
        *out = dentry_block->dentries[block_idx];
        cache_release_block(kfs->cache, block, 0);
        cache_release_block(kfs->cache, indirect, 0);
        cache_release_block(kfs->cache, dindirect, 0);
    }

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
    struct ktfs_fs * kfs = (struct ktfs_fs*)fs;//gkfs;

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
    uint32_t root_inode_block_pos = kfs->inodeblock_offset + iblk;
    //open inode table
    void * block;
    int err = cache_get_block(kfs->cache, blk2pos(root_inode_block_pos), &block);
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

    while(1){
        if(i >= num_dentries) return -ENOENT;

        err = read_dentry(kfs, root_inode, i, &dentry);
        if(err) return err;

        if(strcmp(dentry.name, name) == 0) break;
        i++;
    }


    //get inode number,store in linked list
    //get to the newest file
    struct ktfs_file * new = kcalloc(1,sizeof(struct ktfs_file));
    //kprintf("initialize new file open\n");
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
    struct ktfs_file *file = (struct ktfs_file *)uio;
    struct ktfs_fs *kfs = file->fs;
    file->opened = 0;//close file

    if(kfs->files == NULL) return;//no file open

    if(kfs->files == file){//remove the first
        struct ktfs_file *del = kfs->files;
        kfs->files = del->next;
        if (kfs->files == NULL) kfs->files_tail = NULL;
        kfree(del);
        cache_flush(kfs->cache);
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
    cache_flush(kfs->cache);
    return;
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
    uint32_t blksz = KTFS_BLKSZ;

    //calculate inode
    uint32_t inode_num = file->dentry.inode / inum;
    uint32_t inode_idx = file->dentry.inode % inum;
    //read inode block
    void * block;
    int err = cache_get_block(kfs->cache,
        blk2pos(kfs->inodeblock_offset + inode_num), &block);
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
                blk2pos(inode.indirect + kfs->datablock_offset), &block);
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
                blk2pos(inode.dindirect[top] + kfs->datablock_offset), &block);
            if(err != 0) return err;
            struct ktfs_indirect_data_block * dindirect =
                (struct ktfs_indirect_data_block *)block;

            uint32_t indirect_blk = dindirect->data_block[mid];
            cache_release_block(kfs->cache, block, 0);

            err = cache_get_block(kfs->cache,
                blk2pos(indirect_blk + kfs->datablock_offset), &block);
            if(err != 0) return err;
            struct ktfs_indirect_data_block * indirect =
                (struct ktfs_indirect_data_block *)block;
            block_num = indirect->data_block[low];
            cache_release_block(kfs->cache, block, 0);
        }

        block_num += kfs->datablock_offset;

        err = cache_get_block(kfs->cache, blk2pos(block_num), &block);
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

 如果大小不够在这里面直接分配吗，还是需要用control的指令来分配
 写的时候是从pos写把所有东西往后面推还是像insert一样覆盖后面的，如果推要如何实现

 

 */
long ktfs_store(struct uio* uio, const void* buf, unsigned long len) {
    // FIXME
    return -ENOTSUP;//-------------------------------------------------------------remove when done
    //convert to file
    if(uio == NULL || buf == NULL || len == 0) return -EINVAL;

    struct ktfs_file *file = (struct ktfs_file *)uio;//match uio pointer to file
    if(file->opened != 1) {kprintf("File not open"); return -EINVAL; }

    //struct ktfs_fs * kfs = file->fs;//get filesystem pointer from backward pointer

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
这个file如果没有大小的时候也需要放在文件系统里面吗，如何分配block

 */
int ktfs_create(struct filesystem* fs, const char* name) {
    // FIXME
    //convert fs to kfs

    //search if file exist

    //create a file structure, add to link list

    //add to dentry, make inode, check inode enough
    
    return -ENOTSUP;
}

//remove all block link with this inode
static int clear_data_bitmap(struct ktfs_fs * kfs, uint32_t blknum){
    //use blknum to calculate which bitmap
    uint32_t blksz = KTFS_BLKSZ;
    uint32_t bitsz = blksz * 8;//8bit/byte
    uint32_t bitmap_num = blknum / bitsz;
    uint32_t bitmap_idx = blknum % bitsz;
    uint32_t bitmap_byte = bitmap_idx / 8;
    uint32_t bitmap_bit = bitmap_idx % 8;
    void * block;
    int err;

    err = cache_get_block(kfs->cache, blk2pos(bitmap_num + kfs->bitmapblock_offset), &block);
    if(err) return err;
    struct ktfs_bitmap * bitmap = (struct ktfs_bitmap *)block;
    bitmap->bytes[bitmap_byte] &= ~(1U << bitmap_bit);
    cache_release_block(kfs->cache, block, 1);
    return 0;
}

static int clear_inode_bitmap(struct ktfs_fs * kfs, uint32_t inum){
    //use blknum to calculate which bitmap
    uint32_t blksz = KTFS_BLKSZ;
    uint32_t bitsz = blksz * 8;//8bit/byte
    uint32_t bitmap_num = inum / bitsz;
    uint32_t bitmap_idx = inum % bitsz;
    uint32_t bitmap_byte = bitmap_idx / 8;
    uint32_t bitmap_bit = bitmap_idx % 8;
    void * block;
    int err;

    err = cache_get_block(kfs->cache, blk2pos(bitmap_num + 1), &block);
    if(err) return err;
    struct ktfs_bitmap * bitmap = (struct ktfs_bitmap *)block;
    bitmap->bytes[bitmap_byte] &= ~(1U << bitmap_bit);
    cache_release_block(kfs->cache, block, 1);
    return 0;
}

static int remove_dentry(struct ktfs_fs * kfs, const char* name){
    //loop to find dentry

    //write the last to its pos

    //decrease size by 1
    return 0;
}

/**
 * @brief Deletes a certain file from the file system with the given name
 * @param fs The file system to delete the file from
 * @param name The name of the file to be deleted
 * @return 0 if successful, negative error code if error
 必须要先mount才能delte吧
 增加新的文件会更改现有文件系统的offset吗
 */
int ktfs_delete(struct filesystem* fs, const char* name) {
    // FIXME
    return -ENOTSUP;//--------------------------------------------------remove after done
    //convert pointer
    struct ktfs_fs * kfs = (struct ktfs_fs*)fs;
    struct uio * uio;
    int err;

    //open the file first
    err = ktfs_open(fs, name, &uio);
    if(err != 0) return err;
    struct ktfs_file * file = (struct ktfs_file *)uio;

    uint32_t total_blk, blknum;
    //loop to remove all bitmap for data
    for(int i = 0; i < total_blk; i++){
        /*if(){
            blknum = ;
        }else if(){

        }else{

        }*/
        //call helper
        err = clear_data_bitmap(kfs, blknum);
        if(err) return err;
    }
    return -ENOTSUP;
    
    //clear inode bitmap
    uint32_t inum = file->dentry.inode;
    err = clear_inode_bitmap(kfs, inum);
    if(err) return err;

    //remove dentry, !!!change dentry size, must continus
    err = remove_dentry(kfs, name);
    if(err) return err;
    
    //store all changes
    cache_flush(kfs->cache);

    //call close to close the file
    ktfs_close(uio);
    return -ENOTSUP;
}

//helper to get empty block
static int getemptyblock(struct ktfs_fs * kfs, uint32_t *blknum){
    uint32_t blksz = KTFS_BLKSZ;
    void * block;
    int err;
    //search all bitmap
    for(uint32_t j = kfs->bitmapblock_offset; j < kfs->inodeblock_offset; j++){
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
                    *blknum = bit + byte_i * 8 + (j - kfs->bitmapblock_offset) * blksz * 8;//8 bit in one byte
                    return 0;
                }
            }
        }
        cache_release_block(kfs->cache, block, 0);
    }
    return -ENODATABLKS;
}

//put the empty block to the right position in inode
static int addblockinode(struct ktfs_file * file, uint32_t blknum, uint32_t endblk){
    struct ktfs_fs * kfs = file->fs;
    //read inode block
    //uint32_t blksz = KTFS_BLKSZ;
    uint32_t inum = KTFS_INUM;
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
    if(endblk < KTFS_INDIRECT){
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

    endblk -= KTFS_INDIRECT;
    //dindirect block

    return 0;
}

static int prealloc_inode_nodes(struct ktfs_file * file, uint32_t old_blocks, uint32_t new_blocks){
    struct ktfs_fs * kfs = file->fs;
    uint32_t blksz = KTFS_BLKSZ;
    uint32_t inum = KTFS_INUM;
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

    // TODO: preallocate double-indirect nodes here if you add dindirect support

    cache_release_block(kfs->cache, block, 1);
    return 0;
}


static int ktfs_grow_file(struct ktfs_file * file, uint32_t new_size){
    struct ktfs_fs * kfs = file->fs;
    uint32_t old_size = file->size;
    uint32_t blksz = KTFS_BLKSZ;
    int err;

    if(new_size < old_size) return -ENOTSUP;
    if(new_size == old_size) return 0;

    //calculate old block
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

    //set new size to disk
    {
        uint32_t inum = KTFS_INUM;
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

    //set new size in ktfs_file
    file->size = new_size;

    return 0;
}

/*
if(inode->indirect == 0){
    uint32_t new_ind_blk;
    err = getemptyblock(kfs, &new_ind_blk);
    if(err){cache_release_block(kfs->cache, block, 0); return err;}//这里炸了还需要release block吗，本来bitmap也没有去释放

    inode->indirect = new_ind_blk;
    //clear indirect block
    
}
*/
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

    switch (cmd) {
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
        if(pos > file->size) return -EINVAL;
        file->pos = pos;
        return 0;
        }
        default: return -EINVAL;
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
