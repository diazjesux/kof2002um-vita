#ifndef KOF_THREADS_H
#define KOF_THREADS_H
#include <pthread.h>
#include "rt.h"

#define MAX_THREADS 16
typedef struct {
    int used, finished;
    u32 id, fn, arg, stack_top, exit_code;
    pthread_t host;
    Regs r; FPU f; XMM x[8];
    u8 tib[0x40];
    u32 tls[64];
} GThread;

extern GThread THREADS[MAX_THREADS];
void gil_release(void);
void gil_acquire(void);
void gil_yield(void);
void gil_sleep_ms(u32 ms);
GThread *thread_self(void);
GThread *thread_create(u32 fn, u32 arg);
void threads_init_main(u32 stack_top);
u32 thread_id(void);
#endif
