/* rt.c - soporte del runtime (memoria, FPU, despacho de llamadas) */
#include <stdio.h>
#include <stdlib.h>
#include "rt.h"

u8 *MEM;
volatile u32 CUR_FN;
Regs R;
FPU F = { .cw = 0x27f };
XMM X[8];

extern const u32 FT_ADDR[];
extern const gfn FT_FN[];
extern const int FT_N;

/* funciones del host (APIs de Windows reimplementadas) registradas en direcciones falsas */
#define HOST_BASE 0xF0000000u
#define HOST_MAX  8192
gfn HOST_FN[HOST_MAX];
const char *HOST_NAME[HOST_MAX];
int HOST_N;

unsigned char HOST_FLUSH[HOST_MAX]; void (*host_flush_hook)(void);
u32 host_register(const char *name, gfn fn){
    HOST_FN[HOST_N] = fn; HOST_NAME[HOST_N] = name;
    return HOST_BASE + 16u * (u32)(HOST_N++);
}

gfn find_fn(u32 a){
    int lo = 0, hi = FT_N - 1;
    while (lo <= hi){
        int m = (lo + hi) >> 1;
        if (FT_ADDR[m] == a) return FT_FN[m];
        if (FT_ADDR[m] < a) lo = m + 1; else hi = m - 1;
    }
    return 0;
}

void call_ind(u32 a){
    if (a >= HOST_BASE){
        u32 i = (a - HOST_BASE) / 16u;
        if (i < (u32)HOST_N){
            extern int HOST_CUR, LOG_API;
            int prev = HOST_CUR; HOST_CUR = (int)i;
            if (LOG_API) fprintf(stderr, "  api %s\n", HOST_NAME[i]);
            if (HOST_FLUSH[i] && host_flush_hook) host_flush_hook();   /* cambio de estado D3D: enviar el lote pendiente */
            HOST_FN[i]();
            HOST_CUR = prev;
            return;
        }
    }
    gfn f = find_fn(a);
    if (!f){
        if (a == 0xF0FFFFF0u){ fprintf(stderr, "[KOF] salto al retorno falso\n"); exit(7); }
        fprintf(stderr, "[KOF] call_ind: direccion sin funcion 0x%08x (esp=%08x ret=%08x)\n", a, R.esp, RD32(R.esp));
        exit(2);
    }
    f();
}

void unimpl(u32 a, const char *t){
    fprintf(stderr, "[KOF] instruccion no soportada en 0x%08x: %s\n", a, t);
    exit(3);
}
void trap(u32 a){
    fprintf(stderr, "[KOF] int3/trap en 0x%08x\n", a);
    exit(4);
}

/* el .exe esta compilado con SSE2 (no SSE3 ni SSE4) */
#define CPU_EDX 0x06808001u   /* fpu, tsc, cmov, mmx, sse, sse2 */
void cpuid_impl(void){
    u32 leaf = R.eax;
    if (leaf == 0){ R.eax = 1; R.ebx = 0x756e6547; R.edx = 0x49656e69; R.ecx = 0x6c65746e; }
    else { R.eax = 0x00000633; R.ebx = 0; R.ecx = 0; R.edx = CPU_EDX; }
}

double fpu_round(double v){
    switch ((F.cw >> 10) & 3){
        case 0: return nearbyint(v);   /* al mas cercano (par) */
        case 1: return floor(v);
        case 2: return ceil(v);
        default: return trunc(v);
    }
}

void fpu_xam(void){
    double v = ST(0);
    F.sw &= ~0x4700;
    if (signbit(v)) F.sw |= 0x0200;
    if (v != v) F.sw |= 0x0100;
    else if (isinf(v)) F.sw |= 0x0500;
    else if (v == 0) F.sw |= 0x4000;
    else F.sw |= 0x0400;
}

void fpu_prem(int ieee){
    double a = ST(0), b = ST(1);
    ST(0) = ieee ? remainder(a, b) : fmod(a, b);
    F.sw &= ~0x0400;   /* C2=0: reduccion completa */
}

/* flotante de 80 bits <-> double */
double RDF80(u32 a){
    u64 m = RD64(a); u16 se = RD16(a + 8);
    int e = se & 0x7fff; int s = se >> 15;
    double v;
    if (e == 0 && m == 0) v = 0;
    else if (e == 0x7fff) v = (m << 1) ? NAN : INFINITY;
    else v = ldexp((double)m, e - 16383 - 63);
    return s ? -v : v;
}
void WRF80(u32 a, double v){
    u16 se = signbit(v) ? 0x8000 : 0; u64 m = 0;
    if (v != v){ se |= 0x7fff; m = 0xc000000000000000ull; }
    else if (isinf(v)){ se |= 0x7fff; m = 0x8000000000000000ull; }
    else if (v != 0){
        int e; double f = frexp(fabs(v), &e);
        m = (u64)ldexp(f, 64); se |= (u16)(e - 1 + 16383);
    }
    WR64(a, m); WR16(a + 8, se);
}
