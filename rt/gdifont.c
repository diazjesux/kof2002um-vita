/* gdifont.c - fuentes GDI de la UI (CreateFontIndirectW, GetGlyphOutlineW...) usando glifos
 * pre-renderizados de Liberation Sans Bold (compatible en medidas con Arial) en Data/fonts/kof_glyphs.bin */
#include <string.h>
#include "host.h"
#include "plat.h"

typedef struct { u16 code; s16 ox, oy; u16 bw, bh; s16 adv; u32 off; } __attribute__((packed)) Glyph;
typedef struct { u32 h, asc, desc, n; Glyph *g; u8 *pix; } Size;
static Size SZ[16]; static int nsz = -1;
static int font_h[256], nfont, cur_font;          /* handle 0x2200+i -> altura pedida */

static void load(void){
    if (nsz >= 0) return;
    nsz = 0;
    char p[512]; snprintf(p, sizeof p, "%s/Data/fonts/kof_glyphs.bin", plat_game_dir());
    FILE *f = fopen(p, "rb");
    if (!f){ snprintf(p, sizeof p, "app0:kof_glyphs.bin"); f = fopen(p, "rb"); }
    if (!f){ host_log("[gdi] falta %s: los textos del menu no se veran\n", p); return; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    u8 *d = malloc(n); if (fread(d, 1, n, f) != (size_t)n){ fclose(f); return; } fclose(f);
    if (memcmp(d, "KFNT", 4)) return;
    u32 cnt; memcpy(&cnt, d + 4, 4);
    u8 *q = d + 8;
    for (u32 i = 0; i < cnt && i < 16; i++){
        Size *s = &SZ[nsz++];
        memcpy(&s->h, q, 16); q += 16;
        s->g = (Glyph *)q; q += s->n * sizeof(Glyph);
        u32 dl; memcpy(&dl, q, 4); q += 4;
        s->pix = q; q += dl;
    }
    host_log("[gdi] fuente cargada: %d tamanos\n", nsz);
}
static Size *cur_size(void){
    load();
    if (!nsz) return NULL;
    int h = cur_font >= 0x2200 && cur_font < 0x2200 + nfont ? font_h[cur_font - 0x2200] : 32;
    Size *best = &SZ[0];
    for (int i = 0; i < nsz; i++) if (abs((int)SZ[i].h - h) < abs((int)best->h - h)) best = &SZ[i];
    return best;
}
static Glyph *find(Size *s, u32 c){
    int lo = 0, hi = (int)s->n - 1;
    while (lo <= hi){ int m = (lo + hi) / 2; if (s->g[m].code == c) return &s->g[m]; if (s->g[m].code < c) lo = m + 1; else hi = m - 1; }
    return NULL;
}

void CreateFontIndirectW(void){
    u32 lf = ARG(0);
    int h = (int)RD32(lf);
    if (h < 0) h = -h * 2288 / 2048;               /* altura de letra -> altura de celda */
    if (h == 0) h = 16;
    if (nfont >= 256) RET(0x2200, 1);
    font_h[nfont] = h;
    if (LOG_API) host_log("[gdi] CreateFont altura %d peso %d\n", h, RD32(lf + 16));
    RET(0x2200 + nfont++, 1);
}
void SelectObject(void){
    u32 o = ARG(1), prev = cur_font;
    if (o >= 0x2200 && o < 0x2300){ cur_font = o; RET(prev ? prev : 0x2200, 2); }
    RET(1, 2);
}
void GetTextMetricsA(void){
    u32 tm = ARG(1);
    Size *s = cur_size();
    for (int i = 0; i < 56; i += 4) WR32(tm + i, 0);
    if (!s) RET(0, 2);
    WR32(tm + 0, s->h); WR32(tm + 4, s->asc); WR32(tm + 8, s->desc);
    WR32(tm + 12, s->h * 2288 / 2048 - s->h > 0 ? s->h - s->h * 2048 / 2288 : 0);
    WR32(tm + 20, s->h / 2); WR32(tm + 24, s->h); WR32(tm + 28, 700);
    WR32(tm + 36, 96); WR32(tm + 40, 96);
    WR8(tm + 44, 0x20); WR8(tm + 45, 0xFF); WR8(tm + 46, 0x1F); WR8(tm + 47, 0x20);
    RET(1, 2);
}
void GetKerningPairsA(void){ RET(0, 3); }
void GetGlyphIndicesW(void){
    u32 str = ARG(1), c = ARG(2), out = ARG(3), fl = ARG(4);
    Size *s = cur_size();
    for (u32 i = 0; i < c; i++){
        u32 ch = RD16(str + 2 * i);
        WR16(out + 2 * i, s && find(s, ch) ? (u16)ch : (fl & 1) ? 0xFFFF : 0);
    }
    RET(c, 5);
}
void GetGlyphOutlineW(void){
    u32 ch = ARG(1), fmt = ARG(2), gm = ARG(3), cb = ARG(4), buf = ARG(5);
    Size *s = cur_size();
    Glyph *g = s ? find(s, ch) : NULL;
    if (!g && s) g = find(s, 0x20);
    if (!g || (fmt & 0x7F) != 6){ RET(0xFFFFFFFFu, 7); }
    u32 stride = (g->bw + 3u) & ~3u, size = stride * g->bh;
    WR32(gm, g->bw); WR32(gm + 4, g->bh); WR32(gm + 8, (u32)(s32)g->ox); WR32(gm + 12, (u32)(s32)g->oy);
    WR16(gm + 16, (u16)g->adv); WR16(gm + 18, 0);
    if (buf && cb){ u32 n = cb < size ? cb : size; memcpy(MEM + buf, s->pix + g->off, n); }
    RET(size, 7);
}
