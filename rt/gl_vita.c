#include <psp2/display.h>
#include <malloc.h>
#include <math.h>
#include <stddef.h>
#include <sys/stat.h>
/* gl_vita.c - Direct3D 9 sobre vitaGL (GPU de la PS Vita).
 * Reemplaza a sw.c en la version de Vita: mismas funciones sw_* que llama d3d9.c.
 *
 * Convenciones:
 *  - Todo se dibuja en texturas con framebuffer (FBO), incluido el backbuffer, con la Y invertida
 *    en el shader de vertices: asi la fila 0 de la textura es la fila de arriba, igual que en D3D,
 *    y las coordenadas de textura del juego funcionan sin cambios.
 *  - En Present se copia el backbuffer a la pantalla de la Vita (960x544) manteniendo la proporcion.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vitaGL.h>
#include "host.h"
#include "d3d9_int.h"
#include "shader.h"
#include "shader_cg.h"
#include "plat.h"

#define GT_MAX 16384
#define RING 3
#define GT_MAX_DIAG 8192
static GLuint sk[4096]; static u32 sv[4096];   /* estado de muestreo aplicado a cada textura GL */
static void sampler_forget(GLuint tx){ u32 h = (tx * 2654435761u) >> 20; if (sk[h] == tx) sk[h] = 0; }

/* ---- cache del estado GL: vitaGL cobra cada llamada aunque no cambie nada; con ~370 dibujos por
   cuadro (seleccion de personajes) las llamadas repetidas pesaban varios ms ---- */
static struct {
    GLuint prog; int vp[4]; float dr[2]; GLuint tex[8]; int active; u32 attr;
    int blend; GLenum bs, bd, be; int depth; GLenum df; int dm; int sc; int scr[4]; int cm;
} GC;
static void gc_invalidate(void){ memset(&GC, 0xFF, sizeof GC); GC.attr = 0xFFFFFFFFu; }
static void gc_active(int u){ if (GC.active != u){ glActiveTexture(GL_TEXTURE0 + u); GC.active = u; } }
static void gc_bind(int u, GLuint t){ if (GC.tex[u] != t){ gc_active(u); glBindTexture(GL_TEXTURE_2D, t); GC.tex[u] = t; } }
static void gc_prog(GLuint p){ if (GC.prog != p){ glUseProgram(p); GC.prog = p; } }
static void gc_attr(int k, int on){
    u32 b = 1u << k;
    if (GC.attr == 0xFFFFFFFFu){ GC.attr = 0; for (int i = 0; i < 16; i++) glDisableVertexAttribArray(i); }
    if (on && !(GC.attr & b)){ glEnableVertexAttribArray(k); GC.attr |= b; }
    else if (!on && (GC.attr & b)){ glDisableVertexAttribArray(k); GC.attr &= ~b; }
}

static void gc_bound_here(GLuint t){ if (GC.active >= 0 && GC.active < 8) GC.tex[GC.active] = t; else gc_invalidate(); }
typedef struct { GLuint tex, fbo, depth; int seen, w, h, fmt, rt; GLuint ring[RING]; int nupd, cur; u8 *shadow; } GLTex;
static GLTex *GT;

int SW_FRAME;
u64 T_DRAW, T_PRESENT, T_CLEAR;
static u64 T_COMP, T_UP, B_UP, T_GLDRAW;
static int draw_calls;
static int trace_on, traced, big_frames;   /* registro detallado de un cuadro con muchos dibujos (cortinas) */
static char trace_prev[300]; static int trace_rep;
static void trace_line(const char *l){
    if (!strcmp(l, trace_prev)){ trace_rep++; return; }
    if (trace_rep) host_log("[traza]   (x%d mas)\n", trace_rep);
    trace_rep = 0; snprintf(trace_prev, sizeof trace_prev, "%s", l); host_log("[traza] %s\n", l);
}
static int cur_fbo_obj = -1;
static u32 cur_w, cur_h;

void prof_hit(const char *k){ (void)k; }
void prof_dump(void){}

static void glerr(const char *where){
    GLenum e = glGetError();
    static int n;
    if (e != GL_NO_ERROR && n++ < 50) host_log("[gl] error 0x%x en %s\n", e, where);
}

/* ---------------- texturas ---------------- */
static int tex_index(int id){
    if (!id) return 0;
    D3DObj *o = &OBJ[id];
    if (o->type == 3 && o->parent) return o->parent;
    return id;
}

static void ensure_rt(int id){
    GLTex *g = &GT[id];
    D3DObj *t = &OBJ[id];
    if (g->fbo) return;
    g->rt = 1; g->w = t->lvl[0].w; g->h = t->lvl[0].h;
    glGenTextures(1, &g->tex); sampler_forget(g->tex);
    glBindTexture(GL_TEXTURE_2D, g->tex); gc_bound_here(g->tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, g->w, g->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glGenFramebuffers(1, &g->fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, g->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g->tex, 0);
    /* el bufer de profundidad (4 bytes por pixel) se crea solo si se dibuja con profundidad
       activada (need_depth); en este juego 2D casi nunca, y eran ~12 MB de memoria de video */
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    host_log("[gl] textura de dibujo #%d %dx%d fbo=%u estado=0x%x\n", id, g->w, g->h, g->fbo, st);
    cur_fbo_obj = -1;
    glerr("ensure_rt");
}


static int n_depth;
static void need_depth(void){
    if (!S.rs[7] || cur_fbo_obj <= 0) return;
    GLTex *g = &GT[cur_fbo_obj];
    if (g->depth || !g->fbo) return;
    glGenRenderbuffers(1, &g->depth);
    glBindRenderbuffer(GL_RENDERBUFFER, g->depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, g->w, g->h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, g->depth);
    n_depth++;
    host_log("[gl] profundidad creada para #%d %dx%d (total %d)\n", cur_fbo_obj, g->w, g->h, n_depth);
}

/* ---------------- banco de texturas reciclables ---------------- */
typedef struct { GLuint tex; int w, h, fmt, free_at; } PoolTex;
static PoolTex *pool; static int npool, cappool;
static u64 pool_bytes;
static u64 ev_bytes; static int ev_count, ev_restored;
static void evict_scan(void);
static void pool_del(int i){
    glDeleteTextures(1, &pool[i].tex); sampler_forget(pool[i].tex);
    pool_bytes -= (u64)pool[i].w * pool[i].h * 4;
    pool[i] = pool[--npool];
}
static void pool_trim(void){
    /* texturas que nadie reusa en ~3 s se borran, y el banco no pasa de 24 MB (antes crecia sin
       limite y la pantalla de victoria terminaba sin memoria de video) */
    int del = 0;
    for (int i = 0; i < npool; ){
        if (pool[i].free_at < SW_FRAME - 180){ pool_del(i); del++; continue; }
        i++;
    }
    static u64 cap = 24u << 20;
    if (SW_FRAME % 30 == 0) cap = vglMemFree(VGL_MEM_VRAM) < (12u << 20) ? (4u << 20) : (24u << 20);   /* poca memoria de video: banco chico */
    while (pool_bytes > cap){
        int oi = -1;
        for (int j = 0; j < npool; j++) if (pool[j].free_at <= SW_FRAME && (oi < 0 || pool[j].free_at < pool[oi].free_at)) oi = j;
        if (oi < 0) break;
        pool_del(oi); del++;
    }
    if (del) gc_invalidate();
}
static void pool_put(GLuint tex, int w, int h, int fmt){
    pool_bytes += (u64)w * h * 4;
    if (npool == cappool){ cappool = cappool ? cappool * 2 : 256; pool = realloc(pool, cappool * sizeof *pool); }
    pool[npool].tex = tex; pool[npool].w = w; pool[npool].h = h; pool[npool].fmt = fmt; pool[npool].free_at = SW_FRAME + 6;   /* margen amplio: la textura se escribe directo en memoria */
    npool++;
}
static GLuint pool_get(int w, int h, int fmt){
    for (int i = 0; i < npool; i++)
        if (pool[i].w == w && pool[i].h == h && pool[i].fmt == fmt && pool[i].free_at <= SW_FRAME){
            GLuint t = pool[i].tex; pool_bytes -= (u64)w * h * 4; pool[i] = pool[--npool]; return t;
        }
    return 0;
}

static u8 *conv; static u32 conv_cap;
static u8 *conv_buf(u32 n){ if (n > conv_cap){ free(conv); conv = malloc(n); conv_cap = conv ? n : 0; if (!conv) host_log("[gl] sin memoria para convertir textura (%u KB)\n", n >> 10); } return conv; }

static void upload_rows(GLTex *g, D3DObj *t, u32 y0, u32 y1, int first){
    (void)g;
    u32 w = t->lvl[0].w, h = t->lvl[0].h, pitch = t->lvl[0].pitch, f = t->format;
    const u8 *src = MEM + t->lvl[0].mem;
    GLenum ifmt = GL_RGBA, fmt = GL_RGBA;
    const void *data;
    if (f == 50 || f == 28){                         /* L8 / A8: directo */
        if (pitch == w) data = src + (size_t)y0 * w;   /* sin copia intermedia */
        else {
            u8 *d = conv_buf(w * h);
            if (!d) return;
            for (u32 y = y0; y < y1; y++) memcpy(d + (y - y0) * w, src + y * pitch, w);
            data = d;
        }
        ifmt = fmt = (f == 50) ? GL_LUMINANCE : GL_ALPHA;
    } else {
        u8 *d = conv_buf(w * h * 4);
        if (!d) return;
        if (f == 21 || f == 22){   /* ARGB 32 bits: camino rapido (intercambiar rojo y azul por palabra) */
            u32 am = f == 22 ? 0xFF000000u : 0;
            for (u32 y = y0; y < y1; y++){
                const u32 *r = (const u32 *)(src + y * pitch); u32 *o = (u32 *)(d + (y - y0) * w * 4);
                for (u32 x = 0; x < w; x++){ u32 c = r[x] | am; o[x] = (c & 0xFF00FF00u) | ((c >> 16) & 0xFFu) | ((c & 0xFFu) << 16); }
            }
        } else if (f == 23 || f == 24 || f == 25 || f == 26){
            /* 16 bits: expansion con desplazamientos (antes multiplicaba y dividia por pixel:
               ~4 ms por textura de 128x256, y el juego sube dos asi en cada cuadro) */
            for (u32 y = y0; y < y1; y++){
                const u16 *r = (const u16 *)(src + y * pitch); u32 *o = (u32 *)(d + (y - y0) * w * 4);
                if (f == 23) for (u32 x = 0; x < w; x++){ u32 v = r[x], R = (v >> 11) & 31, G = (v >> 5) & 63, B = v & 31;
                    o[x] = 0xFF000000u | ((B << 3 | B >> 2) << 16) | ((G << 2 | G >> 4) << 8) | (R << 3 | R >> 2); }
                else if (f == 26) for (u32 x = 0; x < w; x++){ u32 v = r[x];
                    o[x] = ((v >> 12) & 15) * 0x11000000u | (v & 15) * 0x110000u | ((v >> 4) & 15) * 0x1100u | ((v >> 8) & 15) * 0x11u; }
                else { u32 am = f == 24 ? 0xFF000000u : 0;
                    for (u32 x = 0; x < w; x++){ u32 v = r[x], R = (v >> 10) & 31, G = (v >> 5) & 31, B = v & 31;
                        o[x] = ((v & 0x8000) ? 0xFF000000u : am) | ((B << 3 | B >> 2) << 16) | ((G << 3 | G >> 2) << 8) | (R << 3 | R >> 2); } }
            }
        } else
        for (u32 y = y0; y < y1; y++){
            const u8 *r = src + y * pitch;
            u8 *o = d + (y - y0) * w * 4;
            for (u32 x = 0; x < w; x++, o += 4){
                u32 c;
                switch (f){
                    case 21: case 22: { u32 v; memcpy(&v, r + 4 * x, 4); c = v; if (f == 22) c |= 0xFF000000u; break; }
                    case 23: { u16 v; memcpy(&v, r + 2 * x, 2); c = 0xFF000000u | (((v >> 11) & 31) * 255 / 31) << 16 | (((v >> 5) & 63) * 255 / 63) << 8 | ((v & 31) * 255 / 31); break; }
                    case 24: case 25: { u16 v; memcpy(&v, r + 2 * x, 2);
                        c = ((f == 24 || (v & 0x8000)) ? 0xFF000000u : 0) | (((v >> 10) & 31) * 255 / 31) << 16 | (((v >> 5) & 31) * 255 / 31) << 8 | ((v & 31) * 255 / 31); break; }
                    case 26: { u16 v; memcpy(&v, r + 2 * x, 2); c = ((u32)((v >> 12) & 15) * 17) << 24 | ((u32)((v >> 8) & 15) * 17) << 16 | ((u32)((v >> 4) & 15) * 17) << 8 | (v & 15) * 17; break; }
                    case 51: c = (u32)r[2 * x + 1] << 24 | r[2 * x] * 0x010101u; break;
                    default: c = 0xFFFF00FFu; break;
                }
                o[0] = (c >> 16) & 255; o[1] = (c >> 8) & 255; o[2] = c & 255; o[3] = c >> 24;
            }
        }
        data = d;
        if (fmt_is_dxt(f)){ static int once; if (!once++) host_log("[gl] aviso: textura DXT sin soporte todavia\n"); }
    }
    /* escritura directa en la memoria de la textura: glTexSubImage2D de vitaGL convierte pixel por
       pixel y tardaba ~20 ms por MB (pantalla de victoria, sprites nuevos). Se desactiva creando
       el archivo ux0:data/kof2002um/sin_directo */
    static int directo = -1;
    if (directo < 0){ char fn[256]; snprintf(fn, sizeof fn, "%s/sin_directo", plat_game_dir()); FILE *k = fopen(fn, "rb"); directo = !k; if (k) fclose(k);
                      host_log("[gl] subida directa de texturas: %s\n", directo ? "si" : "no"); }
    u32 bpp = (fmt == GL_RGBA) ? 4 : 1;
    if (directo && w >= 8 && (w & 7) == 0 && !fmt_is_dxt(f)){
        u64 ta = plat_time_us();
        if (first) glTexImage2D(GL_TEXTURE_2D, 0, ifmt, w, h, 0, fmt, GL_UNSIGNED_BYTE, NULL);
        u64 tb2 = plat_time_us();
        u8 *dst = vglGetTexDataPointer(GL_TEXTURE_2D);
        if (dst){ memcpy(dst + (size_t)y0 * w * bpp, data, (size_t)(y1 - y0) * w * bpp);
            u64 tc2 = plat_time_us();
            if (tc2 - ta > 20000){ static int n; if (n++ < 10) host_log("[gl] subida lenta %ux%u f%u: crear %.0f ms, copiar %.0f ms\n", w, h, f, (tb2 - ta) / 1000.0, (tc2 - tb2) / 1000.0); }
            return; }
    }
    if (first) glTexImage2D(GL_TEXTURE_2D, 0, ifmt, w, h, 0, fmt, GL_UNSIGNED_BYTE, data);
    else glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y0, w, y1 - y0, fmt, GL_UNSIGNED_BYTE, data);
}
static void upload_impl(int id);
/* diagnostico: que texturas se suben mas (cada 5 s) */
static u32 up_cnt[GT_MAX_DIAG], up_us[GT_MAX_DIAG], up_new[GT_MAX_DIAG];
static void upload(int id){
    int nueva = !GT[id].tex;
    u64 tu = plat_time_us(); upload_impl(id); u64 dt = plat_time_us() - tu; T_UP += dt;
    B_UP += (u64)OBJ[id].lvl[0].w * OBJ[id].lvl[0].h * 4;
    if (id < GT_MAX_DIAG){ up_cnt[id]++; up_us[id] += (u32)dt; up_new[id] += nueva; }
    static int last;
    if (SW_FRAME - last >= 300){
        last = SW_FRAME;
        char b[900]; int n = 0;
        for (int r = 0; r < 6; r++){
            int k = 0; for (int i = 1; i < GT_MAX_DIAG; i++) if (up_us[i] > up_us[k]) k = i;
            if (!up_us[k]) break;
            n += snprintf(b + n, sizeof b - n, " #%d %ux%u f%u: %u veces (%u nuevas) %.1f ms;", k, OBJ[k].lvl[0].w, OBJ[k].lvl[0].h, OBJ[k].format, up_cnt[k], up_new[k], up_us[k] / 1000.0);
            up_us[k] = 0;
        }
        if (n) host_log("[subidas] cuadro %d (5 s):%s\n", SW_FRAME, b);
        memset(up_cnt, 0, sizeof up_cnt); memset(up_us, 0, sizeof up_us); memset(up_new, 0, sizeof up_new);
    }
}
static void upload_impl(int id){
    GLTex *g = &GT[id];
    D3DObj *t = &OBJ[id];
    u32 w = t->lvl[0].w, h = t->lvl[0].h, pitch = t->lvl[0].pitch, f = t->format;
    const u8 *src = MEM + t->lvl[0].mem;
    /* cada actualizacion usa una textura GL nueva del banco; la anterior se recicla 3 cuadros
       despues (cuando la GPU seguro ya la uso). Asi varias actualizaciones en un mismo cuadro
       (paletas, tiles) no se pisan entre si. */
    /* texturas grandes (>= 512x512) que el juego reescribe cada cuadro (retratos de la pantalla de
       victoria): se comparan con la copia anterior y solo se suben las filas que cambiaron */
    int big = (u64)w * h >= 512 * 512 && !fmt_is_dxt(f);
    u32 y0 = 0, y1 = h;
    if (big && g->tex && g->shadow && g->w == (int)w && g->h == (int)h && g->fmt == (int)f){
        u32 rb = pitch;
        while (y0 < h && !memcmp(g->shadow + y0 * rb, src + y0 * rb, rb)) y0++;
        if (y0 == h){ g->seen = t->dirty; return; }
        /* cambio: subir completa a una textura nueva del banco (escribir sobre la que la GPU aun
           puede estar leyendo causaba glitches momentaneos en el fondo del menu) */
        memcpy(g->shadow, src, (size_t)pitch * h);
        y0 = 0; y1 = h;
    }
    else if (big){ free(g->shadow); g->shadow = malloc(pitch * h); if (g->shadow) memcpy(g->shadow, src, pitch * h); }
    (void)y0; (void)y1;
    if (g->tex) pool_put(g->tex, g->w, g->h, g->fmt);
    g->tex = pool_get(w, h, f);
    int first = g->tex == 0;
    if (first){ glGenTextures(1, &g->tex); sampler_forget(g->tex); }
    glBindTexture(GL_TEXTURE_2D, g->tex); gc_bound_here(g->tex);
    upload_rows(g, t, 0, h, first);
    g->w = w; g->h = h; g->fmt = f;
    g->seen = t->dirty;
    glerr("upload");
}

static GLuint tex_for_stage(int stage){
    int id = tex_index(S.tex[stage]);
    if (!id) return 0;
    D3DObj *t = &OBJ[id];
    GLTex *g = &GT[id];
    if (t->usage & 1){ ensure_rt(id); return g->tex; }
    if (!g->tex || g->seen != t->dirty) upload(id);
    return g->tex;
}


/* ---------------- destino de dibujo ---------------- */
/* diagnostico: secuencia de destinos de dibujo de un cuadro cada 10 s (cada cambio de destino
   es una "escena" de la GPU que carga y guarda toda la imagen) */
static int tseq_on, tseq_n, tseq_id[96], tseq_d[96], n_switch;
static char dlog[3000]; static int dlog_n;
static void bind_target(void){
    int sid = S.rt ? S.rt : S.backbuffer;
    int id = tex_index(sid);
    ensure_rt(id);
    if (cur_fbo_obj != id){
        glBindFramebuffer(GL_FRAMEBUFFER, GT[id].fbo);
        cur_fbo_obj = id;
        n_switch++;
        if (tseq_on && tseq_n < 96){ tseq_id[tseq_n] = id; tseq_d[tseq_n] = 0; tseq_n++; }
    }
    cur_w = GT[id].w; cur_h = GT[id].h;
    if (GC.vp[0] != (int)S.vp.x || GC.vp[1] != (int)S.vp.y || GC.vp[2] != (int)S.vp.w || GC.vp[3] != (int)S.vp.h){
        glViewport(S.vp.x, S.vp.y, S.vp.w, S.vp.h); GC.vp[0] = S.vp.x; GC.vp[1] = S.vp.y; GC.vp[2] = S.vp.w; GC.vp[3] = S.vp.h; }
    if (GC.dr[0] != S.vp.minz || GC.dr[1] != S.vp.maxz){ glDepthRangef(S.vp.minz, S.vp.maxz); GC.dr[0] = S.vp.minz; GC.dr[1] = S.vp.maxz; }
}

/* ---------------- programas (vertices + pixeles) ---------------- */
typedef struct {
    int vs, ps; u32 cmask; int at, tcmask; GLuint prog;
    CgInfo vi, pi;
    GLint loc_vc, loc_pc, loc_fix, loc_at, loc_ts, loc_tofs, loc_s[8];
    int bad, primed;
    float cvc[256][4], cpc[32][4], cts[8][4], ctofs[6][4], cat[4], cfix[4];   /* ultimos valores enviados (para no repetirlos) */
} Prog;
static Prog progs[256]; static int nprogs;

static Shader *get_sh(int id){ D3DObj *o = &OBJ[id]; if (!o->sh) o->sh = shader_parse(o->shader); return o->sh; }

static int compile_failed;
/* cache de shaders compilados en la tarjeta: compilar un shader CG en la Vita tarda ~200 ms
   (tirones al entrar a menus o al aparecer efectos); la segunda vez se carga el binario GXP */
static int n_comp, n_cache;
static GLuint compile(GLenum type, const char *src, const char *what){
    /* cache de shaders compilados: compilar en la Vita tarda 200-400 ms por shader (tirones en
       cortinas y cambios de pantalla). vglGetShaderBinary entrega el formato propio de vitaGL, que
       se vuelve a cargar con glShaderBinary (no con vglShaderGxpBinary: eso dibujaba en negro).
       Se desactiva creando el archivo ux0:data/kof2002um/sin_cache */
    static int usar = -1;
    if (usar < 0){ char k[256]; snprintf(k, sizeof k, "%s/sin_cache", plat_game_dir()); FILE *x = fopen(k, "rb"); usar = !x; if (x) fclose(x);
                   host_log("[gl] cache de shaders: %s\n", usar ? "si" : "no"); }
    u64 tc = plat_time_us();
    u64 h = 1469598103934665603ull ^ type;
    for (const char *c = src; *c; c++){ h ^= (u8)*c; h *= 1099511628211ull; }
    char fn[256];
    snprintf(fn, sizeof fn, "%s/cache2", plat_game_dir()); mkdir(fn, 0777);
    snprintf(fn, sizeof fn, "%s/cache2/%016llx.bin", plat_game_dir(), (unsigned long long)h);
    GLuint s = glCreateShader(type);
    FILE *f = usar ? fopen(fn, "rb") : NULL;
    if (f){
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        void *bin = malloc(n > 0 ? n : 1);
        int ok = n > 0 && fread(bin, 1, n, f) == (size_t)n;
        fclose(f);
        if (ok){
            glShaderBinary(1, &s, 0, bin, (GLsizei)n);
            free(bin); n_cache++;
            T_COMP += plat_time_us() - tc;
            return s;
        }
        free(bin);
    }
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok){
        compile_failed = 1;
        char log[1024] = ""; glGetShaderInfoLog(s, sizeof log, NULL, log);
        host_log("[gl] ERROR compilando %s:\n%s\n--- fuente ---\n%s\n", what, log, src);
    } else if (usar){
        static u8 *bin; if (!bin) bin = malloc(512 * 1024);
        GLsizei len = 0;
        vglGetShaderBinary(s, 512 * 1024, &len, bin);
        if (len > 0 && (f = fopen(fn, "wb"))){ fwrite(bin, 1, len, f); fclose(f); }
    }
    n_comp++;
    T_COMP += plat_time_us() - tc;
    return s;
}

/* vertice: elementos de la declaracion actual (o del FVF) */
typedef struct { int usage, index, type, offset; } VElem;
static int cur_elems(VElem *e){
    int n = 0;
    if (S.decl){
        D3DObj *d = &OBJ[S.decl];
        for (int i = 0; i < d->ndecl && n < 16; i++){
            if (d->decl[i].stream != 0) continue;
            e[n].usage = d->decl[i].usage; e[n].index = d->decl[i].index; e[n].type = d->decl[i].type; e[n].offset = d->decl[i].offset; n++;
        }
        return n;
    }
    u32 fvf = S.fvf, off = 0, p = fvf & 0x400E;
    if (p == 4){ e[n].usage = 9; e[n].index = 0; e[n].type = 3; e[n].offset = 0; n++; off = 16; }
    else { e[n].usage = 0; e[n].index = 0; e[n].type = 2; e[n].offset = 0; n++; off = 12; if (p >= 6 && p <= 0xE) off += 4 * ((p - 4) / 2); }
    if (fvf & 0x10){ e[n].usage = 3; e[n].index = 0; e[n].type = 2; e[n].offset = off; n++; off += 12; }
    if (fvf & 0x20) off += 4;
    if (fvf & 0x40){ e[n].usage = 10; e[n].index = 0; e[n].type = 4; e[n].offset = off; n++; off += 4; }
    if (fvf & 0x80){ e[n].usage = 10; e[n].index = 1; e[n].type = 4; e[n].offset = off; n++; off += 4; }
    for (u32 t = 0; t < ((fvf >> 8) & 15) && n < 16; t++){
        u32 ff = (fvf >> (16 + 2 * t)) & 3; int sz = ff == 0 ? 2 : ff == 1 ? 3 : ff == 2 ? 4 : 1;
        e[n].usage = 5; e[n].index = t; e[n].type = sz - 1; e[n].offset = off; n++; off += 4 * sz;
    }
    return n;
}

static void gpu_selftest(const char *psrc, int psid);
/* archivo "con_discard": volver a usar siempre la prueba alfa en el shader (como antes) */
static int at_forced(void){ static int v = -1; if (v < 0){ char fn[256]; snprintf(fn, sizeof fn, "%s/con_discard", plat_game_dir()); FILE *k = fopen(fn, "rb"); v = k != NULL; if (k) fclose(k); host_log("[gl] discard solo con prueba alfa: %s\n", v ? "NO" : "si"); } return v; }
static Prog *get_prog(void){
    Shader *vs = get_sh(S.vs), *ps = get_sh(S.ps);
    /* que atributos del shader de vertices son D3DCOLOR (necesitan .zyxw) */
    VElem el[16]; int ne = cur_elems(el);
    u32 cmask = 0; int k = 0;
    for (int i = 0; i < vs->ndcl; i++){
        if (vs->dcl[i].type != 1) continue;
        for (int j = 0; j < ne; j++) if (el[j].usage == vs->dcl[i].usage && el[j].index == vs->dcl[i].uindex && el[j].type == 4) cmask |= 1u << k;
        k++;
    }
    int at = (S.rs[15] && S.rs[25] != 8) || at_forced();
    for (int i = 0; i < nprogs; i++) if (progs[i].vs == S.vs && progs[i].ps == S.ps && progs[i].cmask == cmask && progs[i].at == at) return &progs[i];
    if (nprogs >= 256) return &progs[0];
    Prog *p = &progs[nprogs++];
    memset(p, 0, sizeof *p);
    p->vs = S.vs; p->ps = S.ps; p->cmask = cmask; p->at = at;
    extern int CG_ALPHATEST, CG_TCOFS, CG_TCOFS_MASK;
    { static int k = -1; if (k < 0){ char fn[256]; snprintf(fn, sizeof fn, "%s/sin_tcofs", plat_game_dir()); FILE *f = fopen(fn, "rb"); k = f != NULL; if (f) fclose(f);
        host_log("[gl] lectura de indice directa (desplazamiento en vertices): %s\n", k ? "NO" : "si"); } CG_TCOFS = !k; }
    CG_ALPHATEST = at;
    char *psrc = cg_pixel(ps, &p->pi);
    CG_ALPHATEST = 1;
    CG_TCOFS_MASK = 0;
    for (int t = 0; t < 6; t++) if (p->pi.tc_samp[t] >= 0) CG_TCOFS_MASK |= 1 << t;
    char *vsrc = cg_vertex(vs, cmask, &p->vi);
    p->tcmask = CG_TCOFS_MASK;
    CG_TCOFS_MASK = 0;
    host_log("[gl] programa nuevo vs#%d ps#%d%s\n", S.vs, S.ps, at ? " (prueba alfa)" : "");
    if (0) gpu_selftest(psrc, S.ps);   /* autoprueba de paletas: ya no hace falta */
    if (p->vi.error || p->pi.error) host_log("[gl] aviso: traduccion incompleta vs#%d ps#%d\n", S.vs, S.ps);
    compile_failed = 0;
    GLuint v = compile(GL_CG_VERTEX_SHADER_EXT, vsrc, "vertices");
    GLuint f = compile(GL_CG_FRAGMENT_SHADER_EXT, psrc, "pixeles");
    if (compile_failed){
        /* enlazar un shader que no compilo truena dentro de vitaGL: se marca y no se dibuja */
        host_log("[gl] programa vs#%d ps#%d descartado (no compilo)\n", S.vs, S.ps);
        p->bad = 1; free(vsrc); free(psrc); return p;
    }
    p->prog = glCreateProgram();
    glAttachShader(p->prog, v);
    glAttachShader(p->prog, f);
    for (int i = 0; i < p->vi.nin; i++){ char n[8]; sprintf(n, "a%d", i); glBindAttribLocation(p->prog, i, n); }
    glLinkProgram(p->prog);
    GLint ok = 0; glGetProgramiv(p->prog, GL_LINK_STATUS, &ok);
    if (!ok){ char log[1024] = ""; glGetProgramInfoLog(p->prog, sizeof log, NULL, log); host_log("[gl] ERROR enlazando vs#%d ps#%d: %s\n", S.vs, S.ps, log); p->bad = 1; }
    p->loc_vc = glGetUniformLocation(p->prog, "vc");
    p->loc_pc = glGetUniformLocation(p->prog, "pc");
    p->loc_fix = glGetUniformLocation(p->prog, "u_fix");
    p->loc_at = glGetUniformLocation(p->prog, "u_at");
    p->loc_ts = glGetUniformLocation(p->prog, "u_ts");
    p->loc_tofs = p->tcmask ? glGetUniformLocation(p->prog, "u_tofs") : -1;
    for (int s = 0; s < 8; s++){ char n[8]; sprintf(n, "s%d", s); p->loc_s[s] = (p->pi.samplers >> s) & 1 ? glGetUniformLocation(p->prog, n) : -1; }
    host_log("[gl] programa %d: vs#%d ps#%d atributos=%d vc=%d pc=%d samplers=%x ok=%d\n", nprogs, S.vs, S.ps, p->vi.nin, p->vi.nvc, p->pi.npc, p->pi.samplers, ok);
    free(vsrc); free(psrc);
    glerr("get_prog");
    return p;
}


/* ---------------- autoprueba de la GPU: busqueda en paleta como hace el juego ----------------
   Dibuja con el shader de pixeles traducido una rampa de indices 0..255 (textura L8) contra una
   paleta de prueba de 256x1 y compara lo que sale de la GPU con lo esperado. */
static void gpu_selftest(const char *psrc, int psid){
    static const char *vt =
        "void main(float4 a0, float4 a1, out float4 o_pos : POSITION, out float4 o_v6 : TEXCOORD6, out float4 o_v0 : TEXCOORD0)\n"
        "{ o_pos = a0; o_v6 = float4(0.0, 0.0, 0.0, 1.0); o_v0 = a1; }\n";
    compile_failed = 0;
    GLuint v = compile(GL_CG_VERTEX_SHADER_EXT, vt, "prueba-v"), f = compile(GL_CG_FRAGMENT_SHADER_EXT, psrc, "prueba-p");
    if (compile_failed) return;
    GLuint pr = glCreateProgram(); glAttachShader(pr, v); glAttachShader(pr, f);
    glBindAttribLocation(pr, 0, "a0"); glBindAttribLocation(pr, 1, "a1"); glLinkProgram(pr);
    u8 ramp[256], pal[256 * 4];
    for (int i = 0; i < 256; i++){ ramp[i] = (u8)i; pal[4 * i] = (u8)i; pal[4 * i + 1] = (u8)(i * 3); pal[4 * i + 2] = (u8)(255 - i); pal[4 * i + 3] = 255; }
    GLuint tx[3]; glGenTextures(3, tx);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, tx[0]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, 256, 1, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, ramp);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, tx[1]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 256, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, pal);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, tx[2]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 256, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    GLuint fb; glGenFramebuffers(1, &fb); glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tx[2], 0);
    glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, 0);
    glViewport(0, 0, 256, 8); glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_SCISSOR_TEST); glColorMask(1, 1, 1, 1);
    glUseProgram(pr);
    for (int s = 0; s < 2; s++){ char n[8]; sprintf(n, "s%d", s); glUniform1i(glGetUniformLocation(pr, n), s); }
    float ts[8][4]; memset(ts, 0, sizeof ts);
    for (int s = 0; s < 2; s++){ ts[s][0] = 256; ts[s][1] = 1; ts[s][2] = 1.0f / 256; ts[s][3] = 1; }
    GLint l = glGetUniformLocation(pr, "u_ts"); if (l >= 0) glUniform4fv(l, 8, ts[0]);
    float at[4] = {0}; l = glGetUniformLocation(pr, "u_at"); if (l >= 0) glUniform4fv(l, 1, at);
    float pc[8][4]; memset(pc, 0, sizeof pc); l = glGetUniformLocation(pr, "pc"); if (l >= 0) glUniform4fv(l, 2, pc[0]);
    static float pos[16] = { -1, -1, 0, 1,  1, -1, 0, 1,  -1, 1, 0, 1,  1, 1, 0, 1 };
    static float uv[16] = { 0, 0, 0, 1,  1, 0, 0, 1,  0, 1, 0, 1,  1, 1, 0, 1 };
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 16, pos);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 16, uv);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(0); glDisableVertexAttribArray(1);
    gc_invalidate();
    static u8 px[256 * 8 * 4];
    glReadPixels(0, 0, 256, 8, GL_RGBA, GL_UNSIGNED_BYTE, px);
    int bad = 0; char b[400]; int n = 0;
    for (int i = 0; i < 256; i++){
        const u8 *q = px + 4 * (256 * 4 + i);
        int ok = q[0] == pal[4 * i] && q[1] == pal[4 * i + 1] && q[2] == pal[4 * i + 2];
        if (!ok){ if (bad < 12) n += snprintf(b + n, sizeof b - n, " %d->(%d,%d,%d)", i, q[0], q[1], q[2]); bad++; }
    }
    host_log("[prueba gpu] ps#%d: %d de 256 colores mal;%s\n", psid, bad, b);
    { const u8 *q = px + 4 * (256 * 4); host_log("[prueba gpu] ps#%d muestras: 0=(%d,%d,%d,%d) 10=(%d,%d,%d,%d) 128=(%d,%d,%d,%d) 200=(%d,%d,%d,%d)\n", psid,
        q[0], q[1], q[2], q[3], q[40], q[41], q[42], q[43], q[512], q[513], q[514], q[515], q[800], q[801], q[802], q[803]); }
    glBindFramebuffer(GL_FRAMEBUFFER, 0); cur_fbo_obj = -1;
    glDeleteFramebuffers(1, &fb); glDeleteTextures(3, tx); glDeleteProgram(pr);
    glActiveTexture(GL_TEXTURE0);
    glerr("prueba gpu");
}

/* ---------------- estados ---------------- */
static GLenum blend_f(u32 f){
    switch (f){
        case 1: return GL_ZERO; case 2: return GL_ONE; case 3: return GL_SRC_COLOR; case 4: return GL_ONE_MINUS_SRC_COLOR;
        case 5: return GL_SRC_ALPHA; case 6: return GL_ONE_MINUS_SRC_ALPHA; case 7: return GL_DST_ALPHA; case 8: return GL_ONE_MINUS_DST_ALPHA;
        case 9: return GL_DST_COLOR; case 10: return GL_ONE_MINUS_DST_COLOR; case 11: return GL_SRC_ALPHA_SATURATE;
        default: return GL_ONE;
    }
}
static GLenum cmp_f(u32 f){
    switch (f){
        case 1: return GL_NEVER; case 2: return GL_LESS; case 3: return GL_EQUAL; case 4: return GL_LEQUAL;
        case 5: return GL_GREATER; case 6: return GL_NOTEQUAL; case 7: return GL_GEQUAL; default: return GL_ALWAYS;
    }
}
static void apply_states(void){
    int be = S.rs[27] ? 1 : 0;
    if (GC.blend != be){ if (be) glEnable(GL_BLEND); else glDisable(GL_BLEND); GC.blend = be; }
    if (be){
        GLenum bs = blend_f(S.rs[19]), bd = blend_f(S.rs[20]);
        if (GC.bs != bs || GC.bd != bd){ glBlendFunc(bs, bd); GC.bs = bs; GC.bd = bd; }
        u32 op = S.rs[171];
        GLenum eq = op == 2 ? GL_FUNC_SUBTRACT : op == 3 ? GL_FUNC_REVERSE_SUBTRACT : op == 4 ? GL_MIN : op == 5 ? GL_MAX : GL_FUNC_ADD;
        if (GC.be != eq){ glBlendEquation(eq); GC.be = eq; }
    }
    int de = S.rs[7] ? 1 : 0;
    if (GC.depth != de){ if (de) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST); GC.depth = de; }
    if (de){
        GLenum df = cmp_f(S.rs[23]); int dm = S.rs[14] ? 1 : 0;
        if (GC.df != df){ glDepthFunc(df); GC.df = df; }
        if (GC.dm != dm){ glDepthMask(dm ? GL_TRUE : GL_FALSE); GC.dm = dm; }
    }
    int se = S.rs[174] ? 1 : 0;
    if (GC.sc != se){ if (se) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST); GC.sc = se; }
    if (se){
        int r[4] = { S.scissor[0], S.scissor[1], S.scissor[2] - S.scissor[0], S.scissor[3] - S.scissor[1] };
        if (memcmp(r, GC.scr, sizeof r)){ glScissor(r[0], r[1], r[2], r[3]); memcpy(GC.scr, r, sizeof r); }
    }
    int m = S.rs[168] & 15;
    if (GC.cm != m){ glColorMask(m & 1, (m >> 1) & 1, (m >> 2) & 1, (m >> 3) & 1); GC.cm = m; }
}
static void apply_sampler(int stage, GLuint tx){
    /* glTexParameteri es caro en vitaGL: se recuerda lo aplicado a cada textura */
    u32 key = S.ss[stage][6] | S.ss[stage][5] << 4 | S.ss[stage][1] << 8 | S.ss[stage][2] << 12;
    u32 h = (tx * 2654435761u) >> 20;
    if (sk[h] == tx && sv[h] == key) return;
    sk[h] = tx; sv[h] = key;
    u32 mn = S.ss[stage][6], mg = S.ss[stage][5];
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mn == 2 ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mg == 2 ? GL_LINEAR : GL_NEAREST);
    u32 au = S.ss[stage][1], av = S.ss[stage][2];
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, au == 1 ? GL_REPEAT : au == 2 ? GL_MIRRORED_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, av == 1 ? GL_REPEAT : av == 2 ? GL_MIRRORED_REPEAT : GL_CLAMP_TO_EDGE);
}

/* ---------------- dibujo ---------------- */
static const u8 *vptr_override;
void gl_flush(void);
typedef struct { int k, on, type, offset; } AttrBind;
static AttrBind ab[16]; static int nab;
static int setup_only, vc_identity;   /* lote: preparar estado sin dibujar / matriz identidad (vertices ya transformados) */
static void draw_now(u32 prim, u32 count, u32 vbase, u32 stride, u32 ibase, u32 ifmt){
    u64 t0 = plat_time_us();
    draw_calls++;
    if (!S.vs || !S.ps){ static int once; if (!once++) host_log("[gl] aviso: dibujo sin shaders (tuberia fija) ignorado\n"); return; }
    GLenum mode; u32 nv;
    switch (prim){
        case 4: mode = GL_TRIANGLES; nv = count * 3; break;
        case 5: mode = GL_TRIANGLE_STRIP; nv = count + 2; break;
        case 6: mode = GL_TRIANGLE_FAN; nv = count + 2; break;
        case 2: mode = GL_LINES; nv = count * 2; break;
        case 3: mode = GL_LINE_STRIP; nv = count + 1; break;
        case 1: mode = GL_POINTS; nv = count; break;
        default: return;
    }
    bind_target(); need_depth();
    if (tseq_on && tseq_n){ tseq_d[tseq_n - 1]++;
        if (dlog_n < (int)sizeof dlog - 64) dlog_n += snprintf(dlog + dlog_n, sizeof dlog - dlog_n, " [#%d ps%d %s%s%s%s n%d]", cur_fbo_obj, S.ps,
            S.rs[27] ? "B" : "-", (S.rs[15] && S.rs[25] != 8) ? "A" : "-", S.rs[7] ? "Z" : "-", S.rs[14] ? "W" : "-", count); }
    Prog *p = get_prog();
    if (p->bad) return;
    gc_prog(p->prog);
    /* atributos */
    Shader *vs = get_sh(S.vs);
    VElem el[16]; int ne = cur_elems(el);
    int k = 0; nab = 0;
    for (int i = 0; i < vs->ndcl && k < 16; i++){
        if (vs->dcl[i].type != 1) continue;
        int found = -1;
        for (int j = 0; j < ne; j++) if (el[j].usage == vs->dcl[i].usage && el[j].index == vs->dcl[i].uindex) found = j;
        if (found < 0 && vs->dcl[i].usage == 0) for (int j = 0; j < ne; j++) if (el[j].usage == 9) found = j;
        if (found < 0){ gc_attr(k, 0); glVertexAttrib4f(k, 0, 0, 0, 1); ab[nab].k = k; ab[nab].on = 0; nab++; k++; continue; }
        const VElem *e = &el[found];
        ab[nab].k = k; ab[nab].on = 1; ab[nab].type = e->type; ab[nab].offset = e->offset; nab++;
        const void *ptr = (vptr_override ? vptr_override : MEM + vbase) + e->offset;
        gc_attr(k, 1);
        switch (e->type){
            case 0: case 1: case 2: case 3: glVertexAttribPointer(k, e->type + 1, GL_FLOAT, GL_FALSE, stride, ptr); break;
            case 4: glVertexAttribPointer(k, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, ptr); break;
            case 5: glVertexAttribPointer(k, 4, GL_UNSIGNED_BYTE, GL_FALSE, stride, ptr); break;
            case 6: glVertexAttribPointer(k, 2, GL_SHORT, GL_FALSE, stride, ptr); break;
            case 7: glVertexAttribPointer(k, 4, GL_SHORT, GL_FALSE, stride, ptr); break;
            case 8: glVertexAttribPointer(k, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, ptr); break;
            default: glVertexAttribPointer(k, 4, GL_FLOAT, GL_FALSE, stride, ptr); break;
        }
        k++;
    }
    /* constantes */
    /* solo se envian las constantes que cambiaron desde el ultimo dibujo con este programa */
#define UNI(loc, n, src, cache) do { if ((loc) >= 0 && (!p->primed || memcmp((cache), (src), 16 * (n)))){ memcpy((cache), (src), 16 * (n)); glUniform4fv((loc), (n), (const float *)(src)); } } while (0)
    if (vc_identity){
        static float vt[256][4];
        memcpy(vt, S.vsc, 16 * p->vi.nvc);
        memset(vt, 0, 64); vt[0][0] = vt[1][1] = vt[2][2] = vt[3][3] = 1.0f;
        UNI(p->loc_vc, p->vi.nvc, vt[0], p->cvc[0]);
    } else UNI(p->loc_vc, p->vi.nvc, S.vsc[0], p->cvc[0]);
    UNI(p->loc_pc, p->pi.npc, S.psc[0], p->cpc[0]);
    { float fx[4] = { -0.03f / (S.vp.w ? S.vp.w : 1), 1.0f / (S.vp.h ? S.vp.h : 1), 0, 0 };   /* x: 1/64 de pixel hacia dentro, para no caer justo en el borde del texel (lineas rojas) */   /* x: la Vita ya cae en el centro de D3D9 (medido con la cortina) */
      UNI(p->loc_fix, 1, fx, p->cfix); }
    {   float at[4] = { 0, 0, 0, 0 };
        if (S.rs[15] && S.rs[25] != 8){ at[0] = 1; at[1] = (S.rs[24] & 255) / 255.0f; if (S.rs[25] == 7) at[1] -= 0.5f / 255.0f; }
        UNI(p->loc_at, 1, at, p->cat);
    }
    /* texturas */
    float ts[8][4]; memset(ts, 0, sizeof ts);
    for (int s = 0; s < 8; s++){
        if (p->loc_s[s] < 0) continue;
        /* activar la unidad ANTES de preparar la textura: upload() hace glBindTexture y antes
           pisaba la textura de la etapa anterior (sprites dibujados con la paleta = rayas/colores) */
        gc_active(s);
        GLuint tx = tex_for_stage(s);
        {   /* muestreo puntual: se ajusta la coordenada al centro del texel (como en D3D9) para que la
               poca precision de la GPU no escoja el texel vecino (colores de paleta equivocados) */
            int id = tex_index(S.tex[s]);
            if (id && S.ss[s][5] != 2 && S.ss[s][6] != 2 && GT[id].w && GT[id].h){
                ts[s][0] = (float)GT[id].w; ts[s][1] = (float)GT[id].h; ts[s][2] = 1.0f / GT[id].w; ts[s][3] = 1.0f / GT[id].h;
            }
        }
        gc_bind(s, tx);
        gc_active(s);
        apply_sampler(s, tx);
        if (!p->primed) glUniform1i(p->loc_s[s], s);
    }
    gc_active(0);
    UNI(p->loc_ts, 8, ts[0], p->cts[0]);
    if (p->loc_tofs >= 0){
        float to[6][4]; memset(to, 0, sizeof to);
        for (int t = 0; t < 6; t++){ int k = p->pi.tc_samp[t]; if (k >= 0 && ts[k][0] > 0){ to[t][0] = 0.02f * ts[k][2]; to[t][1] = 0.02f * ts[k][3]; } }
        UNI(p->loc_tofs, 6, to[0], p->ctofs[0]);
    }
    p->primed = 1;
    apply_states();
    if (trace_on){
        /* volcado para estudiar la cortina en PC: texturas, constantes y vertices del cuadro */
        static FILE *dv; static int nd;
        if (!dv){ char fn[256]; snprintf(fn, sizeof fn, "%s/dump", plat_game_dir()); mkdir(fn, 0777);
                  snprintf(fn, sizeof fn, "%s/dump/dibujos.bin", plat_game_dir()); dv = fopen(fn, "wb"); }
        if (dv && nd < 4000){
            int t0i = tex_index(S.tex[0]), t1i = tex_index(S.tex[1]);
            u32 hdr[16] = { 0x57415244, (u32)S.vs, (u32)S.ps, prim, count, (u32)S.rt, (u32)t0i, (u32)t1i, stride, ibase, (u32)ne, 0, 0, 0, 0, 0 };
            fwrite(hdr, 4, 16, dv);
            fwrite(el, sizeof(VElem), 16, dv);
            fwrite(S.vsc[0], 16, 8, dv); fwrite(S.psc[0], 16, 8, dv);
            u32 nvb = nv * stride; fwrite(&nvb, 4, 1, dv); fwrite(MEM + vbase, 1, nvb, dv);
            for (int k2 = 0; k2 < 2; k2++){
                int ti = k2 ? t1i : t0i; static u8 saved[GT_MAX];
                if (ti && !saved[ti] && !(OBJ[ti].usage & 1) && OBJ[ti].lvl[0].mem){
                    saved[ti] = 1; char fn[256];
                    snprintf(fn, sizeof fn, "%s/dump/tex%d_%ux%u_f%u.bin", plat_game_dir(), ti, OBJ[ti].lvl[0].w, OBJ[ti].lvl[0].h, OBJ[ti].format);
                    FILE *tf = fopen(fn, "wb"); if (tf){ fwrite(MEM + OBJ[ti].lvl[0].mem, 1, OBJ[ti].lvl[0].pitch * OBJ[ti].lvl[0].h, tf); fclose(tf); }
                }
            }
            nd++;
        }
    }
    if (0){
        char l[300]; int t0i = tex_index(S.tex[0]), t1i = tex_index(S.tex[1]);
        const float *pv = (const float *)(MEM + vbase);
        snprintf(l, sizeof l, "vs%d ps%d prim%d n%u rt%d t0=%d(%ux%u f%u%s) t1=%d blend%u %u/%u at%u/%u z%u/%u cw%x sc%u vp%d,%d,%d,%d v0=%.0f,%.0f",
            S.vs, S.ps, prim, count, S.rt, t0i, t0i ? OBJ[t0i].lvl[0].w : 0, t0i ? OBJ[t0i].lvl[0].h : 0, t0i ? OBJ[t0i].format : 0,
            t0i && (OBJ[t0i].usage & 1) ? " RT" : "", t1i, S.rs[27], S.rs[19], S.rs[20], S.rs[15], S.rs[24], S.rs[7], S.rs[14], S.rs[168], S.rs[174],
            S.vp.x, S.vp.y, S.vp.w, S.vp.h, ibase ? 0.0 : pv[0], ibase ? 0.0 : pv[1]);
        trace_line(l);
    }
    for (int i = k; i < 16; i++) if (GC.attr != 0xFFFFFFFFu && (GC.attr & (1u << i))) gc_attr(i, 0);
    if (setup_only){ T_DRAW += plat_time_us() - t0; return; }
    u64 tg = plat_time_us();
    if (ibase) glDrawElements(mode, nv, ifmt == 102 ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT, MEM + ibase);
    else glDrawArrays(mode, 0, nv);
    T_GLDRAW += plat_time_us() - tg;
    for (int i = k; i < 16; i++) if (GC.attr & (1u << i)) gc_attr(i, 0);
    glerr("draw");
    T_DRAW += plat_time_us() - t0;
}

/* ---------------- lotes: juntar dibujos seguidos con el mismo estado ----------------
   La seleccion de personajes (~370 dibujos) y la cortina (~1200 cuadritos) mandaban cada
   rectangulo por separado; ahora los rectangulos con el mismo estado se envian juntos. */
static u8 *bbuf; static u32 bcap, bnv, bstride;
static int bactive, btb;
static u32 state_ver, bver;
static void state_touch(void){ state_ver++; }
/* ---- lotes de rectangulos ----
   La seleccion de personajes (~370 dibujos) y la cortina (~1200 cuadritos) mandan cada rectangulo
   por separado y cambian la matriz de posicion (constantes c0-c3) antes de cada uno. Si el shader
   de vertices solo usa c0-c3 para la posicion, aqui se transforman los vertices en la CPU y se
   dibujan todos juntos con matriz identidad. El estado del lote se prepara en GL al empezarlo;
   al cerrarlo solo se apuntan los vertices y se dibuja. */
typedef struct { u32 rs[256]; u32 ss[8][14]; int tex[8], dirty[8]; int vs, ps, decl, rt, depth; u32 fvf, stride; Viewport vp; s32 sc[4]; float psc[32][4]; float vsc[16][4]; } BKey;
static BKey bkey, tkey;
static void make_key(BKey *k, u32 stride, int tb){
    memcpy(k->rs, S.rs, sizeof k->rs); memcpy(k->ss, S.ss, sizeof k->ss);
    for (int i = 0; i < 8; i++){ int t = tex_index(S.tex[i]); k->tex[i] = t; k->dirty[i] = t ? OBJ[t].dirty : 0; }
    k->vs = S.vs; k->ps = S.ps; k->decl = S.decl; k->rt = S.rt; k->depth = S.depth; k->fvf = S.fvf; k->stride = stride;
    k->vp = S.vp; memcpy(k->sc, S.scissor, sizeof k->sc);
    memcpy(k->psc, S.psc, sizeof k->psc); memcpy(k->vsc, S.vsc, sizeof k->vsc);
    if (tb) memset(k->vsc, 0, 64);
}
/* 1 = el shader de vertices usa c0-c3 solo para calcular la posicion a partir de la posicion */
static signed char vtonly[GT_MAX];
static int vs_transform_only(int id){
    if (vtonly[id]) return vtonly[id] == 1;
    Shader *v = get_sh(id); int ok = !v->ps && !v->bad;
    int taint[32] = {0}, posin = -1, posout = -1;
    for (int i = 0; i < v->ndcl; i++){
        if (v->dcl[i].type == 1 && v->dcl[i].usage == 0) posin = v->dcl[i].idx;
        if (v->dcl[i].type == 6 && v->dcl[i].usage == 0) posout = v->dcl[i].idx;
    }
    if (posin < 0) ok = 0;
    for (int i = 0; ok && i < v->nins; i++){
        const ShIns *in = &v->ins[i];
        if (in->op == 31 || in->op == 81 || in->op == 0) continue;            /* dcl, def, nop */
        int t = 0, other = 0;
        for (int q = 0; q < in->nsrc; q++){
            const ShSrc *a = &in->s[q];
            if (a->rel) other = 1;
            if (a->type == 2){ if (a->idx > 3 || v->hasdef[a->idx]) other = 1; else t = 1; }
            else if (a->type == 0 && taint[a->idx & 31]) t = 1;
            else if (a->type == 1 && a->idx != posin) other = 1;
        }
        int isposout = (in->d.type == 4 && in->d.idx == 0) || (in->d.type == 6 && in->d.idx == posout);
        if (in->d.type == 0){ if (t && other) ok = 0; taint[in->d.idx & 31] = t; }
        else if (isposout){ if (other) ok = 0; }
        else if (t) ok = 0;
        if (in->op >= 25 && in->op <= 30) ok = 0;   /* llamadas / bucles */
    }
    vtonly[id] = ok ? 1 : 2;
    host_log("[gl] shader de vertices #%d: %s\n", id, ok ? "solo posicion (se puede agrupar)" : "general");
    return ok;
}
static float (*vsc_src)[4];
static const float *vsc_cb(int i, ShCtx *x){ const Shader *sh = x->sh; return (i < 256 && sh->hasdef[i]) ? sh->defc[i] : vsc_src[i & 255]; }
static int bpos_off, bpos_type;
/* forma rapida: salida_i = base_i + suma_j v_j * c[map(i,j)] (se deduce una vez por shader corriendo el
   interprete con constantes de prueba; si no cuadra se usa el interprete en cada vertice) */
typedef struct { signed char map[4][4]; float base[4]; int ok; } VForm;
static VForm vform[GT_MAX]; static signed char vform_done[GT_MAX];
static void run_pos(Shader *v, const float *pin, float (*c)[4], float out[4]){
    ShCtx x; memset(&x, 0, sizeof x); x.sh = v; x.c = vsc_cb; vsc_src = c;
    for (int i = 0; i < v->ndcl; i++) if (v->dcl[i].type == 1 && v->dcl[i].usage == 0) memcpy(x.v[v->dcl[i].idx & 15], pin, 16);
    shader_run(v, &x);
    float *o = x.opos;
    if (v->major >= 3) for (int i = 0; i < v->ndcl; i++) if (v->dcl[i].type == 6 && v->dcl[i].usage == 0) o = x.o[v->dcl[i].idx & 15];
    memcpy(out, o, 16);
}
static VForm *get_form(int id){
    if (vform_done[id]) return &vform[id];
    vform_done[id] = 1;
    VForm *f = &vform[id]; Shader *v = get_sh(id);
    static float c[256][4]; memset(c, 0, sizeof c);
    float z[4] = { 0, 0, 0, 0 }, o[4];
    run_pos(v, z, c, f->base);
    memset(f->map, -1, sizeof f->map);
    for (int j = 0; j < 4; j++){
        float e[4] = { 0, 0, 0, 0 }; e[j] = 1;
        for (int k = 0; k < 16; k++){
            memset(c, 0, 16 * 16); c[k >> 2][k & 3] = 1;
            run_pos(v, e, c, o);
            for (int i = 0; i < 4; i++) if (o[i] - f->base[i] > 0.5f) f->map[i][j] = (signed char)k;
        }
    }
    /* comprobacion con valores cualquiera */
    f->ok = 1;
    for (int k = 0; k < 16; k++) c[k >> 2][k & 3] = 0.37f * k - 1.3f;
    float t[4] = { 3.5f, -2.25f, 0.75f, 1.0f }, r[4];
    run_pos(v, t, c, o);
    for (int i = 0; i < 4; i++){
        r[i] = f->base[i];
        for (int j = 0; j < 4; j++) if (f->map[i][j] >= 0) r[i] += t[j] * c[f->map[i][j] >> 2][f->map[i][j] & 3];
        if (fabsf(r[i] - o[i]) > 1e-3f * (1 + fabsf(o[i]))) f->ok = 0;
    }
    host_log("[gl] shader de vertices #%d: forma rapida %s\n", id, f->ok ? "si" : "no");
    return f;
}
static void transform_vertex(u8 *vx){
    float pin[4] = { 0, 0, 0, 1 };
    memcpy(pin, vx + bpos_off, bpos_type == 3 ? 16 : 12);
    VForm *fm = get_form(S.vs);
    if (fm->ok){
        float o[4];
        for (int i = 0; i < 4; i++){
            float r = fm->base[i];
            for (int j = 0; j < 4; j++){ int m = fm->map[i][j]; if (m >= 0) r += pin[j] * S.vsc[m >> 2][m & 3]; }
            o[i] = r;
        }
        /* con posicion float4 se guarda la posicion de recorte completa (sin dividir entre w):
           dividir rompia la perspectiva del tunel del menu (textura doble/deformada) */
        if (bpos_type == 3) memcpy(vx + bpos_off, o, 16);
        else { float w = o[3] != 0 ? o[3] : 1, q[3] = { o[0] / w, o[1] / w, o[2] / w }; memcpy(vx + bpos_off, q, 12); }
        return;
    }
    Shader *v = get_sh(S.vs);
    ShCtx x; memset(&x, 0, sizeof x); x.sh = v; x.c = vsc_cb; vsc_src = S.vsc;
    for (int i = 0; i < v->ndcl; i++) if (v->dcl[i].type == 1 && v->dcl[i].usage == 0) memcpy(x.v[v->dcl[i].idx & 15], pin, 16);
    shader_run(v, &x);
    float *o = x.opos;
    if (v->major >= 3) for (int i = 0; i < v->ndcl; i++) if (v->dcl[i].type == 6 && v->dcl[i].usage == 0) o = x.o[v->dcl[i].idx & 15];
    if (bpos_type == 3) memcpy(vx + bpos_off, o, 16);
    else { float w = o[3] != 0 ? o[3] : 1, q[3] = { o[0] / w, o[1] / w, o[2] / w }; memcpy(vx + bpos_off, q, 12); }
}
/* posicion float3: solo se puede agrupar si la w resultante es 1 (sin perspectiva) */
static int w_is_one(const u8 *v, u32 n, u32 stride){
    VForm *fm = get_form(S.vs);
    if (!fm->ok) return 0;
    for (u32 k = 0; k < n; k++){
        float pin[4] = { 0, 0, 0, 1 }; memcpy(pin, v + k * stride + bpos_off, 12);
        float r = fm->base[3];
        for (int j = 0; j < 4; j++){ int m = fm->map[3][j]; if (m >= 0) r += pin[j] * S.vsc[m >> 2][m & 3]; }
        if (fabsf(r - 1.0f) > 1e-6f) return 0;
    }
    return 1;
}
void gl_flush(void){
    if (!bactive) return;
    bactive = 0;
    u64 tg = plat_time_us();
    for (int i = 0; i < nab; i++){
        if (!ab[i].on) continue;
        const void *ptr = bbuf + ab[i].offset; int k = ab[i].k; u32 st = bstride;
        switch (ab[i].type){
            case 0: case 1: case 2: case 3: glVertexAttribPointer(k, ab[i].type + 1, GL_FLOAT, GL_FALSE, st, ptr); break;
            case 4: case 8: glVertexAttribPointer(k, 4, GL_UNSIGNED_BYTE, GL_TRUE, st, ptr); break;
            case 5: glVertexAttribPointer(k, 4, GL_UNSIGNED_BYTE, GL_FALSE, st, ptr); break;
            case 6: glVertexAttribPointer(k, 2, GL_SHORT, GL_FALSE, st, ptr); break;
            case 7: glVertexAttribPointer(k, 4, GL_SHORT, GL_FALSE, st, ptr); break;
            default: glVertexAttribPointer(k, 4, GL_FLOAT, GL_FALSE, st, ptr); break;
        }
    }
    glDrawArrays(GL_TRIANGLES, 0, bnv);
    T_GLDRAW += plat_time_us() - tg; T_DRAW += plat_time_us() - tg;
}
static void append(u32 prim, u32 count, const u8 *v, u32 stride){
    u32 add = prim == 5 ? 6 : count * 3;
    if ((bnv + add) * stride > bcap){ bcap = (bnv + add) * stride * 2 + 65536; bbuf = realloc(bbuf, bcap); }
    u8 *d = bbuf + bnv * stride;
    if (prim == 5){   /* tira de 4 vertices -> 2 triangulos (0,1,2) (2,1,3) */
        static const int ord[6] = { 0, 1, 2, 2, 1, 3 };
        for (int i = 0; i < 4; i++) memcpy(d + ord[i] * 0 + i * stride, v + i * stride, stride);
        if (btb) for (int i = 0; i < 4; i++) transform_vertex(d + i * stride);
        u8 tmp[4 * 64]; if (stride <= 64){ memcpy(tmp, d, 4 * stride);
            for (int i = 0; i < 6; i++) memcpy(d + i * stride, tmp + ord[i] * stride, stride); }
        else { for (int i = 0; i < 6; i++) memcpy(d + i * stride, v + ord[i] * stride, stride);
               if (btb) for (int i = 0; i < 6; i++) transform_vertex(d + i * stride); }
    } else { memcpy(d, v, add * stride); if (btb) for (u32 i = 0; i < add; i++) transform_vertex(d + i * stride); }
    bnv += add;
    draw_calls++;
}
static void draw_any(u32 prim, u32 count, u32 vbase, u32 stride, u32 ibase, u32 ifmt){
    static int hooked; if (!hooked){ extern void (*host_flush_hook)(void); host_flush_hook = state_touch; hooked = 1; }
    static int lotes = -1;
    if (lotes < 0){ char k[256]; snprintf(k, sizeof k, "%s/sin_lotes", plat_game_dir()); FILE *x = fopen(k, "rb"); lotes = !x; if (x) fclose(x);
                    host_log("[gl] juntar dibujos: %s\n", lotes ? "si" : "no"); }
    int mergeable = lotes && !ibase && ((prim == 5 && count == 2) || (prim == 4 && count <= 64)) && S.vs && S.ps;
    if (!mergeable){ gl_flush(); draw_now(prim, count, vbase, stride, ibase, ifmt); return; }
    int tb = vs_transform_only(S.vs);
    if (tb){   /* la posicion debe ser float3/float4 para poder escribirla ya transformada */
        VElem el[16]; int ne = cur_elems(el), f = -1;
        for (int j = 0; j < ne; j++) if (el[j].usage == 0 || el[j].usage == 9) f = j;
        if (f < 0 || (el[f].type != 2 && el[f].type != 3) || el[f].usage == 9) tb = 0;
        else { bpos_off = el[f].offset; bpos_type = el[f].type;
               if (bpos_type == 2 && !w_is_one(MEM + vbase, prim == 5 ? 4 : count * 3, stride)) tb = 0; }
    }
    /* camino rapido: ningun Set* (salvo constantes de vertices) desde que empezo el lote */
    if (bactive && tb == btb && state_ver == bver && stride == bstride &&
        !memcmp(tb ? S.vsc[4] : S.vsc[0], tb ? bkey.vsc[4] : bkey.vsc[0], tb ? 12 * 16 : 16 * 16)){
        append(prim, count, MEM + vbase, stride); return;
    }
    make_key(&tkey, stride, tb);
    if (bactive && tb == btb && !memcmp(&tkey, &bkey, sizeof tkey)){ bver = state_ver; append(prim, count, MEM + vbase, stride); return; }
    gl_flush();
    /* nuevo lote: preparar el estado GL ahora (con identidad si se transforma en la CPU) */
    vc_identity = tb; setup_only = 1;
    u32 dc = draw_calls;
    draw_now(prim, count, vbase, stride, 0, 0);
    setup_only = 0; vc_identity = 0; draw_calls = dc;
    Prog *p = get_prog(); if (p->bad) return;
    memcpy(&bkey, &tkey, sizeof bkey); bver = state_ver;
    bnv = 0; bstride = stride; bactive = 1; btb = tb;
    append(prim, count, MEM + vbase, stride);
}

void sw_draw(u32 prim, u32 start, u32 count, int indexed, s32 base_vertex, u32 u1, u32 u2){
    (void)u1; (void)u2;
    if (!S.vb) return;
    D3DObj *vb = &OBJ[S.vb];
    u32 stride = S.vb_stride;
    if (indexed){
        if (!S.ib) return;
        D3DObj *ib = &OBJ[S.ib];
        u32 isz = ib->format == 102 ? 4 : 2;
        draw_any(prim, count, vb->lvl[0].mem + S.vb_off + (u32)(base_vertex * (s32)stride), stride, ib->lvl[0].mem + start * isz, ib->format);
    } else draw_any(prim, count, vb->lvl[0].mem + S.vb_off + start * stride, stride, 0, 0);
}
void sw_draw_up(u32 prim, u32 count, u32 vdata, u32 stride, u32 idata, u32 ifmt){
    draw_any(prim, count, vdata, stride, idata, ifmt);
}

static void quad_put(const QuadT *q, const float *off, int recolor, u32 color, u8 *d){
    memcpy(d, q->v, sizeof q->v);
    if (recolor) for (int i = 0; i < 4; i++) memcpy(d + i * QUAD_STRIDE + QUAD_COLOR, &color, 4);
    S.vsc[0][3] = q->tx + off[0]; S.vsc[1][3] = q->ty + off[1];
}
/* n rectangulos repetidos noff veces: se transforman una vez y las copias solo suman el desplazamiento */
void sw_draw_quads(const QuadT *q, int n, const float (*off)[2], int noff, int recolor, u32 color, u32 scratch){
    if (n <= 0 || noff <= 0) return;
    quad_put(&q[0], off[0], recolor, color, MEM + scratch);
    draw_any(5, 2, scratch, QUAD_STRIDE, 0, 0);
    if (!(bactive && btb && bstride == QUAD_STRIDE && bpos_type == 2)){
        for (int o = 0; o < noff; o++) for (int i = o ? 0 : 1; i < n; i++){ quad_put(&q[i], off[o], recolor, color, MEM + scratch); draw_any(5, 2, scratch, QUAD_STRIDE, 0, 0); }
        return;
    }
    u8 tmp[4 * QUAD_STRIDE]; u32 first = bnv - 6;
    for (int i = 1; i < n; i++){ quad_put(&q[i], off[0], recolor, color, tmp); append(5, 2, tmp, QUAD_STRIDE); }
    if (noff == 1) return;
    u32 nv = (u32)n * 6, need = (bnv + nv * (noff - 1)) * bstride;
    if (need > bcap){ bcap = need * 2 + 65536; bbuf = realloc(bbuf, bcap); }
    float p0[3], p1[3];
    quad_put(&q[0], off[0], 0, 0, tmp); transform_vertex(tmp); memcpy(p0, tmp + bpos_off, 12);
    for (int o = 1; o < noff; o++){
        quad_put(&q[0], off[o], 0, 0, tmp); transform_vertex(tmp); memcpy(p1, tmp + bpos_off, 12);
        float dx = p1[0] - p0[0], dy = p1[1] - p0[1];
        u8 *d = bbuf + bnv * bstride;
        memcpy(d, bbuf + first * bstride, nv * bstride);
        for (u32 i = 0; i < nv; i++, d += bstride){ float *f = (float *)(d + bpos_off); f[0] += dx; f[1] += dy; }
        bnv += nv; draw_calls += n;
    }
}

void sw_clear(u32 count, u32 rects, u32 flags, u32 color){
    gl_flush();
    u64 t0 = plat_time_us();
    bind_target();
    glEnable(GL_SCISSOR_TEST);
    /* area: viewport, recortado por el scissor si esta activo (D3D9 lo respeta en Clear) */
    int bx0 = S.vp.x, by0 = S.vp.y, bx1 = S.vp.x + S.vp.w, by1 = S.vp.y + S.vp.h;
    if (S.rs[174]){ if (S.scissor[0] > bx0) bx0 = S.scissor[0]; if (S.scissor[1] > by0) by0 = S.scissor[1];
                    if (S.scissor[2] < bx1) bx1 = S.scissor[2]; if (S.scissor[3] < by1) by1 = S.scissor[3]; }
    GLbitfield m = 0;
    if (flags & 1){ glColorMask(1, 1, 1, 1); glClearColor(((color >> 16) & 255) / 255.f, ((color >> 8) & 255) / 255.f, (color & 255) / 255.f, (color >> 24) / 255.f); m |= GL_COLOR_BUFFER_BIT; }
    if (flags & 2){ glDepthMask(GL_TRUE); glClearDepthf(RDF32(R.esp + 4 + 4 * 5)); m |= GL_DEPTH_BUFFER_BIT; }
    if (flags & 4){ glClearStencil(RD32(R.esp + 4 + 4 * 6)); m |= GL_STENCIL_BUFFER_BIT; }
    if (trace_on){ char l[160]; snprintf(l, sizeof l, "CLEAR rt%d flags%x color%08x rects%u area %d,%d-%d,%d", S.rt, flags, color, rects ? count : 0, bx0, by0, bx1, by1); trace_line(l); }
    if (m){
        if (rects && count){   /* solo los rectangulos pedidos (antes se limpiaba todo) */
            for (u32 i = 0; i < count && i < 4096; i++){
                int x0 = (int)RD32(rects + 16 * i), y0 = (int)RD32(rects + 16 * i + 4), x1 = (int)RD32(rects + 16 * i + 8), y1 = (int)RD32(rects + 16 * i + 12);
                if (x0 < bx0) x0 = bx0; if (y0 < by0) y0 = by0; if (x1 > bx1) x1 = bx1; if (y1 > by1) y1 = by1;
                if (x1 <= x0 || y1 <= y0) continue;
                glScissor(x0, y0, x1 - x0, y1 - y0); glClear(m);
            }
        } else if (bx1 > bx0 && by1 > by0){ glScissor(bx0, by0, bx1 - bx0, by1 - by0); glClear(m); }
    }
    glDisable(GL_SCISSOR_TEST);
    gc_invalidate();
    glerr("clear");
    T_CLEAR += plat_time_us() - t0;
}

/* ---------------- pantalla ---------------- */
static GLuint blit_prog; static GLint blit_tex;
static void blit_init(void){
    const char *vs =
        "void main(float2 a0, float2 a1, out float4 o_pos : POSITION, out float2 o_t : TEXCOORD0)\n"
        "{ o_pos = float4(a0, 0.0, 1.0); o_t = a1; }\n";
    const char *fs =
        "float4 main(float2 t : TEXCOORD0, uniform sampler2D tex) : COLOR\n"
        "{ return float4(tex2D(tex, t).xyz, 1.0); }\n";
    GLuint v = compile(GL_CG_VERTEX_SHADER_EXT, vs, "blit vertices"), f = compile(GL_CG_FRAGMENT_SHADER_EXT, fs, "blit pixeles");
    blit_prog = glCreateProgram();
    glAttachShader(blit_prog, v); glAttachShader(blit_prog, f);
    glBindAttribLocation(blit_prog, 0, "a0"); glBindAttribLocation(blit_prog, 1, "a1");
    glLinkProgram(blit_prog);
    blit_tex = glGetUniformLocation(blit_prog, "tex");
}

void sw_present(void){
    gl_flush();
    u64 tp = plat_time_us();
    SW_FRAME++;
    int bb = tex_index(S.backbuffer);
    ensure_rt(bb);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    cur_fbo_obj = -1;
    glViewport(0, 0, 960, 544);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE);
    glColorMask(1, 1, 1, 1);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (!blit_prog) blit_init();
    /* encajar manteniendo proporcion */
    float sw = 960.f / GT[bb].w, sh = 544.f / GT[bb].h, sc = sw < sh ? sw : sh;
    float hw = GT[bb].w * sc / 960.f, hh = GT[bb].h * sc / 544.f;
    static float vtx[16];
    float q[16] = { -hw, hh, 0, 0,   -hw, -hh, 0, 1,   hw, hh, 1, 0,   hw, -hh, 1, 1 };
    memcpy(vtx, q, sizeof q);
    glUseProgram(blit_prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, GT[bb].tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glUniform1i(blit_tex, 0);
    glEnableVertexAttribArray(0); glEnableVertexAttribArray(1);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, vtx);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, vtx + 2);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(0); glDisableVertexAttribArray(1);
    gc_invalidate();
    /* una vez por segundo: cuanto tarda la GPU en terminar el cuadro (glFinish) y cuanto
       espera el cambio de pantalla; para saber si el limite es la GPU */
    static u64 t_fin, t_swap, n_fin; static u32 vb_last; static int vb_miss;
    if (SW_FRAME % 60 == 30){ u64 a = plat_time_us(); glFinish(); t_fin += plat_time_us() - a; n_fin++; }
    { u64 a = plat_time_us(); vglSwapBuffers(GL_FALSE); t_swap += plat_time_us() - a; }
    { u32 vb = sceDisplayGetVcount(); if (vb_last && vb - vb_last > 1) vb_miss++; vb_last = vb; }
    if (tseq_on){
        char b[1024]; int n = 0;
        for (int i = 0; i < tseq_n && n < 900; i++) n += snprintf(b + n, sizeof b - n, " #%d(%dx%d%s):%d", tseq_id[i], GT[tseq_id[i]].w, GT[tseq_id[i]].h, GT[tseq_id[i]].depth ? ",z" : "", tseq_d[i]);
        host_log("[gpu] destinos del cuadro %d:%s\n", SW_FRAME, b);
        host_log("[gpu] dibujos (B=mezcla A=prueba alfa Z=profundidad W=escribe prof.):%s\n", dlog); dlog_n = 0; dlog[0] = 0;
        tseq_on = 0;
    }
    if (SW_FRAME % 600 == 299){ tseq_on = 1; tseq_n = 0; }
    if (SW_FRAME % 600 == 599 && n_fin){
        host_log("[gpu] cambios de destino por cuadro: %.1f\n", n_switch / 600.0); n_switch = 0;
        host_log("[gpu] esperar a la GPU %.1f ms (muestra) | cambio de pantalla %.1f ms por cuadro | cuadros que perdieron la sincronia: %d de 600\n",
                 t_fin / (double)n_fin / 1000.0, t_swap / 600.0 / 1000.0, vb_miss);
        t_fin = t_swap = n_fin = 0; vb_miss = 0;
    }
    glerr("present");
    T_PRESENT += plat_time_us() - tp;
    pool_trim();
    evict_scan();
    {   /* estadisticas cada 60 cuadros */
        static u64 t_last, d0, p0, c0; static int f_last;
        u64 now = plat_time_us();
        if (!t_last){ t_last = now; f_last = SW_FRAME; d0 = T_DRAW; p0 = T_PRESENT; c0 = T_CLEAR; }
        if (SW_FRAME - f_last >= 60){
            double n = SW_FRAME - f_last, tot = (now - t_last) / n / 1000.0;
            double dr = (T_DRAW - d0) / n / 1000.0, pr = (T_PRESENT - p0) / n / 1000.0, cl = (T_CLEAR - c0) / n / 1000.0;
            static u64 su0, sb0, sf0, sfb0, sg0; extern u64 T_FILE, B_FILE;
            host_log("[rend] cuadro %d: %.1f fps | por cuadro %.1f ms = juego %.1f + dibujo %.1f + limpiar %.1f + pantalla %.1f (%d dibujos)"
                     " | texturas %.1f ms %llu KB | archivos %.1f ms | gpu %.1f ms | shaders %d nuevos %d de cache\n",
                     SW_FRAME, 1000.0 / tot, tot, tot - dr - pr - cl, dr, cl, pr, draw_calls,
                     (T_UP - su0) / n / 1000.0, (unsigned long long)((B_UP - sb0) / (u64)n >> 10), (T_FILE - sf0) / n / 1000.0,
                     (T_GLDRAW - sg0) / n / 1000.0, n_comp, n_cache);
            if (SW_FRAME % 600 < 60){
                u64 tb = 0, rb = 0; int nt = 0, nr = 0;
                for (int i = 1; i < GT_MAX; i++){
                    if (!GT[i].tex) continue;
                    if (GT[i].fbo){ nr++; rb += (u64)GT[i].w * GT[i].h * 8; }
                    else { nt++; tb += (u64)GT[i].w * GT[i].h * (fmt_is_dxt(GT[i].fmt) ? 1 : 4); }
                }
                struct mallinfo mi = mallinfo();
                extern u32 guest_heap_mb(int live);
                host_log("[mem] texturas vivas %d (%llu MB) + dibujo %d (%llu MB) + banco %d (%llu MB) | vitaGL libre: vram %u MB, ram %u MB"
                         " | heap host %u MB | juego %u MB (vivo %u MB) | descartadas %d (%llu MB), recuperadas %d\n", nt, (unsigned long long)(tb >> 20), nr, (unsigned long long)(rb >> 20),
                         npool, (unsigned long long)(pool_bytes >> 20), (unsigned)(vglMemFree(VGL_MEM_VRAM) >> 20), (unsigned)(vglMemFree(VGL_MEM_RAM) >> 20),
                         (unsigned)(mi.uordblks >> 20), guest_heap_mb(0), guest_heap_mb(1), ev_count, (unsigned long long)(ev_bytes >> 20), ev_restored);
            }
            su0 = T_UP; sb0 = B_UP; sf0 = T_FILE; sfb0 = B_FILE; sg0 = T_GLDRAW; (void)sfb0;
            t_last = now; f_last = SW_FRAME; d0 = T_DRAW; p0 = T_PRESENT; c0 = T_CLEAR;
        }
    }
    {   /* tirones: cuadros de mas de 40 ms, con el desglose de que paso */
        static u64 last, c0, u0, ub0, f0, fb0, d0;
        extern u64 T_FILE, B_FILE;
        u64 now = plat_time_us();
        static int ntiron; static u64 tsec;
        if (now - tsec > 1000000){ tsec = now; ntiron = 0; }
        if (last && now - last > 70000 && ntiron++ < 3)
            host_log("[tiron] cuadro %d: %.0f ms | compilar shaders %.0f ms | subir texturas %.0f ms (%llu KB) | leer archivos %.0f ms (%llu KB) | dibujar %.0f ms (%d dibujos)\n",
                SW_FRAME, (now - last) / 1000.0, (T_COMP - c0) / 1000.0, (T_UP - u0) / 1000.0, (unsigned long long)((B_UP - ub0) >> 10),
                (T_FILE - f0) / 1000.0, (unsigned long long)((B_FILE - fb0) >> 10), (T_DRAW - d0) / 1000.0, draw_calls);
        last = now; c0 = T_COMP; u0 = T_UP; ub0 = B_UP; f0 = T_FILE; fb0 = B_FILE; d0 = T_DRAW;
    }
    if (trace_on){
        trace_on = 0; traced++;
        for (int id = 1; id < GT_MAX; id++){
            if (!GT[id].fbo) continue;
            static u8 *px; if (!px) px = malloc(1024 * 512 * 4);
            int w = GT[id].w, h = GT[id].h; if (w * h > 1024 * 512) continue;
            glBindFramebuffer(GL_FRAMEBUFFER, GT[id].fbo);
            glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
            char fn[256]; snprintf(fn, sizeof fn, "%s/dump/rt%d_%dx%d.rgba", plat_game_dir(), id, w, h);
            FILE *f = fopen(fn, "wb"); if (f){ fwrite(px, 1, w * h * 4, f); fclose(f); }
        }
        cur_fbo_obj = -1;
        host_log("[traza] volcado listo\n");
    }
    else if (0 && draw_calls > 1000 && ++big_frames == 25 && traced < 1){ trace_on = 1; host_log("[traza] cuadro %d con %d dibujos; se registra el siguiente\n", SW_FRAME, draw_calls); }
    draw_calls = 0;
}

void sw_init(void){
    if (!GT) GT = calloc(GT_MAX, sizeof(GLTex));
    for (int i = 0; i < GT_MAX; i++) GT[i].seen = -1;
    for (int i = 0; i < 256; i++) S.rs[i] = 0;
    S.rs[7] = 1; S.rs[14] = 1; S.rs[23] = 4; S.rs[19] = 2; S.rs[20] = 1; S.rs[171] = 1; S.rs[25] = 8;
    S.rs[22] = 3; S.rs[168] = 0xF; S.rs[60] = 0xFFFFFFFF;
    for (int i = 0; i < 8; i++){ S.ss[i][1] = 1; S.ss[i][2] = 1; S.ss[i][3] = 1; S.ss[i][5] = 1; S.ss[i][6] = 1; }
    gc_invalidate();
    host_log("[gl] dibujador vitaGL listo\n");
}

void sw_copy_tex(D3DObj *src, D3DObj *dst){
    gl_flush();
    if (!src || !dst) return;
    { extern void d3d_ensure_mem(D3DObj *, int); d3d_ensure_mem(src, 1); d3d_ensure_mem(dst, 1); }
    for (u32 l = 0; l < src->levels && l < dst->levels; l++)
        memcpy(MEM + dst->lvl[l].mem, MEM + src->lvl[l].mem, src->lvl[l].pitch * fmt_rows(src->format, src->lvl[l].h));
    dst->dirty++;
}
void sw_stretch(D3DObj *src, u32 srect, D3DObj *dst, u32 drect){ (void)src; (void)srect; (void)dst; (void)drect; static int once; if (!once++) host_log("[gl] aviso: StretchRect sin implementar\n"); }
void sw_colorfill(D3DObj *s, u32 rect, u32 color){ (void)s; (void)rect; (void)color; static int once; if (!once++) host_log("[gl] aviso: ColorFill sin implementar\n"); }
void sw_free_obj(D3DObj *o){
    gl_flush();
    int id = (int)(o - OBJ);
    if (id <= 0 || id >= GT_MAX || !GT) return;
    GLTex *g = &GT[id];
    if (g->fbo){ glDeleteFramebuffers(1, &g->fbo); glDeleteRenderbuffers(1, &g->depth); if (g->tex) glDeleteTextures(1, &g->tex); gc_invalidate(); }
    else if (g->tex) pool_put(g->tex, g->w, g->h, g->fmt);
    free(g->shadow);
    memset(g, 0, sizeof *g); g->seen = -1;
    free(o->cache); o->cache = NULL;
}

void sw_before_lock(void){ gl_flush(); }

/* ---------------- copias descartadas ----------------
 * Cada textura existia dos veces: en la GPU y en la memoria del juego (decenas de MB). Las que el
 * juego no toca en 5 s se quedan solo en la GPU; si el juego las vuelve a bloquear se recuperan
 * leyendo la GPU y deshaciendo la conversion de formato (todas son exactas).
 * Se desactiva creando ux0:data/kof2002um/sin_descartar */
static int fmt_reversible(u32 f){ return f == 21 || f == 22 || f == 23 || f == 24 || f == 25 || f == 26 || f == 28 || f == 50 || f == 51; }
void sw_restore_tex(D3DObj *t){
    int id = (int)(t - OBJ);
    if (id <= 0 || id >= GT_MAX) return;
    GLTex *g = &GT[id];
    if (!g->tex) return;
    gl_flush();
    glBindTexture(GL_TEXTURE_2D, g->tex); gc_bound_here(g->tex);
    const u8 *p = vglGetTexDataPointer(GL_TEXTURE_2D);
    if (!p) return;
    u32 w = t->lvl[0].w, h = t->lvl[0].h, pitch = t->lvl[0].pitch, f = t->format;
    u8 *dst = MEM + t->lvl[0].mem;
    for (u32 y = 0; y < h; y++){
        u8 *o = dst + y * pitch;
        if (f == 28 || f == 50){ memcpy(o, p + (size_t)y * w, w); continue; }
        const u8 *r = p + (size_t)y * w * 4;
        for (u32 x = 0; x < w; x++, r += 4){
            u32 R = r[0], G = r[1], B = r[2], A = r[3];
            switch (f){
                case 21: case 22: { u32 v = B | G << 8 | R << 16 | A << 24; memcpy(o + 4 * x, &v, 4); break; }
                case 23: { u16 v = (u16)(((R * 31 + 127) / 255) << 11 | ((G * 63 + 127) / 255) << 5 | (B * 31 + 127) / 255); memcpy(o + 2 * x, &v, 2); break; }
                case 24: case 25: { u16 v = (u16)((A >= 128 ? 0x8000 : 0) | ((R * 31 + 127) / 255) << 10 | ((G * 31 + 127) / 255) << 5 | (B * 31 + 127) / 255); memcpy(o + 2 * x, &v, 2); break; }
                case 26: { u16 v = (u16)((A / 17) << 12 | (R / 17) << 8 | (G / 17) << 4 | (B / 17)); memcpy(o + 2 * x, &v, 2); break; }
                case 51: o[2 * x] = (u8)R; o[2 * x + 1] = (u8)A; break;
            }
        }
    }
    ev_restored++;
}
static void evict_scan(void){
    static int off = -1, cur = 1;
    if (off < 0){ char fn[256]; snprintf(fn, sizeof fn, "%s/sin_descartar", plat_game_dir()); FILE *k = fopen(fn, "rb"); off = k != NULL; if (k) fclose(k);
        host_log("[gl] descartar copias de texturas: %s\n", off ? "NO" : "si"); }
    if (off) return;
    for (int n = 0; n < 256; n++){
        int id = cur; cur = cur + 1 < 8192 ? cur + 1 : 1;
        D3DObj *t = &OBJ[id];
        if (t->type != 2 || t->evicted || !t->lvl[0].mem || (t->usage & 1)) continue;
        GLTex *g = &GT[id];
        if (!g->tex || g->fbo || g->shadow || g->seen != t->dirty) continue;
        if (!fmt_reversible(t->format) || (t->lvl[0].w & 7) || g->w != (int)t->lvl[0].w || g->h != (int)t->lvl[0].h) continue;
        if (SW_FRAME - t->last_lock < 300) continue;
        int mips = 0; for (int l = 1; l < 16; l++) if (t->lvl[l].mem) mips = 1;
        if (mips) continue;
        u32 sz = t->lvl[0].pitch * t->lvl[0].h;
        if (sz < 4096) continue;
        gfree(t->lvl[0].mem); t->lvl[0].mem = 0; t->evicted = 1;
        if (t->surf[0]) OBJ[t->surf[0]].lvl[0].mem = 0;
        ev_bytes += sz; ev_count++;
    }
}

/* ---------------- cinematicas (movie_vita.c) ---------------- */
/* el cuadro llega en NV12 (Y completo + UV intercalado a la mitad): dos texturas y la
   conversion a RGB (BT.601) en el shader */
static GLuint mv_ty, mv_tuv, mv_prog; static GLint mv_ly, mv_luv;
static void mv_init(void){
    const char *vs =
        "void main(float2 a0, float2 a1, out float4 o_pos : POSITION, out float2 o_t : TEXCOORD0)\n"
        "{ o_pos = float4(a0, 0.0, 1.0); o_t = a1; }\n";
    const char *fs =
        "float4 main(float2 t : TEXCOORD0, uniform sampler2D ty, uniform sampler2D tuv) : COLOR\n"
        "{ float y = (tex2D(ty, t).r - 0.0627) * 1.164; float4 c = tex2D(tuv, t); float u = c.r - 0.5, v = c.a - 0.5;\n"
        "  return float4(saturate(y + 1.596 * v), saturate(y - 0.392 * u - 0.813 * v), saturate(y + 2.017 * u), 1.0); }\n";
    GLuint v = compile(GL_CG_VERTEX_SHADER_EXT, vs, "video vertices"), f = compile(GL_CG_FRAGMENT_SHADER_EXT, fs, "video pixeles");
    mv_prog = glCreateProgram();
    glAttachShader(mv_prog, v); glAttachShader(mv_prog, f);
    glBindAttribLocation(mv_prog, 0, "a0"); glBindAttribLocation(mv_prog, 1, "a1");
    glLinkProgram(mv_prog);
    mv_ly = glGetUniformLocation(mv_prog, "ty"); mv_luv = glGetUniformLocation(mv_prog, "tuv");
}
static void mv_tex_params(void){
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}
void gl_movie_frame(const unsigned char *nv12, int w, int h){
    glBindFramebuffer(GL_FRAMEBUFFER, 0); cur_fbo_obj = -1;
    glViewport(0, 0, 960, 544);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND); glDisable(GL_CULL_FACE);
    glColorMask(1, 1, 1, 1);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (!mv_prog) mv_init();
    if (!mv_ty){ glGenTextures(1, &mv_ty); glGenTextures(1, &mv_tuv); }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, mv_ty);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, w, h, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, nv12);
    mv_tex_params();
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, mv_tuv);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE_ALPHA, w / 2, h / 2, 0, GL_LUMINANCE_ALPHA, GL_UNSIGNED_BYTE, nv12 + w * h);
    mv_tex_params();
    /* 4:3 dentro de 960x544 (los videos son 640x480 o 320x240) */
    float ar = 4.0f / 3.0f, qw = 544.f * ar / 960.f, qh = 1.0f;
    static float vtx[16];
    float q[16] = { -qw, qh, 0, 0,   -qw, -qh, 0, 1,   qw, qh, 1, 0,   qw, -qh, 1, 1 };
    memcpy(vtx, q, sizeof q);
    glUseProgram(mv_prog);
    glUniform1i(mv_ly, 0); glUniform1i(mv_luv, 1);
    glEnableVertexAttribArray(0); glEnableVertexAttribArray(1);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, vtx);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, vtx + 2);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(0); glDisableVertexAttribArray(1);
    glActiveTexture(GL_TEXTURE0);
    gc_invalidate();
    vglSwapBuffers(GL_FALSE);
    glerr("video");
}
void gl_movie_end(void){
    if (mv_ty){ glDeleteTextures(1, &mv_ty); glDeleteTextures(1, &mv_tuv); mv_ty = mv_tuv = 0; }
    glBindFramebuffer(GL_FRAMEBUFFER, 0); cur_fbo_obj = -1;
    gc_invalidate();
}
