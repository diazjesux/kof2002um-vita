/* d3d9_int.h - estructuras internas de la capa Direct3D 9 */
#ifndef KOF_D3D9_INT_H
#define KOF_D3D9_INT_H
#include "rt.h"

typedef struct { u32 w, h, pitch, mem; } Level;
typedef struct { u16 stream, offset; u8 type, method, usage, index; } DeclElem;

typedef struct {
    int type, refs;
    u32 guest;                   /* puntero del objeto en la memoria del juego */
    u32 w, h, levels, usage, format, pool;
    Level lvl[16];
    int surf[16];                /* superficies de cada nivel */
    int parent, level;           /* para superficies */
    int dirty;
    int evicted, last_lock;      /* Vita: copia en memoria del juego descartada (la textura vive en la GPU) */
    u32 *cache; int cache_dirty_seen; u32 cache_w, cache_h;   /* textura decodificada a ARGB */
    DeclElem decl[16]; int ndecl;
    u32 shader;
    void *sh;                    /* shader ya analizado */
} D3DObj;

typedef struct { u32 x, y, w, h; float minz, maxz; } Viewport;

typedef struct {
    u32 bb_w, bb_h;
    int backbuffer, depth, rt;
    float world[16], view[16], proj[16];
    Viewport vp;
    u32 rs[256];
    u32 tss[8][33];
    u32 ss[8][14];
    int tex[8];
    u32 fvf; int decl;
    int vb, ib; u32 vb_off, vb_stride;
    int vs, ps;
    float vsc[256][4], psc[32][4];
    s32 scissor[4];
} D3DState;

extern D3DState S;
extern D3DObj *OBJ;
D3DObj *obj_of(u32 guest);
D3DObj *create_texture(u32 w, u32 h, u32 levels, u32 usage, u32 fmt, u32 pool);

/* formatos */
#define FMT_DXT1 0x31545844u
#define FMT_DXT3 0x33545844u
#define FMT_DXT5 0x35545844u
static inline int fmt_is_dxt(u32 f){ return f == FMT_DXT1 || f == 0x32545844u || f == FMT_DXT3 || f == 0x34545844u || f == FMT_DXT5; }
static inline u32 fmt_bpp(u32 f){
    switch (f){
        case 20: return 24;
        case 21: case 22: case 31: case 32: case 33: case 35: case 75: case 77: case 71: return 32;
        case 23: case 24: case 25: case 26: case 30: case 51: case 80: case 40: case 81: return 16;
        case 28: case 41: case 50: case 52: case 27: return 8;
        default: return 32;
    }
}
static inline u32 fmt_pitch(u32 f, u32 w){
    if (fmt_is_dxt(f)) return ((w + 3) / 4) * (f == FMT_DXT1 ? 8 : 16);
    return w * fmt_bpp(f) / 8;
}
static inline u32 fmt_rows(u32 f, u32 h){ return fmt_is_dxt(f) ? (h + 3) / 4 : h; }
static inline u32 fmt_offset(u32 f, u32 x, u32 y, u32 pitch){
    if (fmt_is_dxt(f)) return (y / 4) * pitch + (x / 4) * (f == FMT_DXT1 ? 8 : 16);
    return y * pitch + x * fmt_bpp(f) / 8;
}

/* rectangulos ya capturados (outline.c): 4 vertices float3 + color + uv, y la traslacion de su matriz */
#define QUAD_STRIDE 24
#define QUAD_COLOR 12
typedef struct { u8 v[4 * QUAD_STRIDE]; float tx, ty; } QuadT;
extern int (*DRAW_CAPTURE)(u32 prim, u32 count, u32 vdata, u32 stride);
void sw_draw_quads(const QuadT *q, int n, const float (*off)[2], int noff, int recolor, u32 color, u32 scratch);

/* dibujador por software */
void sw_init(void);
void sw_clear(u32 count, u32 rects, u32 flags, u32 color);
void sw_present(void);
void sw_draw(u32 prim, u32 start, u32 count, int indexed, s32 base_vertex, u32 unused1, u32 unused2);
void sw_draw_up(u32 prim, u32 count, u32 vdata, u32 stride, u32 idata, u32 ifmt);
void sw_copy_tex(D3DObj *src, D3DObj *dst);
void sw_stretch(D3DObj *src, u32 srect, D3DObj *dst, u32 drect);
void sw_colorfill(D3DObj *s, u32 rect, u32 color);
void sw_free_obj(D3DObj *o);

#endif
