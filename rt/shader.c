/* shader.c - interprete de shaders Direct3D 9 (vs/ps 2.0 y 3.0) para el dibujador por software.
 * Soporta las instrucciones que usa KOF 2002 UM: mov add sub mul mad dp3 dp4 min max cmp rcp rsq
 * slt sge frc lrp abs texld def. Los mismos shaders se traducen a GLSL para la Vita.
 */
#include <stdlib.h>
#include "host.h"
#include "d3d9_int.h"
#include "shader.h"

static int rtype(u32 t){ return ((t >> 28) & 7) | ((t >> 8) & 0x18); }

Shader *shader_parse(u32 addr){
    u32 ver = RD32(addr);
    Shader *s = calloc(1, sizeof *s);
    s->ps = (ver >> 16) == 0xFFFF;
    s->major = (ver >> 8) & 255;
    u32 p = addr + 4;
    for (;;){
        u32 t = RD32(p);
        if (t == 0x0000FFFFu) break;
        u32 op = t & 0xFFFF;
        if (op == 0xFFFE){ p += 4 + 4 * ((t >> 16) & 0x7FFF); continue; }
        u32 n = (t >> 24) & 15;
        u32 a[16];
        for (u32 i = 0; i < n && i < 16; i++) a[i] = RD32(p + 4 + 4 * i);
        p += 4 + 4 * n;
        if (op == 31){                                   /* dcl */
            u32 u = a[0], d = a[1];
            int ty = rtype(d), idx = d & 0x7FF;
            if (ty == 10){ continue; }
            if (s->ndcl < 32){
                ShDcl *c = &s->dcl[s->ndcl++];
                c->type = ty; c->idx = idx; c->usage = u & 31; c->uindex = (u >> 16) & 15;
            }
            continue;
        }
        if (op == 81){                                   /* def */
            int idx = a[0] & 0x7FF;
            if (idx < 256){ memcpy(s->defc[idx], &a[1], 16); s->hasdef[idx] = 1; }
            continue;
        }
        if (op == 47 || op == 48) continue;              /* defb/defi */
        if (s->nins >= MAX_INS){ s->bad = 1; break; }
        ShIns *in = &s->ins[s->nins++];
        memset(in, 0, sizeof *in);
        in->op = op;
        in->ctl = (t >> 16) & 0xFF;
        u32 k = 0;
        int has_dst = !(op == 65 || op == 40 || op == 41 || op == 42 || op == 43);
        if (has_dst && n > 0){
            u32 d = a[k++];
            in->d.type = rtype(d); in->d.idx = d & 0x7FF; in->d.mask = (d >> 16) & 15; in->d.mod = (d >> 20) & 15;
        }
        while (k < n && in->nsrc < 3){
            u32 sw = a[k++];
            ShSrc *sr = &in->s[in->nsrc++];
            sr->type = rtype(sw); sr->idx = sw & 0x7FF; sr->mod = (sw >> 24) & 15;
            for (int c = 0; c < 4; c++) sr->sw[c] = (sw >> (16 + 2 * c)) & 3;
            if (sw & (1 << 13)){ if (k < n) k++; sr->rel = 1; }
        }
        switch (op){
            case 1: case 2: case 3: case 4: case 5: case 6: case 7: case 8: case 9: case 10: case 11:
            case 12: case 13: case 18: case 19: case 35: case 66: case 88: case 65: case 0: case 90: case 32: case 36: case 46: case 41: case 42: case 43: break;
            default: s->bad = 1; host_log("[shader] instruccion no soportada %u\n", op); break;
        }
    }
    return s;
}

/* ---------------- ejecucion ---------------- */
static void rd_src(const ShSrc *sr, ShCtx *x, float out[4]){
    const float *r;
    static const float zero[4] = { 0, 0, 0, 0 };
    switch (sr->type){
        case 0: r = x->r[sr->idx & 31]; break;
        case 1: r = x->v[sr->idx & 15]; break;
        case 2: r = x->c(sr->idx, x); break;
        case 3: r = x->ps ? x->t[sr->idx & 7] : zero; break;   /* ps2: t#; vs: a0 */
        default: r = zero; break;
    }
    float v[4] = { r[sr->sw[0]], r[sr->sw[1]], r[sr->sw[2]], r[sr->sw[3]] };
    switch (sr->mod){
        case 1: for (int i = 0; i < 4; i++) v[i] = -v[i]; break;
        case 6: for (int i = 0; i < 4; i++) v[i] = 1 - v[i]; break;
        case 7: for (int i = 0; i < 4; i++) v[i] = 2 * v[i]; break;
        case 11: for (int i = 0; i < 4; i++) v[i] = fabsf(v[i]); break;
        case 12: for (int i = 0; i < 4; i++) v[i] = -fabsf(v[i]); break;
        case 4: for (int i = 0; i < 4; i++) v[i] = 2 * v[i] - 1; break;
        case 2: for (int i = 0; i < 4; i++) v[i] = v[i] - 0.5f; break;
    }
    memcpy(out, v, 16);
}
static float *dst_reg(const ShDst *d, ShCtx *x){
    switch (d->type){
        case 0: return x->r[d->idx & 31];
        case 4: return x->opos;                      /* rastout: oPos */
        case 5: return x->od[d->idx & 1];            /* oD# */
        case 6: return x->o[d->idx & 15];            /* oT# (vs2) / o# (vs3) */
        case 8: return x->oc;                        /* oC0 */
        default: return x->r[31];
    }
}

void shader_run(const Shader *s, ShCtx *x){
    for (int i = 0; i < s->nins; i++){
        const ShIns *in = &s->ins[i];
        float a[4] = { 0 }, b[4] = { 0 }, c[4] = { 0 }, r[4] = { 0 };
        if (in->nsrc > 0) rd_src(&in->s[0], x, a);
        if (in->nsrc > 1) rd_src(&in->s[1], x, b);
        if (in->nsrc > 2) rd_src(&in->s[2], x, c);
        switch (in->op){
            case 0: continue;
            case 1: case 46: memcpy(r, a, 16); break;
            case 2: for (int k = 0; k < 4; k++) r[k] = a[k] + b[k]; break;
            case 3: for (int k = 0; k < 4; k++) r[k] = a[k] - b[k]; break;
            case 4: for (int k = 0; k < 4; k++) r[k] = a[k] * b[k] + c[k]; break;
            case 5: for (int k = 0; k < 4; k++) r[k] = a[k] * b[k]; break;
            case 6: { float v = a[0] != 0 ? 1 / a[0] : INFINITY; for (int k = 0; k < 4; k++) r[k] = v; break; }
            case 7: { float v = a[0] > 0 ? 1 / sqrtf(a[0]) : INFINITY; for (int k = 0; k < 4; k++) r[k] = v; break; }
            case 8: { float v = a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; for (int k = 0; k < 4; k++) r[k] = v; break; }
            case 9: { float v = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]; for (int k = 0; k < 4; k++) r[k] = v; break; }
            case 10: for (int k = 0; k < 4; k++) r[k] = a[k] < b[k] ? a[k] : b[k]; break;
            case 11: for (int k = 0; k < 4; k++) r[k] = a[k] > b[k] ? a[k] : b[k]; break;
            case 12: for (int k = 0; k < 4; k++) r[k] = a[k] < b[k] ? 1.f : 0.f; break;
            case 13: for (int k = 0; k < 4; k++) r[k] = a[k] >= b[k] ? 1.f : 0.f; break;
            case 18: for (int k = 0; k < 4; k++) r[k] = a[k] * (b[k] - c[k]) + c[k]; break;
            case 19: for (int k = 0; k < 4; k++) r[k] = a[k] - floorf(a[k]); break;
            case 32: { float v = powf(fabsf(a[0]), b[0]); for (int k = 0; k < 4; k++) r[k] = v; break; }
            case 35: for (int k = 0; k < 4; k++) r[k] = fabsf(a[k]); break;
            case 36: { float l = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]); for (int k = 0; k < 4; k++) r[k] = l > 0 ? a[k] / l : 0; break; }
            case 88: for (int k = 0; k < 4; k++) r[k] = a[k] >= 0 ? b[k] : c[k]; break;
            case 90: { float v = a[0] * b[0] + a[1] * b[1] + c[0]; for (int k = 0; k < 4; k++) r[k] = v; break; }
            case 65: if (a[0] < 0 || a[1] < 0 || a[2] < 0) x->killed = 1; continue;
            case 66: x->tex(in->s[1].idx, a[0], a[1], r, x); break;
            case 41: {   /* ifc: si es falso, saltar al else/endif del mismo nivel */
                int c = in->ctl & 7, t = c == 1 ? a[0] > b[0] : c == 2 ? a[0] == b[0] : c == 3 ? a[0] >= b[0] :
                        c == 4 ? a[0] < b[0] : c == 5 ? a[0] != b[0] : c == 6 ? a[0] <= b[0] : 0;
                if (!t){ int lv = 0; for (i++; i < s->nins; i++){ int o = s->ins[i].op;
                    if (o == 41) lv++; else if (o == 43){ if (!lv) break; lv--; } else if (o == 42 && !lv) break; } }
                continue;
            }
            case 42: { int lv = 0; for (i++; i < s->nins; i++){ int o = s->ins[i].op;   /* fin del then: saltar al endif */
                    if (o == 41) lv++; else if (o == 43){ if (!lv) break; lv--; } } continue; }
            case 43: continue;
            default: break;
        }
        if (in->d.mod & 1) for (int k = 0; k < 4; k++) r[k] = r[k] < 0 ? 0 : r[k] > 1 ? 1 : r[k];
        float *d = dst_reg(&in->d, x);
        for (int k = 0; k < 4; k++) if (in->d.mask & (1 << k)) d[k] = r[k];
    }
}
