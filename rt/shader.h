#ifndef KOF_SHADER_H
#define KOF_SHADER_H
#include "rt.h"

#define MAX_INS 256
typedef struct { int type, idx, mask, mod; } ShDst;
typedef struct { int type, idx, mod, rel; int sw[4]; } ShSrc;
typedef struct { int op, ctl, nsrc; ShDst d; ShSrc s[3]; } ShIns;
typedef struct { int type, idx, usage, uindex; } ShDcl;
typedef struct {
    int ps, major, bad;
    int nins; ShIns ins[MAX_INS];
    int ndcl; ShDcl dcl[32];
    float defc[256][4]; u8 hasdef[256];
} Shader;

typedef struct ShCtx ShCtx;
struct ShCtx {
    int ps, killed;
    float r[32][4];
    float v[16][4];          /* entradas */
    float t[8][4];           /* ps2: coordenadas de textura */
    float opos[4], od[2][4], o[16][4], oc[4];
    const float *(*c)(int idx, ShCtx *x);
    void (*tex)(int sampler, float u, float v, float out[4], ShCtx *x);
    const Shader *sh;
};

Shader *shader_parse(u32 addr);
void shader_run(const Shader *s, ShCtx *x);
#endif
