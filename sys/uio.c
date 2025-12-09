/*! @file uio.c‌‌‍‍‌‍⁠‌‌​‌‌‌⁠‍‌‌​⁠‍‌‌‌‍​⁠‍‌‌‍⁠​‌‌‍‌​⁠​‍‌‌‌‌‌⁠‍‍‌​⁠⁠‌‌‌​‌​‌‍‌‍‌‍‌‌‍‍​⁠​⁠‌​‍‍‌⁠‌‍‌‍‌​‌‌‍​‌​​‍‌‍‌‍‌​⁠‌‌‍‍‍‌‌‌‌​⁠⁠‌
    @brief Uniform I/O interface
    @copyright Copyright (c) 2024-2025 University of Illinois

*/

#ifdef UIO_DEBUG
#define DEBUG
#endif

#ifdef UIO_TRACE
#define TRACE
#endif

#include "uio.h"

#include <stddef.h>  // for NULL and offsetof

#include "error.h"
#include "heap.h"
#include "memory.h"
#include "misc.h"
#include "string.h"
#include "thread.h"
#include "uioimpl.h"

static void nulluio_close(struct uio* uio);

static long nulluio_read(struct uio* uio, void* buf, unsigned long bufsz);

static long nulluio_write(struct uio* uio, const void* buf, unsigned long buflen);

// INTERNAL GLOBAL VARIABLES AND CONSTANTS
//

void uio_close(struct uio* uio) {
    debug("uio_close: refcnt=%d, has_close=%d", uio->refcnt, (uio->intf->close != NULL));

    // Decrement reference count if it's greater than 0
    if (uio->refcnt > 0) {
        uio->refcnt--;
        debug("uio_close: decremented refcnt to %d", uio->refcnt);
    }

    // Only call the actual close method when refcnt reaches 0
    if (uio->refcnt == 0 && uio->intf->close != NULL) {
        debug("uio_close: calling close method");
        uio->intf->close(uio);
    } else if (uio->refcnt > 0) {
        debug("uio_close: NOT calling close (refcnt=%d still has references)", uio->refcnt);
    }
}

long uio_read(struct uio* uio, void* buf, unsigned long bufsz) {
    if (uio->intf->read != NULL) {
        if (0 <= (long)bufsz)
            return uio->intf->read(uio, buf, bufsz);
        else
            return -EINVAL;
    } else
        return -ENOTSUP;
}

long uio_write(struct uio* uio, const void* buf, unsigned long buflen) {
    if (uio->intf->write != NULL) {
        if (0 <= (long)buflen)
            return uio->intf->write(uio, buf, buflen);
        else
            return -EINVAL;
    } else
        return -ENOTSUP;
}

int uio_cntl(struct uio* uio, int op, void* arg) {
    if (uio->intf->cntl != NULL)
        return uio->intf->cntl(uio, op, arg);
    else
        return -ENOTSUP;
}

unsigned long uio_refcnt(const struct uio* uio) {
    assert(uio != NULL);
    return uio->refcnt;
}

int uio_addref(struct uio* uio) { return ++uio->refcnt; }

struct uio* create_null_uio(void) {
    static const struct uio_intf nulluio_intf = {
        .close = &nulluio_close, .read = &nulluio_read, .write = &nulluio_write};

    static struct uio nulluio = {.intf = &nulluio_intf, .refcnt = 0};

    return &nulluio;
}

static void nulluio_close(struct uio* uio) {
    // ...
}

static long nulluio_read(struct uio* uio, void* buf, unsigned long bufsz) {
    // ...
    return -ENOTSUP;
}

static long nulluio_write(struct uio* uio, const void* buf, unsigned long buflen) {
    // ...
    return -ENOTSUP;
}
//pipe implimentation------------------------------------------------------------------------
struct pipe{
    char * buf;
    unsigned long count;
    unsigned long page_size;
    unsigned long head;
    unsigned long tail;

    struct lock lock;
    
    struct condition condition_read;
    struct condition condition_write;
    //我需要lock嘛
    //if there is other part
    int reader_on;
    int writer_on;
};

struct pipe_uio{
    struct uio base;
    struct pipe * pipe;
    int reader;//1 for reader, 0 if writer
};

static void pipe_close(struct uio * uio);
static long pipe_read(struct uio * uio, void * buf, unsigned long bufsz);
static long pipe_write(struct uio * uio, const void * buf, unsigned long buflen);
static int pipe_cntl(struct uio * uio, int cmd, void * arg){//no cntl needed
    return -ENOTSUP;
}

static struct uio_intf pipe_read_intf = {
    .close = &pipe_close,
    .read = &pipe_read,
    .write = NULL,
    .cntl = &pipe_cntl,
};

static struct uio_intf pipe_write_intf = {
    .close = &pipe_close,
    .read = NULL,
    .write = &pipe_write,
    .cntl = &pipe_cntl,
};

//close pipe struct, only free the buffer if both side close
static void pipe_close(struct uio * uio){//如果另外一个close了pipe，这个要close吗，还是只是不等
    if(uio == NULL) return;
    struct pipe_uio * pipe_uio = (struct pipe_uio *)uio;
    int free_pipe = 0;

    lock_acquire(&pipe_uio->pipe->lock);

    if(pipe_uio->reader){//close reader
        pipe_uio->pipe->reader_on = 0;
        if(pipe_uio->pipe->writer_on == 0){//两边都好了才free buffer和pipe struct
            free_pipe = 1;
        }else{//only clear reader
            condition_broadcast(&pipe_uio->pipe->condition_write);
        }
    }else{//close writer
        pipe_uio->pipe->writer_on = 0;
        if(pipe_uio->pipe->reader_on == 0){//两边都好了才free buffer和pipe struct
            free_pipe = 1;
        }else{//only clear writer
            condition_broadcast(&pipe_uio->pipe->condition_read);
        }
    }

    lock_release(&pipe_uio->pipe->lock);

    //free pipe and buffer
    if(free_pipe){//only free after release lock
        //kfree(pipe_uio->pipe->buf);
        free_phys_page(pipe_uio->pipe->buf);
        kfree(pipe_uio->pipe);
    }

    //free uio
    kfree(pipe_uio);
    return;
}

//read from pipe location like uart
static long pipe_read(struct uio * uio, void * buf, unsigned long bufsz){//还需要disable interrupts吗,应该把所有的byte都写完吗
    //不用check 是不是write，需要check对面还在不在，如果不在call close
    if(uio == NULL || buf == NULL) return -EINVAL;
    struct pipe_uio * pipe_uio = (struct pipe_uio *)uio;
    struct pipe * pipe = pipe_uio->pipe;
    if(pipe == NULL) return -EINVAL;
    
    long bytes_copy = 0;

    lock_acquire(&pipe->lock);

    while(pipe->count == 0 && pipe->writer_on){
        lock_release(&pipe->lock);
        condition_wait(&pipe->condition_read);
        lock_acquire(&pipe->lock);
    }
    //writer closed
    if(pipe->count == 0 && pipe->writer_on == 0){
        lock_release(&pipe->lock);
        return 0;
    }
    //loop to copy all bytes
    while(bytes_copy < bufsz && pipe->count > 0){
        ((char *)buf)[bytes_copy] = pipe->buf[pipe->head];
        pipe->head = (pipe->head + 1) % pipe->page_size;
        pipe->count--;
        bytes_copy++;
    }

    if(bytes_copy> 0){
        condition_broadcast(&pipe->condition_write);
    }

    lock_release(&pipe->lock);

    return bytes_copy;
}

//write to pipe buffer like uart
static long pipe_write(struct uio * uio, const void * buf, unsigned long buflen){
    if(uio == NULL || buf == NULL) return -EINVAL;
    struct pipe_uio * pipe_uio = (struct pipe_uio *)uio;
    struct pipe * pipe = pipe_uio->pipe;
    if(pipe == NULL) return -EINVAL;

    long bytes_copy = 0;

    lock_acquire(&pipe->lock);

    if(pipe->reader_on == 0){
        lock_release(&pipe->lock);
        return -EPIPE;
    }

    while(bytes_copy < buflen){
        while(pipe->count == pipe->page_size && pipe->reader_on){//需要先释放锁再去睡眠，否则无法唤醒
            lock_release(&pipe->lock);
            condition_wait(&pipe->condition_write);
            lock_acquire(&pipe->lock);
        }

        if(pipe->reader_on == 0){
            lock_release(&pipe->lock);
            return (bytes_copy > 0) ? bytes_copy : -EPIPE;
        }

        pipe->buf[pipe->tail] = ((const char *)buf)[bytes_copy];
        pipe->tail = (pipe->tail +1) % pipe->page_size;
        pipe->count++;
        bytes_copy++;
    }
    
    if(bytes_copy > 0){
        condition_broadcast(&pipe->condition_read);
    }

    lock_release(&pipe->lock);

    return bytes_copy;
}

//allocate mamory space to create a pipe, two pipe struct that point to one buffer
void create_pipe(struct uio **wptr, struct uio **rptr){
    if(wptr == NULL || rptr == NULL) return;
    //allocate space
    struct pipe_uio * writer = kcalloc(1, sizeof(struct pipe_uio));//i can't return err with void
    struct pipe_uio * reader = kcalloc(1, sizeof(struct pipe_uio));
    struct pipe * pipe = kcalloc(1, sizeof(struct pipe));
    
    //setup pipe buffer
    pipe->buf = alloc_phys_page();//kcalloc(1,PAGE_SIZE);
    pipe->page_size = PAGE_SIZE;
    pipe->count = 0;
    pipe->head = 0; pipe->tail = 0;
    pipe->reader_on = 1; pipe->writer_on = 1;//我假设开始的时候他们都有吗
    condition_init(&pipe->condition_read, "pipe.condition_read");
    condition_init(&pipe->condition_write, "pipe.condition_write");

    //lock
    lock_init(&pipe->lock);

    //setpu reader writer
    writer->pipe = pipe; writer->reader = 0;
    reader->pipe = pipe; reader->reader = 1;
    uio_init1(&writer->base, &pipe_write_intf);
    uio_init1(&reader->base, &pipe_read_intf);
    
    *wptr = &writer->base;
    *rptr = &reader->base;
}