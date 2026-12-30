/* plat_pc.c - plataforma de pruebas en Linux */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sched.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/time.h>
#include "plat.h"

u8 *plat_guest_alloc(u32 *size){
    void *m = mmap(NULL, *size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    return m == MAP_FAILED ? NULL : m;
}
u64 plat_time_us(void){ struct timeval tv; gettimeofday(&tv, NULL); return (u64)tv.tv_sec * 1000000 + tv.tv_usec; }
void plat_sleep_us(u32 us){ usleep(us); }
void plat_yield(void){ sched_yield(); }
void plat_present(const u8 *argb, u32 w, u32 h, u32 pitch){ (void)argb; (void)w; (void)h; (void)pitch; }
u16 plat_pad(s16 *lx, s16 *ly){ *lx = *ly = 0; return 0; }
const char *plat_game_dir(void){ return "."; }
int plat_fs_case_insensitive(void){ return 0; }
void plat_init_log(void){}
int plat_mode2002(void){ const char *e = getenv("KOF_NMODE"); return e && atoi(e) == 1; }
void plat_gfx_init(void){}

/* ---------------- audio (PC de prueba): KOF_WAVOUT=archivo.wav graba la mezcla ---------------- */
#include <time.h>
static FILE *wavf; static unsigned long wavn;
void plat_audio_thread_setup(void){}
void plat_audio_open(void){
    const char *p = getenv("KOF_WAVOUT");
    if (p && (wavf = fopen(p, "wb"))){ static const unsigned char h[44] = {0}; fwrite(h, 1, 44, wavf); }
}
static void wav_hdr(void){
    unsigned char h[44]; unsigned int v;
    memcpy(h, "RIFF", 4); v = 36 + wavn; memcpy(h + 4, &v, 4); memcpy(h + 8, "WAVEfmt ", 8);
    v = 16; memcpy(h + 16, &v, 4); unsigned short t = 1; memcpy(h + 20, &t, 2); t = 2; memcpy(h + 22, &t, 2);
    v = 48000; memcpy(h + 24, &v, 4); v = 48000 * 4; memcpy(h + 28, &v, 4); t = 4; memcpy(h + 32, &t, 2); t = 16; memcpy(h + 34, &t, 2);
    memcpy(h + 36, "data", 4); v = wavn; memcpy(h + 40, &v, 4);
    long pos = ftell(wavf); fseek(wavf, 0, SEEK_SET); fwrite(h, 1, 44, wavf); fseek(wavf, pos, SEEK_SET);
}
void plat_audio_out(const s16 *buf, int frames){
    extern int SW_FRAME; static int lastf; static double acc;
    if (wavf){
        /* con KOF_VCLOCK el tiempo del juego avanza por cuadros: se escriben 800 muestras por cuadro */
        if (getenv("KOF_VCLOCK")){
            while (SW_FRAME == lastf){ struct timespec ts = {0, 2000000}; nanosleep(&ts, NULL); }
            acc += (SW_FRAME - lastf) * 800.0; lastf = SW_FRAME;
            while (acc >= frames){ fwrite(buf, 4, frames, wavf); wavn += frames * 4; acc -= frames; }
        } else { fwrite(buf, 4, frames, wavf); wavn += frames * 4; }
        if ((wavn & 0xFFFF) < (unsigned)frames * 4) { wav_hdr(); fflush(wavf); }
        if (!getenv("KOF_VCLOCK")){ struct timespec ts = {0, 10600000}; nanosleep(&ts, NULL); }
        return;
    }
    struct timespec ts = {0, 10600000}; nanosleep(&ts, NULL);
}

int plat_movie_play(const char *wmv_rel){ (void)wmv_rel; return -1; }
