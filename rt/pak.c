/* pak.c - kof.pak: todos los archivos del juego en un solo contenedor sin compresion
 * (copiar 1400 archivos sueltos a la Vita es muy lento). Lo crea prepare_data/src/prepare_data.c.
 * Formato: "KOFPAK1\0", u32 n, u32 tam_indice; indice: { u32 off_lo, u32 off_hi, u32 tam, u16 largo, char ruta[largo] }...
 * Rutas en minusculas con '/', relativas a la carpeta del juego (p. ej. "data/ui/xuimainmenu.csv").
 * Un archivo suelto en la carpeta del juego tiene prioridad sobre el del .pak. */
#include <stdio.h>
#include <ctype.h>
#include <strings.h>
#include "host.h"
#include "pak.h"

extern const char *GAME_DIR;
typedef struct { char *path; u32 off, size, hash; } PakEnt;
static PakEnt *PE; static u32 PN;
static char PAK_PATH[600]; static int pak_tried;
static u32 *HT, HTN;

static u32 hstr(const char *s){ u32 h = 2166136261u; for (; *s; s++) h = (h ^ (u8)*s) * 16777619u; return h; }
/* ruta del host (GAME_DIR/...) -> ruta dentro del .pak */
static void norm(const char *in, char *out, size_t cap){
    size_t gl = strlen(GAME_DIR), k = 0;
    if (!strncasecmp(in, GAME_DIR, gl) && (in[gl] == '/' || in[gl] == '\\')) in += gl + 1;
    while (in[0] == '.' && (in[1] == '/' || in[1] == '\\')) in += 2;
    for (; *in && k + 1 < cap; in++){
        char c = *in == '\\' ? '/' : (char)tolower((u8)*in);
        if (c == '/' && k && out[k - 1] == '/') continue;
        out[k++] = c;
    }
    out[k] = 0;
}
void pak_init(void){
    if (pak_tried) return;
    pak_tried = 1;
    snprintf(PAK_PATH, sizeof PAK_PATH, "%s/kof.pak", GAME_DIR);
    FILE *f = fopen(PAK_PATH, "rb");
    if (!f){ host_log("[pak] no hay kof.pak: se usan los archivos sueltos\n"); return; }
    char mg[8]; u32 n = 0, isz = 0, fsz = 0; u8 *ix = NULL;
    if (fread(mg, 1, 8, f) == 8 && !memcmp(mg, "KOFPAK1", 8) && fread(&n, 4, 1, f) == 1 && fread(&isz, 4, 1, f) == 1
        && n && n < 65536 && isz < (8u << 20) && (ix = malloc(isz)) && fread(ix, 1, isz, f) == isz){
        fseek(f, 0, SEEK_END); fsz = (u32)ftell(f);
    }
    fclose(f);
    if (fsz) PE = calloc(n, sizeof *PE);
    HTN = 1; while (HTN < n * 2) HTN <<= 1;
    if (PE) HT = calloc(HTN, 4);
    u32 p = 0, i = 0;
    for (; PE && HT && i < n; i++){
        u32 hi; u16 L; PakEnt *e = &PE[i];
        if (p + 14 > isz) break;
        memcpy(&e->off, ix + p, 4); memcpy(&hi, ix + p + 4, 4); memcpy(&e->size, ix + p + 8, 4); memcpy(&L, ix + p + 12, 2); p += 14;
        if (hi || p + L > isz || e->off > fsz || e->size > fsz - e->off) break;     /* copia incompleta o dañada */
        if (!(e->path = malloc(L + 1u))) break;
        memcpy(e->path, ix + p, L); e->path[L] = 0; p += L;
        e->hash = hstr(e->path);
        u32 k = e->hash & (HTN - 1); while (HT[k]) k = (k + 1) & (HTN - 1);
        HT[k] = i + 1;
    }
    free(ix);
    if (!fsz || i < n){ host_log("[pak] ERROR: %s esta incompleto o dañado; hay que copiarlo otra vez\n", PAK_PATH); PN = 0; return; }
    PN = n;
    host_log("[pak] %s: %u archivos\n", PAK_PATH, PN);
}
static PakEnt *pak_find(const char *path){
    pak_init();
    if (!PN) return NULL;
    char n[600]; norm(path, n, sizeof n);
    u32 h = hstr(n), k = h & (HTN - 1);
    while (HT[k]){ PakEnt *e = &PE[HT[k] - 1]; if (e->hash == h && !strcmp(e->path, n)) return e; k = (k + 1) & (HTN - 1); }
    return NULL;
}
FILE *pak_open(const char *path, long *base, long *size, int bufsize){
    PakEnt *e = pak_find(path);
    if (!e) return NULL;
    FILE *f = fopen(PAK_PATH, "rb");
    if (!f) return NULL;
    setvbuf(f, NULL, bufsize ? _IOFBF : _IONBF, bufsize);
    fseek(f, (long)e->off, SEEK_SET);
    *base = (long)e->off; *size = (long)e->size;
    return f;
}
FILE *game_open(const char *path, long *base, int bufsize){
    long size;
    FILE *f = fopen(path, "rb");
    *base = 0;
    if (!f) return pak_open(path, base, &size, bufsize);
    setvbuf(f, NULL, bufsize ? _IOFBF : _IONBF, bufsize);
    return f;
}
int pak_list(const char *dir, u32 *it, const char **name, u32 *size){
    pak_init();
    if (!PN) return 0;
    char d[600]; norm(dir, d, sizeof d - 1);
    size_t L = strlen(d);
    if (L && d[L - 1] != '/'){ d[L++] = '/'; d[L] = 0; }
    while (*it < PN){
        PakEnt *e = &PE[(*it)++];
        if (!strncmp(e->path, d, L) && !strchr(e->path + L, '/')){ *name = e->path + L; *size = e->size; return 1; }
    }
    return 0;
}
