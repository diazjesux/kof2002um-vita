/* sse_impl.h - instrucciones SSE empaquetadas (en linea en el codigo recompilado) */
#include <math.h>
#include <string.h>
/* sse.c - instrucciones SSE/SSE2 empaquetadas para el codigo recompilado (exe 2022) */

#define OP(name) static inline void sse_##name(XMM *d, const XMM *s, int imm)
#define UNUSED (void)s; (void)imm

static inline s32 sse_f2i_t(double v){
    if (!(v > -2147483649.0 && v < 2147483648.0)) return (s32)0x80000000;
    return (s32)v;
}
static inline s32 sse_f2i_r(double v){
    v = nearbyint(v);
    if (!(v > -2147483649.0 && v < 2147483648.0)) return (s32)0x80000000;
    return (s32)v;
}

/* ---- float empaquetado ---- */
#define PS(name, expr) OP(name){ (void)imm; for (int i = 0; i < 4; i++){ float a = d->f[i], b = s->f[i]; (void)a; (void)b; d->f[i] = (expr); } }
PS(addps, a + b)
PS(subps, a - b)
PS(mulps, a * b)
PS(divps, a / b)
PS(minps, a < b ? a : b)
PS(maxps, a > b ? a : b)
PS(sqrtps, sqrtf(b))
PS(rcpps, 1.0f / b)
PS(rsqrtps, 1.0f / sqrtf(b))
#define PSL(name, expr) OP(name){ (void)imm; for (int i = 0; i < 4; i++){ u32 a = d->u[i], b = s->u[i]; d->u[i] = (expr); } }
PSL(andps, a & b)
PSL(andnps, ~a & b)
PSL(orps, a | b)
PSL(xorps, a ^ b)
#define CMPPS(name, expr) OP(name){ (void)imm; for (int i = 0; i < 4; i++){ float a = d->f[i], b = s->f[i]; d->u[i] = (expr) ? ~0u : 0; } }
CMPPS(cmpeqps, a == b)
CMPPS(cmpltps, a < b)
CMPPS(cmpleps, a <= b)
CMPPS(cmpunordps, a != a || b != b)
CMPPS(cmpneqps, !(a == b))
CMPPS(cmpnltps, !(a < b))
CMPPS(cmpnleps, !(a <= b))
CMPPS(cmpordps, !(a != a || b != b))

OP(cvtdq2ps){ UNUSED; XMM r; for (int i = 0; i < 4; i++) r.f[i] = (float)(s32)s->u[i]; *d = r; }
OP(cvttps2dq){ UNUSED; XMM r; for (int i = 0; i < 4; i++) r.u[i] = (u32)sse_f2i_t(s->f[i]); *d = r; }
OP(cvtps2dq){ UNUSED; XMM r; for (int i = 0; i < 4; i++) r.u[i] = (u32)sse_f2i_r(s->f[i]); *d = r; }
OP(cvtdq2pd){ UNUSED; XMM r; r.d[0] = (s32)s->u[0]; r.d[1] = (s32)s->u[1]; *d = r; }
OP(cvtpd2ps){ UNUSED; XMM r; r.f[0] = (float)s->d[0]; r.f[1] = (float)s->d[1]; r.q[1] = 0; *d = r; }
OP(cvtps2pd){ UNUSED; XMM r; r.d[0] = s->f[0]; r.d[1] = s->f[1]; *d = r; }
OP(cvttpd2dq){ UNUSED; XMM r; r.u[0] = (u32)sse_f2i_t(s->d[0]); r.u[1] = (u32)sse_f2i_t(s->d[1]); r.q[1] = 0; *d = r; }
OP(cvtpd2dq){ UNUSED; XMM r; r.u[0] = (u32)sse_f2i_r(s->d[0]); r.u[1] = (u32)sse_f2i_r(s->d[1]); r.q[1] = 0; *d = r; }

OP(shufps){ XMM r; r.u[0] = d->u[imm & 3]; r.u[1] = d->u[(imm >> 2) & 3]; r.u[2] = s->u[(imm >> 4) & 3]; r.u[3] = s->u[(imm >> 6) & 3]; *d = r; }
OP(unpcklps){ (void)imm; XMM r; r.u[0] = d->u[0]; r.u[1] = s->u[0]; r.u[2] = d->u[1]; r.u[3] = s->u[1]; *d = r; }
OP(unpckhps){ (void)imm; XMM r; r.u[0] = d->u[2]; r.u[1] = s->u[2]; r.u[2] = d->u[3]; r.u[3] = s->u[3]; *d = r; }
OP(movlhps){ (void)imm; d->q[1] = s->q[0]; }
OP(movhlps){ (void)imm; d->q[0] = s->q[1]; }

static inline u32 sse_pmovmskb(const XMM *s){ u32 m = 0; for (int i = 0; i < 16; i++) m |= (u32)(s->b[i] >> 7) << i; return m; }
static inline u32 sse_movmskps(const XMM *s){ u32 m = 0; for (int i = 0; i < 4; i++) m |= (s->u[i] >> 31) << i; return m; }
static inline u32 sse_movmskpd(const XMM *s){ return (u32)(s->q[0] >> 63) | (u32)((s->q[1] >> 63) << 1); }

/* ---- enteros ---- */
#define PI(name, T, F, N, expr) OP(name){ (void)imm; T *a = (T *)d->F; const T *b = (const T *)s->F; for (int i = 0; i < N; i++){ a[i] = (T)(expr); } }
PI(paddb, u8, b, 16, a[i] + b[i])
PI(paddw, u16, w, 8, a[i] + b[i])
PI(paddd, u32, u, 4, a[i] + b[i])
PI(paddq, u64, q, 2, a[i] + b[i])
PI(psubb, u8, b, 16, a[i] - b[i])
PI(psubw, u16, w, 8, a[i] - b[i])
PI(psubd, u32, u, 4, a[i] - b[i])
PI(psubq, u64, q, 2, a[i] - b[i])
static inline int sse_clampi(int v, int lo, int hi){ return v < lo ? lo : v > hi ? hi : v; }
PI(paddusb, u8, b, 16, sse_clampi(a[i] + b[i], 0, 255))
PI(paddusw, u16, w, 8, sse_clampi(a[i] + b[i], 0, 65535))
PI(psubusb, u8, b, 16, sse_clampi(a[i] - b[i], 0, 255))
PI(psubusw, u16, w, 8, sse_clampi(a[i] - b[i], 0, 65535))
PI(paddsb, s8, b, 16, sse_clampi(a[i] + b[i], -128, 127))
PI(paddsw, s16, w, 8, sse_clampi(a[i] + b[i], -32768, 32767))
PI(psubsb, s8, b, 16, sse_clampi(a[i] - b[i], -128, 127))
PI(psubsw, s16, w, 8, sse_clampi(a[i] - b[i], -32768, 32767))
PI(pcmpeqb, u8, b, 16, a[i] == b[i] ? 0xff : 0)
PI(pcmpeqw, u16, w, 8, a[i] == b[i] ? 0xffff : 0)
PI(pcmpeqd, u32, u, 4, a[i] == b[i] ? ~0u : 0)
PI(pcmpgtb, s8, b, 16, a[i] > b[i] ? -1 : 0)
PI(pcmpgtw, s16, w, 8, a[i] > b[i] ? -1 : 0)
PI(pcmpgtd, s32, u, 4, a[i] > b[i] ? -1 : 0)
PI(pmullw, s16, w, 8, (s32)a[i] * b[i])
PI(pmulhw, s16, w, 8, ((s32)a[i] * b[i]) >> 16)
PI(pmulhuw, u16, w, 8, ((u32)a[i] * b[i]) >> 16)
PI(pmulld, u32, u, 4, a[i] * b[i])
PI(pminub, u8, b, 16, a[i] < b[i] ? a[i] : b[i])
PI(pmaxub, u8, b, 16, a[i] > b[i] ? a[i] : b[i])
PI(pminsw, s16, w, 8, a[i] < b[i] ? a[i] : b[i])
PI(pmaxsw, s16, w, 8, a[i] > b[i] ? a[i] : b[i])
PI(pminsd, s32, u, 4, a[i] < b[i] ? a[i] : b[i])
PI(pmaxsd, s32, u, 4, a[i] > b[i] ? a[i] : b[i])
PI(pminud, u32, u, 4, a[i] < b[i] ? a[i] : b[i])
PI(pmaxud, u32, u, 4, a[i] > b[i] ? a[i] : b[i])
PI(pavgb, u8, b, 16, (a[i] + b[i] + 1) >> 1)
PI(pavgw, u16, w, 8, (a[i] + b[i] + 1) >> 1)
OP(pmuludq){ (void)imm; d->q[0] = (u64)d->u[0] * s->u[0]; d->q[1] = (u64)d->u[2] * s->u[2]; }
OP(pmaddwd){ (void)imm; XMM r; for (int i = 0; i < 4; i++) r.u[i] = (u32)((s32)(s16)d->w[2*i] * (s16)s->w[2*i] + (s32)(s16)d->w[2*i+1] * (s16)s->w[2*i+1]); *d = r; }
OP(psadbw){ (void)imm; XMM r; memset(&r, 0, 16); for (int h = 0; h < 2; h++){ u32 t = 0; for (int i = 0; i < 8; i++){ int v = d->b[h*8+i] - s->b[h*8+i]; t += v < 0 ? -v : v; } r.q[h] = t; } *d = r; }

OP(pshufd){ XMM r; for (int i = 0; i < 4; i++) r.u[i] = s->u[(imm >> (2*i)) & 3]; *d = r; }
OP(pshuflw){ XMM r = *s; for (int i = 0; i < 4; i++) r.w[i] = s->w[(imm >> (2*i)) & 3]; *d = r; }
OP(pshufhw){ XMM r = *s; for (int i = 0; i < 4; i++) r.w[4+i] = s->w[4 + ((imm >> (2*i)) & 3)]; *d = r; }
OP(pshufb){ (void)imm; XMM r; for (int i = 0; i < 16; i++) r.b[i] = (s->b[i] & 0x80) ? 0 : d->b[s->b[i] & 15]; *d = r; }
OP(palignr){ u8 t[32]; memcpy(t, s->b, 16); memcpy(t + 16, d->b, 16); XMM r; for (int i = 0; i < 16; i++){ int k = i + imm; r.b[i] = k < 32 ? t[k] : 0; } *d = r; }

/* desplazamientos: s==NULL -> cuenta inmediata */
static inline u64 sse_cnt(const XMM *s, int imm){ return s ? s->q[0] : (u64)imm; }
OP(psrldq){ (void)s; int k = imm > 16 ? 16 : imm; XMM r; memset(&r, 0, 16); memcpy(r.b, d->b + k, 16 - k); *d = r; }
OP(pslldq){ (void)s; int k = imm > 16 ? 16 : imm; XMM r; memset(&r, 0, 16); memcpy(r.b + k, d->b, 16 - k); *d = r; }
OP(psrlw){ u64 k = sse_cnt(s, imm); for (int i = 0; i < 8; i++) d->w[i] = k > 15 ? 0 : d->w[i] >> k; }
OP(psllw){ u64 k = sse_cnt(s, imm); for (int i = 0; i < 8; i++) d->w[i] = k > 15 ? 0 : (u16)(d->w[i] << k); }
OP(psrld){ u64 k = sse_cnt(s, imm); for (int i = 0; i < 4; i++) d->u[i] = k > 31 ? 0 : d->u[i] >> k; }
OP(pslld){ u64 k = sse_cnt(s, imm); for (int i = 0; i < 4; i++) d->u[i] = k > 31 ? 0 : d->u[i] << k; }
OP(psrlq){ u64 k = sse_cnt(s, imm); for (int i = 0; i < 2; i++) d->q[i] = k > 63 ? 0 : d->q[i] >> k; }
OP(psllq){ u64 k = sse_cnt(s, imm); for (int i = 0; i < 2; i++) d->q[i] = k > 63 ? 0 : d->q[i] << k; }
OP(psraw){ u64 k = sse_cnt(s, imm); if (k > 15) k = 15; for (int i = 0; i < 8; i++) d->w[i] = (u16)((s16)d->w[i] >> k); }
OP(psrad){ u64 k = sse_cnt(s, imm); if (k > 31) k = 31; for (int i = 0; i < 4; i++) d->u[i] = (u32)((s32)d->u[i] >> k); }

#define UNPCK(name, T, F, N, hi) OP(name){ (void)imm; XMM r; T *o = (T *)r.F; const T *a = (const T *)d->F, *b = (const T *)s->F; \
    for (int i = 0; i < N/2; i++){ o[2*i] = a[i + (hi ? N/2 : 0)]; o[2*i+1] = b[i + (hi ? N/2 : 0)]; } *d = r; }
UNPCK(punpcklbw, u8, b, 16, 0)
UNPCK(punpcklwd, u16, w, 8, 0)
UNPCK(punpckldq, u32, u, 4, 0)
UNPCK(punpcklqdq, u64, q, 2, 0)
UNPCK(punpckhbw, u8, b, 16, 1)
UNPCK(punpckhwd, u16, w, 8, 1)
UNPCK(punpckhdq, u32, u, 4, 1)
UNPCK(punpckhqdq, u64, q, 2, 1)

OP(packuswb){ (void)imm; XMM r; for (int i = 0; i < 8; i++){ r.b[i] = (u8)sse_clampi((s16)d->w[i], 0, 255); r.b[8+i] = (u8)sse_clampi((s16)s->w[i], 0, 255); } *d = r; }
OP(packsswb){ (void)imm; XMM r; for (int i = 0; i < 8; i++){ r.b[i] = (u8)sse_clampi((s16)d->w[i], -128, 127); r.b[8+i] = (u8)sse_clampi((s16)s->w[i], -128, 127); } *d = r; }
OP(packssdw){ (void)imm; XMM r; for (int i = 0; i < 4; i++){ r.w[i] = (u16)sse_clampi((s32)d->u[i], -32768, 32767); r.w[4+i] = (u16)sse_clampi((s32)s->u[i], -32768, 32767); } *d = r; }
