/* movie_vita.c - cinematicas en la Vita.
 * El juego las reproducia con DirectShow (.wmv). Aqui se usan copias convertidas a .mp4 (H.264 + AAC)
 * en la misma carpeta, reproducidas por el decodificador de video de la Vita (sceAvPlayer).
 * Se reproduce de corrido (igual que el juego original, que tambien se quedaba esperando).
 * Cualquier boton (X, O, START) la salta. */
#include <psp2/avplayer.h>
#include <psp2/audioout.h>
#include <psp2/ctrl.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/sysmodule.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/gxm.h>
#include <pthread.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <vitaGL.h>
#include "rt.h"
#include "host.h"
#include "pak.h"
#include "plat.h"

void gl_movie_frame(const unsigned char *nv12, int w, int h);
void gl_movie_end(void);
u32 galloc_try(u32 size); void gfree(u32 addr);

/* memoria para el decodificador: un bloque de la memoria del juego, repartido en orden */
static u32 ar_base, ar_size, ar_used;
static pthread_mutex_t ar_m = PTHREAD_MUTEX_INITIALIZER;
static void *mv_alloc(void *p, uint32_t align, uint32_t size){
    (void)p;
    if (align < 16) align = 16;
    pthread_mutex_lock(&ar_m);
    u32 a = (ar_used + align - 1) & ~(align - 1);
    void *r = NULL;
    if (a + size <= ar_size){ r = MEM + ar_base + a; ar_used = a + size; }
    pthread_mutex_unlock(&ar_m);
    if (!r) host_log("[video] sin memoria para el decodificador (%u bytes, usado %u de %u)\n", size, ar_used, ar_size);
    return r;
}
static void mv_free(void *p, void *ptr){ (void)p; (void)ptr; }
/* cuadros de video: el decodificador escribe directo en ellos, asi que van en la memoria de
   video (CDRAM) de vitaGL, alineados a 256 KB como en los ejemplos de la Vita */
#define MVT 16
static void *mvt_raw[MVT], *mvt_al[MVT]; static SceUID mvt_uid[MVT];
static void *mv_alloc_tex(void *p, uint32_t align, uint32_t size){
    (void)p;
    if (align < 0x40000) align = 0x40000;
    void *raw = NULL, *al = NULL; SceUID uid = -1; const char *donde = "?";
    /* 1) bloque propio fisicamente contiguo, 2) bloque propio de CDRAM (como los ejemplos de la Vita),
       3) memorias de vitaGL */
    uid = sceKernelAllocMemBlock("kof_video", SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW, (size + 0xFFFFF) & ~0xFFFFFu, NULL);
    if (uid >= 0) donde = "bloque phycont";
    else { uid = sceKernelAllocMemBlock("kof_video", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, (size + 0x3FFFF) & ~0x3FFFFu, NULL); if (uid >= 0) donde = "bloque cdram"; }
    if (uid >= 0){ sceKernelGetMemBlockBase(uid, &al); raw = al; sceGxmMapMemory(al, (size + 0x3FFFF) & ~0x3FFFFu, SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE); }
    else {
        raw = vglAlloc(size + align, VGL_MEM_PHYCONT); donde = "vitaGL phycont";
        if (!raw){ raw = vglAlloc(size + align, VGL_MEM_VRAM); donde = "vitaGL vram"; }
        if (!raw){ host_log("[video] sin memoria para un cuadro (%u bytes)\n", size); return NULL; }
        al = (void *)(((uintptr_t)raw + align - 1) & ~(uintptr_t)(align - 1));
    }
    for (int i = 0; i < MVT; i++) if (!mvt_raw[i]){ mvt_raw[i] = raw; mvt_al[i] = al; mvt_uid[i] = uid; break; }
    host_log("[video] memoria de cuadros %u bytes en %s (%p)\n", size, donde, al);
    return al;
}
static void mv_free_tex(void *p, void *ptr){
    (void)p;
    for (int i = 0; i < MVT; i++) if (mvt_al[i] == ptr){
        glFinish();
        if (mvt_uid[i] >= 0){ sceGxmUnmapMemory(mvt_al[i]); sceKernelFreeMemBlock(mvt_uid[i]); }
        else vglFree(mvt_raw[i]);
        mvt_raw[i] = mvt_al[i] = NULL; mvt_uid[i] = -1; return;
    }
}

static void mv_event(void *p, int32_t id, int32_t src, void *data){
    (void)p;
    host_log("[video] evento %d (fuente %d, dato %08x)\n", id, src, data ? *(u32 *)data : 0);
}
static volatile int mv_run;
static SceAvPlayerHandle mv_h;
static void *mv_audio(void *u){
    (void)u;
    int port = -1, grain = 0, rate = 0, ch = 0;
    while (mv_run){
        SceAvPlayerFrameInfo fi;
        if (sceAvPlayerGetAudioData(mv_h, &fi)){
            int c = fi.details.audio.channelCount ? fi.details.audio.channelCount : 2;
            int n = fi.details.audio.size / (2 * c);
            if (port < 0 || n != grain || (int)fi.details.audio.sampleRate != rate || c != ch){
                if (port >= 0) sceAudioOutReleasePort(port);
                grain = n; rate = fi.details.audio.sampleRate; ch = c;
                port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_MAIN, grain, rate, c == 2 ? SCE_AUDIO_OUT_MODE_STEREO : SCE_AUDIO_OUT_MODE_MONO);
                int vol[2] = { SCE_AUDIO_VOLUME_0DB, SCE_AUDIO_VOLUME_0DB };
                if (port >= 0) sceAudioOutSetVolume(port, SCE_AUDIO_VOLUME_FLAG_L_CH | SCE_AUDIO_VOLUME_FLAG_R_CH, vol);
                host_log("[video] audio: %d Hz, %d canales, %d muestras (puerto %d)\n", rate, c, grain, port);
            }
            if (port >= 0) sceAudioOutOutput(port, fi.pData);
        } else sceKernelDelayThread(2000);
    }
    if (port >= 0) sceAudioOutReleasePort(port);
    return NULL;
}

/* lectura del .mp4 desde kof.pak (reemplazo de archivos del reproductor) */
static FILE *mv_pak; static long mv_pak_base, mv_pak_size;
static int pk_open(void *p, const char *fn){ (void)p; (void)fn; return 0; }
static int pk_close(void *p){ (void)p; return 0; }
static int pk_read(void *p, uint8_t *buf, uint64_t pos, uint32_t len){
    (void)p;
    if ((long)pos >= mv_pak_size) return 0;
    if ((long)(pos + len) > mv_pak_size) len = (uint32_t)(mv_pak_size - (long)pos);
    fseek(mv_pak, mv_pak_base + (long)pos, SEEK_SET);
    return (int)fread(buf, 1, len, mv_pak);
}
static uint64_t pk_size(void *p){ (void)p; return (uint64_t)mv_pak_size; }

/* 1 = se reprodujo (o se intento), -1 = no hay archivo .mp4 (que siga el juego como antes) */
int plat_movie_play(const char *wmv_rel){
    char path[512];
    snprintf(path, sizeof path, "%s/%s", plat_game_dir(), wmv_rel);
    char *dot = strrchr(path, '.');
    if (dot) strcpy(dot, ".mp4");
    SceIoStat st;
    /* el .mp4 suelto o dentro de kof.pak */
    if (mv_pak){ fclose(mv_pak); mv_pak = NULL; }
    if (sceIoGetstat(path, &st) < 0){
        mv_pak = pak_open(path, &mv_pak_base, &mv_pak_size, 64 * 1024);
        if (!mv_pak){ host_log("[video] no existe %s (se salta)\n", path); return -1; }
    }
    host_log("[video] memoria vitaGL libre/total: phycont %u/%u KB, vram %u/%u KB, ram %u/%u KB\n",
             (unsigned)(vglMemFree(VGL_MEM_PHYCONT) >> 10), (unsigned)(vglMemTotal(VGL_MEM_PHYCONT) >> 10),
             (unsigned)(vglMemFree(VGL_MEM_VRAM) >> 10), (unsigned)(vglMemTotal(VGL_MEM_VRAM) >> 10),
             (unsigned)(vglMemFree(VGL_MEM_RAM) >> 10), (unsigned)(vglMemTotal(VGL_MEM_RAM) >> 10));
    static int mod;
    if (!mod){ mod = 1; int r = sceSysmoduleLoadModule(SCE_SYSMODULE_AVPLAYER); host_log("[video] modulo avplayer: %08x\n", r); }
    /* memoria del decodificador */
    static const u32 sizes[] = { 24u << 20, 16u << 20, 12u << 20, 8u << 20 };
    ar_base = 0;
    for (int i = 0; i < 4 && !ar_base; i++){ ar_base = galloc_try(sizes[i]); ar_size = sizes[i]; }
    if (!ar_base){ host_log("[video] sin memoria para reproducir %s\n", path); return -1; }
    ar_used = 0;
    SceAvPlayerInitData in; memset(&in, 0, sizeof in);
    in.memoryReplacement.allocate = mv_alloc;
    in.memoryReplacement.deallocate = mv_free;
    in.memoryReplacement.allocateTexture = mv_alloc_tex;
    in.memoryReplacement.deallocateTexture = mv_free_tex;
    if (mv_pak){
        in.fileReplacement.open = pk_open; in.fileReplacement.close = pk_close;
        in.fileReplacement.readOffset = pk_read; in.fileReplacement.size = pk_size;
    }
    in.eventReplacement.eventCallback = mv_event;
    in.debugLevel = 3;
    in.basePriority = 0xA0;
    in.numOutputVideoFrameBuffers = 2;
    in.autoStart = 1;
    mv_h = sceAvPlayerInit(&in);
    host_log("[video] %s (memoria %u MB) -> %08x\n", path, ar_size >> 20, mv_h);
    /* el "handle" es una direccion (puede verse negativo); los errores son 0x806A00xx */
    if (!mv_h || ((u32)mv_h & 0xFFFF0000u) == 0x806A0000u){ gfree(ar_base); ar_base = 0; return -1; }
    int r = sceAvPlayerAddSource(mv_h, path);
    host_log("[video] AddSource -> %08x, activo %d\n", r, sceAvPlayerIsActive(mv_h));
    if (r < 0){ host_log("[video] AddSource fallo %08x\n", r); sceAvPlayerClose(mv_h); gfree(ar_base); ar_base = 0; return -1; }
    mv_run = 1;
    pthread_t at; pthread_attr_t aa; pthread_attr_init(&aa); pthread_attr_setstacksize(&aa, 64 << 10);
    pthread_create(&at, &aa, mv_audio, NULL);
    /* los botones que ya estaban apretados no cuentan para saltar */
    u32 held = 0xffffffffu, frames = 0;
    u64 t0 = plat_time_us(), tlast = t0;
    for (;;){
        int act = sceAvPlayerIsActive(mv_h);
        if (!act){
            /* recien agregado puede tardar un momento en activarse */
            if (frames == 0 && plat_time_us() - t0 < 3000000){ sceKernelDelayThread(5000); continue; }
            break;
        }
        if (frames == 0 && plat_time_us() - t0 > 5000000){ host_log("[video] sin cuadros despues de 5 s: se cancela\n"); break; }
        SceAvPlayerFrameInfo fi;
        if (sceAvPlayerGetVideoData(mv_h, &fi)){
            if (!frames) host_log("[video] primer cuadro %ux%u (%.2f s)\n", fi.details.video.width, fi.details.video.height, (plat_time_us() - t0) / 1e6);
            gl_movie_frame(fi.pData, fi.details.video.width, fi.details.video.height);
            frames++; tlast = plat_time_us();
        } else {
            sceKernelDelayThread(1000);
            /* si el video se atora (sin cuadros nuevos 3 s) se termina para que el juego siga */
            if (frames && plat_time_us() - tlast > 3000000){ host_log("[video] atorado %u cuadros: se termina\n", frames); break; }
        }
        SceCtrlData c; sceCtrlPeekBufferPositive(0, &c, 1);
        u32 b = c.buttons & (SCE_CTRL_CROSS | SCE_CTRL_CIRCLE | SCE_CTRL_START);
        held &= b;
        if (b & ~held && plat_time_us() - t0 > 300000){ host_log("[video] saltado por el jugador\n"); break; }
    }
    mv_run = 0;
    pthread_join(at, NULL);
    sceAvPlayerStop(mv_h);
    sceAvPlayerClose(mv_h);
    /* lo que el reproductor no devolvio (cuando el video falla no siempre lo hace): se libera
       aqui, si no la memoria de video apartada se iba agotando video tras video */
    { int n = 0; for (int i = 0; i < MVT; i++) if (mvt_al[i]){ mv_free_tex(NULL, mvt_al[i]); n++; }
      if (n) host_log("[video] liberados %d bloques que el reproductor no devolvio\n", n); }
    if (mv_pak){ fclose(mv_pak); mv_pak = NULL; }
    gl_movie_end();
    host_log("[video] fin (%u cuadros, %.1f s, memoria usada %u KB)\n", frames, (plat_time_us() - t0) / 1e6, ar_used >> 10);
    gfree(ar_base); ar_base = 0;
    return 1;
}
