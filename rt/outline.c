/* outline.c - contorno del texto de los menus (solo version GOG 2018).
 * Esa version dibuja cada texto 9 veces: 8 copias desplazadas 1 pixel (el contorno) y el texto.
 * En la Vita el menu principal pasaba de 227 a 1371 dibujos y bajaba a 10 fps. Aqui las 8 copias
 * no se calculan: se captura el texto normal y el contorno se saca de esos mismos rectangulos
 * (cambian el color y la traslacion). Si algo no cuadra se hacen las 8 pasadas originales. */
#include <stddef.h>
#include "host.h"
#include "d3d9_int.h"
#include "game_addr.h"

int (*DRAW_CAPTURE)(u32 prim, u32 count, u32 vdata, u32 stride);   /* d3d9.c: DrawPrimitiveUP */
#ifdef A_text
extern void (*host_flush_hook)(void);
void fn_text_x86(void);

typedef struct { u8 *d; QuadT *q; int *st; int n, cap; D3DState *s; int ns, scap; int bad; } Cap;
static Cap cmain, cprobe, *cur;

static int same_state(const D3DState *a, const D3DState *b){
#define EQ(f, len) (!memcmp(a->f, b->f, len))
    return a->rt == b->rt && a->depth == b->depth && a->vs == b->vs && a->ps == b->ps && a->decl == b->decl && a->fvf == b->fvf
        && !memcmp(&a->vp, &b->vp, sizeof a->vp) && EQ(tex, sizeof a->tex) && EQ(rs, sizeof a->rs) && EQ(ss, sizeof a->ss)
        && EQ(scissor, sizeof a->scissor) && EQ(psc, 64) && EQ(vsc[0], 12) && EQ(vsc[1], 12) && EQ(vsc[2], 14 * 16);
#undef EQ
}
/* devuelve 1 si el dibujo queda capturado */
static int capture(u32 prim, u32 count, u32 vdata, u32 stride){
    Cap *c = cur;
    if (prim != 5 || count != 2 || stride != QUAD_STRIDE){ c->bad = 2; return 0; }
    if (c->n == c->cap){ c->cap = c->cap ? c->cap * 2 : 256; c->q = realloc(c->q, c->cap * sizeof *c->q); c->st = realloc(c->st, c->cap * sizeof *c->st); }
    if (!c->ns || !same_state(&c->s[c->ns - 1], &S)){
        if (c->ns == c->scap){ c->scap += 4; c->s = realloc(c->s, c->scap * sizeof *c->s); }
        c->s[c->ns++] = S;
    }
    QuadT *q = &c->q[c->n]; memcpy(q->v, MEM + vdata, sizeof q->v); q->tx = S.vsc[0][3]; q->ty = S.vsc[1][3];
    c->st[c->n++] = c->ns - 1;
    return 1;
}
static u32 vcol(const QuadT *q){ u32 v; memcpy(&v, q->v + QUAD_COLOR, 4); return v; }
/* dibuja los rectangulos capturados, por tramos del mismo estado */
static void emit(Cap *c, const float (*off)[2], int noff, int recolor, u32 color, u32 scratch){
    for (int i = 0; i < c->n; ){
        int j = i; while (j < c->n && c->st[j] == c->st[i]) j++;
        S = c->s[c->st[i]]; if (host_flush_hook) host_flush_hook();
        sw_draw_quads(c->q + i, j - i, off, noff, recolor, color, scratch);
        i = j;
    }
}

typedef struct { u32 args[8]; u8 fl[0x2c]; u32 g30, g34; } Pass;
static Pass pass[8]; static int npass; static u32 pass_el;
static u32 PC_CALLS, PC_FALL, PC_PROBE;

/* una pasada de contorno con el codigo del juego, tal y como la pidio */
static void run_pass(const Pass *p, u32 x, u32 y){
    Regs sr = R; u8 fl[0x2c]; u32 fp = p->args[0];
    u32 g30 = RD32(A_textg30), g34 = RD32(A_textg34); u8 g66 = MEM[A_textmain];
    memcpy(fl, MEM + fp, sizeof fl); memcpy(MEM + fp, p->fl, sizeof fl);
    WR32(A_textg30, y); WR32(A_textg34, x); MEM[A_textmain] = 0;
    u32 sp = (R.esp - 0x100) & ~15u;
    for (int i = 0; i < 8; i++) WR32(sp + 4 + 4 * i, p->args[i]);
    WR32(sp + 8, x); WR32(sp + 12, y); WR32(sp, 0);
    R.esp = sp; fn_text_x86();
    R = sr; memcpy(MEM + fp, fl, sizeof fl);
    WR32(A_textg30, g30); WR32(A_textg34, g34); MEM[A_textmain] = g66;
}
/* color y desplazamiento por pixel del contorno: se obtienen dibujando (sin mostrar) solo la primera letra */
typedef struct { u32 el, col, m00, m11, vs; u8 fl[0x2c]; } PKey;
typedef struct { PKey k; int ok; u32 color; float kx, ky; } PVal;
static PVal pcache[256];
static PVal *probe(const PKey *k, const Pass *p, u32 x, u32 y){
    PVal *v = &pcache[(k->el >> 4 ^ k->el >> 12) & 255];
    if (v->ok && !memcmp(&v->k, k, sizeof *k)) return v;
    PC_PROBE++;
    u32 t = p->args[3], n = 1; while ((MEM[t + n] & 0xC0) == 0x80) n++;
    u8 old = MEM[t + n]; MEM[t + n] = 0;
    float T[2][2]; u32 col = 0; int ok = 1;
    int (*sc)(u32, u32, u32, u32) = DRAW_CAPTURE; Cap *scur = cur;
    for (int i = 0; i < 2 && ok; i++){
        cprobe.n = cprobe.ns = cprobe.bad = 0; cur = &cprobe; DRAW_CAPTURE = capture;
        run_pass(p, x + i * 65536, y + i * 65536);
        if (!cprobe.n || cprobe.bad) ok = 0;
        else { T[i][0] = cprobe.q[0].tx; T[i][1] = cprobe.q[0].ty; col = vcol(&cprobe.q[0]); }
    }
    DRAW_CAPTURE = sc; cur = scur; MEM[t + n] = old;
    v->ok = 0; if (!ok) return NULL;
    v->k = *k; v->ok = 1; v->color = col; v->kx = T[1][0] - T[0][0]; v->ky = T[1][1] - T[0][1];
    return v;
}

/* 0x413210: dibuja una linea de texto. cdecl (formato, x, y, texto, ancho, alto, fuente, extra) */
void fn_text(void){
    static int off = -1;
    if (off < 0){ extern const char *plat_game_dir(void); char fn[600]; snprintf(fn, sizeof fn, "%s/contorno_original", plat_game_dir());
        FILE *f = fopen(fn, "rb"); off = f || getenv("KOF_NONATIVE"); if (f) fclose(f); }
    u32 sp = R.esp, ret = RD32(sp), el = R.esi;
    if (off || (ret != A_textout1 && ret != A_textout2 && ret != A_textret)){ fn_text_x86(); return; }
    if (ret != A_textret){
        if (RD32(el + 0x80) != RD32(el + 0x7c)){ fn_text_x86(); return; }     /* fuente de contorno distinta */
        if (pass_el != el) npass = 0;
        if (npass == 8){ fn_text_x86(); return; }
        Pass *p = &pass[npass++]; pass_el = el;
        for (int i = 0; i < 8; i++) p->args[i] = RD32(sp + 4 + 4 * i);
        memcpy(p->fl, MEM + p->args[0], sizeof p->fl);
        R.eax = 0; R.esp = sp + 4;
        return;
    }
    int np = pass_el == el ? npass : 0; npass = 0; pass_el = 0;
    if (!np){ fn_text_x86(); return; }
    u32 x = RD32(sp + 8), y = RD32(sp + 12), scratch = (sp - 0x400) & ~15u;
    PKey k; memset(&k, 0, sizeof k);
    cmain.n = cmain.ns = cmain.bad = 0; cur = &cmain; DRAW_CAPTURE = capture;
    fn_text_x86();
    DRAW_CAPTURE = NULL;
    PC_CALLS++;
    Regs after = R; XMM xs[8]; memcpy(xs, X, sizeof xs); FPU fs = F;
    static D3DState live; live = S;
    if (cmain.n){
        int ok = !cmain.bad;
        for (int i = 1; ok && i < cmain.n; i++) if (vcol(&cmain.q[i]) != vcol(&cmain.q[0])) ok = 0;   /* texto de varios colores */
        PVal *v = NULL;
        if (ok){
            const D3DState *s0 = &cmain.s[0];
            k.el = el; k.col = vcol(&cmain.q[0]); memcpy(&k.m00, &s0->vsc[0][0], 4); memcpy(&k.m11, &s0->vsc[1][1], 4); k.vs = s0->vs;
            memcpy(k.fl, pass[0].fl, sizeof k.fl);
            v = probe(&k, &pass[0], x, y);
        }
        if (v){
            float of[8][2];
            for (int i = 0; i < np; i++){
                of[i][0] = v->kx * ((s32)(pass[i].args[1] - x) / 65536.0f);
                of[i][1] = v->ky * ((s32)(pass[i].args[2] - y) / 65536.0f);
            }
            emit(&cmain, of, np, 1, v->color, scratch);
        } else {
            PC_FALL++;
            S = live; if (host_flush_hook) host_flush_hook();
            for (int i = 0; i < np; i++) run_pass(&pass[i], pass[i].args[1], pass[i].args[2]);
        }
        static const float zero[1][2] = {{0, 0}};
        emit(&cmain, zero, 1, 0, 0, scratch);
        S = live; if (host_flush_hook) host_flush_hook();
    }
    R = after; memcpy(X, xs, sizeof xs); F = fs;
    if ((PC_CALLS & 8191) == 1) host_log("[texto] contornos agrupados: %u (pruebas %u, por el camino original %u)\n", PC_CALLS, PC_PROBE, PC_FALL);
}
#endif
