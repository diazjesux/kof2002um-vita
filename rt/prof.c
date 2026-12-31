/* prof.c - perfilador por muestreo: cada 1 ms anota CUR_FN (ultima funcion del juego en la que se entro) */
#include <pthread.h>
#include "host.h"
#include "game_addr.h"
#include "plat.h"

#define PH 8192
static u32 pk[PH], pc_[PH];
static u32 ck[256], cc[256];   /* quien llama a _stricmp (la funcion mas frecuente en algunos escenarios) */
static void *prof_thread(void *u){
    (void)u;
    u32 total = 0;
    for (;;){
        plat_sleep_us(1000);
        extern int HOST_CUR; extern const char *HOST_NAME[];
        int hc = HOST_CUR;
        u32 f = hc >= 0 ? 0xF0000000u | (u32)hc : CUR_FN;   /* dentro de una funcion del sistema (D3D, Win32...) */
        u32 h = (f * 2654435761u) >> 19;
        for (;;){ h &= PH - 1; if (pk[h] == f || !pk[h]){ pk[h] = f; pc_[h]++; break; } h++; }
        if (f == A_stricmp){ extern volatile u32 STRICMP_CALLER; u32 c = STRICMP_CALLER, k = (c * 2654435761u) >> 24;
            for (int t = 0; t < 256; t++, k++){ k &= 255; if (ck[k] == c || !ck[k]){ ck[k] = c; cc[k]++; break; } } }
        if (++total >= 5000){
            host_log("[perfil] funciones mas frecuentes (5 s):");
            for (int r = 0; r < 12; r++){
                int b = -1;
                for (int i = 0; i < PH; i++) if (pc_[i] && (b < 0 || pc_[i] > pc_[b])) b = i;
                if (b < 0) break;
                if (pk[b] >= 0xF0000000u) host_log(" [%s]:%u%%", HOST_NAME[pk[b] & 0xFFFF], pc_[b] * 100 / total);
                else host_log(" %06x:%u%%", pk[b], pc_[b] * 100 / total);
                pc_[b] = 0;
            }
            host_log("\n");
            { extern volatile u32 STRICMP_CALLS; int any = 0;
              for (int r = 0; r < 6; r++){ int b = -1; for (int i = 0; i < 256; i++) if (cc[i] && (b < 0 || cc[i] > cc[b])) b = i;
                  if (b < 0) break; if (!any++) host_log("[perfil] _stricmp: %u llamadas en 5 s; desde:", STRICMP_CALLS);
                  host_log(" %06x:%u", ck[b], cc[b]); cc[b] = 0; }
              if (any) host_log("\n");
              STRICMP_CALLS = 0; memset(ck, 0, sizeof ck); memset(cc, 0, sizeof cc); }
            memset(pk, 0, sizeof pk); memset(pc_, 0, sizeof pc_);
            total = 0;
        }
    }
    return NULL;
}
void prof_start(void){
    if (getenv("KOF_NOPROF")) return;
    pthread_t t; pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 64 << 10);
    pthread_create(&t, &a, prof_thread, NULL);
}
