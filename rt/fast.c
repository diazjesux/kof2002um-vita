/* fast.c - funciones del CRT del juego reemplazadas por versiones nativas (mas rapidas).
 * En la definicion generada se renombra la original a f_XXXX_x86 (ver Makefile.vita). */
#include "host.h"

volatile u32 STRICMP_CALLER; volatile u32 STRICMP_CALLS;
static int native_off(void){ static int off = -1; if (off < 0) off = getenv("KOF_NONATIVE") != NULL; return off; }
void f_6d0724_x86(void); void f_6d1990_x86(void);
/* _strcmpi sin locale (0x6d0724): cdecl (a, b) -> eax */
void f_6d0724(void){
    if (native_off()){ f_6d0724_x86(); return; }
    CUR_FN = 0x6d0724u;
    u32 ret_slot = R.esp;
    STRICMP_CALLER = RD32(ret_slot); STRICMP_CALLS++;
    u32 a = RD32(ret_slot + 4), b = RD32(ret_slot + 8);
    const u8 *p = MEM + a, *q = MEM + b;
    u32 c1, c2;
    do {
        c1 = *p++; if (c1 - 0x41u <= 0x19u) c1 += 0x20;
        c2 = *q++; if (c2 - 0x41u <= 0x19u) c2 += 0x20;
    } while (c1 && c1 == c2);
    R.eax = c1 - c2; R.ecx = c2; R.edx = (u32)(q - MEM);
    R.esp = ret_slot + 4;
}

static inline int nstricmp(u32 a, u32 b){
    const u8 *p = MEM + a, *q = MEM + b; u32 c1, c2;
    do {
        c1 = *p++; if (c1 - 0x41u <= 0x19u) c1 += 0x20;
        c2 = *q++; if (c2 - 0x41u <= 0x19u) c2 += 0x20;
    } while (c1 && c1 == c2);
    return (int)(c1 - c2);
}
/* 0x6ac300: busca en una lista enlazada (nombre en +0x34, siguiente en +0x8c) los nodos con ese
 * nombre y marca +0x88. Se llama una vez por cada nodo de la misma lista (cuadratico): en
 * escenarios con muchos objetos era ~30% del tiempo del juego. Version nativa equivalente. */
void f_6ac300_x86(void);
void f_6ac300(void){
    if (native_off() || RD32(0x1bdf420u)){ f_6ac300_x86(); return; }   /* locale cambiado: la original */
    CUR_FN = 0x6ac300u;
    u32 sp = R.esp, self = R.ecx, name = RD32(sp + 4), kind = RD32(sp + 8), result = 0;
    STRICMP_CALLS++;
    if (kind == 0x70){
        int found = 0;
        for (u32 n = RD32(self + 8); n; n = RD32(n + 0x8c))
            if (RD32(n + 0x3c) == 1 && !nstricmp(RD32(n + 0x34), name) && MEM[n + 0x40] == 0x70){ found = 1; break; }
        if (!found) kind = 0x68;
    }
    for (u32 n = RD32(self + 8); n; n = RD32(n + 0x8c)){
        if (RD32(n + 0x3c) != 1 || nstricmp(RD32(n + 0x34), name)) continue;
        s32 c = (s8)MEM[n + 0x40];
        u8 al = (c == (s32)kind || c == 0x62) ? 1 : 0;
        MEM[n + 0x88] = al;
        if (al) result = n;
    }
    R.eax = result;
    R.esp = sp + 12;
}

/* 0x6ce2a0: memcpy/memmove del CRT (cdecl dst, src, n -> dst) */
void f_6ce2a0_x86(void);
void f_6ce2a0(void){
    if (native_off()){ f_6ce2a0_x86(); return; }
    CUR_FN = 0x6ce2a0u;
    u32 sp = R.esp, d = RD32(sp + 4), s = RD32(sp + 8), n = RD32(sp + 12);
    if (n) memmove(MEM + d, MEM + s, n);
    R.eax = d; R.ecx = 0; R.edx = 0;
    R.esp = sp + 4;
}
/* 0x6d1990: strstr del CRT (cdecl str, sub -> puntero o 0) */
#include <string.h>
void f_6d1990(void){
    if (native_off()){ f_6d1990_x86(); return; }
    CUR_FN = 0x6d1990u;
    u32 sp = R.esp, a = RD32(sp + 4), b = RD32(sp + 8);
    const char *r = strstr((const char *)MEM + a, (const char *)MEM + b);
    R.eax = r ? (u32)((const u8 *)r - MEM) : 0;
    R.esp = sp + 4;
}

/* 0x6b5f30: reproducir la cinematica N (cdecl, bloqueante; el original siempre devuelve 0).
 * En la Vita se usa la copia .mp4 (movie_vita.c); si no hay, la original (que con -user=nomovies
 * no hace nada). Al terminar se hace lo mismo que el final del original. */
void f_6b5f30_x86(void); void f_675eb0(void); void f_6b5e30(void);
int plat_movie_play(const char *wmv_rel);
void f_6b5f30(void){
    u32 sp = R.esp, idx = RD32(sp + 4);
    u32 name = idx < 0x3a ? RD32(0x7d8cd0u + 4 * idx) : 0;
    if (!name || plat_movie_play((const char *)MEM + name) < 0){ f_6b5f30_x86(); return; }
    CUR_FN = 0x6b5f30u;
    WR32(0x21e302cu, 0);
    R.esp -= 4; WR32(R.esp, 0); f_675eb0();
    R.esp -= 4; WR32(R.esp, 0); f_6b5e30();
    R.eax = 0;
    R.esp = sp + 4;
}

/* 0x676460: acciones del jugador N (1..8) = botones crudos traducidos con la configuracion del
 * usuario. Fuera de la pelea (menus, seleccion, pausa) se ignora la configuracion para confirmar,
 * regresar, start y direcciones: X = confirmar, O = regresar siempre, aunque el usuario haya
 * cambiado esos botones. Asi no se puede "perder" el boton de seleccionar. En la pelea, la suya. */
void f_676460_x86(void);
static int btn_guard_off(void){
    static int off = -1;
    if (off < 0){ off = getenv("KOF_NOGUARD") != NULL; extern const char *plat_game_dir(void); char fn[600]; snprintf(fn, sizeof fn, "%s/sin_proteccion_botones", plat_game_dir()); FILE *f = fopen(fn, "rb"); if (f){ off = 1; fclose(f); } }
    return off;
}
volatile u32 GUARD_LOG;
static void k9_watch(void);
static int k9_off(void);
void f_676460(void){
    /* protección de botones quitada a peticion del usuario: se usa la configuracion tal cual */
    f_676460_x86();
    /* KOF 2002 original: el juego lo trae escondido; se activa con la bandera 0x2211b90 */
    { extern int plat_mode2002(void); static int nm = -1; if (nm < 0) nm = plat_mode2002(); if (nm) MEM[0x2211b90u] = 1; }
    { static int sw = -2, na; static int a[8], b[8];
      if (sw == -2){ const char *e = getenv("KOF_CHRSWAP"); na = 0; while (e && na < 8 && sscanf(e, "%x:%x", &a[na], &b[na]) == 2){ na++; e = strchr(e, ','); if (e) e++; } sw = na > 0; }
      if (getenv("KOF_LOGTEAM")){ static u32 last; u32 v = RD32(0x2209784u) ^ (RD32(0x2209364u) << 1); if (v != last){ last = v; host_log("[equipos] P1 %02x %02x %02x  P2 %02x %02x %02x\n", MEM[0x2209784u], MEM[0x2209785u], MEM[0x2209786u], MEM[0x2209364u], MEM[0x2209365u], MEM[0x2209366u]); } }
      if (sw){ static const u32 arr[] = { 0x2209784u, 0x2209364u };
        for (int k = 0; k < na; k++) for (int i = 0; i < 1; i++) for (int j = 0; j < 3; j++) if (MEM[arr[i] + j] == (u8)a[k]) MEM[arr[i] + j] = (u8)b[k]; } }
    if (!k9_off()) k9_watch();
}

/* 0x6b3270 (thiscall pantalla, nombre, etiqueta): crea una lista de opciones en una pantalla XUI.
 * En GRAPHIC SETTING solo se deja visible BORDER (lstscreen); el foco inicial se pone ahi para
 * que no quede en una opcion oculta (las demas estan fuera de la pantalla, ver el .csv). */
void f_6b3270_x86(void);
void f_6b3270(void){
    u32 scr = R.ecx, name = RD32(R.esp + 4);
    if (getenv("KOF_LOGLST")) host_log("[lst] pantalla %08x vt %08x '%s'\n", scr, RD32(scr), name ? (const char *)MEM + name : "");
    int border = RD32(scr) == 0x7344bcu && name && !strcmp((const char *)MEM + name, "lstscreen");
    f_6b3270_x86();
    (void)border;
}

/* 0x6b2280 (thiscall pantalla, elemento con foco): la pantalla sigue el foco de la interfaz XUI.
 * En GRAPHIC SETTING las opciones ocultas no deben recibir el foco: si lo tienen (al entrar, la
 * interfaz pone el foco en FULL SCREEN), se pasa a BORDER. */
void f_6b2280_x86(void); void f_6abc20(void);
static u32 xui_find(u32 xui, const char *name){
    Regs save = R;
    u32 sp = R.esp - 256;
    strcpy((char *)MEM + sp, name);
    R.esp = sp - 16;
    R.esp -= 4; WR32(R.esp, sp);
    R.esp -= 4; WR32(R.esp, 0);
    R.ecx = xui;
    f_6abc20();
    u32 r = R.eax;
    R = save;
    return r;
}
/* opciones escondidas (movidas fuera de la pantalla en los .csv): nunca deben quedarse con el foco */
static const char *const HIDDEN[] = { "lstfullscreen", "lstresolution", "lstfocus", "lstcharacter", "lstflash",
    "btnteam2pvs", "btnsingle2pvs", "btngraphicsetting", 0 };
static const char *el_group(u32 el){
    if (!el || !RD32(el + 0x34)) return 0;
    return (const char *)MEM + RD32(el + 0x34);
}
static int gfx_hidden(u32 el){
    const char *n = el_group(el);
    if (!n) return 0;
    for (int i = 0; HIDDEN[i]; i++) if (!strcasecmp(n, HIDDEN[i])) return 1;
    return 0;
}
/* mismo efecto visual que 0x6ac300: estado (n = normal, h = resaltado) de los elementos del grupo */
static void xui_state(u32 xui, const char *group, int kind){
    for (u32 n = RD32(xui + 8); n; n = RD32(n + 0x8c)){
        if (RD32(n + 0x3c) != 1 || !RD32(n + 0x34) || strcasecmp((const char *)MEM + RD32(n + 0x34), group)) continue;
        s32 c = (s8)MEM[n + 0x40];
        MEM[n + 0x88] = (c == kind || c == 0x62) ? 1 : 0;
    }
}
void f_6b2280(void){
    static u32 good_xui, good_el;
    u32 scr = R.ecx, sp = R.esp, el = RD32(sp + 4);
    u32 xui = RD32(scr + 0xc);
    if (!btn_guard_off() && xui && el){
        if (!gfx_hidden(el)){ good_xui = xui; good_el = el; }
        else {
            u32 to = 0; const char *grp = 0;
            if (good_xui == xui && good_el && !gfx_hidden(good_el)){ to = good_el; grp = el_group(good_el); }
            else if (RD32(scr) == 0x7344bcu){ to = xui_find(xui, "lstborderart:right"); grp = "lstborderart"; }
            static int logs; if (logs < 10){ logs++; host_log("[menu] foco en opcion oculta '%s' -> '%s'\n", el_group(el), grp ? grp : "?"); }
            if (to && grp){
                char old[64], nw[64];
                snprintf(old, sizeof old, "%s", el_group(el)); snprintf(nw, sizeof nw, "%s", grp);
                xui_state(xui, old, 'n');
                xui_state(xui, nw, 'h');
                WR32(xui + 0x14, to); WR32(sp + 4, to);
            }
        }
    }
    f_6b2280_x86();
}

/* 0x6aae30 (thiscall xui, nombre, mostrar, por_grupo): muestra/oculta los elementos de la interfaz
 * cuyo nombre (o grupo) coincide ('*' al final = prefijo). Recorre toda la lista con _stricmp por
 * elemento y se llama muchisimas veces por cuadro en algunas pantallas (12 fps en la Vita). */
void f_6aae30_x86(void);
void f_6aae30(void){
    if (native_off()){ f_6aae30_x86(); return; }
    u32 sp = R.esp, ret = RD32(sp);
    u32 x = R.ecx, name = RD32(sp + 4);
    u8 show = MEM[sp + 8], bygroup = MEM[sp + 12];
    u8 res = 0;
    const char *nm = (const char *)MEM + name;
    const char *star = strchr(nm, '*');
    size_t plen = star ? (size_t)(star - nm) : 0;
    static int lg = -1; if (lg < 0) lg = getenv("KOF_LOGXUI") != NULL;
    if (lg){
        static u32 calls, walked, maxch; calls++;
        u32 ch = 0; for (u32 y = x; y; y = RD32(y + 0xc)){ ch++; for (u32 e = RD32(y + 8); e; e = RD32(e + 0x8c)) walked++; }
        if (ch > maxch) maxch = ch;
        extern int SW_FRAME; u32 frame_no = (u32)SW_FRAME;
        static u32 lastf; if (frame_no - lastf >= 300){ lastf = frame_no; host_log("[xui] cuadro %u: %u llamadas, %u elementos recorridos, cadena max %u\n", frame_no, calls, walked, maxch); calls = walked = maxch = 0; }
    }
    while (x){
        int found = 0;
        for (u32 e = RD32(x + 8); e; e = RD32(e + 0x8c)){
            u32 en = RD32(e + (bygroup ? 0x34 : 0x30));
            const char *s = (const char *)MEM + en;
            int m = plen ? strncasecmp(s, nm, plen) == 0 : strcasecmp(s, nm) == 0;
            if (!m) continue;
            if (e == RD32(x + 0x14) && !show) WR32(x + 0x14, 0);
            if (RD32(e + 0x3c) == 1){
                s8 c = (s8)MEM[e + 0x40];
                if (c != 0x6e && c != 0x62 && show) continue;
            }
            MEM[e + 0x88] = show;
            found = 1;
        }
        if (found){ res = 1; break; }
        x = RD32(x + 0xc);
        bygroup = 0;
    }
    R.eax = (R.eax & ~0xffu) | res;
    R.esp = sp + 4 + 12;
    (void)ret;
}

/* 0x6abc20 (thiscall xui, nombre): busca un elemento de la interfaz por nombre (y lo recuerda en +0x4c) */
void f_6abc20_x86(void);
void f_6abc20(void){
    if (native_off()){ f_6abc20_x86(); return; }
    u32 sp = R.esp, x = R.ecx;
    const char *nm = (const char *)MEM + RD32(sp + 4);
    u32 r = 0;
    for (u32 e = RD32(x + 8); e; e = RD32(e + 0x8c))
        if (!strcasecmp((const char *)MEM + RD32(e + 0x30), nm)){ WR32(x + 0x4c, e); r = e; break; }
    R.eax = r;
    R.esp = sp + 8;
}

/* 0x6a9fe0 (thiscall xui, nombre, color): pone color RGB a los elementos que coinciden ('*' = prefijo) */
void f_6a9fe0_x86(void);
void f_6a9fe0(void){
    if (native_off()){ f_6a9fe0_x86(); return; }
    u32 sp = R.esp, x = R.ecx;
    const char *nm = (const char *)MEM + RD32(sp + 4);
    u32 col = RD32(sp + 8);
    const char *star = strchr(nm, '*');
    size_t plen = star ? (size_t)(star - nm) : 0;
    for (u32 e = RD32(x + 8); e; e = RD32(e + 0x8c)){
        const char *s = (const char *)MEM + RD32(e + 0x30);
        if (plen ? strncasecmp(s, nm, plen) : strcasecmp(s, nm)) continue;
        WR32(e + 4, RD32(e + 4) | 0x10);
        WR32(e + 0x20, (col >> 16) & 0xff); WR32(e + 0x24, (col >> 8) & 0xff); WR32(e + 0x28, col & 0xff);
    }
    R.esp = sp + 12;
}

/* ===================== K9999 (version alterna de Nameless) =====================
 * El juego trae escondidos los datos originales de K9999: Data/game/obj/p25.bin (dibujos y
 * animaciones, misma ranura 0x25 que Nameless) y sus colores en Data/game/base/pal_a_.bin
 * (paletas 2640-2647). Si el jugador elige a Nameless con START presionado, se carga K9999:
 *  - al abrir obj2/p25.bin(-n) se abre obj/p25.bin
 *  - las paletas 2640-2647 del pal_a.bin ya cargado en memoria se cambian por las de K9999 */
#define K9_PAL_BUF   0x222b3e0u          /* pal_a.bin en memoria (buffer fijo del juego) */
#define K9_NPAL      72
/* fuente de K9999:
 *  2 = obj2/p4e.bin-n del parche Enhance (dibujos al estilo UM; colores en su seccion 5)
 *  1 = obj/p25.bin + pal_a_.bin (datos viejos del KOF 2002 original)  */
static int k9_src = -1;
static u16 k9_dst[K9_NPAL]; static u8 k9_pal_k[K9_NPAL][32], k9_pal_n[K9_NPAL][32];
static int k9_npal, k9_have_n;
static u8 k9_alt[2], k9_prev[2][3] = {{0xff,0xff,0xff},{0xff,0xff,0xff}};
static int k9_loads;
int k9_voice_on;                    /* xact.c: cambia las voces de Nameless por las de K9999 */
/* personajes extra (K9999 / Orochi Iori): apagados hasta el port sobre el exe 2022 + Enhance */
#ifndef KOF_EXTRAS
#define KOF_EXTRAS 0
#endif
static int k9_off(void){
    static int off = -1;
    if (!KOF_EXTRAS) return 1;
    if (off < 0){ extern int plat_mode2002(void); if (plat_mode2002()){ off = 1; return off; } extern const char *plat_game_dir(void); char fn[600];
        snprintf(fn, sizeof fn, "%s/sin_k9999", plat_game_dir()); FILE *f = fopen(fn, "rb"); off = f != NULL; if (f) fclose(f); }
    return off;
}
static void k9_init_src(void){
    if (k9_src >= 0) return;
    extern const char *plat_game_dir(void); char fn[600];
    k9_src = 1; k9_npal = 0;
    snprintf(fn, sizeof fn, "%s/Data/game/obj2/p4e.bin-n", plat_game_dir());
    FILE *f = fopen(fn, "rb");
    if (f){
        u32 h[7]; u32 s5[3];
        if (fread(h, 4, 7, f) == 7 && h[5] && h[6] > h[5] && !fseek(f, h[5], SEEK_SET) && fread(s5, 4, 3, f) == 3){
            /* tabla del juego: paleta de cada color de cada personaje (u16 [slot*8+color]) */
            for (int c = 0; c < 8; c++){
                u32 di = RD16(0x70f9c0u + (0x25 * 8 + c) * 2);
                for (int k = 0; k < 8; k++){
                    fseek(f, h[5] + s5[0] + (c * 16 + k) * 32, SEEK_SET);
                    if (fread(k9_pal_k[k9_npal], 1, 32, f) != 32) break;
                    k9_dst[k9_npal++] = di + k;
                }
            }
            u32 di = RD16(0x70fdf0u + 0x25 * 2);          /* paletas extra (u16 [slot]) */
            for (int k = 0; k < 8; k++){
                fseek(f, h[5] + s5[0] + (128 + k) * 32, SEEK_SET);
                if (fread(k9_pal_k[k9_npal], 1, 32, f) != 32) break;
                k9_dst[k9_npal++] = di + k;
            }
            if (k9_npal == K9_NPAL) k9_src = 2; else k9_npal = 0;
        }
        fclose(f);
    }
    if (k9_src == 1){
        snprintf(fn, sizeof fn, "%s/Data/game/base/pal_a_.bin", plat_game_dir());
        f = fopen(fn, "rb");
        if (f){ for (int k = 0; k < 8; k++){ if (fseek(f, (2640 + k) * 32, SEEK_SET) || fread(k9_pal_k[k], 1, 32, f) != 32) break; k9_dst[k] = 2640 + k; k9_npal = k + 1; } fclose(f); }
    }
    host_log("[k9999] fuente: %s, %d paletas\n", k9_src == 2 ? "obj2/p4e.bin-n (Enhance)" : "obj/p25.bin + pal_a_.bin", k9_npal);
}
static int k9_team_has(int p){
    static const u32 ord[2] = { 0x22097a0u, 0x220936cu };
    for (int j = 0; j < 3; j++) if (MEM[ord[p] + j] == 0x25 || MEM[(p ? 0x2209364u : 0x2209784u) + j] == 0x25) return 1;
    return 0;
}
static void k9_set_palette(int k9){
    k9_init_src();
    if (!k9_have_n){
        if (RD16(K9_PAL_BUF + 2640 * 32) != 0x0a50){ host_log("[k9999] pal_a.bin no esta donde se esperaba\n"); return; }
        for (int i = 0; i < k9_npal; i++) memcpy(k9_pal_n[i], MEM + K9_PAL_BUF + k9_dst[i] * 32u, 32);
        k9_have_n = 1;
    }
    for (int i = 0; i < k9_npal; i++) memcpy(MEM + K9_PAL_BUF + k9_dst[i] * 32u, k9 ? k9_pal_k[i] : k9_pal_n[i], 32);
}
static int k9_pal_ok(void){
    for (int i = 0; i < k9_npal; i++) if (memcmp(MEM + K9_PAL_BUF + k9_dst[i] * 32u, k9_pal_k[i], 32)) return 0;
    return 1;
}
/* Orochi Iori: el juego lo trae (ranura 0x3f) pero no se puede elegir. START al elegir a Iori (0x15). */
static int oi_off(void){
    static int off = -1;
    if (!KOF_EXTRAS) return 1;
    if (off < 0){ extern int plat_mode2002(void); if (plat_mode2002()){ off = 1; return off; } extern const char *plat_game_dir(void); char fn[600];
        snprintf(fn, sizeof fn, "%s/sin_orochi_iori", plat_game_dir()); FILE *f = fopen(fn, "rb"); off = f != NULL; if (f) fclose(f); }
    return off;
}
/* se llama seguido (entrada del juego): detecta cuando un jugador elige a Nameless o a Iori y si tenia START */
static void k9_watch(void){
    static const u32 sel[2] = { 0x2209784u, 0x2209364u };
    static const u32 raw[2] = { 0x16846dcu, 0x16846e0u };
    static u64 start_t[2];
    extern u64 plat_time_us(void);
    u64 now = plat_time_us();
    for (int p = 0; p < 2; p++){
        if (RD32(raw[p]) & 0x10) start_t[p] = now;      /* START presionado hace poco (medio segundo) */
        int st = start_t[p] && now - start_t[p] < 600000;
        for (int j = 0; j < 3; j++){
            u8 v = MEM[sel[p] + j];
            if (v == 0x25 && k9_prev[p][j] != 0x25){
                k9_alt[p] = st;
                host_log("[k9999] jugador %d elige Nameless %s\n", p + 1, st ? "con START -> K9999" : "(normal)");
            }
            if (v == 0x15 && k9_prev[p][j] != 0x15 && st && !oi_off()){
                MEM[sel[p] + j] = 0x3f; v = 0x3f;
                host_log("[orochi iori] jugador %d elige Iori con START -> Orochi Iori\n", p + 1);
            }
            k9_prev[p][j] = v;
        }
    }
    /* mientras K9999 este en algun equipo, sus colores se mantienen (el juego vuelve a copiar
     * las paletas en cada pelea y round) */
    static int last = -1;
    int want = (k9_alt[0] && k9_team_has(0)) || (k9_alt[1] && k9_team_has(1));
    k9_voice_on = want;
    if (want){ k9_init_src(); if (k9_npal && !k9_pal_ok()) k9_set_palette(1); }
    else if (last == 1 && k9_have_n) k9_set_palette(0);
    last = want;
}
/* win32.c: al abrir un archivo. Devuelve 1 si hay que fingir que no existe; puede cambiar path */
int k9_redirect(char *path, size_t cap){
    if (k9_off()) return 0;
    size_t L = strlen(path);
    int isn = L >= 14 && !strcasecmp(path + L - 14, "obj2/p25.bin-n");
    int isb = L >= 12 && !strcasecmp(path + L - 12, "obj2/p25.bin");
    if (!isn && !isb) return 0;
    static int k9_last;
    static u64 t_last;
    extern u64 plat_time_us(void);
    u64 now = plat_time_us();
    int first = isn || now - t_last > 2000000;     /* el juego abre primero la version -n (existe para Nameless) */
    t_last = now;
    if (first){
        int h0 = k9_team_has(0), h1 = k9_team_has(1);
        if (h0 && h1) k9_last = k9_alt[(k9_loads++) & 1];
        else if (h0) k9_last = k9_alt[0];
        else if (h1) k9_last = k9_alt[1];
        else k9_last = 0;
        k9_set_palette(k9_last);
        host_log("[k9999] cargando %s\n", k9_last ? "K9999" : "Nameless");
    }
    int k9 = k9_last;
    if (!k9) return 0;
    k9_init_src();
    char np[1024];
    if (k9_src == 2){                        /* dibujos del parche Enhance */
        snprintf(np, sizeof np, "%.*sobj2/p4e.bin-n", (int)(L - (isn ? 14 : 12)), path);
        strncpy(path, np, cap - 1); path[cap - 1] = 0;
        return 0;
    }
    if (isn) return 1;                       /* no hay version -n de K9999 */
    snprintf(np, sizeof np, "%.*sobj/p25.bin", (int)(L - 12), path);
    strncpy(path, np, cap - 1); path[cap - 1] = 0;
    return 0;
}
