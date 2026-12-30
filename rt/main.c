/* main.c - cargador del ejecutable de KOF 2002 UM sobre el codigo recompilado.
 * Pone las secciones del .exe en la memoria del juego en sus direcciones
 * originales, llena la IAT con funciones del host y llama al punto de entrada.
 */
#include <stdarg.h>
#include <pthread.h>
#include "plat.h"
#include "host.h"
#include "threads.h"

/* mapa de memoria del juego (direcciones originales de Windows):
 *   0x00010000 TIB falso | 0x00400000-0x02DC7000 imagen del .exe | pilas | heap */
#ifdef __vita__
static u32 GUEST_SIZE = 0x12000000u;      /* se intenta 288 MB y se baja si no hay */
#define STACK_TOP    0x03800000u          /* pila principal 4 MB; hilos de 2 MB debajo */
#else
static u32 GUEST_SIZE = 0x40000000u;
#define STACK_TOP    0x0A000000u
#endif
#define STACK_SIZE   0x00400000u
#ifdef __vita__
#define HEAP_BASE    0x03800000u
#else
#define HEAP_BASE    0x10000000u
#endif
#define HEAP_END     GUEST_SIZE

extern const u32 ENTRY_POINT;
extern gfn HOST_FN[];
extern int HOST_N;
int HOST_CUR = -1;
int LOG_API = 0;
const char *GAME_DIR = ".";
static char exe_path[512];

#ifdef __vita__
/* En la Vita escribir el registro a la tarjeta tardaba hasta 100 ms (tirones cada segundo):
 * los mensajes van a un anillo en memoria y un hilo de baja prioridad los escribe. */
#include <pthread.h>
#define LOGRING (256 * 1024)
static char logring[LOGRING]; static u32 lr_head, lr_tail;   /* head: escribir, tail: leer */
static pthread_mutex_t lrm = PTHREAD_MUTEX_INITIALIZER;
static int lr_thread;
void host_log_flush(void){
    static char tmp[LOGRING];
    pthread_mutex_lock(&lrm);
    u32 n = 0;
    while (lr_tail != lr_head){ tmp[n++] = logring[lr_tail]; lr_tail = (lr_tail + 1) % LOGRING; }
    pthread_mutex_unlock(&lrm);
    if (n){ fwrite(tmp, 1, n, stderr); fflush(stderr); }
}
static void *log_thread(void *u){
    (void)u;
    for (;;){ extern void plat_sleep_us(u32); plat_sleep_us(500000); host_log_flush(); }
    return NULL;
}
void host_log(const char *fmt, ...){
    char b[1024];
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    if (n < 0) return; if (n >= (int)sizeof b) n = sizeof b - 1;
    pthread_mutex_lock(&lrm);
    if (!lr_thread){
        lr_thread = 1; atexit(host_log_flush);
        pthread_t t; pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setstacksize(&a, 64 << 10);
        pthread_create(&t, &a, log_thread, NULL);
    }
    for (int i = 0; i < n; i++){
        u32 nh = (lr_head + 1) % LOGRING;
        if (nh == lr_tail) break;           /* lleno: se pierde el resto */
        logring[lr_head] = b[i]; lr_head = nh;
    }
    pthread_mutex_unlock(&lrm);
}
#else
void host_log_flush(void){ fflush(stderr); }
void host_log(const char *fmt, ...){
    va_list ap; va_start(ap, fmt);
    vfprintf(stderr, fmt, ap); va_end(ap);
}
#endif

/* ---------------- heap del juego ----------------
 * pequenos (<=256 KB): clases de potencia de 2 con listas libres.
 * grandes: tamano exacto (multiplo de 64 KB), mejor ajuste, division y fusion de huecos.
 */
static u32 heap_brk = HEAP_BASE;
static u32 freelist[32];
static int size_class(u32 n){ int c = 4; while ((1u << c) < n) c++; return c; }
#define SMALL_MAX (16u << 10)
#define MAGIC 0x4b4f4621u          /* "KOF!" */
#define LCLASS 99

static u64 live_bytes, peak_bytes;
typedef struct { u32 addr, size; int free; } LBlock;
static LBlock *lb; static int nlb, caplb;

static u32 bump(u32 n){
    if (heap_brk + n > HEAP_END){
        /* el tope se alcanzo, pero suele haber huecos grandes libres (texturas descartadas, etc.):
           se corta el pedazo del final del hueco libre mas chico donde quepa */
        int best = -1;
        for (int i = 0; i < nlb; i++) if (lb[i].free && lb[i].size >= n && (best < 0 || lb[i].size < lb[best].size)) best = i;
        if (best >= 0){
            static int avisado;
            if (!avisado){ avisado = 1; host_log("[KOF] heap al tope: se reusan huecos grandes para bloques chicos\n"); }
            lb[best].size -= n;
            u32 p = lb[best].addr + lb[best].size;
            if (!lb[best].size){ memmove(&lb[best], &lb[best + 1], (nlb - best - 1) * sizeof *lb); nlb--; }
            return p;
        }
        host_log("[KOF] sin memoria (%u bytes, usado %u MB, vivo %u MB)\n", n, (heap_brk - HEAP_BASE) >> 20, (u32)(live_bytes >> 20)); exit(5);
    }
    u32 p = heap_brk; heap_brk += n; return p;
}
static u32 large_alloc(u32 need){
    need = (need + 0xFFF) & ~0xFFFu;
    int best = -1;
    for (int i = 0; i < nlb; i++) if (lb[i].free && lb[i].size >= need && (best < 0 || lb[i].size < lb[best].size)) best = i;
    if (best >= 0){
        if (lb[best].size - need >= (64u << 10)){           /* dividir */
            if (nlb == caplb){ caplb = caplb ? caplb * 2 : 256; lb = realloc(lb, caplb * sizeof *lb); }
            memmove(&lb[best + 2], &lb[best + 1], (nlb - best - 1) * sizeof *lb);
            lb[best + 1].addr = lb[best].addr + need; lb[best + 1].size = lb[best].size - need; lb[best + 1].free = 1;
            lb[best].size = need; nlb++;
        }
        lb[best].free = 0;
        return lb[best].addr;
    }
    u32 p = bump(need);
    if (nlb == caplb){ caplb = caplb ? caplb * 2 : 256; lb = realloc(lb, caplb * sizeof *lb); }
    lb[nlb].addr = p; lb[nlb].size = need; lb[nlb].free = 0; nlb++;
    return p;
}
static void large_free(u32 p){
    int lo = 0, hi = nlb - 1, i = -1;
    while (lo <= hi){ int m = (lo + hi) / 2; if (lb[m].addr == p){ i = m; break; } if (lb[m].addr < p) lo = m + 1; else hi = m - 1; }
    if (i < 0){ host_log("[KOF] free grande invalido %08x\n", p); return; }
    lb[i].free = 1;
    if (i + 1 < nlb && lb[i + 1].free && lb[i].addr + lb[i].size == lb[i + 1].addr){
        lb[i].size += lb[i + 1].size; memmove(&lb[i + 1], &lb[i + 2], (nlb - i - 2) * sizeof *lb); nlb--;
    }
    if (i > 0 && lb[i - 1].free && lb[i - 1].addr + lb[i - 1].size == lb[i].addr){
        lb[i - 1].size += lb[i].size; memmove(&lb[i], &lb[i + 1], (nlb - i - 1) * sizeof *lb); nlb--;
    }
}
static u32 block_cap(u32 p){
    u32 c = RD32(p);
    if (c != LCLASS) return (1u << c) - 16;
    for (int i = 0; i < nlb; i++) if (lb[i].addr == p) return lb[i].size - 16;
    return 0;
}

/* depuracion: quien pidio cada bloque (primera direccion de retorno del juego fuera del CRT) */
#define TRK 200000
static u32 *trk_addr, *trk_size, *trk_caller; static int ntrk, memtrack = -1;
static u32 guess_caller(void){
    for (u32 i = 0; i < 64; i++){
        u32 v = RD32(R.esp + 4 * i);
        if (v >= 0x401000 && v < 0x6c0000) return v;
    }
    return 0;
}
static void trk_add(u32 a, u32 sz){
    if (memtrack < 0){ memtrack = getenv("KOF_MEMTRACK") != NULL; if (memtrack){ trk_addr = calloc(TRK, 4); trk_size = calloc(TRK, 4); trk_caller = calloc(TRK, 4); } }
    if (!memtrack || sz < 65536 || ntrk >= TRK) return;
    trk_addr[ntrk] = a; trk_size[ntrk] = sz; trk_caller[ntrk] = guess_caller();
    if (getenv("KOF_MEMWHO") && (trk_caller[ntrk] == 0x68f4e5 || trk_caller[ntrk] == 0x68f7bf)){ extern char LAST_FILE[]; host_log("[img] %08x %6u KB  %s\n", trk_caller[ntrk], sz >> 10, LAST_FILE); }
    ntrk++;
}
static void trk_del(u32 a){ for (int i = 0; i < ntrk; i++) if (trk_addr[i] == a){ trk_addr[i] = 0; return; } }
static void trk_report(void){
    if (!memtrack) return;
    u32 cal[4096]; u64 tot[4096]; int n = 0;
    for (int i = 0; i < ntrk; i++){
        if (!trk_addr[i]) continue;
        int k; for (k = 0; k < n && cal[k] != trk_caller[i]; k++);
        if (k == n && n < 4096){ cal[n] = trk_caller[i]; tot[n] = 0; n++; }
        tot[k] += trk_size[i];
    }
    for (int pass = 0; pass < 25; pass++){
        int b = -1; for (int k = 0; k < n; k++) if (tot[k] && (b < 0 || tot[k] > tot[b])) b = k;
        if (b < 0) break;
        host_log("[memtrack] %08x  %6llu KB\n", cal[b], (unsigned long long)(tot[b] >> 10)); tot[b] = 0;
    }
}
static void mem_report(void){ trk_report(); { extern void prof_dump(void); prof_dump(); } host_log("[mem] heap usado (brk) %u MB, vivo maximo %llu MB, vivo al final %llu MB\n", (heap_brk - HEAP_BASE) >> 20, (unsigned long long)(peak_bytes >> 20), (unsigned long long)(live_bytes >> 20)); }
u32 guest_heap_mb(int live){ return live ? (u32)(live_bytes >> 20) : (heap_brk - HEAP_BASE) >> 20; }
u32 galloc(u32 size){
    if (size == 0) size = 1;
    u32 need = size + 16, p;
    if (need <= SMALL_MAX){
        int c = size_class(need);
        if (freelist[c]){ p = freelist[c]; freelist[c] = RD32(p + 8); }
        else p = bump(1u << c);
        WR32(p, c);
    } else {
        p = large_alloc(need);
        WR32(p, LCLASS);
    }
    WR32(p + 4, size);
    WR32(p + 8, MAGIC);
    live_bytes += size; if (live_bytes > peak_bytes) peak_bytes = live_bytes;
    trk_add(p + 16, size);
    memset(MEM + p + 16, 0, size);
    return p + 16;
}
/* como galloc pero devuelve 0 si no hay lugar (en vez de cerrar el juego); solo bloques grandes */
u32 galloc_try(u32 size){
    u32 need = ((size + 16) + 0xFFF) & ~0xFFFu;
    int ok = heap_brk + need <= HEAP_END;
    for (int i = 0; i < nlb && !ok; i++) if (lb[i].free && lb[i].size >= need) ok = 1;
    if (!ok || size + 16 <= SMALL_MAX) return 0;
    return galloc(size);
}
void gfree(u32 a){
    if (!a) return;
    u32 p = a - 16;
    if (RD32(p + 8) != MAGIC){ host_log("[KOF] free invalido %08x\n", a); return; }
    u32 c = RD32(p);
    live_bytes -= RD32(p + 4);
    if (memtrack > 0) trk_del(a);
    WR32(p + 8, 0);
    if (c == LCLASS){ large_free(p); return; }
    WR32(p + 8, freelist[c]);
    freelist[c] = p;
    WR32(p + 12, 0xDEADF4EEu);
}
u32 gsize(u32 a){ return a ? RD32(a - 12) : 0; }
u32 grealloc(u32 a, u32 size){
    if (!a) return galloc(size);
    u32 old = gsize(a);
    u32 cap = block_cap(a - 16);
    if (size <= cap){ if (size > old) memset(MEM + a + old, 0, size - old); WR32(a - 12, size); return a; }
    u32 n = galloc(size);
    memcpy(MEM + n, MEM + a, old);
    gfree(a);
    return n;
}
u32 gstrdup(const char *s){ u32 n = (u32)strlen(s) + 1; u32 p = galloc(n); memcpy(MEM + p, s, n); return p; }

/* ---------------- llamadas del host al juego ---------------- */
u32 guest_call(u32 fn, int nargs, ...){
    va_list ap; va_start(ap, nargs);
    u32 args[16];
    for (int i = 0; i < nargs; i++) args[i] = va_arg(ap, u32);
    va_end(ap);
    u32 save_esp = R.esp;
    for (int i = nargs - 1; i >= 0; i--){ R.esp -= 4; WR32(R.esp, args[i]); }
    R.esp -= 4; WR32(R.esp, 0xF0FFFFF0u);      /* retorno falso */
    call_ind(fn);
    R.esp = save_esp;                         /* sirve para stdcall y cdecl */
    return R.eax;
}

/* ---------------- COM falso ---------------- */
u32 com_make(const char *iface, int n, const gfn *methods, u32 extra){
    u32 vt = galloc(4 * n);
    for (int i = 0; i < n; i++){
        char *nm = malloc(strlen(iface) + 16);
        sprintf(nm, "%s::m%d", iface, i);
        WR32(vt + 4 * i, host_register(nm, methods[i]));
    }
    u32 obj = galloc(4 + extra);
    WR32(obj, vt);
    return obj;
}

/* ---------------- API no implementada ---------------- */
static void api_missing(void){
    host_log("[KOF] API no implementada: %s (ret=%08x)\n", HOST_NAME[HOST_CUR], RD32(R.esp));
    exit(6);
}

/* ---------------- carga del PE ---------------- */
static u8 *load_file(const char *path, long *len){
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); *len = ftell(f); fseek(f, 0, SEEK_SET);
    u8 *b = malloc(*len);
    if (fread(b, 1, *len, f) != (size_t)*len){ fclose(f); free(b); return NULL; }
    fclose(f);
    return b;
}

static void load_pe(const char *path){
    long len;
    u8 *d = load_file(path, &len);
    if (!d){ host_log("[KOF] no pude abrir %s\n", path); exit(1); }
    u32 pe = *(u32 *)(d + 0x3c);
    u16 nsec = *(u16 *)(d + pe + 6);
    u32 opt = pe + 24;
    u32 base = *(u32 *)(d + opt + 28);
    u32 hdrsize = *(u32 *)(d + opt + 60);
    memcpy(MEM + base, d, hdrsize);
    u32 so = opt + *(u16 *)(d + pe + 20);
    for (int i = 0; i < nsec; i++){
        u8 *s = d + so + 40 * i;
        u32 vs = *(u32 *)(s + 8), va = *(u32 *)(s + 12), rs = *(u32 *)(s + 16), ro = *(u32 *)(s + 20);
        memcpy(MEM + base + va, d + ro, rs < vs ? rs : vs);
    }
    /* IAT -> funciones del host */
    u32 imp = base + *(u32 *)(d + opt + 104);
    int total = 0, missing = 0;
    for (;; imp += 20){
        u32 ilt = RD32(imp), name = RD32(imp + 12), iat = RD32(imp + 16);
        if (!name) break;
        const char *dll = (char *)MEM + base + name;
        u32 t = base + (ilt ? ilt : iat), slot = base + iat;
        for (; RD32(t); t += 4, slot += 4){
            u32 e = RD32(t);
            char full[256];
            if (e & 0x80000000u) snprintf(full, sizeof full, "%s!ord%u", dll, e & 0xffff);
            else snprintf(full, sizeof full, "%s!%s", dll, (char *)MEM + base + e + 2);
            gfn fn = win32_lookup(full);
            total++;
            if (!fn){ fn = api_missing; missing++; }
            WR32(slot, host_register(strdup(full), fn));
        }
    }
    host_log("[KOF] imports: %d, sin implementar: %d\n", total, missing);
    free(d);
}

/* TIB/PEB minimos para fs: */
static void setup_tib(void){
    u32 tib = FS_BASE;
    memset(MEM + tib, 0, 0x1000);
    WR32(tib + 0x00, 0xFFFFFFFFu);            /* cadena SEH vacia */
    WR32(tib + 0x04, STACK_TOP);
    WR32(tib + 0x08, STACK_TOP - STACK_SIZE);
    WR32(tib + 0x18, tib);                    /* self */
    WR32(tib + 0x20, 1234);                   /* pid */
    WR32(tib + 0x24, 1);                      /* tid */
    WR32(tib + 0x2c, tib + 0x800);            /* array TLS */
    WR32(tib + 0x30, tib + 0xC00);            /* PEB */
    WR32(tib + 0xC00 + 0x08, 0x400000);       /* PEB.ImageBase */
}

static int g_argc; static char **g_argv;
static void *game_main(void *unused){
    (void)unused;
    int argc = g_argc; char **argv = g_argv;
    GAME_DIR = plat_game_dir();
    snprintf(exe_path, sizeof exe_path, "%s/KingOfFighters2002UM.exe.unpacked.exe", GAME_DIR);
    const char *exe = argc > 1 ? argv[1] : exe_path;
    if (argc > 2) GAME_DIR = argv[2];
    if (getenv("KOF_LOG")) LOG_API = 1;
    plat_gfx_init();
    u32 gs = GUEST_SIZE;
    MEM = plat_guest_alloc(&gs);
    if (!MEM){ host_log("[KOF] no se pudo reservar la memoria del juego\n"); exit(1); }
    GUEST_SIZE = gs;
    host_log("[KOF] memoria del juego: %u MB (heap %u MB)\n", gs >> 20, (gs - HEAP_BASE) >> 20);
    win32_init();
    load_pe(exe);
    setup_tib();
    { extern void win32_late_init(void); win32_late_init(); }
    threads_init_main(STACK_TOP);
    R.esp = STACK_TOP - 64;
    R.esp -= 4; WR32(R.esp, 0xF0FFFFF0u);
    { extern void prof_start(void); prof_start(); }
    host_log("[KOF] arrancando en 0x%08x\n", ENTRY_POINT);
    call_ind(ENTRY_POINT);
    host_log("[KOF] el punto de entrada regreso (eax=%u)\n", R.eax);
    exit((int)R.eax);
    return NULL;
}

int main(int argc, char **argv){
    plat_init_log();
    atexit(mem_report);
    g_argc = argc; g_argv = argv;
    { extern int SCREEN_W, SCREEN_H; const char *w = getenv("KOF_W"), *h = getenv("KOF_H");
      if (w && h){ SCREEN_W = atoi(w); SCREEN_H = atoi(h); }
      /* volver a 640x480 (4:3 sin bordes) creando el archivo pantalla_640x480 en la carpeta del juego */
      extern const char *plat_game_dir(void); char fn[600]; snprintf(fn, sizeof fn, "%s/pantalla_640x480", plat_game_dir());
      FILE *k = fopen(fn, "rb"); if (k){ fclose(k); SCREEN_W = 640; SCREEN_H = 480; } }
    /* el codigo recompilado anida llamadas en la pila de C: hilo con pila grande */
    pthread_t th; pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 16u << 20);
    pthread_create(&th, &at, game_main, NULL);
    pthread_join(th, NULL);
    return 0;
}
