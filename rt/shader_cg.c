/* shader_cg.c - traduce shaders Direct3D 9 (bytecode ya analizado por shader.c) a CG para la GPU de la Vita.
 *
 * Convenciones (las mismas en vertices y pixeles, porque los genero yo):
 *   - atributos de vertice: a0, a1, ... (en el orden de los dcl del shader de vertices)
 *   - varyings: texcoord N -> TEXCOORD N (N<6), color 0 -> TEXCOORD6, color 1 -> TEXCOORD7
 *   - constantes: vc[] (vertices), pc[] (pixeles); las def del shader quedan como literales
 *   - u_fix (vertices): x = 1/ancho del viewport, y = 1/alto -> medio pixel de D3D9 y Y invertida
 *   - u_at (pixeles): x = prueba alfa activa, y = referencia (funcion "mayor que")
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "shader.h"
#include "shader_cg.h"

typedef struct { char *p; int n, cap; } Buf;
static void bp(Buf *b, const char *fmt, ...){
    va_list ap;
    for (;;){
        va_start(ap, fmt);
        int k = vsnprintf(b->p + b->n, b->cap - b->n, fmt, ap);
        va_end(ap);
        if (k >= 0 && b->n + k < b->cap){ b->n += k; return; }
        b->cap = b->cap ? b->cap * 2 : 4096;
        b->p = realloc(b->p, b->cap);
    }
}

static const char SW[] = "xyzw";
/* lecturas de indice directas: el empujon de +0.02 texel va en el shader de vertices (u_tofs) y la
   lectura queda "no dependiente" (la GPU la adelanta; antes era dependiente y muy lenta) */
static int g_vslot[16];          /* registro v# (ps3) -> slot de varying; -1 */
static int g_ps3;
static int g_tc_samp[8];         /* slot de varying -> sampler leido directo con ella (-1 nada) */
int CG_TCOFS = 1;                /* 0: como antes (ajuste en el shader de pixeles) */
int CG_TCOFS_MASK = 0;           /* para cg_vertex: slots a los que sumar u_tofs */
/* "v3" (ps3) / "t1" (ps2) sin swizzle ni modificadores -> slot de varying; -1 si no */
static int direct_slot(const char *a){
    char c = g_ps3 ? 'v' : 't';
    if (a[0] != c || !a[1]) return -1;
    for (const char *q = a + 1; *q; q++) if (*q < '0' || *q > '9') return -1;
    int r = atoi(a + 1);
    if (r < 0 || r > 15) return -1;
    int sl = g_ps3 ? g_vslot[r] : (r < 6 ? r : -1);
    return sl >= 0 && sl < 6 ? sl : -1;
}

static int vary_slot(int usage, int idx){            /* semantica TEXCOORD para cada varying */
    if (usage == 10) return idx ? 7 : 6;              /* color */
    if (usage == 5 && idx < 6) return idx;             /* texcoord */
    return -1;
}

/* nombre del registro fuente */
static void reg_name(const Shader *s, const ShSrc *r, char *out, int ps, int *err){
    switch (r->type){
        case 0: sprintf(out, "r%d", r->idx); break;
        case 1: sprintf(out, "v%d", r->idx); break;
        case 2:
            if (r->idx < 256 && s->hasdef[r->idx]){
                const float *f = s->defc[r->idx];
                sprintf(out, "float4(%.9g, %.9g, %.9g, %.9g)", f[0], f[1], f[2], f[3]);
            } else sprintf(out, "%s[%d]", ps ? "pc" : "vc", r->idx);
            break;
        case 3: if (ps){ sprintf(out, "t%d", r->idx); break; } /* fallthrough: a0 en vertices no soportado */
        default: sprintf(out, "float4(0,0,0,0)"); *err = 1; break;
    }
    if (r->rel) *err = 1;
}
static void src_expr(const Shader *s, const ShSrc *r, char *out, int ps, int *err){
    char base[96], sw[8] = "";
    reg_name(s, r, base, ps, err);
    if (!(r->sw[0] == 0 && r->sw[1] == 1 && r->sw[2] == 2 && r->sw[3] == 3)){
        sw[0] = '.'; for (int i = 0; i < 4; i++) sw[1 + i] = SW[r->sw[i]]; sw[5] = 0;
    }
    char v[128];
    if (base[0] == 'f' && sw[0]) snprintf(v, sizeof v, "(%s)%s", base, sw);
    else snprintf(v, sizeof v, "%s%s", base, sw);
    switch (r->mod){
        case 0: strcpy(out, v); break;
        case 1: sprintf(out, "(-%s)", v); break;
        case 6: sprintf(out, "(1.0 - %s)", v); break;
        case 7: sprintf(out, "(2.0 * %s)", v); break;
        case 11: sprintf(out, "abs(%s)", v); break;
        case 12: sprintf(out, "(-abs(%s))", v); break;
        case 4: sprintf(out, "(2.0 * %s - 1.0)", v); break;
        case 2: sprintf(out, "(%s - 0.5)", v); break;
        default: strcpy(out, v); *err = 1; break;
    }
}
static void dst_name(const Shader *s, const ShDst *d, char *out, int *err){
    switch (d->type){
        case 0: sprintf(out, "r%d", d->idx); break;
        case 4: strcpy(out, "oPos"); break;
        case 5: sprintf(out, "oD%d", d->idx & 1); break;
        case 6: sprintf(out, s->major >= 3 ? "o%d" : "oT%d", d->idx); break;
        case 8: strcpy(out, "oC0"); break;
        default: strcpy(out, "rx"); *err = 1; break;
    }
}

static void body(const Shader *s, Buf *b, int ps, int *err, int *samplers){
    int has_dep = 0;
    for (int k = 0; k < s->nins; k++) if (s->ins[k].op == 66 && s->ins[k].s[0].type == 0) has_dep = 1;
    for (int i = 0; i < s->nins; i++){
        const ShIns *in = &s->ins[i];
        char a[160] = "", c1[160] = "", c2[160] = "", e[600];
        if (in->nsrc > 0) src_expr(s, &in->s[0], a, ps, err);
        if (in->nsrc > 1 && in->op != 66) src_expr(s, &in->s[1], c1, ps, err);
        if (in->nsrc > 2) src_expr(s, &in->s[2], c2, ps, err);
        switch (in->op){
            case 0: continue;
            case 1: snprintf(e, sizeof e, "%s", a); break;
            case 2: snprintf(e, sizeof e, "(%s + %s)", a, c1); break;
            case 3: snprintf(e, sizeof e, "(%s - %s)", a, c1); break;
            case 4: snprintf(e, sizeof e, "(%s * %s + %s)", a, c1, c2); break;
            case 5: snprintf(e, sizeof e, "(%s * %s)", a, c1); break;
            case 6: snprintf(e, sizeof e, "(1.0 / (%s).x).xxxx", a); break;
            case 7: snprintf(e, sizeof e, "rsqrt(abs((%s).x)).xxxx", a); break;
            case 8: snprintf(e, sizeof e, "dot((%s).xyz, (%s).xyz).xxxx", a, c1); break;
            case 9: snprintf(e, sizeof e, "dot(%s, %s).xxxx", a, c1); break;
            case 10: snprintf(e, sizeof e, "min(%s, %s)", a, c1); break;
            case 11: snprintf(e, sizeof e, "max(%s, %s)", a, c1); break;
            case 12: snprintf(e, sizeof e, "(1.0 - step(%s, %s))", c1, a); break;
            case 13: snprintf(e, sizeof e, "step(%s, %s)", c1, a); break;
            case 18: snprintf(e, sizeof e, "lerp(%s, %s, %s)", c2, c1, a); break;
            case 19: snprintf(e, sizeof e, "frac(%s)", a); break;
            case 32: snprintf(e, sizeof e, "pow(abs((%s).x), (%s).x).xxxx", a, c1); break;
            case 35: snprintf(e, sizeof e, "abs(%s)", a); break;
            case 36: snprintf(e, sizeof e, "float4(normalize((%s).xyz), 0.0)", a); break;
            case 46: snprintf(e, sizeof e, "%s", a); break;
            case 88: snprintf(e, sizeof e, "lerp(%s, %s, step(0.0, %s))", c2, c1, a); break;   /* cmp: el ?: por componente falla en el compilador de la Vita */
            case 90: snprintf(e, sizeof e, "((%s).x * (%s).x + (%s).y * (%s).y + (%s).x).xxxx", a, c1, a, c1, c2); break;
            case 65: bp(b, "    if (any((%s).xyz < 0.0)) discard;\n", a); continue;
            case 41: {   /* ifc: comparacion en ctl (1 >, 2 ==, 3 >=, 4 <, 5 !=, 6 <=) */
                static const char *ops[8] = { "!=", ">", "==", ">=", "<", "!=", "<=", "!=" };
                bp(b, "    if ((%s).x %s (%s).x) {\n", a, ops[in->ctl & 7], c1); continue;
            }
            case 42: bp(b, "    } else {\n"); continue;
            case 43: bp(b, "    }\n"); continue;
            case 66: {
                int smp = in->s[1].idx & 7;
                samplers[smp] = 1;
                /* lectura dependiente (paleta): la coordenada viene de otra textura y puede perder precision;
                   en PC siempre cae justo al inicio del texel, asi que se le da mas margen */
                /* el resultado se redondea a 1/255 (texturas de 8 bits) para que los indices de paleta
                   lleguen exactos aunque la unidad de texturas devuelva media precision */
                /* solo los shaders con lecturas dependientes (paletas) pagan el costo extra:
                   - lectura dependiente: coordenada ajustada al centro del texel
                   - lectura normal en ese shader: resultado redondeado a 1/255 (es el indice)
                   - shaders sin paleta: tex2D directo (mas rapido para la GPU) */
                int dep = a[0] == 'r';
                if (dep)
                    snprintf(e, sizeof e, "tex2D(s%d, (u_ts[%d].x > 0.0) ? (floor((%s).xy * u_ts[%d].xy + 0.002) + 0.5) * u_ts[%d].zw : (%s).xy)", smp, smp, a, smp, smp, a);
                else if (has_dep && CG_TCOFS && ps && direct_slot(a) >= 0){
                    /* indice leido directo de la coordenada interpolada (ya desplazada en vertices) */
                    int sl = direct_slot(a);
                    if (g_tc_samp[sl] < 0 || g_tc_samp[sl] == smp){
                        g_tc_samp[sl] = smp;
                        snprintf(e, sizeof e, "(floor(tex2D(s%d, (%s).xy) * 255.0 + 0.5) * (1.0 / 255.0))", smp, a);
                    } else
                        snprintf(e, sizeof e, "(floor(tex2D(s%d, (u_ts[%d].x > 0.0) ? (floor((%s).xy * u_ts[%d].xy + 0.02) + 0.5) * u_ts[%d].zw : (%s).xy) * 255.0 + 0.5) * (1.0 / 255.0))", smp, smp, a, smp, smp, a);
                }
                else if (has_dep)   /* indice (sprite con paleta): coordenada al centro del texel, empujando un poco hacia
                                       dentro si cae justo en el borde (lineas rojas/azules en personajes del fondo) */
                    snprintf(e, sizeof e, "(floor(tex2D(s%d, (u_ts[%d].x > 0.0) ? (floor((%s).xy * u_ts[%d].xy + 0.02) + 0.5) * u_ts[%d].zw : (%s).xy) * 255.0 + 0.5) * (1.0 / 255.0))", smp, smp, a, smp, smp, a);
                else
                    snprintf(e, sizeof e, "tex2D(s%d, (%s).xy)", smp, a);
                break;
            }
            default: bp(b, "    /* instruccion %d no soportada */\n", in->op); *err = 1; continue;
        }
        char d[16];
        dst_name(s, &in->d, d, err);
        if (in->d.mod & 1){ char t[640]; snprintf(t, sizeof t, "saturate(%s)", e); strcpy(e, t); }
        if (in->d.mask == 15) bp(b, "    %s = %s;\n", d, e);
        else {
            char m[5]; int k = 0;
            for (int j = 0; j < 4; j++) if (in->d.mask & (1 << j)) m[k++] = SW[j];
            m[k] = 0;
            bp(b, "    %s.%s = (%s).%s;\n", d, m, e, m);
        }
    }
}

static int max_const(const Shader *s){
    int m = 0;
    for (int i = 0; i < s->nins; i++)
        for (int k = 0; k < s->ins[i].nsrc; k++){
            const ShSrc *r = &s->ins[i].s[k];
            if (r->type == 2 && !(r->idx < 256 && s->hasdef[r->idx]) && r->idx + 1 > m) m = r->idx + 1;
        }
    return m;
}

/* ---------------- vertices ---------------- */
char *cg_vertex(const Shader *s, u32 color_attr_mask, CgInfo *info){
    Buf b = { 0 };
    int err = 0, samplers[8] = { 0 };
    memset(info, 0, sizeof *info);
    int nvc = max_const(s); if (nvc < 1) nvc = 1;
    info->nvc = nvc;
    bp(&b, "void main(\n");
    for (int i = 0; i < s->ndcl; i++){
        const ShDcl *d = &s->dcl[i];
        if (d->type != 1) continue;
        int k = info->nin++;
        info->in_usage[k] = d->usage; info->in_uidx[k] = d->uindex; info->in_reg[k] = d->idx;
        bp(&b, "    float4 a%d,\n", k);
    }
    bp(&b, "    uniform float4 vc[%d],\n    uniform float4 u_fix,\n", nvc);
    if (CG_TCOFS_MASK) bp(&b, "    uniform float4 u_tofs[6],\n");
    bp(&b, "    out float4 o_pos : POSITION");
    /* salidas */
    int out_slot[16]; for (int i = 0; i < 16; i++) out_slot[i] = -1;
    int pos_reg = -1;
    if (s->major >= 3){
        for (int i = 0; i < s->ndcl; i++){
            const ShDcl *d = &s->dcl[i];
            if (d->type != 6) continue;
            if (d->usage == 0){ pos_reg = d->idx; continue; }
            int sl = vary_slot(d->usage, d->uindex);
            if (sl >= 0){ out_slot[d->idx & 15] = sl; bp(&b, ",\n    out float4 o_v%d : TEXCOORD%d", sl, sl); }
        }
    } else {
        int wr_t[8] = { 0 }, wr_d[2] = { 0 };
        for (int i = 0; i < s->nins; i++){
            const ShDst *d = &s->ins[i].d;
            if (d->type == 6 && d->idx < 6) wr_t[d->idx] = 1;
            if (d->type == 5) wr_d[d->idx & 1] = 1;
        }
        for (int t = 0; t < 6; t++) if (wr_t[t]) bp(&b, ",\n    out float4 o_v%d : TEXCOORD%d", t, t);
        for (int c = 0; c < 2; c++) if (wr_d[c]) bp(&b, ",\n    out float4 o_v%d : TEXCOORD%d", 6 + c, 6 + c);
        info->vs2_wr = 0;
        for (int t = 0; t < 6; t++) if (wr_t[t]) info->vs2_wr |= 1 << t;
        for (int c = 0; c < 2; c++) if (wr_d[c]) info->vs2_wr |= 1 << (6 + c);
    }
    bp(&b, ")\n{\n");
    for (int k = 0; k < info->nin; k++){
        const char *swz = (color_attr_mask >> k) & 1 ? ".zyxw" : "";
        bp(&b, "    float4 v%d = a%d%s;\n", info->in_reg[k], k, swz);
    }
    for (int r = 0; r < 8; r++) bp(&b, "    float4 r%d = float4(0, 0, 0, 0);\n", r);
    if (s->major >= 3){ for (int r = 0; r < 8; r++) bp(&b, "    float4 o%d = float4(0, 0, 0, 0);\n", r); }
    else {
        bp(&b, "    float4 oPos = float4(0, 0, 0, 1);\n    float4 oD0 = float4(0, 0, 0, 0);\n    float4 oD1 = float4(0, 0, 0, 0);\n");
        for (int t = 0; t < 6; t++) bp(&b, "    float4 oT%d = float4(0, 0, 0, 0);\n", t);
    }
    body(s, &b, 0, &err, samplers);
    /* posicion: medio pixel de D3D9, Y invertida (dibujo de arriba hacia abajo), z de [0,1] a [-1,1] */
    if (s->major >= 3) bp(&b, "    float4 p = o%d;\n", pos_reg >= 0 ? pos_reg : 0);
    else bp(&b, "    float4 p = oPos;\n");
    bp(&b, "    p.x = p.x + p.w * u_fix.x;\n    p.y = -p.y + p.w * u_fix.y;\n    p.z = 2.0 * p.z - p.w;\n    o_pos = p;\n");
    if (s->major >= 3){
        for (int i = 0; i < 16; i++) if (out_slot[i] >= 0) bp(&b, "    o_v%d = o%d;\n", out_slot[i], i);
    } else {
        for (int t = 0; t < 6; t++) if (info->vs2_wr & (1 << t)) bp(&b, "    o_v%d = oT%d;\n", t, t);
        for (int c = 0; c < 2; c++) if (info->vs2_wr & (1 << (6 + c))) bp(&b, "    o_v%d = oD%d;\n", 6 + c, c);
    }
    if (CG_TCOFS_MASK){
        int declared[8] = { 0 };
        if (s->major >= 3){ for (int i = 0; i < 16; i++) if (out_slot[i] >= 0 && out_slot[i] < 8) declared[out_slot[i]] = 1; }
        else for (int t = 0; t < 6; t++) declared[t] = (info->vs2_wr >> t) & 1;
        for (int t = 0; t < 6; t++) if ((CG_TCOFS_MASK >> t) & 1 && declared[t]) bp(&b, "    o_v%d.xy = o_v%d.xy + u_tofs[%d].xy;\n", t, t, t);
    }
    bp(&b, "}\n");
    info->error = err;
    return b.p;
}

/* ---------------- pixeles ---------------- */
/* 0: el programa se usa sin prueba alfa -> sin "discard" (en la GPU de la Vita un discard,
   aunque no se ejecute, apaga la eliminacion de pixeles ocultos y cada capa cuesta completa) */
int CG_ALPHATEST = 1;
char *cg_pixel(const Shader *s, CgInfo *info){
    Buf b = { 0 }, body_b = { 0 };
    int err = 0, samplers[8] = { 0 };
    memset(info, 0, sizeof *info);
    g_ps3 = s->major >= 3;
    for (int i = 0; i < 16; i++) g_vslot[i] = -1;
    for (int i = 0; i < 8; i++) g_tc_samp[i] = -1;
    if (g_ps3) for (int i = 0; i < s->ndcl; i++){ const ShDcl *d = &s->dcl[i]; if (d->type == 1){ int sl = vary_slot(d->usage, d->uindex); if (sl >= 0 && sl < 6) g_vslot[d->idx & 15] = sl; } }
    body(s, &body_b, 1, &err, samplers);
    for (int i = 0; i < 8; i++) info->tc_samp[i] = g_tc_samp[i];
    int use_t = 0, use_v = 0;
    for (int i = 0; i < s->nins; i++) for (int k = 0; k < s->ins[i].nsrc; k++){
        const ShSrc *r = &s->ins[i].s[k];
        if (r->type == 3 && r->idx < 6) use_t |= 1 << r->idx;
        if (r->type == 1 && r->idx < 2) use_v |= 1 << r->idx;
    }
    int npc = max_const(s); if (npc < 1) npc = 1;
    info->npc = npc;
    bp(&b, "float4 main(\n");
    int first = 1;
    #define SEP() do { if (!first) bp(&b, ",\n"); first = 0; } while (0)
    if (s->major >= 3){
        for (int i = 0; i < s->ndcl; i++){
            const ShDcl *d = &s->dcl[i];
            if (d->type != 1) continue;
            int sl = vary_slot(d->usage, d->uindex);
            if (sl < 0) continue;
            SEP(); bp(&b, "    float4 i_v%d : TEXCOORD%d", sl, sl);
        }
    } else {
        /* ps_2_0: v0/v1 = colores, t# = coordenadas; se declaran solo las usadas */
        for (int t = 0; t < 6; t++) if (use_t & (1 << t)){ SEP(); bp(&b, "    float4 i_v%d : TEXCOORD%d", t, t); }
        for (int c = 0; c < 2; c++) if (use_v & (1 << c)){ SEP(); bp(&b, "    float4 i_v%d : TEXCOORD%d", 6 + c, 6 + c); }
    }
    for (int k = 0; k < 8; k++) if (samplers[k]){ SEP(); bp(&b, "    uniform sampler2D s%d", k); info->samplers |= 1 << k; }
    SEP(); bp(&b, "    uniform float4 pc[%d]", npc);
    SEP(); bp(&b, "    uniform float4 u_at");
    SEP(); bp(&b, "    uniform float4 u_ts[8]");
    bp(&b, ") : COLOR\n{\n");
    if (s->major >= 3){
        for (int i = 0; i < s->ndcl; i++){
            const ShDcl *d = &s->dcl[i];
            if (d->type != 1) continue;
            int sl = vary_slot(d->usage, d->uindex);
            if (sl >= 0) bp(&b, "    float4 v%d = i_v%d;\n", d->idx, sl);
        }
    } else {
        for (int t = 0; t < 6; t++) if (use_t & (1 << t)) bp(&b, "    float4 t%d = i_v%d;\n", t, t);
        for (int c = 0; c < 2; c++) if (use_v & (1 << c)) bp(&b, "    float4 v%d = i_v%d;\n", c, 6 + c);
    }
    for (int r = 0; r < 8; r++) bp(&b, "    float4 r%d = float4(0, 0, 0, 0);\n", r);
    bp(&b, "    float4 oC0 = float4(0, 0, 0, 0);\n");
    if (body_b.p) bp(&b, "%s", body_b.p);
    if (CG_ALPHATEST) bp(&b, "    if (u_at.x > 0.5 && oC0.w <= u_at.y) discard;\n");
    bp(&b, "    return oC0;\n}\n");
    free(body_b.p);
    info->error = err;
    return b.p;
}
