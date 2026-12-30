/* plat_vita.c - plataforma PS Vita (VitaSDK) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/display.h>
#include <psp2/ctrl.h>
#include <psp2/io/stat.h>
#include "plat.h"
#include <vitaGL.h>

#define DIR_JUEGO "ux0:data/kof2002um"
int _newlib_heap_size_user = 40 * 1024 * 1024;     /* heap de C del host (pilas de hilos, caches) */

u64 plat_time_us(void);
/* relojes al maximo normal (444 MHz) solo si estan mas bajos: si el usuario usa un plugin
 * con mas velocidad (p. ej. 500 MHz) no se toca */
static void subir_relojes(void){
    if (scePowerGetArmClockFrequency() < 444) scePowerSetArmClockFrequency(444);
    if (scePowerGetBusClockFrequency() < 222) scePowerSetBusClockFrequency(222);
    if (scePowerGetGpuClockFrequency() < 222) scePowerSetGpuClockFrequency(222);
    if (scePowerGetGpuXbarClockFrequency() < 166) scePowerSetGpuXbarClockFrequency(166);
}
/* modo KOF 2002 original: mantener L al abrir el juego (o crear el archivo modo_2002) */
static int g_mode2002 = -1;
int plat_mode2002(void){ return g_mode2002 > 0; }
static void leer_modo_2002(void){
    SceCtrlData c; memset(&c, 0, sizeof c);
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    sceCtrlPeekBufferPositive(0, &c, 1);
    g_mode2002 = (c.buttons & SCE_CTRL_LTRIGGER) ? 1 : 0;
    SceUID f = sceIoOpen(DIR_JUEGO "/modo_2002", SCE_O_RDONLY, 0);
    if (f >= 0){ g_mode2002 = 1; sceIoClose(f); }
}
void plat_init_log(void){
    leer_modo_2002();
    sceIoMkdir(DIR_JUEGO, 0777);
    sceIoMkdir(DIR_JUEGO "/Data", 0777);        /* con kof.pak no hay carpeta Data: ahi guarda el juego */
    /* el registro anterior se conserva como log_anterior.txt (si se abre el juego otra vez
       despues de un cierre, no se pierde lo que paso) */
    sceIoRemove(DIR_JUEGO "/log_anterior4.txt");
    sceIoRename(DIR_JUEGO "/log_anterior3.txt", DIR_JUEGO "/log_anterior4.txt");
    sceIoRename(DIR_JUEGO "/log_anterior2.txt", DIR_JUEGO "/log_anterior3.txt");
    sceIoRename(DIR_JUEGO "/log_anterior.txt", DIR_JUEGO "/log_anterior2.txt");
    sceIoRename(DIR_JUEGO "/log.txt", DIR_JUEGO "/log_anterior.txt");
    freopen(DIR_JUEGO "/log.txt", "w", stderr);
    setvbuf(stderr, NULL, _IOFBF, 64 * 1024);
    subir_relojes();
    fprintf(stderr, "[vita] modo: %s\n", g_mode2002 > 0 ? "KOF 2002 ORIGINAL (L al arrancar o archivo modo_2002)" : "UM");
    fprintf(stderr, "[vita] relojes: cpu %d, bus %d, gpu %d, xbar %d MHz\n", scePowerGetArmClockFrequency(),
            scePowerGetBusClockFrequency(), scePowerGetGpuClockFrequency(), scePowerGetGpuXbarClockFrequency());   /* el registro se escribe en bloques (cada linea a la tarjeta era lenta) */
    /* autoprueba de las funciones del sistema que fallaron antes */
    fprintf(stderr, "[vita] prueba reloj...\n");
    u64 a = plat_time_us();
    fprintf(stderr, "[vita] reloj ok (%llu)\n", (unsigned long long)a);
    fprintf(stderr, "[vita] prueba pausa...\n");
    sceKernelDelayThread(1000);
    fprintf(stderr, "[vita] pausa ok (%llu us)\n", (unsigned long long)(plat_time_us() - a));
}

u8 *plat_guest_alloc(u32 *size){
    SceKernelFreeMemorySizeInfo fi;
    memset(&fi, 0, sizeof fi); fi.size = sizeof fi;
    sceKernelGetFreeMemorySize(&fi);
    fprintf(stderr, "[vita] memoria libre: usuario %d MB, cdram %d MB, phycont %d MB\n",
            fi.size_user >> 20, fi.size_cdram >> 20, fi.size_phycont >> 20);
    u32 want = *size;
    u32 avail = fi.size_user > (8 << 20) ? (u32)fi.size_user - (8u << 20) : 0;   /* dejar 8 MB al sistema */
    if (want > avail) want = avail & ~0xFFFFFu;
    int first_err = 0;
    for (u32 sz = want; sz >= 0x04000000u; sz -= 0x00400000u){
        SceUID id = sceKernelAllocMemBlock("kof_guest", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, sz, NULL);
        if (id >= 0){
            void *p = NULL;
            sceKernelGetMemBlockBase(id, &p);
            *size = sz;
            fprintf(stderr, "[vita] bloque del juego: %u MB\n", sz >> 20);
            return p;
        }
        if (!first_err){ first_err = id; fprintf(stderr, "[vita] AllocMemBlock(%u MB) error 0x%08x\n", sz >> 20, (unsigned)id); }
    }
    return NULL;
}
void plat_gfx_init(void){
#ifdef KOF_GL
    SceKernelFreeMemorySizeInfo fi; memset(&fi, 0, sizeof fi); fi.size = sizeof fi;
    sceKernelGetFreeMemorySize(&fi);
    /* vitaGL: texturas en CDRAM; en RAM solo deja lo que el juego no necesita */
    int keep = fi.size_user - (16 << 20);          /* ~16 MB de RAM para vitaGL (con 32 se los comia igual y al juego le faltaban) */
    if (keep < (200 << 20)) keep = 200 << 20;
    { SceKernelFreeMemorySizeInfo f0; f0.size = sizeof f0; sceKernelGetFreeMemorySize(&f0);
      fprintf(stderr, "[vita] antes de vitaGL: usuario %d MB, cdram %d MB, phycont %d MB\n", f0.size_user >> 20, f0.size_cdram >> 20, f0.size_phycont >> 20); }
    /* se dejan 12 MB de CDRAM fuera de vitaGL: el decodificador de video de las cinematicas
       necesita bloques propios de esa memoria (con todo dentro de vitaGL no arrancaba) */
    GLboolean ok = vglInitWithCustomThreshold(0, 960, 544, keep, 12 * 1024 * 1024, 256 * 1024, 256 * 1024, SCE_GXM_MULTISAMPLE_NONE);
    fprintf(stderr, "[vita] vitaGL iniciado=%d (RAM reservada para el juego %d MB)\n", ok, keep >> 20);
#endif
}
u64 plat_time_us(void){ struct timeval tv; gettimeofday(&tv, NULL); return (u64)tv.tv_sec * 1000000u + (u64)tv.tv_usec; }
void plat_sleep_us(u32 us){ sceKernelDelayThread(us); }
void plat_yield(void){ sceKernelDelayThread(100); }
const char *plat_game_dir(void){ return DIR_JUEGO; }
int plat_fs_case_insensitive(void){ return 1; }

/* ---------------- pantalla: framebuffer propio en CDRAM, 960x544 ---------------- */
#define FB_W 960
#define FB_H 544
static u32 *fb[2];
static int fb_cur;
static void fb_init(void){
    if (fb[0]) return;
    for (int i = 0; i < 2; i++){
        SceUID id = sceKernelAllocMemBlock("kof_fb", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, 2 * 1024 * 1024, NULL);
        sceKernelGetMemBlockBase(id, (void **)&fb[i]);
        memset(fb[i], 0, FB_W * FB_H * 4);
    }
}
void plat_present(const u8 *argb, u32 w, u32 h, u32 pitch){
    fb_init();
    u32 *dst = fb[fb_cur];
    /* escalar manteniendo proporcion: alto 544 */
    u32 ow = w * FB_H / h; if (ow > FB_W) ow = FB_W;
    u32 ox = (FB_W - ow) / 2;
    for (u32 y = 0; y < FB_H; y++){
        const u32 *src = (const u32 *)(argb + (y * h / FB_H) * pitch);
        u32 *row = dst + y * FB_W;
        for (u32 x = 0; x < ow; x++){
            u32 c = src[x * w / ow];
            row[ox + x] = 0xFF000000u | ((c & 0xFF) << 16) | (c & 0xFF00) | ((c >> 16) & 0xFF);   /* ARGB -> ABGR */
        }
    }
    SceDisplayFrameBuf f;
    memset(&f, 0, sizeof f);
    f.size = sizeof f; f.base = dst; f.pitch = FB_W; f.pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8;
    f.width = FB_W; f.height = FB_H;
    sceDisplaySetFrameBuf(&f, SCE_DISPLAY_SETBUF_NEXTFRAME);
    fb_cur ^= 1;
}

/* ---------------- controles -> XInput ---------------- */
u16 plat_pad(s16 *lx, s16 *ly){
    static int init;
    if (!init){ sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG); init = 1; }
    SceCtrlData c;
    memset(&c, 0, sizeof c);
    sceCtrlPeekBufferPositive(0, &c, 1);
    u16 b = 0;
    if (c.buttons & SCE_CTRL_UP) b |= 0x0001;
    if (c.buttons & SCE_CTRL_DOWN) b |= 0x0002;
    if (c.buttons & SCE_CTRL_LEFT) b |= 0x0004;
    if (c.buttons & SCE_CTRL_RIGHT) b |= 0x0008;
    if (c.buttons & SCE_CTRL_START) b |= 0x0010;
    if (c.buttons & SCE_CTRL_SELECT) b |= 0x0020;
    if (c.buttons & SCE_CTRL_LTRIGGER) b |= 0x0100;
    if (c.buttons & SCE_CTRL_RTRIGGER) b |= 0x0200;
    if (c.buttons & SCE_CTRL_CROSS) b |= 0x1000;      /* A */
    if (c.buttons & SCE_CTRL_CIRCLE) b |= 0x2000;     /* B */
    if (c.buttons & SCE_CTRL_SQUARE) b |= 0x4000;     /* X */
    if (c.buttons & SCE_CTRL_TRIANGLE) b |= 0x8000;   /* Y */
    /* palanca: (128 - 0) * 256 = 32768 no cabe en s16 y se volvia -32768 (arriba = abajo) */
    int x = (c.lx - 128) * 256, y = (128 - c.ly) * 256;
    if (x > 32767) x = 32767; if (x < -32768) x = -32768;
    if (y > 32767) y = 32767; if (y < -32768) y = -32768;
    /* juego de pelea: la palanca se convierte en cruceta (8 direcciones, zona muerta ~40%) */
    if (y > 13000) b |= 0x0001; else if (y < -13000) b |= 0x0002;
    if (x < -13000) b |= 0x0004; else if (x > 13000) b |= 0x0008;
    *lx = 0; *ly = 0;
    return b;
}

/* ---------------- audio ---------------- */
#include <psp2/audioout.h>
static int aport = -1;
void plat_audio_thread_setup(void){
    sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), 0x40000);
}
void plat_audio_open(void){
    aport = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, 512, 48000, SCE_AUDIO_OUT_MODE_STEREO);
    /* el mezclador en su propio nucleo (el 2) para no quitarle tiempo al juego */
    int r = sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), 0x40000 /* SCE_KERNEL_CPU_MASK_USER_2 */);
    /* prioridad alta: si el juego ocupa el nucleo, el audio igual entra a tiempo (si no, se entrecorta) */
    int r2 = sceKernelChangeThreadPriority(sceKernelGetThreadId(), 64);
    host_log("[vita] audio: nucleo 2 (%08x), prioridad alta (%08x)\n", r, r2);
    host_log("[vita] audio: puerto %d\n", aport);
}
void plat_audio_out(const s16 *buf, int frames){
    (void)frames;
    if (aport >= 0) sceAudioOutOutput(aport, buf); else sceKernelDelayThread(10000);
}
