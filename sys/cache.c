/*! @file cache.c‌‌‍‍‌‍⁠‌‌​‌‌‌⁠‍‌‌​⁠‍‌‌‌‍​⁠‍‌‌‍⁠​‌‌‍‌​⁠​‍‌‌‌‌‌⁠‍‍‌​⁠⁠‌‌‌​‌​‌‍‌‍‌‍‌‌‍‍​⁠​⁠‌​‍‍‌⁠‌‍‌‍‌​‌‌‍​‌​​‍‌‍‌‍‌​⁠‌‌‍‍‍‌‌‌‌​⁠⁠‌
    @brief Block cache for a storage device.
    @copyright Copyright (c) 2024-2025 University of Illinois

*/

#include <stdint.h>
#ifdef CACHE_TRACE
#define TRACE
#endif

#ifdef CACHE_DEBUG
#define DEBUG
#endif

#include "cache.h"

#include "conf.h"
#include "console.h"
#include "device.h"
#include "devimpl.h"
#include "error.h"
#include "heap.h"
#include "memory.h"
#include "misc.h"
#include "string.h"
#include "thread.h"

// INTERNAL TYPE DEFINITIONS
//

struct d_block{
    uint8_t data[CACHE_BLKSZ];
};

struct cache_block{
    struct d_block * data;     // must be at the first
    uint8_t dirty;
    uint8_t used;                       // 0 for empty, 1 for filled
    unsigned long long back_pos;
    int hit_count;
    struct lock block_lock;
};

struct cache{
    struct cache_block* block_table[CACHE_NBLKS];
    struct storage* back_device;
    int used_count;                 // count how many blocks are in use
    struct condition all_block_using;       // condition that all the block is in use and miss cache needs to wait
};

/**
 * @brief Creates/initializes a cache with the passed backing storage device (disk) and makes it
 * available through cptr.
 * @param disk Pointer to the backing storage device.
 * @param cptr Pointer to the cache to create.
 * @return 0 on success, negative error code if error
 */
int create_cache(struct storage* disk, struct cache** cptr) {
    // FIXME
    // null pointer check
    if(disk == NULL) return -EINVAL;
    if(cptr == NULL) return -EINVAL;

    *cptr = kcalloc(1, sizeof(struct cache));

    // set up the back devide pointer
    (*cptr)->back_device = disk;

    // reset all the assets of every block
    for(int i = 0; i < CACHE_NBLKS; i++){
        (*cptr)->block_table[i] = kcalloc(1, sizeof(struct cache_block));
        (*cptr)->block_table[i]->data = kcalloc(1, sizeof(struct d_block));
        (*cptr)->block_table[i]->back_pos = 0;
        (*cptr)->block_table[i]->hit_count = 0;
        (*cptr)->block_table[i]->used = 0;
        (*cptr)->block_table[i]->dirty = 0;
        lock_init(&(*cptr)->block_table[i]->block_lock);
    }
    // set used count to 0
    (*cptr)->used_count = 0;
    return 0;
}

/**
 * @brief Reads a CACHE_BLKSZ sized block from the backing interface into the cache.
 * @param cache Pointer to the cache.
 * @param pos Position in the backing storage device. Must be aligned to a multiple of the block
 * size of the backing interface.
 * @param pptr Pointer to the block pointer read from the cache. Assume that CACHE_BLKSZ will always
 * be equal to the block size of the storage disk. Any replacement policy is permitted, as long as
 * your design meets the above specifications.
 * @return 0 on success, negative error code if error
 */
int cache_get_block(struct cache* cache, unsigned long long pos, void** pptr) {
    // FIXME
    // null pointer check
    // uint32_t watchpoint = pos / 512;
    // kprintf("getting block = %u", watchpoint);
    if(cache == NULL) return -EINVAL;
    if(pptr == NULL) return -EINVAL;
    // alignment check
    if(pos % CACHE_BLKSZ != 0) return -EINVAL;

    // find for hit
    if(cache->used_count != 0){
        for(int i = 0; i < CACHE_NBLKS; i++){
            if((cache->block_table[i]->used != 0) && (cache->block_table[i]->back_pos == pos)){
                // cache hit

                // acquireing lock for this block                                                                      lock release at cache_release_block
                lock_acquire(&cache->block_table[i]->block_lock);

                cache->block_table[i]->hit_count += 1;
                *((uint8_t**)pptr) = (uint8_t*)cache->block_table[i]->data;
                return 0;
            }
        }
    }

    // cache miss
    struct cache_block * blkptr = NULL;
    // check if the cache has free space
    if(cache->used_count == CACHE_NBLKS){
        // find the least hit block
        int min_hit;
        while(blkptr == NULL){
            min_hit = -1;
            blkptr = NULL;
            for(int i = 0; i < CACHE_NBLKS; i++){
            // iterate through blocks not using by other thread
                if(cache->block_table[i]->block_lock.cnt == 0){
                    if(blkptr == NULL || cache->block_table[i]->hit_count < min_hit){
                        min_hit = cache->block_table[i]->hit_count;
                        blkptr = cache->block_table[i];
                    }
                }
            }
            if(blkptr == NULL){
                condition_wait(&cache->all_block_using);
            }
        }
        
        // restore the cache
        int check = cache_restore_block(cache, (void *)blkptr);
        if(check != 0) return check;
    }
    else{
        // find an empty block
        for(int i = 0; i < CACHE_NBLKS; i++){
            if(cache->block_table[i]->used == 0){
                blkptr = cache->block_table[i];
                break;
            }
        }
    }

    // Read from disk to cache
    // acquireing lock for this block                                                                      lock release at cache_release_block
    lock_acquire(&blkptr->block_lock);
    blkptr->back_pos = pos;
    blkptr->hit_count = 0;
    blkptr->used = 1;
    blkptr->dirty = 0;
    cache->used_count += 1;

    long check = storage_fetch(cache->back_device, pos, (void *)blkptr->data, CACHE_BLKSZ);
    if(check != CACHE_BLKSZ){
        lock_release(&blkptr->block_lock);
        blkptr->hit_count = 0;
        blkptr->used = 0;
        blkptr->back_pos = 0;
        blkptr->dirty = 0;
        cache->used_count -= 1;
        return -EIO;
    }

    *((uint8_t**)pptr) = (uint8_t*)blkptr->data;
    return 0;
}

/**
 * @brief Releases a block previously obtained from cache_get_block().
 * @param cache Pointer to the cache.
 * @param pblk Pointer to a block that was made available in cache_get_block() (which means that
 * pblk == *pptr for some pptr).
 * @param dirty Indicates whether the block has been modified (1) or not (0). If dirty == 1, the
 * block has been written to. If dirty == 0, the block has not been written to.
 * @return 0 on success, negative error code if error
 */
void cache_release_block(struct cache* cache, void* pblk, int dirty) {
    // FIXME
    // null pointer check
    if(cache == NULL) return;
    if(pblk == NULL) return;

    struct cache_block* blkptr = NULL;
    for(int i = 0; i < CACHE_NBLKS; i++){
        blkptr = cache->block_table[i];
        if(blkptr->used == 1 && blkptr->data == pblk) break;
    }
    
    // block not found
    if(blkptr->data != pblk) return;

    int wait_check = 0;
    if(blkptr->block_lock.release.wait_list.head != NULL){
        // some thread is waiting for this block as well
        wait_check = 1;
    }
    
    // release the lock
    lock_release(&blkptr->block_lock);
    if(wait_check == 0){
        // no body is waiting for this block to be release, so who ever wait for a free block in 
        // cache could use this block to place new block
        condition_broadcast(&cache->all_block_using);
    }
    if(dirty){
            blkptr->dirty = 1;
    }

    //cache_restore_block(cache, blkptr);
}

/**
 * @brief Flushes the cache to the backing device
 * @param cache Pointer to the cache to flush
 * @return 0 on success, error code if error
 */
int cache_flush(struct cache* cache) {
    // FIXME
    if(cache == NULL) return -EINVAL;

    if(cache->used_count == 0){
        return 0;
    }

    //chech if any block has not release, if so, return invalid
    for(int i = 0; i < CACHE_NBLKS; i++){
        if(cache->block_table[i]->used != 0){
            if(cache->block_table[i]->block_lock.cnt != 0) return -EINVAL;
        }
    }

    for(int i = 0; i < CACHE_NBLKS; i++){
        if(cache->block_table[i]->used != 0){
            int check = cache_restore_block(cache, (void *)cache->block_table[i]);
            if(check != 0) return check;
        }
    }

    return 0;
}

// Helper functions

// resmove the block form cache, base on it's dirty status, decide if it needs to be write to the disk
// return 0 for success, negative value for error
int cache_restore_block(struct cache* cache, void* pblk) {
    // FIXME
    // null pointer check
    if(cache == NULL) return -EINVAL;
    if(pblk == NULL) return -EINVAL;

    struct cache_block* blkptr = (struct cache_block*)pblk;
    if(blkptr->used == 0) return -EINVAL;       // trying to restore a block that is empty

    //check if the lock is release, if it's not, release it and initialize it
    if(blkptr->block_lock.cnt != 0){
        return -EBUSY;      // trying to restore a block is in using
    }
    
    if(blkptr->dirty == 1){
        long check = storage_store(cache->back_device, blkptr->back_pos, blkptr->data, CACHE_BLKSZ);
        if(check != CACHE_BLKSZ) return -EINVAL;
    }

    blkptr->hit_count = 0;
    blkptr->used = 0;
    blkptr->back_pos = 0;
    blkptr->dirty = 0;
    cache->used_count -= 1;

    return 0;
}

// display the status of the cache
void cache_display(struct cache* cache, int start, int end){
    if(start > CACHE_NBLKS) start = 0;
    if(end > CACHE_NBLKS) end = CACHE_NBLKS;
    kprintf("------------------------------------------------------\n");
    for(int i = start; i < end; i++){
        kprintf("Block %d\n", i);
        kprintf("POS: %d\t", cache->block_table[i]->back_pos/512);
        kprintf("USE: %d\t", cache->block_table[i]->used);
        kprintf("HIT: %d\n", cache->block_table[i]->hit_count);
        kprintf("ACQ: %d\t", cache->block_table[i]->block_lock.cnt);
        kprintf("DIRT: %d\t", cache->block_table[i]->dirty);
        int wait_check = cache->block_table[i]->block_lock.release.wait_list.head != NULL;
        kprintf("WAIT: %d\n\n", wait_check);
    }
    kprintf("Total Used: %d\n", cache->used_count);
    kprintf("------------------------------------------------------\n");
}