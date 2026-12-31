/* rt.h - runtime para el codigo recompilado de KOF 2002 UM (x86 -> C)
 * Cada funcion x86 se traduce a una funcion C "void f_XXXXXX(void)".
 * Los registros viven en R (global) y se copian a variables locales dentro
 * de cada funcion. La memoria del juego usa direcciones originales: MEM+addr.
 */
#ifndef KOF_RT_H
#define KOF_RT_H
#include <stdint.h>
#include <string.h>
#include <math.h>

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;

extern u8 *MEM;

typedef struct {
    u32 eax, ecx, edx, ebx, esp, ebp, esi, edi;
    u32 DF;
    u32 mxcsr;
} Regs;
extern Regs R;

typedef struct {
    double st[8];
    int top;
    u16 cw, sw;
} FPU;
extern FPU F;

typedef union { double d[2]; float f[4]; u32 u[4]; u64 q[2]; u16 w[8]; u8 b[16]; } XMM;
extern XMM X[8];

#define FS_BASE 0x00010000u   /* TIB falso */

/* perfilador por muestreo: la ultima funcion del juego en la que se entro */
extern volatile u32 CUR_FN;
#define FN_ENTER(a) (CUR_FN = (a))

/* ---- memoria ---- */
static inline u8  RD8 (u32 a){ return MEM[a]; }
static inline u16 RD16(u32 a){ u16 v; memcpy(&v, MEM + a, 2); return v; }
static inline u32 RD32(u32 a){ u32 v; memcpy(&v, MEM + a, 4); return v; }
static inline u64 RD64(u32 a){ u64 v; memcpy(&v, MEM + a, 8); return v; }
static inline void WR8 (u32 a, u8  v){ MEM[a] = v; }
static inline void WR16(u32 a, u16 v){ memcpy(MEM + a, &v, 2); }
static inline void WR32(u32 a, u32 v){ memcpy(MEM + a, &v, 4); }
static inline void WR64(u32 a, u64 v){ memcpy(MEM + a, &v, 8); }
static inline float  RDF32(u32 a){ float v;  memcpy(&v, MEM + a, 4); return v; }
static inline double RDF64(u32 a){ double v; memcpy(&v, MEM + a, 8); return v; }
static inline void WRF32(u32 a, float v){ memcpy(MEM + a, &v, 4); }
static inline void WRF64(u32 a, double v){ memcpy(MEM + a, &v, 8); }
double RDF80(u32 a);
void   WRF80(u32 a, double v);

static inline u32 PAR(u32 r){ r &= 0xff; r ^= r >> 4; r ^= r >> 2; r ^= r >> 1; return (~r) & 1; }

/* ---- FPU x87 ---- */
#define ST(i) F.st[(F.top + (i)) & 7]
static inline void FPUSH(double v){ F.top = (F.top - 1) & 7; F.st[F.top] = v; }
static inline void FPOP(void){ F.top = (F.top + 1) & 7; }
static inline void FCOM(double a, double b){
    F.sw &= ~0x4500;
    if (a != a || b != b) F.sw |= 0x4500;
    else if (a < b) F.sw |= 0x0100;
    else if (a == b) F.sw |= 0x4000;
}
static inline u16 FSTSW(void){ return (u16)((F.sw & ~0x3800) | ((F.top & 7) << 11)); }
double fpu_round(double v);          /* segun el modo de redondeo de F.cw */
static inline s64 FIST(double v){ return (s64)fpu_round(v); }
void fpu_xam(void);
void fpu_prem(int ieee);

/* ---- llamadas ---- */
typedef void (*gfn)(void);
void call_ind(u32 addr);              /* llamada a direccion del juego o a funcion del host */
void unimpl(u32 addr, const char *txt);
void trap(u32 addr);
void cpuid_impl(void);

#include "sse.h"

#define SAVE  do{ R.eax=eax; R.ecx=ecx; R.edx=edx; R.ebx=ebx; R.esp=esp; R.ebp=ebp; R.esi=esi; R.edi=edi; }while(0)
#define LOAD  do{ eax=R.eax; ecx=R.ecx; edx=R.edx; ebx=R.ebx; esp=R.esp; ebp=R.ebp; esi=R.esi; edi=R.edi; }while(0)
#define DECL  u32 eax=R.eax, ecx=R.ecx, edx=R.edx, ebx=R.ebx, esp=R.esp, ebp=R.ebp, esi=R.esi, edi=R.edi; \
              u32 CF=0, ZF=0, SF=0, OF=0, PF=0; (void)CF;(void)ZF;(void)SF;(void)OF;(void)PF

#endif
