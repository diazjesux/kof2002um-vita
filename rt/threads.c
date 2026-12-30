/* threads.c - hilos del juego sobre hilos reales del host con un candado global (GIL).
 * Solo un hilo del juego corre a la vez; se ceden el turno en las llamadas que esperan.
 * Al cambiar de hilo se guardan/restauran los registros, la FPU, XMM y el TIB (fs:).
 */
#include <pthread.h>
#include "plat.h"
#include "host.h"
#include "threads.h"

static pthread_mutex_t gil = PTHREAD_MUTEX_INITIALIZER;
static pthread_key_t self_key; static int key_made;
#define self ((GThread *)pthread_getspecific(self_key))
GThread THREADS[MAX_THREADS];
static int nthreads;
static u32 t_stack_base;

#define TIB_SAVE 0x40

static void save_ctx(GThread *t){
    t->r = R; t->f = F; memcpy(t->x, X, sizeof X);
    memcpy(t->tib, MEM + FS_BASE, TIB_SAVE);
}
static void load_ctx(GThread *t){
    R = t->r; F = t->f; memcpy(X, t->x, sizeof X);
    memcpy(MEM + FS_BASE, t->tib, TIB_SAVE);
}

void gil_release(void){ save_ctx(self); pthread_mutex_unlock(&gil); }
void gil_acquire(void){ pthread_mutex_lock(&gil); load_ctx(self); }
void gil_yield(void){
    if (nthreads <= 1) return;
    gil_release();
    plat_yield();
    gil_acquire();
}
void gil_sleep_ms(u32 ms){
    gil_release();
    if (ms == 0) plat_yield(); else plat_sleep_us(ms * 1000);
    gil_acquire();
}

GThread *thread_self(void){ return self; }
u32 thread_id(void){ return self ? self->id : 1; }

void threads_init_main(u32 stack_top){
    if (!key_made){ pthread_key_create(&self_key, NULL); key_made = 1; }
    pthread_setspecific(self_key, &THREADS[0]);
    self->id = 1; self->used = 1; self->stack_top = stack_top;
    nthreads = 1;
    t_stack_base = stack_top - 0x00400000u;      /* debajo de los 4 MB de la pila principal */
    pthread_mutex_lock(&gil);
}

static void *thread_main(void *arg){
    GThread *t = arg;
    pthread_setspecific(self_key, t);
    pthread_mutex_lock(&gil);
    /* contexto inicial: pila propia, TIB propio */
    memset(&R, 0, sizeof R);
    F.top = 0; F.cw = 0x27f; F.sw = 0;
    memset(MEM + FS_BASE, 0, TIB_SAVE);
    WR32(FS_BASE + 0x00, 0xFFFFFFFFu);
    WR32(FS_BASE + 0x04, t->stack_top);
    WR32(FS_BASE + 0x08, t->stack_top - 0x100000);
    WR32(FS_BASE + 0x18, FS_BASE);
    WR32(FS_BASE + 0x24, t->id);
    WR32(FS_BASE + 0x2c, FS_BASE + 0x800);
    WR32(FS_BASE + 0x30, FS_BASE + 0xC00);
    R.esp = t->stack_top - 64;
    R.esp -= 4; WR32(R.esp, t->arg);
    R.esp -= 4; WR32(R.esp, 0xF0FFFFF0u);
    host_log("[hilo %u] inicia en %08x\n", t->id, t->fn);
    call_ind(t->fn);
    host_log("[hilo %u] termino (ret=%u)\n", t->id, R.eax);
    t->exit_code = R.eax;
    t->finished = 1;
    nthreads--;
    pthread_mutex_unlock(&gil);
    return NULL;
}

GThread *thread_create(u32 fn, u32 arg){
    int i;
    for (i = 1; i < MAX_THREADS && THREADS[i].used; i++);
    if (i >= MAX_THREADS){ host_log("[KOF] demasiados hilos\n"); exit(11); }
    GThread *t = &THREADS[i];
    memset(t, 0, sizeof *t);
    t->used = 1; t->id = 100 + i; t->fn = fn; t->arg = arg;
    t->stack_top = t_stack_base - (u32)(i - 1) * 0x00200000u;   /* 2 MB por hilo debajo de la pila principal */
    nthreads++;
    pthread_attr_t at;
    pthread_attr_init(&at);
#ifdef __vita__
    pthread_attr_setstacksize(&at, 4u << 20);
#else
    pthread_attr_setstacksize(&at, 64u << 20);            /* la recompilacion anida llamadas en la pila de C */
#endif
    pthread_create(&t->host, &at, thread_main, t);
    pthread_attr_destroy(&at);
    return t;
}
