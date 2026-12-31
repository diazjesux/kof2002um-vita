/* sw.c - dibujador por software de Direct3D 9 (solo para pruebas en PC y capturas).
 * Implementa la tuberia fija: vertices transformados o pretransformados, etapas de textura,
 * prueba alfa, mezcla y buffer Z. En la Vita esto se reemplaza por vitaGL.
 */
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include "host.h"
#include "d3d9_int.h"
#include "shader.h"
#include "plat.h"
static void ps_run(const float *diff, const float *spec, const float uv[8][4], float out[4]);

typedef struct { float x, y, z, w; float c[4], s[4]; float t[8][4]; } Vtx;

static float *zbuf; static u32 zbuf_w, zbuf_h;
int SW_FRAME;
#define frame_no SW_FRAME
static int shot_every, max_frames;

void sw_init(void){
    for (int i = 0; i < 256; i++) S.rs[i] = 0;
    S.rs[7] = 1; S.rs[14] = 1; S.rs[23] = 4; S.rs[19] = 2; S.rs[20] = 1; S.rs[171] = 1; S.rs[25] = 8;
    S.rs[22] = 3; S.rs[168] = 0xF; S.rs[60] = 0xFFFFFFFF; S.rs[137] = 1; S.rs[9] = 2;
    for (int i = 0; i < 8; i++){
        S.tss[i][1] = i ? 1 : 4; S.tss[i][2] = 2; S.tss[i][3] = 1;
        S.tss[i][4] = i ? 1 : 2; S.tss[i][5] = 2; S.tss[i][6] = 1; S.tss[i][11] = i;
        S.ss[i][1] = 1; S.ss[i][2] = 1; S.ss[i][3] = 1; S.ss[i][5] = 1; S.ss[i][6] = 1;
    }
    for (int i = 0; i < 16; i += 5) S.world[i] = S.view[i] = S.proj[i] = 1;
    zbuf_w = S.bb_w; zbuf_h = S.bb_h;
    zbuf = malloc(sizeof(float) * zbuf_w * zbuf_h);
    for (u32 i = 0; i < zbuf_w * zbuf_h; i++) zbuf[i] = 1.0f;
    const char *e = getenv("KOF_SHOT"); shot_every = e ? atoi(e) : 0;
    e = getenv("KOF_FRAMES"); max_frames = e ? atoi(e) : 0;
#ifndef __vita__
    mkdir("frames", 0755);
#endif
}

static D3DObj *cur_rt(void){ return &OBJ[S.rt ? S.rt : S.backbuffer]; }

/* ---------------- decodificacion de texturas a ARGB ---------------- */
static u32 rgb565(u16 c){ u32 r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31; return 0xFF000000u | ((r * 255 / 31) << 16) | ((g * 255 / 63) << 8) | (b * 255 / 31); }
static void dxt_block(const u8 *b, u32 f, u32 out[16]){
    const u8 *cb = b;
    u8 alpha[16];
    if (f == FMT_DXT3 || f == 0x32545844u){
        for (int i = 0; i < 16; i++){ u8 v = (b[i / 2] >> ((i & 1) * 4)) & 15; alpha[i] = v * 17; }
        cb = b + 8;
    } else if (f == FMT_DXT5 || f == 0x34545844u){
        u8 a0 = b[0], a1 = b[1], tab[8]; tab[0] = a0; tab[1] = a1;
        if (a0 > a1) for (int i = 2; i < 8; i++) tab[i] = ((8 - i) * a0 + (i - 1) * a1) / 7;
        else { for (int i = 2; i < 6; i++) tab[i] = ((6 - i) * a0 + (i - 1) * a1) / 5; tab[6] = 0; tab[7] = 255; }
        u64 bits = 0; for (int i = 0; i < 6; i++) bits |= (u64)b[2 + i] << (8 * i);
        for (int i = 0; i < 16; i++) alpha[i] = tab[(bits >> (3 * i)) & 7];
        cb = b + 8;
    } else memset(alpha, 255, 16);
    u16 c0 = cb[0] | (cb[1] << 8), c1 = cb[2] | (cb[3] << 8);
    u32 p[4]; p[0] = rgb565(c0); p[1] = rgb565(c1);
    #define MIX(a, b, wa, wb, d) ((((((a) >> 16) & 255) * wa + (((b) >> 16) & 255) * wb) / d) << 16 | (((((a) >> 8) & 255) * wa + (((b) >> 8) & 255) * wb) / d) << 8 | ((((a) & 255) * wa + ((b) & 255) * wb) / d))
    if (c0 > c1 || f != FMT_DXT1){ p[2] = 0xFF000000u | MIX(p[0], p[1], 2, 1, 3); p[3] = 0xFF000000u | MIX(p[0], p[1], 1, 2, 3); }
    else { p[2] = 0xFF000000u | MIX(p[0], p[1], 1, 1, 2); p[3] = 0; }
    u32 idx = cb[4] | (cb[5] << 8) | (cb[6] << 16) | ((u32)cb[7] << 24);
    for (int i = 0; i < 16; i++){
        u32 c = p[(idx >> (2 * i)) & 3];
        if (f != FMT_DXT1) c = (c & 0xFFFFFF) | ((u32)alpha[i] << 24);
        out[i] = c;
    }
}
static u32 *tex_argb(D3DObj *t){
    if (t->type == 3 && t->parent) t = &OBJ[t->parent];
    if (t->cache && t->cache_dirty_seen == t->dirty) return t->cache;
    u32 w = t->lvl[0].w, h = t->lvl[0].h, pitch = t->lvl[0].pitch, f = t->format;
    if (!t->cache || t->cache_w != w || t->cache_h != h){ free(t->cache); t->cache = malloc(4 * w * h); t->cache_w = w; t->cache_h = h; }
    const u8 *src = MEM + t->lvl[0].mem;
    u32 *d = t->cache;
    if (fmt_is_dxt(f)){
        for (u32 by = 0; by < (h + 3) / 4; by++) for (u32 bx = 0; bx < (w + 3) / 4; bx++){
            u32 blk[16];
            dxt_block(src + by * pitch + bx * (f == FMT_DXT1 ? 8 : 16), f, blk);
            for (int i = 0; i < 16; i++){ u32 x = bx * 4 + (i & 3), y = by * 4 + i / 4; if (x < w && y < h) d[y * w + x] = blk[i]; }
        }
    } else for (u32 y = 0; y < h; y++){
        const u8 *r = src + y * pitch;
        for (u32 x = 0; x < w; x++){
            u32 c;
            switch (f){
                case 21: case 32: { u32 v; memcpy(&v, r + 4 * x, 4); c = f == 21 ? v : ((v & 0xFF00FF00u) | ((v >> 16) & 255) | ((v & 255) << 16)); break; }
                case 22: { u32 v; memcpy(&v, r + 4 * x, 4); c = v | 0xFF000000u; break; }
                case 23: { u16 v; memcpy(&v, r + 2 * x, 2); c = rgb565(v); break; }
                case 24: case 25: { u16 v; memcpy(&v, r + 2 * x, 2); u32 R = (v >> 10) & 31, G = (v >> 5) & 31, B = v & 31;
                    c = ((f == 24 || (v & 0x8000)) ? 0xFF000000u : 0) | ((R * 255 / 31) << 16) | ((G * 255 / 31) << 8) | (B * 255 / 31); break; }
                case 26: { u16 v; memcpy(&v, r + 2 * x, 2); c = ((u32)((v >> 12) & 15) * 17 << 24) | ((u32)((v >> 8) & 15) * 17 << 16) | ((u32)((v >> 4) & 15) * 17 << 8) | ((v & 15) * 17); break; }
                case 28: c = (u32)r[x] << 24 | 0xFFFFFF; break;
                case 50: c = 0xFF000000u | r[x] * 0x010101u; break;
                case 51: c = (u32)r[2 * x + 1] << 24 | r[2 * x] * 0x010101u; break;
                default: c = 0xFFFF00FFu; break;
            }
            d[y * w + x] = c;
        }
    }
    t->cache_dirty_seen = t->dirty;
    return d;
}
void sw_free_obj(D3DObj *o){ free(o->cache); o->cache = NULL; }

/* ---------------- muestreo ---------------- */
static inline int addr(int i, int n, u32 mode){
    if (mode == 3 || mode == 4){ return i < 0 ? 0 : i >= n ? n - 1 : i; }
    if (mode == 2){ int p = ((i % (2 * n)) + 2 * n) % (2 * n); return p < n ? p : 2 * n - 1 - p; }
    return ((i % n) + n) % n;
}
/* lectura directa de un texel (sin copia decodificada) para los formatos comunes */
static int pal_dbg = -1;
typedef struct { const u8 *base; u32 pitch, fmt; const u32 *cache; int w, h; } TexView;
static inline u32 texel(const TexView *tv, int x, int y){
    if (tv->cache) return tv->cache[y * tv->w + x];
    const u8 *r = tv->base + y * tv->pitch;
    switch (tv->fmt){
        case 50: return 0xFF000000u | r[x] * 0x010101u;
        case 22: { u32 v; memcpy(&v, r + 4 * x, 4); return v | 0xFF000000u; }
        default: { u32 v; memcpy(&v, r + 4 * x, 4); return v; }     /* 21 */
    }
}
static int tex_view(int stage, TexView *tv){
    D3DObj *t = S.tex[stage] ? &OBJ[S.tex[stage]] : NULL;
    if (!t || !t->lvl[0].mem) return 0;
    D3DObj *b = (t->type == 3 && t->parent) ? &OBJ[t->parent] : t;
    tv->fmt = b->format; tv->w = (int)b->lvl[0].w; tv->h = (int)b->lvl[0].h;
    if (pal_dbg > 0 && stage == 1){ static u8 seen[65536]; int id = (int)(b - OBJ); if (id < 65536 && !seen[id]){ seen[id] = 1;
        host_log("[paltex] ps#%d id=%d fmt=%u %ux%u usage=%x tipo=%d\n", S.ps, id, b->format, b->lvl[0].w, b->lvl[0].h, b->usage, t->type); } }
    tv->base = MEM + b->lvl[0].mem; tv->pitch = b->lvl[0].pitch; tv->cache = NULL;
    static int swc = -1; if (swc < 0) swc = getenv("KOF_SWCACHE") != NULL;
    if (swc || !(tv->fmt == 50 || tv->fmt == 21 || tv->fmt == 22)){ tv->cache = tex_argb(t); tv->w = (int)b->cache_w; tv->h = (int)b->cache_h; }
    return 1;
}
static int pal_w, pal_h; static long pal_hu[21], pal_hv[21], pal_n;
void pal_report(void){
    if (!pal_dbg || !pal_n) return;
    char b[600]; int n = sprintf(b, "[pal] %dx%d n=%ld u:", pal_w, pal_h, pal_n);
    for (int i = 0; i < 20; i++) n += sprintf(b + n, " %ld", pal_hu[i]);
    n += sprintf(b + n, " | v:"); for (int i = 0; i < 20; i++) n += sprintf(b + n, " %ld", pal_hv[i]);
    host_log("%s\n", b); memset(pal_hu, 0, sizeof pal_hu); memset(pal_hv, 0, sizeof pal_hv); pal_n = 0;
}
static void sample(int stage, float u, float v, float out[4]){
    TexView tv;
    if (pal_dbg < 0) pal_dbg = getenv("KOF_PALDBG") != NULL;
    if (!tex_view(stage, &tv)){ out[0] = out[1] = out[2] = out[3] = 1; return; }
    int w = tv.w, h = tv.h;
    u32 am = S.ss[stage][1], bm = S.ss[stage][2];
    int lin = S.ss[stage][5] == 2 || S.ss[stage][6] == 2;
    if (!lin){
        { static int sh = -999; if (sh == -999){ const char *e = getenv("KOF_PALSHIFT"); sh = e ? atoi(e) : 0; }
          if (sh && stage == 1 && w == 256 && h == 1) u += sh / 256.0f; }
        if (stage == 1 && pal_dbg){ float fu = u * w - floorf(u * w), fv = v * h - floorf(v * h);
            pal_hu[(int)(fu * 20)]++; pal_hv[(int)(fv * 20)]++; pal_w = w; pal_h = h; pal_n++; }
        int x = addr((int)floorf(u * w), w, am), y = addr((int)floorf(v * h), h, bm);
        u32 c = texel(&tv, x, y);
        out[0] = ((c >> 16) & 255) / 255.f; out[1] = ((c >> 8) & 255) / 255.f; out[2] = (c & 255) / 255.f; out[3] = (c >> 24) / 255.f;
        return;
    }
    float fx = u * w - 0.5f, fy = v * h - 0.5f;
    int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
    float ax = fx - x0, ay = fy - y0;
    int xa = addr(x0, w, am), xb = addr(x0 + 1, w, am), ya = addr(y0, h, bm), yb = addr(y0 + 1, h, bm);
    u32 c[4] = { texel(&tv, xa, ya), texel(&tv, xb, ya), texel(&tv, xa, yb), texel(&tv, xb, yb) };
    float wt[4] = { (1 - ax) * (1 - ay), ax * (1 - ay), (1 - ax) * ay, ax * ay };
    for (int k = 0; k < 4; k++){
        int sh = k == 0 ? 16 : k == 1 ? 8 : k == 2 ? 0 : 24;
        float a = 0;
        for (int j = 0; j < 4; j++) a += wt[j] * ((c[j] >> sh) & 255);
        out[k] = a / 255.f;
    }
}

/* ---------------- etapas de textura (tuberia fija) ---------------- */
static void arg_val(u32 a, const float *diff, const float *spec, const float *cur, const float *tex, const float *temp, float out[4]){
    const float *src;
    float tf[4];
    switch (a & 7){
        case 0: src = diff; break;
        case 1: src = cur; break;
        case 2: src = tex; break;
        case 3: { u32 c = S.rs[60]; tf[0] = ((c >> 16) & 255) / 255.f; tf[1] = ((c >> 8) & 255) / 255.f; tf[2] = (c & 255) / 255.f; tf[3] = (c >> 24) / 255.f; src = tf; break; }
        case 4: src = spec; break;
        case 5: src = temp; break;
        default: src = diff; break;
    }
    for (int i = 0; i < 4; i++) out[i] = src[i];
    if (a & 0x20) out[0] = out[1] = out[2] = out[3];
    if (a & 0x10) for (int i = 0; i < 4; i++) out[i] = 1 - out[i];
}
static float op1(u32 op, float a1, float a2, float a0, const float *diff, const float *tex, const float *cur, float fa){
    switch (op){
        case 2: return a1;
        case 3: return a2;
        case 4: return a1 * a2;
        case 5: return 2 * a1 * a2;
        case 6: return 4 * a1 * a2;
        case 7: return a1 + a2;
        case 8: return a1 + a2 - 0.5f;
        case 9: return 2 * (a1 + a2 - 0.5f);
        case 10: return a1 - a2;
        case 11: return a1 + a2 - a1 * a2;
        case 12: return a1 * diff[3] + a2 * (1 - diff[3]);
        case 13: return a1 * tex[3] + a2 * (1 - tex[3]);
        case 14: return a1 * fa + a2 * (1 - fa);
        case 15: return a1 + a2 * (1 - tex[3]);
        case 16: return a1 * cur[3] + a2 * (1 - cur[3]);
        case 25: return a0 + a1 * a2;
        case 26: return a0 * a1 + (1 - a0) * a2;
        default: return a1;
    }
}
static void shade(const float *diff, const float *spec, const float uv[8][4], float out[4]){
    float cur[4] = { diff[0], diff[1], diff[2], diff[3] }, temp[4] = { 0, 0, 0, 0 };
    float fa = (S.rs[60] >> 24) / 255.f;
    for (int st = 0; st < 8; st++){
        u32 cop = S.tss[st][1];
        if (cop == 1) break;
        u32 ti = S.tss[st][11] & 7;
        float tex[4];
        sample(st, uv[ti][0], uv[ti][1], tex);
        float c1[4], c2[4], c0[4], a1[4], a2[4], a0[4], res[4];
        arg_val(S.tss[st][2], diff, spec, cur, tex, temp, c1);
        arg_val(S.tss[st][3], diff, spec, cur, tex, temp, c2);
        arg_val(S.tss[st][26], diff, spec, cur, tex, temp, c0);
        for (int i = 0; i < 3; i++) res[i] = op1(cop, c1[i], c2[i], c0[i], diff, tex, cur, fa);
        u32 aop = S.tss[st][4];
        if (aop == 1) res[3] = cur[3];
        else {
            arg_val(S.tss[st][5], diff, spec, cur, tex, temp, a1);
            arg_val(S.tss[st][6], diff, spec, cur, tex, temp, a2);
            arg_val(S.tss[st][27], diff, spec, cur, tex, temp, a0);
            res[3] = op1(aop, a1[3], a2[3], a0[3], diff, tex, cur, fa);
        }
        for (int i = 0; i < 4; i++){ float v = res[i]; res[i] = v < 0 ? 0 : v > 1 ? 1 : v; }
        if (S.tss[st][28] == 5) memcpy(temp, res, sizeof res); else memcpy(cur, res, sizeof res);
    }
    if (S.rs[29]) for (int i = 0; i < 3; i++){ float v = cur[i] + spec[i]; cur[i] = v > 1 ? 1 : v; }   /* SPECULARENABLE */
    memcpy(out, cur, sizeof cur);
}

/* ---------------- mezcla y escritura ---------------- */
static float bf(u32 f, const float *s, const float *d, int i){
    switch (f){
        case 1: return 0; case 2: return 1;
        case 3: return s[i]; case 4: return 1 - s[i];
        case 5: return s[3]; case 6: return 1 - s[3];
        case 7: return d[3]; case 8: return 1 - d[3];
        case 9: return d[i]; case 10: return 1 - d[i];
        case 11: { float a = s[3] < 1 - d[3] ? s[3] : 1 - d[3]; return i == 3 ? 1 : a; }
        case 14: { u32 c = S.rs[193]; float v[4] = { ((c >> 16) & 255) / 255.f, ((c >> 8) & 255) / 255.f, (c & 255) / 255.f, (c >> 24) / 255.f }; return v[i]; }
        default: return 1;
    }
}
static int alpha_test(float a){
    if (!S.rs[15]) return 1;
    u32 ref = S.rs[24] & 255, v = (u32)(a * 255 + 0.5f);
    switch (S.rs[25]){
        case 1: return 0; case 2: return v < ref; case 3: return v == ref; case 4: return v <= ref;
        case 5: return v > ref; case 6: return v != ref; case 7: return v >= ref; default: return 1;
    }
}
static int ztest(float z, float d){
    switch (S.rs[23]){
        case 1: return 0; case 2: return z < d; case 3: return z == d; case 4: return z <= d;
        case 5: return z > d; case 6: return z != d; case 7: return z >= d; default: return 1;
    }
}
static void put_pixel(u8 *row, int x, const float *src, float z, float *zp){
    if (!alpha_test(src[3])) return;
    if (zp && S.rs[7]){ if (!ztest(z, *zp)) return; if (S.rs[14]) *zp = z; }
    u32 *p = (u32 *)(row + 4 * x);
    u32 dc = *p;
    float d[4] = { ((dc >> 16) & 255) / 255.f, ((dc >> 8) & 255) / 255.f, (dc & 255) / 255.f, (dc >> 24) / 255.f };
    float o[4];
    if (S.rs[27]){
        u32 sb = S.rs[19], db = S.rs[20], op = S.rs[171];
        for (int i = 0; i < 4; i++){
            float a = src[i] * bf(sb, src, d, i), b = d[i] * bf(db, src, d, i), r;
            switch (op){ case 2: r = a - b; break; case 3: r = b - a; break; case 4: r = src[i] < d[i] ? src[i] : d[i]; break;
                         case 5: r = src[i] > d[i] ? src[i] : d[i]; break; default: r = a + b; }
            o[i] = r < 0 ? 0 : r > 1 ? 1 : r;
        }
    } else memcpy(o, src, sizeof o);
    u32 m = S.rs[168];
    u32 nc = ((u32)(o[3] * 255 + .5f) << 24) | ((u32)(o[0] * 255 + .5f) << 16) | ((u32)(o[1] * 255 + .5f) << 8) | (u32)(o[2] * 255 + .5f);
    u32 wm = (m & 1 ? 0xFF0000u : 0) | (m & 2 ? 0xFF00u : 0) | (m & 4 ? 0xFFu : 0) | (m & 8 ? 0xFF000000u : 0);
    *p = (dc & ~wm) | (nc & wm);
}

/* ---------------- rasterizador de triangulos ---------------- */
static void raster_tri(const Vtx *a, const Vtx *b, const Vtx *c, int ntex){
    D3DObj *rt = cur_rt();
    int W = (int)rt->w, H = (int)rt->h;
    float area = (b->x - a->x) * (c->y - a->y) - (b->y - a->y) * (c->x - a->x);
    if (area == 0) return;
    int x0 = (int)ceilf(fminf(a->x, fminf(b->x, c->x))), x1 = (int)floorf(fmaxf(a->x, fmaxf(b->x, c->x)));
    int y0 = (int)ceilf(fminf(a->y, fminf(b->y, c->y))), y1 = (int)floorf(fmaxf(a->y, fmaxf(b->y, c->y)));
    int cx0 = (int)S.vp.x, cy0 = (int)S.vp.y, cx1 = (int)(S.vp.x + S.vp.w) - 1, cy1 = (int)(S.vp.y + S.vp.h) - 1;
    if (S.rs[174]){ if (S.scissor[0] > cx0) cx0 = S.scissor[0]; if (S.scissor[1] > cy0) cy0 = S.scissor[1];
                    if (S.scissor[2] - 1 < cx1) cx1 = S.scissor[2] - 1; if (S.scissor[3] - 1 < cy1) cy1 = S.scissor[3] - 1; }
    if (cx1 > W - 1) cx1 = W - 1; if (cy1 > H - 1) cy1 = H - 1; if (cx0 < 0) cx0 = 0; if (cy0 < 0) cy0 = 0;
    if (x0 < cx0) x0 = cx0; if (y0 < cy0) y0 = cy0; if (x1 > cx1) x1 = cx1; if (y1 > cy1) y1 = cy1;
    if (x0 > x1 || y0 > y1) return;
    float inv = 1.0f / area;
    u8 *base = MEM + rt->lvl[0].mem;
    u32 pitch = rt->lvl[0].pitch;
    int usez = (rt - OBJ) == S.backbuffer && zbuf;
    int gouraud = S.rs[9] != 1;
    for (int y = y0; y <= y1; y++){
        u8 *row = base + y * pitch;
        for (int x = x0; x <= x1; x++){
            float px = (float)x, py = (float)y;
            float w0 = ((b->x - px) * (c->y - py) - (b->y - py) * (c->x - px)) * inv;
            float w1 = ((c->x - px) * (a->y - py) - (c->y - py) * (a->x - px)) * inv;
            float w2 = 1 - w0 - w1;
            if (w0 < 0 || w1 < 0 || w2 < 0){
                /* regla arriba-izquierda simplificada: aceptar bordes exactos */
                if (w0 < -1e-5f || w1 < -1e-5f || w2 < -1e-5f) continue;
            }
            float p0 = w0 * a->w, p1 = w1 * b->w, p2 = w2 * c->w, ps = p0 + p1 + p2;
            if (ps == 0) continue;
            p0 /= ps; p1 /= ps; p2 /= ps;
            float diff[4], spec[4], uv[8][4];
            for (int i = 0; i < 4; i++){
                diff[i] = gouraud ? p0 * a->c[i] + p1 * b->c[i] + p2 * c->c[i] : c->c[i];
                spec[i] = gouraud ? p0 * a->s[i] + p1 * b->s[i] + p2 * c->s[i] : c->s[i];
            }
            for (int t = 0; t < ntex; t++) for (int k = 0; k < 4; k++) uv[t][k] = p0 * a->t[t][k] + p1 * b->t[t][k] + p2 * c->t[t][k];
            for (int t = ntex; t < 8; t++) uv[t][0] = uv[t][1] = uv[t][2] = uv[t][3] = 0;
            float col[4];
            if (S.ps){ ps_run(diff, spec, uv, col); if (col[3] < 0) continue; }
            else shade(diff, spec, uv, col);
            float z = w0 * a->z + w1 * b->z + w2 * c->z;
            put_pixel(row, x, col, z, usez ? &zbuf[y * zbuf_w + x] : NULL);
        }
    }
}

/* ---------------- lectura de vertices ---------------- */
static void unpack_color(u32 c, float *o){ o[0] = ((c >> 16) & 255) / 255.f; o[1] = ((c >> 8) & 255) / 255.f; o[2] = (c & 255) / 255.f; o[3] = (c >> 24) / 255.f; }
static int pretransformed;
static int vtx_ntex;

static void mat_mul_vec(const float *m, const float *v, float *o){
    for (int i = 0; i < 4; i++) o[i] = v[0] * m[0 * 4 + i] + v[1] * m[1 * 4 + i] + v[2] * m[2 * 4 + i] + v[3] * m[3 * 4 + i];
}
static float attr[14][8][4];     /* [usage][indice] del vertice actual (para shaders) */

/* ---------------- shaders ---------------- */
static const float *vs_const(int i, ShCtx *x){ const Shader *s = x->sh; return (i < 256 && s->hasdef[i]) ? s->defc[i] : S.vsc[i & 255]; }
static const float *ps_const(int i, ShCtx *x){ const Shader *s = x->sh; return (i < 256 && s->hasdef[i]) ? s->defc[i] : S.psc[i & 31]; }
static void sample(int stage, float u, float v, float out[4]);
static void ps_tex(int sampler, float u, float v, float out[4], ShCtx *x){ (void)x; sample(sampler & 7, u, v, out); }
static Shader *get_shader(int id){
    D3DObj *o = &OBJ[id];
    if (!o->sh) o->sh = shader_parse(o->shader);
    return o->sh;
}
static void clip_to_screen(Vtx *v, const float *p){
    float w = p[3] != 0 ? p[3] : 1e-6f;
    v->x = S.vp.x + (p[0] / w + 1) * 0.5f * S.vp.w;
    v->y = S.vp.y + (1 - p[1] / w) * 0.5f * S.vp.h;
    v->z = S.vp.minz + p[2] / w * (S.vp.maxz - S.vp.minz);
    v->w = w > 0 ? 1.0f / w : -1;
}
static void vs_run(Vtx *v){
    Shader *s = get_shader(S.vs);
    ShCtx x; memset(&x, 0, sizeof x);
    x.sh = s; x.c = vs_const;
    for (int i = 0; i < s->ndcl; i++){
        ShDcl *d = &s->dcl[i];
        if (d->type == 1 && d->usage < 14 && d->uindex < 8){
            memcpy(x.v[d->idx & 15], attr[d->usage][d->uindex], 16);
            if (d->usage == 10 && !S.decl && d->uindex == 0 && !(S.fvf & 0x40)) for (int k = 0; k < 4; k++) x.v[d->idx & 15][k] = 1;
        }
    }
    shader_run(s, &x);
    float pos[4] = { x.opos[0], x.opos[1], x.opos[2], x.opos[3] };
    memset(v->c, 0, 16); memset(v->s, 0, 16);
    if (s->major >= 3){
        for (int i = 0; i < s->ndcl; i++){
            ShDcl *d = &s->dcl[i];
            if (d->type != 6) continue;
            float *o = x.o[d->idx & 15];
            if (d->usage == 0) memcpy(pos, o, 16);
            else if (d->usage == 10) memcpy(d->uindex ? v->s : v->c, o, 16);
            else if (d->usage == 5 && d->uindex < 8) memcpy(v->t[d->uindex], o, 16);
        }
    } else {
        memcpy(v->c, x.od[0], 16); memcpy(v->s, x.od[1], 16);
        for (int t = 0; t < 8; t++) memcpy(v->t[t], x.o[t], 16);
    }
    vtx_ntex = 8;
    clip_to_screen(v, pos);
}
static void ps_run(const float *diff, const float *spec, const float uv[8][4], float out[4]){
    Shader *s = get_shader(S.ps);
    ShCtx x; memset(&x, 0, sizeof x);
    x.sh = s; x.ps = 1; x.c = ps_const; x.tex = ps_tex;
    if (s->major >= 3){
        for (int i = 0; i < s->ndcl; i++){
            ShDcl *d = &s->dcl[i];
            if (d->type != 1) continue;
            float *dst = x.v[d->idx & 15];
            if (d->usage == 10) memcpy(dst, d->uindex ? spec : diff, 16);
            else if (d->usage == 5 && d->uindex < 8) memcpy(dst, uv[d->uindex], 16);
        }
    } else {
        memcpy(x.v[0], diff, 16); memcpy(x.v[1], spec, 16);
        for (int t = 0; t < 8; t++) memcpy(x.t[t], uv[t], 16);
    }
    shader_run(s, &x);
    if (x.killed){ out[3] = -1; return; }
    for (int k = 0; k < 4; k++){ float v = x.oc[k]; out[k] = v < 0 ? 0 : v > 1 ? 1 : v; }
}
static void fetch(u32 addr, Vtx *v){
    memset(v, 0, sizeof *v);
    v->c[0] = v->c[1] = v->c[2] = v->c[3] = 1;
    float pos[4] = { 0, 0, 0, 1 };
    memset(attr, 0, sizeof attr);
    if (S.decl){
        D3DObj *d = &OBJ[S.decl];
        pretransformed = 0; vtx_ntex = 0;
        for (int i = 0; i < d->ndecl; i++){
            DeclElem *e = &d->decl[i];
            if (e->stream != 0) continue;
            u32 a = addr + e->offset;
            float f[4] = { 0, 0, 0, 1 };
            switch (e->type){
                case 0: f[0] = RDF32(a); break;
                case 1: f[0] = RDF32(a); f[1] = RDF32(a + 4); break;
                case 2: for (int k = 0; k < 3; k++) f[k] = RDF32(a + 4 * k); break;
                case 3: for (int k = 0; k < 4; k++) f[k] = RDF32(a + 4 * k); break;
                case 4: unpack_color(RD32(a), f); break;
                case 5: for (int k = 0; k < 4; k++) f[k] = RD8(a + k); break;
                case 6: f[0] = (s16)RD16(a); f[1] = (s16)RD16(a + 2); break;
                case 7: for (int k = 0; k < 4; k++) f[k] = (s16)RD16(a + 2 * k); break;
                case 8: for (int k = 0; k < 4; k++) f[k] = RD8(a + k) / 255.f; break;
                default: break;
            }
            if (e->usage < 14 && e->index < 8) memcpy(attr[e->usage][e->index], f, 16);
            switch (e->usage){
                case 0: memcpy(pos, f, 12); if (e->type == 3) pos[3] = f[3]; break;
                case 9: memcpy(pos, f, 16); pretransformed = 1; break;
                case 10: memcpy(e->index ? v->s : v->c, f, 16); break;
                case 5: if (e->index < 8){ memcpy(v->t[e->index], f, 16); if (e->index + 1 > vtx_ntex) vtx_ntex = e->index + 1; } break;
            }
        }
    } else {
        u32 fvf = S.fvf, a = addr;
        u32 p = fvf & 0x400E;
        pretransformed = p == 4;
        pos[0] = RDF32(a); pos[1] = RDF32(a + 4); pos[2] = RDF32(a + 8);
        if (p == 4){ pos[3] = RDF32(a + 12); a += 16; }
        else { a += 12; if (p >= 6 && p <= 0xE) a += 4 * ((p - 4) / 2); }
        if (fvf & 0x10) a += 12;
        if (fvf & 0x20) a += 4;
        if (fvf & 0x40){ unpack_color(RD32(a), v->c); a += 4; }
        if (fvf & 0x80){ unpack_color(RD32(a), v->s); a += 4; }
        int nt = (fvf >> 8) & 15;
        vtx_ntex = nt;
        for (int t = 0; t < nt; t++){
            u32 fmt = (fvf >> (16 + 2 * t)) & 3;
            int n = fmt == 0 ? 2 : fmt == 1 ? 3 : fmt == 2 ? 4 : 1;
            for (int k = 0; k < n; k++) v->t[t][k] = RDF32(a + 4 * k);
            a += 4 * n;
        }
    }
    if (!S.decl){
        memcpy(attr[pretransformed ? 9 : 0][0], pos, 16);
        memcpy(attr[10][0], v->c, 16); memcpy(attr[10][1], v->s, 16);
        for (int t = 0; t < 8; t++) memcpy(attr[5][t], v->t[t], 16);
    }
    if (S.vs){ vs_run(v); return; }
    if (pretransformed){
        v->x = pos[0]; v->y = pos[1]; v->z = pos[2]; v->w = pos[3] != 0 ? pos[3] : 1;
    } else {
        float t1[4], t2[4], t3[4];
        mat_mul_vec(S.world, pos, t1); mat_mul_vec(S.view, t1, t2); mat_mul_vec(S.proj, t2, t3);
        float w = t3[3] != 0 ? t3[3] : 1e-6f;
        float nx = t3[0] / w, ny = t3[1] / w, nz = t3[2] / w;
        v->x = S.vp.x + (nx + 1) * 0.5f * S.vp.w - 0.0f;
        v->y = S.vp.y + (1 - ny) * 0.5f * S.vp.h - 0.0f;
        v->z = S.vp.minz + nz * (S.vp.maxz - S.vp.minz);
        v->w = 1.0f / w;
        if (w < 0) v->w = -1;
    }
}
static int stride_of_fvf(void){
    if (S.decl){ return S.vb_stride; }
    u32 fvf = S.fvf, n = 0, p = fvf & 0x400E;
    n += p == 4 ? 16 : 12; if (p >= 6 && p <= 0xE) n += 4 * ((p - 4) / 2);
    if (fvf & 0x10) n += 12; if (fvf & 0x20) n += 4; if (fvf & 0x40) n += 4; if (fvf & 0x80) n += 4;
    for (u32 t = 0; t < ((fvf >> 8) & 15); t++){ u32 f = (fvf >> (16 + 2 * t)) & 3; n += 4 * (f == 0 ? 2 : f == 1 ? 3 : f == 2 ? 4 : 1); }
    return (int)n;
}


/* ---------------- perfil de uso (solo PC, KOF_PROF=1) ---------------- */
#define NPROF 512
static char prof_key[NPROF][320]; static int prof_cnt[NPROF], nprof, prof_on = -1;
void prof_hit(const char *k){
    if (prof_on < 0) prof_on = getenv("KOF_PROF") != NULL;
    if (!prof_on) return;
    for (int i = 0; i < nprof; i++) if (!strcmp(prof_key[i], k)){ prof_cnt[i]++; return; }
    if (nprof < NPROF){ strncpy(prof_key[nprof], k, 319); prof_cnt[nprof++] = 1; }
}
void prof_dump(void){
    if (prof_on <= 0) return;
    for (int pass = 0; pass < nprof; pass++){
        int b = -1; for (int i = 0; i < nprof; i++) if (prof_cnt[i] > 0 && (b < 0 || prof_cnt[i] > prof_cnt[b])) b = i;
        if (b < 0) break;
        host_log("[prof] %7d  %s\n", prof_cnt[b], prof_key[b]); prof_cnt[b] = -prof_cnt[b];
    }
}
static void prof_draw(u32 prim, int indexed, u32 ifmt, u32 stride){
    if (prof_on == 0) return;
    char k[320], d[96] = "";
    if (S.decl){ D3DObj *o = &OBJ[S.decl]; for (int i = 0; i < o->ndecl && strlen(d) < 80; i++){ char e[16]; snprintf(e, sizeof e, "%d/%d:%d,", o->decl[i].usage, o->decl[i].index, o->decl[i].type); strcat(d, e); } }
    else snprintf(d, sizeof d, "fvf=%x", S.fvf);
    D3DObj *t0 = S.tex[0] ? &OBJ[S.tex[0]] : NULL, *t1 = S.tex[1] ? &OBJ[S.tex[1]] : NULL;
    snprintf(k, sizeof k, "draw p%u%s%s st%u [%s] vs%d ps%d blend%u(%u,%u,op%u) at%u(%u,%u) z%u sc%u rt%s t0=%u(%ux%u f%u a%u) t1=%u(%ux%u f%u) cw%x",
        prim, indexed ? " idx" : "", indexed ? (ifmt == 102 ? "32" : "16") : "", stride, d, S.vs, S.ps,
        S.rs[27], S.rs[19], S.rs[20], S.rs[171], S.rs[15], S.rs[25], S.rs[24] & 255, S.rs[7], S.rs[174],
        (S.rt == 0 || S.rt == S.backbuffer) ? "BB" : "TEX",
        t0 ? t0->format : 0, t0 ? t0->lvl[0].w : 0, t0 ? t0->lvl[0].h : 0, S.ss[0][5], S.ss[0][1],
        t1 ? t1->format : 0, t1 ? t1->lvl[0].w : 0, t1 ? t1->lvl[0].h : 0, S.ss[1][5], S.rs[168]);
    prof_hit(k);
}
static int draw_calls, warned_shader;
u64 T_DRAW, T_PRESENT, T_CLEAR;     /* microsegundos acumulados */
static void mark_rt_dirty(void){ D3DObj *rt = cur_rt(); rt->dirty++; if (rt->parent) OBJ[rt->parent].dirty++; }
static int skip_draw(void){
    static int sk = -1; if (sk < 0) sk = getenv("KOF_SKIPDRAW") != NULL;
    if (!sk || !shot_every) return 0;
    int r = (int)(frame_no % shot_every);
    return r != 0 && r < shot_every - 2;   /* solo se dibujan los cuadros que se capturan */
}
static void draw_generic(u32 prim, u32 count, u32 vbase, u32 stride, u32 ibase, u32 ifmt, s32 basev){
    if (skip_draw()) return;
    draw_calls++;
    mark_rt_dirty();
    prof_draw(prim, ibase != 0, ifmt, stride);

    u32 nverts;
    switch (prim){ case 4: nverts = count * 3; break; case 5: case 6: nverts = count + 2; break; default: return; }
    Vtx tri[3];
    Vtx first, prev, prev2;
    for (u32 i = 0; i < nverts; i++){
        u32 idx = i;
        if (ibase) idx = ifmt == 102 ? RD32(ibase + 4 * i) : RD16(ibase + 2 * i);
        Vtx v;
        fetch(vbase + (u32)((s32)idx + basev) * stride, &v);
        if (prim == 4){
            tri[i % 3] = v;
            if (i % 3 == 2 && tri[0].w > 0 && tri[1].w > 0 && tri[2].w > 0) raster_tri(&tri[0], &tri[1], &tri[2], vtx_ntex);
        } else if (prim == 5){
            if (i >= 2 && prev2.w > 0 && prev.w > 0 && v.w > 0) raster_tri(&prev2, &prev, &v, vtx_ntex);
            prev2 = prev; prev = v;
        } else {
            if (i == 0) first = v;
            else if (i >= 2 && first.w > 0 && prev.w > 0 && v.w > 0) raster_tri(&first, &prev, &v, vtx_ntex);
            prev = v;
        }
    }
}
static void sw_draw_impl(u32 prim, u32 start, u32 count, int indexed, s32 base_vertex);
void sw_draw(u32 prim, u32 start, u32 count, int indexed, s32 base_vertex, u32 u1, u32 u2){
    (void)u1; (void)u2;
    u64 t = plat_time_us(); sw_draw_impl(prim, start, count, indexed, base_vertex); T_DRAW += plat_time_us() - t;
}
static void sw_draw_impl(u32 prim, u32 start, u32 count, int indexed, s32 base_vertex){
    if (!S.vb) return;
    D3DObj *vb = &OBJ[S.vb];
    u32 stride = S.vb_stride ? S.vb_stride : (u32)stride_of_fvf();
    if (indexed){
        if (!S.ib) return;
        D3DObj *ib = &OBJ[S.ib];
        u32 isz = ib->format == 102 ? 4 : 2;
        draw_generic(prim, count, vb->lvl[0].mem + S.vb_off, stride, ib->lvl[0].mem + start * isz, ib->format, base_vertex);
    } else {
        draw_generic(prim, count, vb->lvl[0].mem + S.vb_off + start * stride, stride, 0, 0, 0);
    }
}
void sw_draw_up(u32 prim, u32 count, u32 vdata, u32 stride, u32 idata, u32 ifmt){
    u64 t = plat_time_us();
    draw_generic(prim, count, vdata, stride, idata, ifmt, 0);
    T_DRAW += plat_time_us() - t;
}

static void quad_put(const QuadT *q, const float *off, int recolor, u32 color, u8 *d){
    memcpy(d, q->v, sizeof q->v);
    if (recolor) for (int i = 0; i < 4; i++) memcpy(d + i * QUAD_STRIDE + QUAD_COLOR, &color, 4);
    S.vsc[0][3] = q->tx + off[0]; S.vsc[1][3] = q->ty + off[1];
}
void sw_draw_quads(const QuadT *q, int n, const float (*off)[2], int noff, int recolor, u32 color, u32 scratch){
    for (int o = 0; o < noff; o++) for (int i = 0; i < n; i++){ quad_put(&q[i], off[o], recolor, color, MEM + scratch); sw_draw_up(5, 2, scratch, QUAD_STRIDE, 0, 0); }
}

/* ---------------- operaciones de superficie ---------------- */
void sw_clear(u32 count, u32 rects, u32 flags, u32 color){
    u64 t0c = plat_time_us();
    D3DObj *rt = cur_rt();
    mark_rt_dirty();
    u32 x0 = S.vp.x, y0 = S.vp.y, x1 = S.vp.x + S.vp.w, y1 = S.vp.y + S.vp.h;
    if (x1 > rt->w) x1 = rt->w; if (y1 > rt->h) y1 = rt->h;
    if (S.rs[174]){ if ((u32)S.scissor[0] > x0) x0 = S.scissor[0]; if ((u32)S.scissor[1] > y0) y0 = S.scissor[1];
                    if ((u32)S.scissor[2] < x1) x1 = S.scissor[2]; if ((u32)S.scissor[3] < y1) y1 = S.scissor[3]; }
    u32 nr = rects && count ? count : 1;
    for (u32 i = 0; i < nr && i < 4096; i++){
        u32 a0 = x0, b0 = y0, a1 = x1, b1 = y1;
        if (rects && count){ s32 r0 = RD32(rects + 16 * i), r1 = RD32(rects + 16 * i + 4), r2 = RD32(rects + 16 * i + 8), r3 = RD32(rects + 16 * i + 12);
            if (r0 > (s32)a0) a0 = r0; if (r1 > (s32)b0) b0 = r1; if (r2 < (s32)a1) a1 = r2 < 0 ? 0 : r2; if (r3 < (s32)b1) b1 = r3 < 0 ? 0 : r3; }
        if (flags & 1) for (u32 y = b0; y < b1; y++){ u32 *r = (u32 *)(MEM + rt->lvl[0].mem + y * rt->lvl[0].pitch); for (u32 x = a0; x < a1; x++) r[x] = color; }
    }
    if ((flags & 2) && zbuf && (rt - OBJ) == S.backbuffer){
        float z = RDF32(R.esp + 4 + 4 * 5);   /* argumento Z de Clear */
        for (u32 i = 0; i < zbuf_w * zbuf_h; i++) zbuf[i] = z;
    }
    T_CLEAR += plat_time_us() - t0c;
}

static void save_frame(const char *name){
    D3DObj *bb = &OBJ[S.backbuffer];
    FILE *f = fopen(name, "wb");
    if (!f) return;
    fprintf(f, "P6\n%u %u\n255\n", bb->w, bb->h);
    for (u32 y = 0; y < bb->h; y++){
        u32 *r = (u32 *)(MEM + bb->lvl[0].mem + y * bb->lvl[0].pitch);
        for (u32 x = 0; x < bb->w; x++){ u8 px[3] = { (r[x] >> 16) & 255, (r[x] >> 8) & 255, r[x] & 255 }; fwrite(px, 1, 3, f); }
    }
    fclose(f);
}
static void snap_check(void){
    static const char *e = (const char *)1; if (e == (const char *)1) e = getenv("KOF_SNAP");
    if (!e) return;
    char key[16]; snprintf(key, sizeof key, ",%d,", SW_FRAME);
    char buf[512]; snprintf(buf, sizeof buf, ",%s,", e);
    if (!strstr(buf, key)) return;
    char fn[64]; snprintf(fn, sizeof fn, "snap_%05d.bin", SW_FRAME);
    FILE *f = fopen(fn, "wb"); if (f){ const char *ee = getenv("KOF_SNAPEND"); u32 end = ee ? (u32)strtoul(ee, 0, 16) : 0x2300000u;
        fwrite(MEM + 0x75a000, 1, end - 0x75a000, f); fclose(f); }
}
void sw_present(void){
    snap_check();
    frame_no++;
    u64 tp = plat_time_us();
    { D3DObj *bb = &OBJ[S.backbuffer]; plat_present(MEM + bb->lvl[0].mem, bb->w, bb->h, bb->lvl[0].pitch); }
    T_PRESENT += plat_time_us() - tp;
    if (shot_every && frame_no % shot_every == 0){
        char n[64]; snprintf(n, sizeof n, "frames/f%05d.ppm", frame_no);
        save_frame(n);
    }
    {   /* estadisticas: cada 30 cuadros, tiempo total y desglose */
        static u64 t_last; static int f_last; static u64 d0, p0, c0;
        u64 now = plat_time_us();
        if (!t_last){ t_last = now; f_last = frame_no; d0 = T_DRAW; p0 = T_PRESENT; c0 = T_CLEAR; }
        if (frame_no - f_last >= 30){
            double n = frame_no - f_last, tot = (now - t_last) / n / 1000.0;
            double dr = (T_DRAW - d0) / n / 1000.0, pr = (T_PRESENT - p0) / n / 1000.0, cl = (T_CLEAR - c0) / n / 1000.0;
            host_log("[rend] cuadro %d: %.2f fps | por cuadro %.0f ms = juego %.0f + dibujo %.0f + limpiar %.0f + pantalla %.0f (%d dibujos)\n",
                     frame_no, 1000.0 / tot, tot, tot - dr - pr - cl, dr, cl, pr, draw_calls);
            pal_report();
            t_last = now; f_last = frame_no; d0 = T_DRAW; p0 = T_PRESENT; c0 = T_CLEAR;
        }
    }
    draw_calls = 0;
    if (max_frames && frame_no >= max_frames){ save_frame("frames/ultimo.ppm"); host_log("[sw] fin tras %d cuadros\n", frame_no); exit(0); }
}

void sw_restore_tex(D3DObj *t){ (void)t; }
void sw_copy_tex(D3DObj *src, D3DObj *dst){
    if (!src || !dst) return;
    for (u32 l = 0; l < src->levels && l < dst->levels; l++){
        u32 n = src->lvl[l].pitch * fmt_rows(src->format, src->lvl[l].h);
        memcpy(MEM + dst->lvl[l].mem, MEM + src->lvl[l].mem, n);
    }
    dst->dirty++;
}
void sw_stretch(D3DObj *src, u32 sr, D3DObj *dst, u32 dr){
    if (!src || !dst) return;
    s32 sx0 = 0, sy0 = 0, sx1 = src->w, sy1 = src->h, dx0 = 0, dy0 = 0, dx1 = dst->w, dy1 = dst->h;
    if (sr){ sx0 = RD32(sr); sy0 = RD32(sr + 4); sx1 = RD32(sr + 8); sy1 = RD32(sr + 12); }
    if (dr){ dx0 = RD32(dr); dy0 = RD32(dr + 4); dx1 = RD32(dr + 8); dy1 = RD32(dr + 12); }
    if (fmt_bpp(src->format) != 32 || fmt_bpp(dst->format) != 32) return;
    for (s32 y = dy0; y < dy1; y++) for (s32 x = dx0; x < dx1; x++){
        s32 sx = sx0 + (x - dx0) * (sx1 - sx0) / (dx1 - dx0), sy = sy0 + (y - dy0) * (sy1 - sy0) / (dy1 - dy0);
        WR32(dst->lvl[0].mem + y * dst->lvl[0].pitch + 4 * x, RD32(src->lvl[0].mem + sy * src->lvl[0].pitch + 4 * sx));
    }
    dst->dirty++; if (dst->parent) OBJ[dst->parent].dirty++;
}
void sw_colorfill(D3DObj *s, u32 r, u32 color){
    if (!s) return;
    u32 x0 = 0, y0 = 0, x1 = s->w, y1 = s->h;
    if (r){ x0 = RD32(r); y0 = RD32(r + 4); x1 = RD32(r + 8); y1 = RD32(r + 12); }
    for (u32 y = y0; y < y1; y++) for (u32 x = x0; x < x1; x++) WR32(s->lvl[0].mem + y * s->lvl[0].pitch + 4 * x, color);
    s->dirty++;
}

void sw_before_lock(void){}
