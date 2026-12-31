#include <sys/stat.h>
#include "plat.h"
/* d3d9.c - Direct3D 9 reimplementado.
 * Objetos COM falsos (IDirect3D9, IDirect3DDevice9, texturas, superficies, buffers)
 * con un dibujador por software (sw_*.c) para pruebas en PC; en Vita se cambia por vitaGL.
 */
#include "host.h"
#include "d3d9_int.h"
void prof_hit(const char *k); void prof_dump(void);

int D3D_LOG = 0;
static int call_counts[8][128];

/* ---- tabla de metodos: nombre, numero de argumentos (incluye this), implementacion ---- */
typedef struct { const char *name; int nargs; gfn fn; } Method;

static int cur_iface;                  /* para el registro */
#define IF_D3D 0
#define IF_DEV 1
#define IF_TEX 2
#define IF_SURF 3
#define IF_VB 4
#define IF_IB 5
#define IF_MISC 6

static const char *IFN[] = { "D3D9", "Device", "Texture", "Surface", "VB", "IB", "Misc" };

/* metodo generico: registra y regresa S_OK sacando los argumentos correctos */
#define GEN(ifc, idx, nm, n) static void g_##ifc##_##idx(void){ \
    if (D3D_LOG || call_counts[ifc][idx]++ < 3) host_log("  [d3d] %s::%s (sin implementar)\n", IFN[ifc], nm); \
    RET(0, n); }

/* ======================= objetos ======================= */
#define MAXOBJ 8192
static int free_ids[MAXOBJ]; static int nfree;
D3DObj *OBJ;                 /* en el heap: un arreglo fijo tan grande rompe el cargador de la Vita */
static int nobj = 1;

D3DObj *obj_of(u32 guest){
    if (!guest) return NULL;
    u32 id = RD32(guest + 4);
    return (id > 0 && id < MAXOBJ && OBJ[id].guest == guest) ? &OBJ[id] : NULL;
}

static u32 vt_cache[8];
static u32 make_vtable(const Method *m, int n, const char *iface){
    u32 vt = galloc(4 * n);
    for (int i = 0; i < n; i++){
        char *nm = malloc(64);
        snprintf(nm, 64, "%s::%s", iface, m[i].name);
        u32 a = host_register(nm, m[i].fn);
        WR32(vt + 4 * i, a);
        { extern unsigned char HOST_FLUSH[]; if (!strcmp(iface, "Dev") && !strncmp(m[i].name, "Set", 3) && strcmp(m[i].name, "SetVertexShaderConstantF")) HOST_FLUSH[(a - 0xF0000000u) / 16u] = 1; }
    }
    return vt;
}

static D3DObj *new_obj(int type, u32 vt){
    int id;
    if (nfree) id = free_ids[--nfree];
    else { if (nobj >= MAXOBJ){ host_log("[d3d] demasiados objetos\n"); exit(10); } id = nobj++; }
    D3DObj *o = &OBJ[id];
    memset(o, 0, sizeof *o);
    o->type = type;
    o->refs = 1;
    o->guest = galloc(16);
    WR32(o->guest, vt);
    WR32(o->guest + 4, id);
    return o;
}

/* ======================= IUnknown ======================= */
static void m_QueryInterface(void){ WR32(ARG(2), 0); RET(0x80004002u, 3); }
static void m_AddRef(void){ D3DObj *o = obj_of(ARG(0)); if (o) o->refs++; RET(o ? o->refs : 1, 1); }
static void obj_destroy(D3DObj *o){
    int id = (int)(o - OBJ);
    if (o->type == IF_TEX){
        for (int l = 0; l < 16; l++){
            if (o->surf[l]){ D3DObj *s = &OBJ[o->surf[l]]; gfree(s->guest); memset(s, 0, sizeof *s); free_ids[nfree++] = o->surf[l]; }
            if (o->lvl[l].mem) gfree(o->lvl[l].mem);
        }
    }
    if (o->type == IF_VB || o->type == IF_IB){ if (o->lvl[0].mem) gfree(o->lvl[0].mem); }
    if (o->type == IF_TEX || o->type == IF_SURF) sw_free_obj(o);
    gfree(o->guest);
    memset(o, 0, sizeof *o);
    free_ids[nfree++] = id;
}
static void m_Release(void){
    D3DObj *o = obj_of(ARG(0));
    if (!o) RET(0, 1);
    if (--o->refs > 0) RET(o->refs, 1);
    o->refs = 0;
    /* las superficies de una textura viven con su textura; los demas objetos se destruyen */
    if (o->type == IF_SURF && o->parent){ RET(0, 1); }
    int busy = (int)(o - OBJ) == S.backbuffer || (int)(o - OBJ) == S.depth;
    for (int i = 0; i < 8; i++) if (S.tex[i] == (int)(o - OBJ)) S.tex[i] = 0;
    if (S.vb == (int)(o - OBJ)) S.vb = 0;
    if (S.ib == (int)(o - OBJ)) S.ib = 0;
    if (!busy && o->type != IF_DEV && o->type != IF_D3D && o->type != IF_MISC) obj_destroy(o);
    RET(0, 1);
}

/* ======================= IDirect3DTexture9 / Surface ======================= */
static u32 tex_vt, surf_vt, vb_vt, ib_vt;

static void make_levels(D3DObj *t){
    u32 w = t->w, h = t->h;
    if (t->levels == 0){ t->levels = 1; u32 a = w, b = h; while (a > 1 || b > 1){ a = a > 1 ? a / 2 : 1; b = b > 1 ? b / 2 : 1; t->levels++; } }
    if (t->levels > 16) t->levels = 16;
    for (u32 l = 0; l < t->levels; l++){
        u32 pitch = fmt_pitch(t->format, w);
        u32 rows = fmt_rows(t->format, h);
        t->lvl[l].w = w; t->lvl[l].h = h; t->lvl[l].pitch = pitch;
        /* solo el nivel 0 se reserva ya; los mipmaps (que el juego no usa) al primer LockRect */
#ifdef KOF_GL
        int gpu_only = (t->usage & 3) != 0;            /* destino de dibujo / profundidad: viven en la GPU */
#else
        int gpu_only = 0;
#endif
        t->lvl[l].mem = (l == 0 && !gpu_only) ? galloc(pitch * rows + 16) : 0;
        w = w > 1 ? w / 2 : 1; h = h > 1 ? h / 2 : 1;
    }
}

D3DObj *create_texture(u32 w, u32 h, u32 levels, u32 usage, u32 fmt, u32 pool){
    D3DObj *t = new_obj(IF_TEX, tex_vt);
    t->w = w; t->h = h; t->levels = levels; t->usage = usage; t->format = fmt; t->pool = pool;
    make_levels(t);
    return t;
}

static D3DObj *surface_for(D3DObj *tex, u32 level){
    if (tex->surf[level]) return &OBJ[tex->surf[level]];
    D3DObj *s = new_obj(IF_SURF, surf_vt);
    s->parent = (int)(tex - OBJ); s->level = level;
    s->w = tex->lvl[level].w; s->h = tex->lvl[level].h; s->format = tex->format;
    s->lvl[0] = tex->lvl[level]; s->levels = 1;
    tex->surf[level] = (int)(s - OBJ);
    s->refs = 1;
    return s;
}

static void t_GetLevelDesc(void){
    D3DObj *t = obj_of(ARG(0)); u32 l = ARG(1), d = ARG(2);
    WR32(d, t->format); WR32(d + 4, 3); WR32(d + 8, t->usage); WR32(d + 12, t->pool);
    WR32(d + 16, 0); WR32(d + 20, 0); WR32(d + 24, t->lvl[l].w); WR32(d + 28, t->lvl[l].h);
    RET(0, 3);
}
static void t_GetLevelCount(void){ D3DObj *t = obj_of(ARG(0)); RET(t->levels, 1); }
static void t_GetSurfaceLevel(void){
    D3DObj *t = obj_of(ARG(0));
    D3DObj *s = surface_for(t, ARG(1));
    s->refs++;
    WR32(ARG(2), s->guest);
    RET(0, 3);
}
void sw_restore_tex(D3DObj *t);
/* nivel 0 de vuelta en la memoria del juego (si se habia descartado, se recupera de la GPU) */
void d3d_ensure_mem(D3DObj *t, int restore){
    if (t->lvl[0].mem) return;
    t->lvl[0].mem = galloc(t->lvl[0].pitch * fmt_rows(t->format, t->lvl[0].h) + 16);
    if (t->evicted){ if (restore) sw_restore_tex(t); t->evicted = 0; }
    if (t->surf[0]) OBJ[t->surf[0]].lvl[0].mem = t->lvl[0].mem;
}
static u32 lk_cnt[8192], lk_rows[8192];
static void lock_level_f(D3DObj *t, u32 l, u32 out, u32 rect, u32 flags){
    extern int SW_FRAME;
    t->last_lock = SW_FRAME;
    { static int on = -1; if (on < 0) on = getenv("KOF_LOCKLOG") != NULL;
      if (on){ int id = (int)(t - OBJ); if (id > 0 && id < 8192){ lk_cnt[id]++; lk_rows[id] += rect ? (RD32(rect + 12) - RD32(rect + 4)) : t->lvl[l].h; }
        static int last; if (SW_FRAME - last >= 300){ last = SW_FRAME;
          for (int r = 0; r < 6; r++){ int b = 0; for (int i = 1; i < 8192; i++) if (lk_cnt[i] > lk_cnt[b]) b = i; if (!lk_cnt[b]) break;
            host_log("[lock] cuadro %d: #%d %ux%u f%u: %u bloqueos, %u filas (de %u)\n", SW_FRAME, b, OBJ[b].w, OBJ[b].h, OBJ[b].format, lk_cnt[b], lk_rows[b], OBJ[b].h); lk_cnt[b] = 0; }
          memset(lk_cnt, 0, sizeof lk_cnt); memset(lk_rows, 0, sizeof lk_rows); } } }
    if (l == 0 && !t->lvl[0].mem) d3d_ensure_mem(t, !(flags & 0x2000));   /* D3DLOCK_DISCARD: no hace falta recuperar */
    if (!t->lvl[l].mem) t->lvl[l].mem = galloc(t->lvl[l].pitch * fmt_rows(t->format, t->lvl[l].h) + 16);
    u32 mem = t->lvl[l].mem, pitch = t->lvl[l].pitch;
    if (rect){
        u32 x = RD32(rect), y = RD32(rect + 4);
        mem += fmt_offset(t->format, x, y, pitch);
    }
    WR32(out, pitch); WR32(out + 4, mem);
}
#define lock_level(t, l, out, rect) lock_level_f(t, l, out, rect, 0)
void sw_before_lock(void);
static void t_LockRect(void){
    sw_before_lock();
    D3DObj *t = obj_of(ARG(0)); u32 l = ARG(1);
    { char k[96]; snprintf(k, sizeof k, "lock tex f%u %ux%u lv%u usage%x", t->format, t->w, t->h, l, t->usage); prof_hit(k); }
    lock_level_f(t, l, ARG(2), ARG(3), ARG(4));
    RET(0, 5);
}
static void t_UnlockRect(void){ D3DObj *t = obj_of(ARG(0)); t->dirty++; RET(0, 2); }
static void t_GetType(void){ RET(3, 1); }
static void t_GetDevice(void){ extern u32 DEVICE_GUEST; WR32(ARG(1), DEVICE_GUEST); RET(0, 2); }

static void s_GetDesc(void){
    D3DObj *s = obj_of(ARG(0)); u32 d = ARG(1);
    WR32(d, s->format); WR32(d + 4, 1); WR32(d + 8, s->usage); WR32(d + 12, s->pool);
    WR32(d + 16, 0); WR32(d + 20, 0); WR32(d + 24, s->w); WR32(d + 28, s->h);
    RET(0, 2);
}
static void s_LockRect(void){ sw_before_lock(); { D3DObj *s = obj_of(ARG(0)); char k[96]; snprintf(k, sizeof k, "lock surf f%u %ux%u", s->format, s->w, s->h); prof_hit(k); } D3DObj *s = obj_of(ARG(0));
    /* superficie de una textura: se bloquea el nivel de la textura (su memoria puede haber cambiado) */
    if (s->parent && OBJ[s->parent].type == IF_TEX){ D3DObj *t = &OBJ[s->parent]; lock_level_f(t, s->level, ARG(1), ARG(2), ARG(3)); s->lvl[0].mem = t->lvl[s->level].mem; }
    else lock_level_f(s, 0, ARG(1), ARG(2), ARG(3));
    RET(0, 4); }
static void s_UnlockRect(void){ D3DObj *s = obj_of(ARG(0)); s->dirty++; if (s->parent) OBJ[s->parent].dirty++; RET(0, 1); }
static void s_GetContainer(void){ D3DObj *s = obj_of(ARG(0)); WR32(ARG(2), s->parent ? OBJ[s->parent].guest : 0); RET(s->parent ? 0 : 0x80004002u, 3); }

/* ======================= buffers ======================= */
static void b_Lock(void){ prof_hit("lock buffer");
    D3DObj *b = obj_of(ARG(0));
    WR32(ARG(3), b->lvl[0].mem + ARG(1));
    RET(0, 5);
}
static void b_Unlock(void){ RET(0, 1); }
static void b_GetDesc(void){
    D3DObj *b = obj_of(ARG(0)); u32 d = ARG(1);
    memset(MEM + d, 0, 24);
    WR32(d, b->format); WR32(d + 4, b->type == IF_VB ? 4 : 5); WR32(d + 8, b->usage); WR32(d + 12, b->pool); WR32(d + 16, b->w);
    RET(0, 2);
}

/* ======================= IDirect3DDevice9 ======================= */
u32 DEVICE_GUEST;
D3DState S;          /* estado del dispositivo */

static void d_TestCooperativeLevel(void){ RET(0, 1); }
static void d_GetAvailableTextureMem(void){ RET(256u << 20, 1); }
static void d_GetDeviceCaps(void){ extern void fill_caps(u32); fill_caps(ARG(1)); RET(0, 2); }
static void d_GetDisplayMode(void){ u32 m = ARG(2); WR32(m, S.bb_w); WR32(m + 4, S.bb_h); WR32(m + 8, 60); WR32(m + 12, 22); RET(0, 3); }
static void d_CreateTexture(void){
    u32 w = ARG(1), h = ARG(2), lv = ARG(3), usage = ARG(4), fmt = ARG(5), pool = ARG(6), out = ARG(7);
    D3DObj *t = create_texture(w, h, lv, usage, fmt, pool);
    if (D3D_LOG) host_log("  [d3d] CreateTexture %ux%u lv=%u fmt=%u usage=%x -> #%d\n", w, h, lv, fmt, usage, (int)(t - OBJ));
    WR32(out, t->guest);
    RET(0, 9);
}
static D3DObj *make_buffer(int type, u32 len, u32 usage, u32 fmt, u32 pool){
    D3DObj *b = new_obj(type, type == IF_VB ? vb_vt : ib_vt);
    b->w = len; b->usage = usage; b->format = fmt; b->pool = pool;
    b->lvl[0].mem = galloc(len + 16);
    return b;
}
static void d_CreateVertexBuffer(void){ prof_hit("call CreateVertexBuffer"); D3DObj *b = make_buffer(IF_VB, ARG(1), ARG(2), ARG(3), ARG(4)); WR32(ARG(5), b->guest); RET(0, 7); }
static void d_CreateIndexBuffer(void){ prof_hit("call CreateIndexBuffer"); D3DObj *b = make_buffer(IF_IB, ARG(1), ARG(2), ARG(3), ARG(4)); WR32(ARG(5), b->guest); RET(0, 7); }
static D3DObj *make_surface(u32 w, u32 h, u32 fmt, u32 usage){
    D3DObj *t = create_texture(w, h, 1, usage, fmt, 0);
    D3DObj *s = surface_for(t, 0);
    return s;
}
static void d_CreateRenderTarget(void){ D3DObj *s = make_surface(ARG(1), ARG(2), ARG(3), 1); WR32(ARG(7), s->guest); RET(0, 9); }
static void d_CreateDepthStencilSurface(void){ D3DObj *s = make_surface(ARG(1), ARG(2), ARG(3), 2); WR32(ARG(7), s->guest); RET(0, 9); }
static void d_CreateOffscreenPlainSurface(void){ D3DObj *s = make_surface(ARG(1), ARG(2), ARG(3), 0); WR32(ARG(5), s->guest); RET(0, 7); }
static void d_GetBackBuffer(void){ D3DObj *s = &OBJ[S.backbuffer]; s->refs++; WR32(ARG(4), s->guest); RET(0, 5); }
static void d_GetRenderTarget(void){ D3DObj *s = &OBJ[S.rt ? S.rt : S.backbuffer]; s->refs++; WR32(ARG(2), s->guest); RET(0, 3); }
static void d_SetRenderTarget(void){ prof_hit("call SetRenderTarget"); D3DObj *s = obj_of(ARG(2)); S.rt = s ? (int)(s - OBJ) : S.backbuffer;
    /* como D3D9: el viewport pasa a cubrir todo el nuevo destino */
    D3DObj *t = &OBJ[S.rt]; S.vp.x = 0; S.vp.y = 0; S.vp.w = t->w; S.vp.h = t->h; S.vp.minz = 0; S.vp.maxz = 1;
    RET(0, 3); }
static void d_GetDepthStencilSurface(void){ D3DObj *s = &OBJ[S.depth]; s->refs++; WR32(ARG(1), s->guest); RET(0, 2); }
static void d_SetDepthStencilSurface(void){ RET(0, 2); }
static void d_BeginScene(void){ RET(0, 1); }
static void d_EndScene(void){ RET(0, 1); }
static void d_Clear(void){ { char k[64]; snprintf(k, sizeof k, "call Clear flags=%u", ARG(3)); prof_hit(k); } sw_clear(ARG(1), ARG(2), ARG(3), ARG(4)); RET(0, 7); }
static void obj_stats(void){
    /* cada 10 s: cuantas texturas vivas tiene el juego y de que tamanos (para ver fugas) */
    extern int SW_FRAME;
    if (SW_FRAME % 600 != 300) return;
    int nt = 0; u64 bytes = 0; int hist[6] = {0};
    for (int i = 1; i < MAXOBJ; i++){
        D3DObj *o = &OBJ[i];
        if (o->type != IF_TEX) continue;
        nt++;
        u32 b = 0; for (u32 l = 0; l < o->levels && l < 16; l++) if (o->lvl[l].mem) b += o->lvl[l].pitch * o->lvl[l].h;
        bytes += b;
        u32 px = o->w * o->h;
        hist[px <= 64*64 ? 0 : px <= 128*128 ? 1 : px <= 256*256 ? 2 : px <= 512*512 ? 3 : px <= 1024*1024 ? 4 : 5]++;
    }
    { int fc[128] = {0}; char fb[256]; int n = 0; fb[0] = 0;
      for (int i = 1; i < MAXOBJ; i++) if (OBJ[i].type == IF_TEX && OBJ[i].format < 128) fc[OBJ[i].format]++;
      for (int f = 0; f < 128; f++) if (fc[f]) n += snprintf(fb + n, sizeof fb - n, " f%d:%d", f, fc[f]);
      host_log("[d3d] formatos:%s\n", fb); }
    host_log("[d3d] texturas del juego: %d (%llu MB en memoria del juego) | <=64:%d <=128:%d <=256:%d <=512:%d <=1024:%d mas:%d\n",
             nt, (unsigned long long)(bytes >> 20), hist[0], hist[1], hist[2], hist[3], hist[4], hist[5]);
}
static void d_Present(void){ prof_hit("call Present"); obj_stats(); sw_present(); RET(0, 5); }
static void d_SetTransform(void){ u32 st = ARG(1); float *m = st == 2 ? S.view : st == 3 ? S.proj : st == 256 ? S.world : NULL; if (m) memcpy(m, MEM + ARG(2), 64); RET(0, 3); }
static void d_GetTransform(void){ u32 st = ARG(1); float *m = st == 2 ? S.view : st == 3 ? S.proj : st == 256 ? S.world : NULL; if (m) memcpy(MEM + ARG(2), m, 64); RET(0, 3); }
static void d_SetViewport(void){ memcpy(&S.vp, MEM + ARG(1), 24); RET(0, 2); }
static void d_GetViewport(void){ memcpy(MEM + ARG(1), &S.vp, 24); RET(0, 2); }
static void d_SetRenderState(void){ u32 k = ARG(1); if (k < 256) S.rs[k] = ARG(2); RET(0, 3); }
static void d_GetRenderState(void){ u32 k = ARG(1); WR32(ARG(2), k < 256 ? S.rs[k] : 0); RET(0, 3); }
static void d_SetTexture(void){ u32 st = ARG(1); D3DObj *t = obj_of(ARG(2)); if (st < 8) S.tex[st] = t ? (int)(t - OBJ) : 0; RET(0, 3); }
static void d_GetTexture(void){ u32 st = ARG(1); u32 g = (st < 8 && S.tex[st]) ? OBJ[S.tex[st]].guest : 0; if (g) OBJ[S.tex[st]].refs++; WR32(ARG(2), g); RET(0, 3); }
static void d_SetTextureStageState(void){ u32 st = ARG(1), ty = ARG(2); if (st < 8 && ty < 33) S.tss[st][ty] = ARG(3); RET(0, 4); }
static void d_GetTextureStageState(void){ u32 st = ARG(1), ty = ARG(2); WR32(ARG(3), (st < 8 && ty < 33) ? S.tss[st][ty] : 0); RET(0, 4); }
static void d_SetSamplerState(void){ u32 st = ARG(1), ty = ARG(2); if (st < 8 && ty < 14) S.ss[st][ty] = ARG(3); RET(0, 4); }
static void d_GetSamplerState(void){ u32 st = ARG(1), ty = ARG(2); WR32(ARG(3), (st < 8 && ty < 14) ? S.ss[st][ty] : 0); RET(0, 4); }
static void d_SetFVF(void){ S.fvf = ARG(1); S.decl = 0; RET(0, 2); }
static void d_GetFVF(void){ WR32(ARG(1), S.fvf); RET(0, 2); }
static void d_SetStreamSource(void){ if (ARG(1) == 0){ D3DObj *b = obj_of(ARG(2)); S.vb = b ? (int)(b - OBJ) : 0; S.vb_off = ARG(3); S.vb_stride = ARG(4); } RET(0, 5); }
static void d_SetIndices(void){ prof_hit("call SetIndices"); D3DObj *b = obj_of(ARG(1)); S.ib = b ? (int)(b - OBJ) : 0; RET(0, 2); }
static void d_SetScissorRect(void){ memcpy(S.scissor, MEM + ARG(1), 16); RET(0, 2); }
static void d_DrawPrimitive(void){ sw_draw(ARG(1), ARG(2), ARG(3), 0, 0, 0, 0); RET(0, 4); }
static void d_DrawIndexedPrimitive(void){ sw_draw(ARG(1), ARG(5), ARG(6), 1, ARG(2), 0, 0); RET(0, 7); }
static void d_DrawPrimitiveUP(void){ if (DRAW_CAPTURE && DRAW_CAPTURE(ARG(1), ARG(2), ARG(3), ARG(4))){ RET(0, 5); return; } sw_draw_up(ARG(1), ARG(2), ARG(3), ARG(4), 0, 0); RET(0, 5); }
static void d_DrawIndexedPrimitiveUP(void){ sw_draw_up(ARG(1), ARG(4), ARG(7), ARG(8), ARG(5), ARG(6)); RET(0, 9); }
static void d_UpdateTexture(void){ prof_hit("call UpdateTexture"); sw_copy_tex(obj_of(ARG(1)), obj_of(ARG(2))); RET(0, 3); }
static void d_StretchRect(void){ prof_hit("call StretchRect"); sw_stretch(obj_of(ARG(1)), ARG(2), obj_of(ARG(3)), ARG(4)); RET(0, 6); }
static void d_ColorFill(void){ prof_hit("call ColorFill"); sw_colorfill(obj_of(ARG(1)), ARG(2), ARG(3)); RET(0, 4); }
static void d_UpdateSurface(void){ prof_hit("call UpdateSurface"); sw_stretch(obj_of(ARG(1)), ARG(2), obj_of(ARG(3)), 0); RET(0, 5); }
static void d_GetRenderTargetData(void){ prof_hit("call GetRenderTargetData"); sw_stretch(obj_of(ARG(1)), 0, obj_of(ARG(2)), 0); RET(0, 3); }
static void d_CreateVertexDeclaration(void){
    D3DObj *o = new_obj(IF_MISC, vt_cache[IF_MISC]);
    u32 p = ARG(1); int n = 0;
    while (RD16(p + 8 * n) != 0xFF && n < 15){ memcpy(&o->decl[n], MEM + p + 8 * n, 8); n++; }
    o->ndecl = n;
    WR32(ARG(2), o->guest); RET(0, 3);
}
static void d_SetVertexDeclaration(void){ D3DObj *o = obj_of(ARG(1)); S.decl = o ? (int)(o - OBJ) : 0; RET(0, 2); }
static void d_CreateShader(void){
    u32 ver = RD32(ARG(1)) >> 16;
    if (ver != 0xFFFE && ver != 0xFFFF){ WR32(ARG(2), 0); RET(0x8876086Cu, 3); }   /* D3DERR_INVALIDCALL */
    D3DObj *o = new_obj(IF_MISC, vt_cache[IF_MISC]);
    o->shader = ARG(1);
    {   /* guardar copia del bytecode (el juego puede liberar el suyo) */
        u32 p = ARG(1), n = 0;
        while (RD32(p + 4 * n) != 0x0000FFFFu && n < 65536) n++;
        n++;
        o->shader = galloc(4 * n);
        memcpy(MEM + o->shader, MEM + p, 4 * n);
        o->ndecl = (int)n;   /* longitud en dwords */
#ifdef KOF_GL
        if (1){   /* en la Vita siempre se guardan, para poder revisar los efectos en PC */
            char fn[256]; snprintf(fn, sizeof fn, "%s/sh", plat_game_dir()); mkdir(fn, 0777);
            snprintf(fn, sizeof fn, "%s/sh/sh%04d.bin", plat_game_dir(), (int)(o - OBJ));
#else
        if (getenv("KOF_DUMPSH")){
            char fn[64]; snprintf(fn, sizeof fn, "shaders/sh%03d.bin", (int)(o - OBJ) % 1000);
#endif
            FILE *f = fopen(fn, "wb"); if (f){ fwrite(MEM + p, 4, n, f); fclose(f); }
        }
    }
    if (D3D_LOG) host_log("  [d3d] CreateShader version %08x #%d\n", RD32(ARG(1)), (int)(o - OBJ));
    WR32(ARG(2), o->guest); RET(0, 3);
}
static void d_SetVertexShader(void){ D3DObj *o = obj_of(ARG(1)); S.vs = o ? (int)(o - OBJ) : 0; RET(0, 2); }
static void d_SetPixelShader(void){ D3DObj *o = obj_of(ARG(1)); S.ps = o ? (int)(o - OBJ) : 0; RET(0, 2); }
static void d_SetVSConstF(void){ u32 r = ARG(1), n = ARG(3); if (r + n <= 256) memcpy(S.vsc[r], MEM + ARG(2), 16 * n); RET(0, 4); }
static void d_SetPSConstF(void){ u32 r = ARG(1), n = ARG(3); if (r + n <= 32) memcpy(S.psc[r], MEM + ARG(2), 16 * n); RET(0, 4); }
static void d_CreateStateBlock(void){ D3DObj *o = new_obj(IF_MISC, vt_cache[IF_MISC]); WR32(ARG(2), o->guest); RET(0, 3); }
static void d_EndStateBlock(void){ D3DObj *o = new_obj(IF_MISC, vt_cache[IF_MISC]); WR32(ARG(1), o->guest); RET(0, 2); }
static void d_CreateQuery(void){ if (ARG(2)){ D3DObj *o = new_obj(IF_MISC, vt_cache[IF_MISC]); WR32(ARG(2), o->guest); } RET(0, 3); }
static void d_Reset(void){ RET(0, 2); }
static void d_GetDirect3D(void){ extern u32 D3D_GUEST; WR32(ARG(1), D3D_GUEST); RET(0, 2); }

GEN(1, 4, "GetAvailableTextureMem", 1) GEN(1, 5, "EvictManagedResources", 1) GEN(1, 9, "GetCreationParameters", 2)
GEN(1, 10, "SetCursorProperties", 4) GEN(1, 11, "SetCursorPosition", 4) GEN(1, 12, "ShowCursor", 2)
GEN(1, 13, "CreateAdditionalSwapChain", 3) GEN(1, 14, "GetSwapChain", 3) GEN(1, 15, "GetNumberOfSwapChains", 1)
GEN(1, 19, "GetRasterStatus", 3) GEN(1, 20, "SetDialogBoxMode", 2) GEN(1, 21, "SetGammaRamp", 4) GEN(1, 22, "GetGammaRamp", 3)
GEN(1, 24, "CreateVolumeTexture", 10) GEN(1, 25, "CreateCubeTexture", 8) GEN(1, 33, "GetFrontBufferData", 3)
GEN(1, 46, "MultiplyTransform", 3) GEN(1, 49, "SetMaterial", 2) GEN(1, 50, "GetMaterial", 2) GEN(1, 51, "SetLight", 3)
GEN(1, 52, "GetLight", 3) GEN(1, 53, "LightEnable", 3) GEN(1, 54, "GetLightEnable", 3) GEN(1, 55, "SetClipPlane", 3)
GEN(1, 56, "GetClipPlane", 3) GEN(1, 60, "BeginStateBlock", 1) GEN(1, 62, "SetClipStatus", 2) GEN(1, 63, "GetClipStatus", 2)
GEN(1, 70, "ValidateDevice", 2) GEN(1, 71, "SetPaletteEntries", 3) GEN(1, 72, "GetPaletteEntries", 3)
GEN(1, 73, "SetCurrentTexturePalette", 2) GEN(1, 74, "GetCurrentTexturePalette", 2) GEN(1, 76, "GetScissorRect", 2)
GEN(1, 77, "SetSoftwareVertexProcessing", 2) GEN(1, 78, "GetSoftwareVertexProcessing", 1) GEN(1, 79, "SetNPatchMode", 2)
GEN(1, 80, "GetNPatchMode", 1) GEN(1, 85, "ProcessVertices", 7) GEN(1, 88, "GetVertexDeclaration", 2)
GEN(1, 93, "GetVertexShader", 2) GEN(1, 95, "GetVertexShaderConstantF", 4) GEN(1, 96, "SetVertexShaderConstantI", 4)
GEN(1, 97, "GetVertexShaderConstantI", 4) GEN(1, 98, "SetVertexShaderConstantB", 4) GEN(1, 99, "GetVertexShaderConstantB", 4)
GEN(1, 101, "GetStreamSource", 5) GEN(1, 102, "SetStreamSourceFreq", 3) GEN(1, 103, "GetStreamSourceFreq", 3)
GEN(1, 105, "GetIndices", 2) GEN(1, 108, "GetPixelShader", 2) GEN(1, 110, "GetPixelShaderConstantF", 4)
GEN(1, 111, "SetPixelShaderConstantI", 4) GEN(1, 112, "GetPixelShaderConstantI", 4) GEN(1, 113, "SetPixelShaderConstantB", 4)
GEN(1, 114, "GetPixelShaderConstantB", 4) GEN(1, 115, "DrawRectPatch", 4) GEN(1, 116, "DrawTriPatch", 4) GEN(1, 117, "DeletePatch", 2)

static const Method DEV_M[119] = {
    {"QueryInterface", 3, m_QueryInterface}, {"AddRef", 1, m_AddRef}, {"Release", 1, m_Release},
    {"TestCooperativeLevel", 1, d_TestCooperativeLevel}, {"GetAvailableTextureMem", 1, d_GetAvailableTextureMem},
    {"EvictManagedResources", 1, g_1_5}, {"GetDirect3D", 2, d_GetDirect3D}, {"GetDeviceCaps", 2, d_GetDeviceCaps},
    {"GetDisplayMode", 3, d_GetDisplayMode}, {"GetCreationParameters", 2, g_1_9}, {"SetCursorProperties", 4, g_1_10},
    {"SetCursorPosition", 4, g_1_11}, {"ShowCursor", 2, g_1_12}, {"CreateAdditionalSwapChain", 3, g_1_13},
    {"GetSwapChain", 3, g_1_14}, {"GetNumberOfSwapChains", 1, g_1_15}, {"Reset", 2, d_Reset}, {"Present", 5, d_Present},
    {"GetBackBuffer", 5, d_GetBackBuffer}, {"GetRasterStatus", 3, g_1_19}, {"SetDialogBoxMode", 2, g_1_20},
    {"SetGammaRamp", 4, g_1_21}, {"GetGammaRamp", 3, g_1_22}, {"CreateTexture", 9, d_CreateTexture},
    {"CreateVolumeTexture", 10, g_1_24}, {"CreateCubeTexture", 8, g_1_25}, {"CreateVertexBuffer", 7, d_CreateVertexBuffer},
    {"CreateIndexBuffer", 7, d_CreateIndexBuffer}, {"CreateRenderTarget", 9, d_CreateRenderTarget},
    {"CreateDepthStencilSurface", 9, d_CreateDepthStencilSurface}, {"UpdateSurface", 5, d_UpdateSurface},
    {"UpdateTexture", 3, d_UpdateTexture}, {"GetRenderTargetData", 3, d_GetRenderTargetData}, {"GetFrontBufferData", 3, g_1_33},
    {"StretchRect", 6, d_StretchRect}, {"ColorFill", 4, d_ColorFill}, {"CreateOffscreenPlainSurface", 7, d_CreateOffscreenPlainSurface},
    {"SetRenderTarget", 3, d_SetRenderTarget}, {"GetRenderTarget", 3, d_GetRenderTarget},
    {"SetDepthStencilSurface", 2, d_SetDepthStencilSurface}, {"GetDepthStencilSurface", 2, d_GetDepthStencilSurface},
    {"BeginScene", 1, d_BeginScene}, {"EndScene", 1, d_EndScene}, {"Clear", 7, d_Clear}, {"SetTransform", 3, d_SetTransform},
    {"GetTransform", 3, d_GetTransform}, {"MultiplyTransform", 3, g_1_46}, {"SetViewport", 2, d_SetViewport},
    {"GetViewport", 2, d_GetViewport}, {"SetMaterial", 2, g_1_49}, {"GetMaterial", 2, g_1_50}, {"SetLight", 3, g_1_51},
    {"GetLight", 3, g_1_52}, {"LightEnable", 3, g_1_53}, {"GetLightEnable", 3, g_1_54}, {"SetClipPlane", 3, g_1_55},
    {"GetClipPlane", 3, g_1_56}, {"SetRenderState", 3, d_SetRenderState}, {"GetRenderState", 3, d_GetRenderState},
    {"CreateStateBlock", 3, d_CreateStateBlock}, {"BeginStateBlock", 1, g_1_60}, {"EndStateBlock", 2, d_EndStateBlock},
    {"SetClipStatus", 2, g_1_62}, {"GetClipStatus", 2, g_1_63}, {"GetTexture", 3, d_GetTexture}, {"SetTexture", 3, d_SetTexture},
    {"GetTextureStageState", 4, d_GetTextureStageState}, {"SetTextureStageState", 4, d_SetTextureStageState},
    {"GetSamplerState", 4, d_GetSamplerState}, {"SetSamplerState", 4, d_SetSamplerState}, {"ValidateDevice", 2, g_1_70},
    {"SetPaletteEntries", 3, g_1_71}, {"GetPaletteEntries", 3, g_1_72}, {"SetCurrentTexturePalette", 2, g_1_73},
    {"GetCurrentTexturePalette", 2, g_1_74}, {"SetScissorRect", 2, d_SetScissorRect}, {"GetScissorRect", 2, g_1_76},
    {"SetSoftwareVertexProcessing", 2, g_1_77}, {"GetSoftwareVertexProcessing", 1, g_1_78}, {"SetNPatchMode", 2, g_1_79},
    {"GetNPatchMode", 1, g_1_80}, {"DrawPrimitive", 4, d_DrawPrimitive}, {"DrawIndexedPrimitive", 7, d_DrawIndexedPrimitive},
    {"DrawPrimitiveUP", 5, d_DrawPrimitiveUP}, {"DrawIndexedPrimitiveUP", 9, d_DrawIndexedPrimitiveUP},
    {"ProcessVertices", 7, g_1_85}, {"CreateVertexDeclaration", 3, d_CreateVertexDeclaration},
    {"SetVertexDeclaration", 2, d_SetVertexDeclaration}, {"GetVertexDeclaration", 2, g_1_88}, {"SetFVF", 2, d_SetFVF},
    {"GetFVF", 2, d_GetFVF}, {"CreateVertexShader", 3, d_CreateShader}, {"SetVertexShader", 2, d_SetVertexShader},
    {"GetVertexShader", 2, g_1_93}, {"SetVertexShaderConstantF", 4, d_SetVSConstF}, {"GetVertexShaderConstantF", 4, g_1_95},
    {"SetVertexShaderConstantI", 4, g_1_96}, {"GetVertexShaderConstantI", 4, g_1_97}, {"SetVertexShaderConstantB", 4, g_1_98},
    {"GetVertexShaderConstantB", 4, g_1_99}, {"SetStreamSource", 5, d_SetStreamSource}, {"GetStreamSource", 5, g_1_101},
    {"SetStreamSourceFreq", 3, g_1_102}, {"GetStreamSourceFreq", 3, g_1_103}, {"SetIndices", 2, d_SetIndices},
    {"GetIndices", 2, g_1_105}, {"CreatePixelShader", 3, d_CreateShader}, {"SetPixelShader", 2, d_SetPixelShader},
    {"GetPixelShader", 2, g_1_108}, {"SetPixelShaderConstantF", 4, d_SetPSConstF}, {"GetPixelShaderConstantF", 4, g_1_110},
    {"SetPixelShaderConstantI", 4, g_1_111}, {"GetPixelShaderConstantI", 4, g_1_112}, {"SetPixelShaderConstantB", 4, g_1_113},
    {"GetPixelShaderConstantB", 4, g_1_114}, {"DrawRectPatch", 4, g_1_115}, {"DrawTriPatch", 4, g_1_116},
    {"DeletePatch", 2, g_1_117}, {"CreateQuery", 3, d_CreateQuery},
};

/* recursos: metodos 3..10 de IDirect3DResource9 */
GEN(2, 4, "SetPrivateData", 5) GEN(2, 5, "GetPrivateData", 4) GEN(2, 6, "FreePrivateData", 2) GEN(2, 7, "SetPriority", 2)
GEN(2, 8, "GetPriority", 1) GEN(2, 9, "PreLoad", 1) GEN(2, 11, "SetLOD", 2) GEN(2, 12, "GetLOD", 1)
GEN(2, 14, "SetAutoGenFilterType", 2) GEN(2, 15, "GetAutoGenFilterType", 1) GEN(2, 16, "GenerateMipSubLevels", 1)
GEN(2, 21, "AddDirtyRect", 2)
static const Method TEX_M[22] = {
    {"QueryInterface", 3, m_QueryInterface}, {"AddRef", 1, m_AddRef}, {"Release", 1, m_Release},
    {"GetDevice", 2, t_GetDevice}, {"SetPrivateData", 5, g_2_4}, {"GetPrivateData", 4, g_2_5}, {"FreePrivateData", 2, g_2_6},
    {"SetPriority", 2, g_2_7}, {"GetPriority", 1, g_2_8}, {"PreLoad", 1, g_2_9}, {"GetType", 1, t_GetType},
    {"SetLOD", 2, g_2_11}, {"GetLOD", 1, g_2_12}, {"GetLevelCount", 1, t_GetLevelCount},
    {"SetAutoGenFilterType", 2, g_2_14}, {"GetAutoGenFilterType", 1, g_2_15}, {"GenerateMipSubLevels", 1, g_2_16},
    {"GetLevelDesc", 3, t_GetLevelDesc}, {"GetSurfaceLevel", 3, t_GetSurfaceLevel}, {"LockRect", 5, t_LockRect},
    {"UnlockRect", 2, t_UnlockRect}, {"AddDirtyRect", 2, g_2_21},
};
GEN(3, 4, "SetPrivateData", 5) GEN(3, 5, "GetPrivateData", 4) GEN(3, 6, "FreePrivateData", 2) GEN(3, 7, "SetPriority", 2)
GEN(3, 8, "GetPriority", 1) GEN(3, 9, "PreLoad", 1) GEN(3, 10, "GetType", 1) GEN(3, 15, "GetDC", 2) GEN(3, 16, "ReleaseDC", 2)
static const Method SURF_M[17] = {
    {"QueryInterface", 3, m_QueryInterface}, {"AddRef", 1, m_AddRef}, {"Release", 1, m_Release},
    {"GetDevice", 2, t_GetDevice}, {"SetPrivateData", 5, g_3_4}, {"GetPrivateData", 4, g_3_5}, {"FreePrivateData", 2, g_3_6},
    {"SetPriority", 2, g_3_7}, {"GetPriority", 1, g_3_8}, {"PreLoad", 1, g_3_9}, {"GetType", 1, g_3_10},
    {"GetContainer", 3, s_GetContainer}, {"GetDesc", 2, s_GetDesc}, {"LockRect", 4, s_LockRect}, {"UnlockRect", 1, s_UnlockRect},
    {"GetDC", 2, g_3_15}, {"ReleaseDC", 2, g_3_16},
};
GEN(4, 4, "SetPrivateData", 5) GEN(4, 5, "GetPrivateData", 4) GEN(4, 6, "FreePrivateData", 2) GEN(4, 7, "SetPriority", 2)
GEN(4, 8, "GetPriority", 1) GEN(4, 9, "PreLoad", 1) GEN(4, 10, "GetType", 1)
static const Method BUF_M[14] = {
    {"QueryInterface", 3, m_QueryInterface}, {"AddRef", 1, m_AddRef}, {"Release", 1, m_Release},
    {"GetDevice", 2, t_GetDevice}, {"SetPrivateData", 5, g_4_4}, {"GetPrivateData", 4, g_4_5}, {"FreePrivateData", 2, g_4_6},
    {"SetPriority", 2, g_4_7}, {"GetPriority", 1, g_4_8}, {"PreLoad", 1, g_4_9}, {"GetType", 1, g_4_10},
    {"Lock", 5, b_Lock}, {"Unlock", 1, b_Unlock}, {"GetDesc", 2, b_GetDesc},
};
/* objetos varios (declaraciones, shaders, state blocks, queries): metodos genericos de 1-3 args */
static void x_Apply(void){ RET(0, 1); }
static void x_GetData(void){ if (ARG(1) && ARG(2) >= 4) WR32(ARG(1), 1); RET(0, 4); }
static void x_Issue(void){ RET(0, 2); }
static void x_GetDevice(void){ extern u32 DEVICE_GUEST; WR32(ARG(1), DEVICE_GUEST); RET(0, 2); }
static const Method MISC_M[8] = {
    {"QueryInterface", 3, m_QueryInterface}, {"AddRef", 1, m_AddRef}, {"Release", 1, m_Release},
    {"GetDevice", 2, x_GetDevice}, {"Capture/GetType", 1, x_Apply}, {"Apply/GetDataSize", 1, x_Apply},
    {"Issue", 2, x_Issue}, {"GetData", 4, x_GetData},
};

/* ======================= IDirect3D9 ======================= */
u32 D3D_GUEST;
static void a_GetAdapterCount(void){ RET(1, 1); }
static void a_GetAdapterIdentifier(void){
    u32 p = ARG(3);
    memset(MEM + p, 0, 1100);
    strcpy(gptr(p), "kof-vita"); strcpy(gptr(p + 512), "KOF Vita Renderer");
    RET(0, 4);
}
static void a_GetAdapterModeCount(void){ RET(1, 3); }
extern int SCREEN_W, SCREEN_H;
static void a_EnumAdapterModes(void){ u32 m = ARG(4); WR32(m, SCREEN_W); WR32(m + 4, SCREEN_H); WR32(m + 8, 60); WR32(m + 12, 22); RET(0, 5); }
static void a_GetAdapterDisplayMode(void){ u32 m = ARG(2); WR32(m, SCREEN_W); WR32(m + 4, SCREEN_H); WR32(m + 8, 60); WR32(m + 12, 22); RET(0, 3); }
static void a_CheckOK(void){ RET(0, 6); }
static void a_CheckDeviceFormat(void){ RET(0, 7); }
static void a_CheckMS(void){ if (ARG(6)) WR32(ARG(6), 1); RET(0, 7); }
static void a_CheckDSMatch(void){ RET(0, 6); }
static void a_CheckConv(void){ RET(0, 5); }
static void a_GetDeviceCaps(void){ extern void fill_caps(u32); fill_caps(ARG(3)); RET(0, 4); }
static void a_GetAdapterMonitor(void){ RET(1, 2); }
static void a_RegisterSoftwareDevice(void){ RET(0, 2); }

static void a_CreateDevice(void){
    u32 pp = ARG(5), out = ARG(6);
    S.bb_w = RD32(pp); S.bb_h = RD32(pp + 4);
    if (!S.bb_w){ S.bb_w = 640; S.bb_h = 480; }
    host_log("[d3d] CreateDevice backbuffer %ux%u formato=%u ventana=%u\n", S.bb_w, S.bb_h, RD32(pp + 8), RD32(pp + 32));
    vt_cache[IF_TEX] = tex_vt = make_vtable(TEX_M, 22, "Tex");
    vt_cache[IF_SURF] = surf_vt = make_vtable(SURF_M, 17, "Surf");
    vt_cache[IF_VB] = vb_vt = make_vtable(BUF_M, 14, "VB");
    vt_cache[IF_IB] = ib_vt = make_vtable(BUF_M, 14, "IB");
    vt_cache[IF_MISC] = make_vtable(MISC_M, 8, "Misc");
    D3DObj *dev = new_obj(IF_DEV, make_vtable(DEV_M, 119, "Dev"));
    DEVICE_GUEST = dev->guest;
    S.backbuffer = (int)(make_surface(S.bb_w, S.bb_h, 22, 1) - OBJ);
    S.depth = (int)(make_surface(S.bb_w, S.bb_h, 75, 2) - OBJ);
    S.rt = S.backbuffer;
    S.vp.w = S.bb_w; S.vp.h = S.bb_h; S.vp.maxz = 1.0f;
    sw_init();
    WR32(out, dev->guest);
    RET(0, 7);
}

static const Method D3D_M[17] = {
    {"QueryInterface", 3, m_QueryInterface}, {"AddRef", 1, m_AddRef}, {"Release", 1, m_Release},
    {"RegisterSoftwareDevice", 2, a_RegisterSoftwareDevice}, {"GetAdapterCount", 1, a_GetAdapterCount},
    {"GetAdapterIdentifier", 4, a_GetAdapterIdentifier}, {"GetAdapterModeCount", 3, a_GetAdapterModeCount},
    {"EnumAdapterModes", 5, a_EnumAdapterModes}, {"GetAdapterDisplayMode", 3, a_GetAdapterDisplayMode},
    {"CheckDeviceType", 6, a_CheckOK}, {"CheckDeviceFormat", 7, a_CheckDeviceFormat},
    {"CheckDeviceMultiSampleType", 7, a_CheckMS}, {"CheckDepthStencilMatch", 6, a_CheckDSMatch},
    {"CheckDeviceFormatConversion", 5, a_CheckConv}, {"GetDeviceCaps", 4, a_GetDeviceCaps},
    {"GetAdapterMonitor", 2, a_GetAdapterMonitor}, {"CreateDevice", 7, a_CreateDevice},
};

void Direct3DCreate9_impl(void){
    if (getenv("KOF_D3DLOG")) D3D_LOG = 1;
    if (!OBJ) OBJ = calloc(MAXOBJ, sizeof(D3DObj));
    D3DObj *o = new_obj(IF_D3D, make_vtable(D3D_M, 17, "D3D9"));
    D3D_GUEST = o->guest;
    RET(o->guest, 1);
}

/* capacidades (D3DCAPS9, 308 bytes): un GPU DX9 generico con shaders 2.0 */
void fill_caps(u32 c){
    memset(MEM + c, 0, 308);
    WR32(c + 0, 1);                         /* DeviceType = HAL */
    WR32(c + 8, 0x20000);                   /* Caps: READ_SCANLINE */
    WR32(c + 12, 0xE0000000);               /* Caps2: CANAUTOGENMIPMAP | FULLSCREENGAMMA | DYNAMICTEXTURES */
    WR32(c + 20, 0x8000000F);               /* PresentationIntervals */
    WR32(c + 28, 0x001BBEF0);               /* DevCaps: HWTRANSFORMANDLIGHT, PUREDEVICE, ... */
    WR32(c + 32, 0x003FFFF2);               /* PrimitiveMiscCaps */
    WR32(c + 36, 0x0FF3FFFF);               /* RasterCaps (incluye SCISSORTEST) */
    WR32(c + 40, 0xFF); WR32(c + 44, 0x1FFF); WR32(c + 48, 0x1FFF); WR32(c + 52, 0xFF);
    WR32(c + 56, 0x0004A108);               /* ShadeCaps */
    WR32(c + 60, 0x0001EDC5);               /* TextureCaps: ALPHA, PERSPECTIVE, MIPMAP, ... (sin POW2 obligatorio) */
    WR32(c + 64, 0x03030700); WR32(c + 68, 0x03030700); WR32(c + 72, 0x03030700);
    WR32(c + 76, 0x3F); WR32(c + 80, 0x3F);
    WR32(c + 84, 0x1F);                     /* LineCaps */
    WR32(c + 88, 2048); WR32(c + 92, 2048);   /* max textura: el juego descarta la interfaz 3x */ WR32(c + 96, 512);
    WR32(c + 100, 8192); WR32(c + 104, 4096); WR32(c + 108, 16);
    WRF32(c + 112, 1e10f);
    WRF32(c + 116, -1e8f); WRF32(c + 120, -1e8f); WRF32(c + 124, 1e8f); WRF32(c + 128, 1e8f);
    WR32(c + 136, 0x1FF);                   /* StencilCaps */
    WR32(c + 140, 0x00180008);              /* FVFCaps: 8 coords de textura */
    WR32(c + 144, 0x03FEFFFF);              /* TextureOpCaps */
    WR32(c + 148, 8); WR32(c + 152, 8);     /* MaxTextureBlendStages, MaxSimultaneousTextures */
    WR32(c + 156, 0x17B);                   /* VertexProcessingCaps */
    WR32(c + 160, 8); WR32(c + 164, 6); WR32(c + 168, 4); WR32(c + 172, 0);
    WRF32(c + 176, 64.0f);
    WR32(c + 180, 0xFFFFF); WR32(c + 184, 0xFFFFF); WR32(c + 188, 16); WR32(c + 192, 255);
    WR32(c + 196, 0xFFFE0200);              /* VertexShaderVersion 2.0 */
    WR32(c + 200, 256);
    WR32(c + 204, 0xFFFF0200);              /* PixelShaderVersion 2.0 */
    WRF32(c + 208, 65504.0f);
    WR32(c + 212, 0x51);                    /* DevCaps2 */
    WR32(c + 232, 1);                       /* NumberOfAdaptersInGroup */
    WR32(c + 236, 0x30F);                   /* DeclTypes */
    WR32(c + 240, 1);                       /* NumSimultaneousRTs */
    WR32(c + 244, 0x03000300);              /* StretchRectFilterCaps */
    WR32(c + 252, 24); WR32(c + 256, 1); WR32(c + 260, 1);    /* VS20Caps */
    WR32(c + 272, 32); WR32(c + 276, 4); WR32(c + 280, 96); WR32(c + 284, 512); /* PS20Caps */
    WR32(c + 292, 65535); WR32(c + 296, 65535);
}
