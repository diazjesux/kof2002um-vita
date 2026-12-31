/* pages.c - paginas de sprites de 256x256 (solo version GOG 2018).
 * El juego guarda las paginas en 24 texturas, pero fuera de la pelea vacia esa lista en cada cuadro
 * (0x435120) y las vuelve a copiar y subir todas aunque sean las mismas: en la pantalla de victoria
 * eran ~65 texturas (4 MB) por cuadro y bajaba a 35 fps. Aqui se conservan hasta 96 paginas y,
 * despues de cada vaciado, solo se comprueba si los datos de origen cambiaron.
 * Pagina en memoria del juego: 256 colores (1 KB) + 256x256 indices (64 KB). */
#include <stddef.h>
#include "host.h"
#include "d3d9_int.h"
#include "game_addr.h"

extern int SW_FRAME;
volatile int FILE_READ_FRAME = -1000;       /* win32.c: ultimo cuadro en que el juego leyo un archivo */
#ifdef A_pages
void fn_page_x86(void); void sw_before_lock(void); void d3d_ensure_mem(D3DObj *t, int restore);

#define NPAGE 96
#define PSOFT 40            /* hasta aqui se crean sin mirar; despues se reutilizan las que no se usan */
#define PIX 65536u
typedef struct { u32 src, epoch, hash; int used, filled; int tex, pal; u32 samp[64]; u8 colors[1024]; } Page;
static Page pg[NPAGE]; static int npg;
static u32 epoch = 1, n_hit, n_same, n_fill, n_pal;

static u32 samp_off(int i){ return (u32)i * 1024u + (u32)(i * 37 % 256) * 4u; }
static u32 full_hash(const u8 *p){
    const u32 *w = (const u32 *)p; u32 h[4] = { 1, 2, 3, 4 };
    for (u32 i = 0; i < PIX / 4; i += 4) for (int k = 0; k < 4; k++) h[k] = (h[k] ^ w[i + k]) * 0x01000193u;
    return h[0] ^ (h[1] << 7 | h[1] >> 25) ^ (h[2] << 13 | h[2] >> 19) ^ (h[3] << 21 | h[3] >> 11);
}
static void fill_pixels(Page *e){
    D3DObj *t = &OBJ[e->tex]; const u8 *s = MEM + e->src + 1024;
    sw_before_lock(); d3d_ensure_mem(t, 0); t->last_lock = SW_FRAME;
    memcpy(MEM + t->lvl[0].mem, s, PIX); t->dirty++;
    e->hash = full_hash(s); for (int i = 0; i < 64; i++) memcpy(&e->samp[i], s + samp_off(i), 4);
    e->filled = SW_FRAME; n_fill++;
}
static void fill_colors(Page *e){
    D3DObj *t = &OBJ[e->pal]; const u8 *s = MEM + e->src;
    sw_before_lock(); d3d_ensure_mem(t, 0); t->last_lock = SW_FRAME;
    u32 *d = (u32 *)(MEM + t->lvl[0].mem); d[0] = 0;
    for (int i = 1; i < 256; i++){ const u8 *c = s + 4 * MEM[A_pageorder + i]; d[i] = 0xFF000000u | (u32)c[0] << 16 | (u32)c[1] << 8 | c[2]; }
    t->dirty++; memcpy(e->colors, s, 1024); n_pal++;
}
static int pixels_changed(Page *e){
    const u8 *s = MEM + e->src + 1024;
    for (int i = 0; i < 64; i++) if (memcmp(&e->samp[i], s + samp_off(i), 4)) return 1;
    /* huella completa: pagina reciente, lecturas de archivo recientes, o por turno (2 por cuadro) */
    int full = SW_FRAME - e->filled < 4 || SW_FRAME - FILE_READ_FRAME < 90;
    if (!full){ u32 k = (u32)(e - pg), turn = (u32)SW_FRAME * 2 % (u32)npg; full = k == turn || k == turn + 1; }
    if (full && full_hash(s) != e->hash) return 1;
    static int chk = -1; if (chk < 0) chk = getenv("KOF_PAGECHK") != NULL;
    if (chk && OBJ[e->tex].lvl[0].mem && memcmp(MEM + OBJ[e->tex].lvl[0].mem, s, PIX)){ host_log("[paginas] DESACTUALIZADA cuadro %d pagina %08x\n", SW_FRAME, e->src); }
    return 0;
}
static int clone(u32 guest, u32 w, u32 h, u32 fmt){
    D3DObj *o = obj_of(guest);
    if (!o || o->format != fmt || o->lvl[0].w != w || o->lvl[0].h != h) return 0;
    u32 lv = o->levels, us = o->usage, pool = o->pool;
    D3DObj *t = create_texture(w, h, lv, us, fmt, pool);
    if (!t || t->lvl[0].pitch != fmt_pitch(fmt, w)) return 0;
    return (int)(t - OBJ);
}
static Page *get_page(u32 src){
    Page *old = NULL;
    for (int i = 0; i < npg; i++){
        if (pg[i].src == src) return &pg[i];
        if (!old || pg[i].used < old->used) old = &pg[i];
    }
    if (npg < NPAGE && (npg < PSOFT || !old || SW_FRAME - old->used < 3)){
        int a = clone(RD32(A_pagetex), 256, 256, 50), b = a ? clone(RD32(A_pagepal), 256, 1, 21) : 0;
        if (a && b){ Page *e = &pg[npg++]; memset(e, 0, sizeof *e); e->tex = a; e->pal = b; return e; }
    }
    return old;
}

/* 0x435ed0 cdecl (contexto, pagina): deja la pagina puesta en las texturas 0 (indices) y 1 (colores) */
void fn_page(void){
    static int off = -1;
    if (off < 0){ extern const char *plat_game_dir(void); char fn[600]; snprintf(fn, sizeof fn, "%s/paginas_original", plat_game_dir());
        FILE *f = fopen(fn, "rb"); off = f || getenv("KOF_NONATIVE"); if (f) fclose(f); }
    if (off || !RD32(A_pagetex) || !RD32(A_pagepal)){ fn_page_x86(); return; }
    u32 sp = R.esp, tab = RD32(RD32(sp + 4)), idx = RD32(sp + 8);
    u32 src = tab + RD32(tab + 4 + 4 * (idx < RD32(tab) ? idx : 0));
    if (!RD32(A_pagesrc + 4 * 23)){ epoch++; WR32(A_pagesrc + 4 * 23, 1); }      /* el juego vacio la lista */
    Page *e = get_page(src);
    if (!e){ WR32(A_pagesrc + 4 * 23, 0); fn_page_x86(); return; }
    if (e->src != src){ e->src = src; fill_pixels(e); fill_colors(e); }
    else if (e->epoch != epoch){
        if (pixels_changed(e)) fill_pixels(e); else n_same++;
        if (memcmp(e->colors, MEM + src, 1024)) fill_colors(e);
    } else n_hit++;
    e->epoch = epoch; e->used = SW_FRAME;
    /* el resto (shaders, formato, SetTexture) lo hace el juego creyendo que la pagina ya estaba en la ranura 0 */
    u32 t0 = RD32(A_pagetex), p0 = RD32(A_pagepal), s0 = RD32(A_pagesrc);
    WR32(A_pagetex, OBJ[e->tex].guest); WR32(A_pagepal, OBJ[e->pal].guest); WR32(A_pagesrc, src);
    fn_page_x86();
    WR32(A_pagetex, t0); WR32(A_pagepal, p0); WR32(A_pagesrc, s0);
    static int last; if (SW_FRAME - last >= 600){ last = SW_FRAME;
        host_log("[paginas] cuadro %d: %d guardadas | repetidas %u, sin cambios %u, copiadas %u, paletas %u\n", SW_FRAME, npg, n_hit, n_same, n_fill, n_pal);
        n_hit = n_same = n_fill = n_pal = 0; }
}
#endif
