/* xact.c - XAudio2 2.7 + XACT3 (3.7) minimos para KOF 2002 UM
 *
 * El juego usa XACT3: bancos de sonido (.xsb), bancos de ondas en memoria (se_wavebank.xwb) y en
 * streaming (bgm_wavebank.xwb). Todas las ondas son MS-ADPCM. Aqui se implementa:
 *   - lectura de .xsb (cues simples y complejos con un evento PlayWave) y .xwb
 *   - decodificador MS-ADPCM, remuestreo lineal a 48 kHz y mezclador estereo
 *   - salida: Vita sceAudioOut; PC: archivo WAV opcional (KOF_WAVOUT=archivo.wav)
 * El mezclador corre en un hilo del host (sin codigo del juego), protegido con un mutex.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <pthread.h>
#include "host.h"
#include "pak.h"
#include "plat.h"

#define OUT_RATE 48000
#define OUT_FRAMES 512

static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static int alog = -1;
#define ALOG(...) do { if (alog) host_log(__VA_ARGS__); } while (0)

/* ---------------- vtables compartidas ---------------- */
static u32 make_vt(const char *iface, int n, const gfn *m){
    u32 vt = galloc(4 * n);
    for (int i = 0; i < n; i++){
        char *nm = malloc(strlen(iface) + 24); sprintf(nm, "%s::m%d", iface, i);
        WR32(vt + 4 * i, host_register(nm, m[i]));
    }
    return vt;
}
static u32 new_obj(u32 vt, u32 id){ u32 o = galloc(16); WR32(o, vt); WR32(o + 4, id); return o; }
#define THIS_ID (RD32(ARG(0) + 4))

/* ---------------- bancos de ondas (.xwb) ---------------- */
typedef struct { int codec, ch, rate, align, bits16; u32 off, len, loop_start, loop_len; } WEntry;
typedef struct { int used; int n; WEntry *e; u32 mem; FILE *f; u32 base; char name[64]; } WBank;
#define MAXWB 8
static WBank WB[MAXWB];

/* dentro de kof.pak los datos empiezan mas adelante */
static void wb_shift(WBank *b, long base){ for (int i = 0; i < b->n; i++) b->e[i].off += (u32)base; }
static int parse_xwb(WBank *b, const u8 *hdr, u32 hlen, u32 file_base){
    if (hlen < 52 || memcmp(hdr, "WBND", 4)) return 0;
    u32 seg[5][2];
    for (int i = 0; i < 5; i++){ memcpy(&seg[i][0], hdr + 12 + 8 * i, 4); memcpy(&seg[i][1], hdr + 16 + 8 * i, 4); }
    if (seg[0][0] + 96 > hlen) return 0;
    const u8 *bd = hdr + seg[0][0];
    u32 flags, count, entmeta; memcpy(&flags, bd, 4); memcpy(&count, bd + 4, 4); memcpy(&entmeta, bd + 72, 4);
    memcpy(b->name, bd + 8, 63); b->name[63] = 0;
    if (seg[1][0] + count * entmeta > hlen) return 0;
    b->n = count; b->e = calloc(count, sizeof(WEntry));
    for (u32 i = 0; i < count; i++){
        const u8 *e = hdr + seg[1][0] + i * entmeta; u32 v[6]; memcpy(v, e, 24);
        WEntry *w = &b->e[i];
        u32 fmt = v[1];
        w->codec = fmt & 3; w->ch = (fmt >> 2) & 7; w->rate = (fmt >> 5) & 0x3FFFF; w->align = (fmt >> 23) & 0xFF; w->bits16 = fmt >> 31;
        w->off = file_base + seg[4][0] + v[2]; w->len = v[3]; w->loop_start = v[4]; w->loop_len = v[5];
    }
    (void)flags;
    return 1;
}

/* ---------------- bancos de sonido (.xsb) ---------------- */
typedef struct { int track, wb, loop, cat; float vol; } XCue;
typedef struct { int used; int n; XCue *c; char **names; char wbname[8][64]; int nwb; } SBank;
#define MAXSB 8
static SBank SB[MAXSB];

static float xvol(u8 db){   /* volumen XACT (byte) -> lineal */
    double d = ((-96.0 - 67.7385212334047) / (1 + pow(db / 80.1748600297963, 0.432254984608615))) + 67.7385212334047;
    return (float)pow(10.0, d / 20.0);
}
static int parse_xsb(SBank *s, const u8 *d, u32 len){
    if (len < 140 || memcmp(d, "SDBK", 4)) return 0;
    u16 nsimple, ncomplex, ntotal; memcpy(&nsimple, d + 19, 2); memcpy(&ncomplex, d + 21, 2); memcpy(&ntotal, d + 25, 2);
    u32 off[10]; memcpy(off, d + 34, 40);
    u32 simple = off[0], complex_ = off[1], hashvals = off[8], wbn = off[6];
    s->nwb = d[27] < 8 ? d[27] : 8;
    for (int i = 0; i < s->nwb; i++){ memcpy(s->wbname[i], d + wbn + 64 * i, 63); s->wbname[i][63] = 0; }
    s->n = ntotal; s->c = calloc(ntotal, sizeof(XCue)); s->names = calloc(ntotal, sizeof(char *));
    for (int i = 0; i < ntotal; i++){
        u32 no; memcpy(&no, d + hashvals + 6 * i, 4);
        s->names[i] = (no < len) ? strdup((const char *)d + no) : strdup("");
    }
    for (int i = 0; i < ntotal; i++){
        XCue *c = &s->c[i]; c->track = -1; c->vol = 1;
        u32 so;
        if (i < nsimple){ memcpy(&so, d + simple + 5 * i + 1, 4); }
        else {   /* cue complejo: solo se usa si apunta a un sonido directo */
            u32 p = complex_ + 15 * (i - nsimple); u8 fl = d[p];
            if (!((fl >> 2) & 1)) continue;
            memcpy(&so, d + p + 1, 4);
        }
        if (so + 12 > len) continue;
        u8 sf = d[so]; u16 cat; memcpy(&cat, d + so + 1, 2);
        c->cat = cat; c->vol = xvol(d[so + 3]);
        u32 p = so + 9;
        if (!(sf & 1)){ u16 tr; memcpy(&tr, d + p, 2); c->track = tr; c->wb = d[p + 2]; c->loop = 0; }
        else {
            u8 ncl = d[p]; p++;
            if (sf & 0x0E){ u16 l; memcpy(&l, d + p, 2); p += l; }
            if (sf & 0x10){ u16 l; memcpy(&l, d + p + 1, 2); p += l; }
            if (ncl){
                u32 co; memcpy(&co, d + p + 1, 4);
                c->vol *= xvol(d[p]);
                if (co + 14 <= len){
                    u32 info; memcpy(&info, d + co + 1, 4);
                    if ((info & 0x1F) == 1){ u16 tr; memcpy(&tr, d + co + 9, 2); c->track = tr; c->wb = d[co + 11]; c->loop = d[co + 12]; }
                }
            }
        }
    }
    (void)ncomplex;
    return 1;
}

/* ---------------- voces (sonidos sonando) ----------------
 * El mezclador NUNCA lee la tarjeta: las ondas que estan en archivo (musica y efectos) las lee un
 * hilo cargador en trozos de ~128 KB (dos por voz: el actual y el siguiente). Si un trozo aun no
 * llega, esa voz espera en silencio un instante y las demas siguen sonando sin cortes.
 * Los efectos ya leidos se guardan en una memoria de 12 MB para no volver a leerlos. */
#define CHUNK (128 * 1024)
typedef struct { u8 *buf; u32 cap, len; int idx; volatile int state; } Chunk;   /* state: 0 vacio, 1 pedido, 2 listo */
typedef struct {
    int used, id, paused, category, slot;
    WBank *b; WEntry *e; int track;
    int loop;                       /* 255 = infinito */
    float vol, pos, step;           /* posicion en muestras de la fuente (fraccional) */
    s16 *pcm; int pcm_n, pcm_first, pcm_cap;  /* muestras decodificadas del bloque actual (intercaladas) */
    u8 *raw; u32 raw_cap;
    Chunk ch[2]; u32 csz;           /* trozos del archivo */
    u32 total;                      /* muestras totales */
    int waits;
} Voice;
#define MAXV 64
static Voice V[MAXV];
static float CATVOL[16] = { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 };
static int CATPAUSE[16];
static pthread_mutex_t lmx = PTHREAD_MUTEX_INITIALIZER;   /* trozos y memoria de efectos */
static int n_wait_events;

/* memoria de efectos (anillo dentro de la memoria del juego, reservada al crear el banco) */
#define ARENA_SZ (12u << 20)
static u32 arena; static u32 arena_head; static WBank *arena_bank;
static u32 *ar_off, *ar_len;
static void arena_init(WBank *b){
    if (arena) return;
    arena = galloc(ARENA_SZ); arena_bank = b;
    ar_off = calloc(b->n, 4); ar_len = calloc(b->n, 4);
}
/* llamadas con lmx tomado */
static const u8 *arena_get(WBank *b, int track){
    if (!arena || b != arena_bank || !ar_len[track]) return NULL;
    return MEM + arena + ar_off[track];
}
static void arena_put(WBank *b, int track, const u8 *d, u32 len){
    if (!arena || b != arena_bank || ar_len[track] || len > ARENA_SZ / 8) return;
    if (arena_head + len > ARENA_SZ) arena_head = 0;
    u32 a0 = arena_head, a1 = arena_head + len;
    for (int i = 0; i < b->n; i++) if (ar_len[i] && ar_off[i] < a1 && ar_off[i] + ar_len[i] > a0) ar_len[i] = 0;
    memcpy(MEM + arena + a0, d, len);
    ar_off[track] = a0; ar_len[track] = len;
    arena_head = (a1 + 15) & ~15u;
}

/* ---- hilo cargador ---- */
typedef struct { int slot, vid, k, idx; FILE *f; u32 off, len; WBank *b; int track, whole; } LReq;
#define LQN 256
static LReq LQ[LQN]; static int lq_head, lq_tail;
static pthread_mutex_t lqm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t lqc = PTHREAD_COND_INITIALIZER;
static int lpush(const LReq *r){
    pthread_mutex_lock(&lqm);
    int nt = (lq_tail + 1) % LQN, ok = nt != lq_head;
    if (ok){ LQ[lq_tail] = *r; lq_tail = nt; pthread_cond_signal(&lqc); }
    pthread_mutex_unlock(&lqm);
    return ok;
}
static void *loader_thread(void *u){
    (void)u;
    extern void plat_audio_thread_setup(void);
    plat_audio_thread_setup();
    static u8 tmp[CHUNK];
    for (;;){
        pthread_mutex_lock(&lqm);
        while (lq_head == lq_tail) pthread_cond_wait(&lqc, &lqm);
        LReq r = LQ[lq_head]; lq_head = (lq_head + 1) % LQN;
        pthread_mutex_unlock(&lqm);
        /* pedido viejo (la voz ya cambio): no leer */
        Voice *v = &V[r.slot];
        if (v->id != r.vid || v->ch[r.k].state != 1 || v->ch[r.k].idx != r.idx) continue;
        clearerr(r.f);
        fseek(r.f, r.off, SEEK_SET);
        u32 got = (u32)fread(tmp, 1, r.len, r.f);
        if (got < r.len){   /* reintento (error de lectura momentaneo) */
            static int nerr; if (nerr++ < 20) host_log("[audio] lectura corta %u de %u (desplazamiento %u), reintento\n", got, r.len, r.off);
            clearerr(r.f); fseek(r.f, r.off, SEEK_SET); got = (u32)fread(tmp, 1, r.len, r.f);
        }
        if (got < r.len) memset(tmp + got, 0, r.len - got);
        pthread_mutex_lock(&lmx);
        if (v->used && v->id == r.vid && v->ch[r.k].state == 1 && v->ch[r.k].idx == r.idx){
            Chunk *c = &v->ch[r.k];
            if (c->cap < r.len){ free(c->buf); c->buf = malloc(r.len); c->cap = c->buf ? r.len : 0; }
            if (c->buf){ memcpy(c->buf, tmp, r.len); c->len = r.len; c->state = 2; }
        }
        if (r.whole) arena_put(r.b, r.track, tmp, r.len);
        pthread_mutex_unlock(&lmx);
    }
    return NULL;
}

static const int AD_COEF[7][2] = { {256,0}, {512,-256}, {0,0}, {192,64}, {240,0}, {460,-208}, {392,-232} };
static const int AD_ADAPT[16] = { 230,230,230,230,307,409,512,614,768,614,512,409,307,230,230,230 };
static int blk_align(const WEntry *e){ return e->codec == 2 ? (e->align + 22) * e->ch : e->align; }
static int blk_samples(const WEntry *e){ int ba = blk_align(e); return e->codec == 2 ? 2 + (ba - 7 * e->ch) * 2 / e->ch : ba / (e->ch * (e->bits16 ? 2 : 1)); }

static u32 nchunks(Voice *v){ return (v->e->len + v->csz - 1) / v->csz; }
/* pide el trozo idx en un hueco que no sea 'keep' (mixer) */
static void chunk_request(Voice *v, int idx, int keep){
    if (idx < 0 || (u32)idx >= nchunks(v)) return;
    for (int k = 0; k < 2; k++) if (v->ch[k].idx == idx && v->ch[k].state) return;
    int k = (keep == 0) ? 1 : 0;
    u32 off = (u32)idx * v->csz, len = v->e->len - off; if (len > v->csz) len = v->csz;
    pthread_mutex_lock(&lmx);
    v->ch[k].idx = idx; v->ch[k].state = 1;
    pthread_mutex_unlock(&lmx);
    LReq r = { v->slot, v->id, k, idx, v->b->f, v->e->off + off, len, v->b, v->track, idx == 0 && len == v->e->len };
    if (!lpush(&r)){ pthread_mutex_lock(&lmx); v->ch[k].state = 0; pthread_mutex_unlock(&lmx); }
}
/* bytes [boff, boff+n) de la onda (relativos a su inicio) o NULL si aun no estan */
static const u8 *src_ptr(Voice *v, u32 boff, u32 n){
    WBank *b = v->b;
    if (!b->f) return MEM + b->mem + v->e->off + boff;
    int idx = (int)(boff / v->csz);
    int k = v->ch[0].idx == idx && v->ch[0].state == 2 ? 0 : v->ch[1].idx == idx && v->ch[1].state == 2 ? 1 : -1;
    if (k < 0){
        int pend = (v->ch[0].idx == idx && v->ch[0].state == 1) || (v->ch[1].idx == idx && v->ch[1].state == 1);
        if (!pend) chunk_request(v, idx, -1);
        return NULL;
    }
    /* adelantar el siguiente trozo (o el del inicio del bucle) */
    int nx = idx + 1;
    if ((u32)nx >= nchunks(v) && v->loop){
        int ba = blk_align(v->e), spb = blk_samples(v->e);
        u32 ls = v->e->loop_len ? v->e->loop_start : 0;
        nx = (int)((ls / spb) * ba / v->csz);
    }
    if (nx != idx) chunk_request(v, nx, k);
    (void)n;
    return v->ch[k].buf + (boff - (u32)idx * v->csz);
}
/* decodifica el bloque que contiene la muestra s; 0 si sus datos aun no llegan */
static int decode_block(Voice *v, u32 s){
    WEntry *e = v->e; int spb = blk_samples(e), ba = blk_align(e), ch = e->ch;
    u32 blk = s / spb;
    if (v->pcm_n && v->pcm_first == (int)(blk * spb)) return 1;
    if (spb * ch > v->pcm_cap){ free(v->pcm); v->pcm = malloc(spb * ch * 2); v->pcm_cap = spb * ch; }
    if ((u32)ba > v->raw_cap){ v->raw = realloc(v->raw, ba); v->raw_cap = ba; }
    u32 boff = blk * ba;
    u32 n = (boff + ba <= e->len) ? (u32)ba : (boff < e->len ? e->len - boff : 0);
    memset(v->raw, 0, ba);
    if (n){ const u8 *p = src_ptr(v, boff, n); if (!p) return 0; memcpy(v->raw, p, n); }
    v->pcm_first = blk * spb; v->pcm_n = spb;
    if (e->codec == 0){
        if (e->bits16) memcpy(v->pcm, v->raw, spb * ch * 2);
        else for (int i = 0; i < spb * ch; i++) v->pcm[i] = (s16)((v->raw[i] - 128) << 8);
        return 1;
    }
    if (e->codec != 2){ memset(v->pcm, 0, spb * ch * 2); return 1; }
    const u8 *r = v->raw;
    int pred[2], delta[2], s1[2], s2[2];
    for (int c = 0; c < ch; c++){ pred[c] = r[c] > 6 ? 0 : r[c]; }
    r += ch;
    for (int c = 0; c < ch; c++){ delta[c] = (s16)(r[0] | r[1] << 8); r += 2; }
    for (int c = 0; c < ch; c++){ s1[c] = (s16)(r[0] | r[1] << 8); r += 2; }
    for (int c = 0; c < ch; c++){ s2[c] = (s16)(r[0] | r[1] << 8); r += 2; }
    s16 *o = v->pcm;
    for (int c = 0; c < ch; c++) o[c] = s2[c];
    for (int c = 0; c < ch; c++) o[ch + c] = s1[c];
    int k = 2 * ch, total = spb * ch;
    while (k < total){
        u8 byte = *r++;
        for (int h = 0; h < 2 && k < total; h++){
            int c = k % ch;
            int nib = h == 0 ? byte >> 4 : byte & 15;
            int sn = nib & 8 ? nib - 16 : nib;
            int p = (s1[c] * AD_COEF[pred[c]][0] + s2[c] * AD_COEF[pred[c]][1]) / 256 + sn * delta[c];
            if (p > 32767) p = 32767; if (p < -32768) p = -32768;
            o[k++] = (s16)p;
            s2[c] = s1[c]; s1[c] = p;
            delta[c] = AD_ADAPT[nib] * delta[c] / 256; if (delta[c] < 16) delta[c] = 16;
        }
    }
    return 1;
}
/* El juego nunca toca las voces: manda ordenes por una cola corta y el mezclador las aplica.
 * Asi el hilo del juego jamas espera lecturas de la tarjeta ni decodificacion. */
enum { CMD_PLAY = 1, CMD_STOP, CMD_PAUSE, CMD_STOPCAT };
typedef struct { int op, id, a, track, loop, cat; float vol; WBank *b; } Cmd;
#define QN 512
static Cmd Q[QN]; static int q_head, q_tail;   /* protegidos por mx (solo copiar) */
#define FINN 4096
static volatile int FIN[FINN];                 /* FIN[id % FINN] == id  -> la voz id ya termino */
static void push_cmd(const Cmd *c){
    pthread_mutex_lock(&mx);
    int nt = (q_tail + 1) % QN;
    if (nt != q_head){ Q[q_tail] = *c; q_tail = nt; }
    pthread_mutex_unlock(&mx);
}
static void voice_free(Voice *v){
    FIN[v->id % FINN] = v->id;
    pthread_mutex_lock(&lmx);
    v->used = 0; v->id = 0; v->ch[0].state = v->ch[1].state = 0;
    /* devolver la memoria de los trozos (64 voces x 2 x 128 KB llenaban la memoria del host) */
    for (int k = 0; k < 2; k++){ free(v->ch[k].buf); v->ch[k].buf = NULL; v->ch[k].cap = 0; }
    pthread_mutex_unlock(&lmx);
}
static void voice_start(int id, WBank *b, int track, int loop, float vol, int cat){
    if (!b || track < 0 || track >= b->n){ FIN[id % FINN] = id; return; }
    WEntry *e = &b->e[track];
    for (int i = 0; i < MAXV; i++) if (!V[i].used){
        Voice *v = &V[i];
        pthread_mutex_lock(&lmx);
        v->used = 1; v->id = id; v->slot = i; v->b = b; v->e = e; v->track = track;
        v->loop = loop; v->vol = vol; v->category = cat; v->paused = 0; v->pos = 0; v->pcm_n = 0; v->waits = 0;
        v->ch[0].state = v->ch[1].state = 0; v->ch[0].idx = v->ch[1].idx = -1;
        v->step = (float)e->rate / OUT_RATE;
        int ba = blk_align(e), spb = blk_samples(e);
        v->csz = ba ? (CHUNK / ba) * ba : CHUNK; if (!v->csz) v->csz = ba;
        v->total = ba ? (e->len / ba) * spb : 0;
        if (e->codec == 2 && ba && e->len % ba){ u32 rest = e->len % ba; if (rest > 7u * e->ch) v->total += 2 + (rest - 7 * e->ch) * 2 / e->ch; }
        /* efecto ya leido antes: copiarlo de la memoria de efectos */
        if (b->f && e->len <= v->csz){
            const u8 *p = arena_get(b, track);
            if (p){
                Chunk *c = &v->ch[0];
                if (c->cap < e->len){ free(c->buf); c->buf = malloc(e->len); c->cap = c->buf ? e->len : 0; }
                if (c->buf){ memcpy(c->buf, p, e->len); c->len = e->len; c->idx = 0; c->state = 2; }
            }
        }
        pthread_mutex_unlock(&lmx);
        if (b->f && v->ch[0].state != 2) chunk_request(v, 0, -1);
        return;
    }
    FIN[id % FINN] = id;   /* sin voces libres: se da por terminado */
}
static void apply_cmds(void){
    static Cmd loc[QN]; int n = 0;
    pthread_mutex_lock(&mx);
    while (q_head != q_tail){ loc[n++] = Q[q_head]; q_head = (q_head + 1) % QN; }
    pthread_mutex_unlock(&mx);
    for (int k = 0; k < n; k++){
        Cmd *c = &loc[k];
        if (c->op == CMD_PLAY) voice_start(c->id, c->b, c->track, c->loop, c->vol, c->cat);
        else if (c->op == CMD_STOP){ for (int i = 0; i < MAXV; i++) if (V[i].used && V[i].id == c->id) voice_free(&V[i]); FIN[c->id % FINN] = c->id; }
        else if (c->op == CMD_PAUSE){ for (int i = 0; i < MAXV; i++) if (V[i].used && V[i].id == c->id) V[i].paused = c->a; }
        else if (c->op == CMD_STOPCAT){ for (int i = 0; i < MAXV; i++) if (V[i].used && (c->cat == 0 || V[i].category == c->cat)) voice_free(&V[i]); }
    }
}

static void mix(s16 *out, int frames){
    static float acc[OUT_FRAMES * 2];
    memset(acc, 0, sizeof(float) * frames * 2);
    apply_cmds();
    for (int i = 0; i < MAXV; i++){
        Voice *v = &V[i];
        if (!v->used || v->paused || CATPAUSE[v->category & 15]) continue;
        WEntry *e = v->e; int ch = e->ch ? e->ch : 1;
        float g = v->vol * CATVOL[v->category & 15];
        u32 lend = (v->loop && e->loop_len) ? e->loop_start + e->loop_len : v->total;
        for (int f = 0; f < frames; f++){
            u32 s = (u32)v->pos;
            if (s >= lend){
                if (v->loop && (e->loop_len || v->total)){
                    u32 ls = e->loop_len ? e->loop_start : 0;
                    v->pos = ls + (v->pos - lend); s = (u32)v->pos;
                    if (v->loop != 255) v->loop--;
                    lend = (v->loop && e->loop_len) ? e->loop_start + e->loop_len : v->total;
                    if (s >= lend){ voice_free(v); break; }
                } else { voice_free(v); break; }
            }
            if (!decode_block(v, s)){ if (v->pos > 0 && !v->waits++) n_wait_events++; break; }   /* datos aun en camino */
            int k = s - v->pcm_first;
            float l = v->pcm[k * ch], r = v->pcm[k * ch + (ch > 1)];
            acc[2 * f] += l * g; acc[2 * f + 1] += r * g;
            v->pos += v->step;
        }
    }
    for (int i = 0; i < frames * 2; i++){ float x = acc[i]; out[i] = x > 32767 ? 32767 : x < -32768 ? -32768 : (s16)x; }
}

/* ---------------- hilo de salida ---------------- */
void plat_audio_open(void);
void plat_audio_out(const s16 *buf, int frames);
static int audio_started;
static void *audio_thread(void *u){
    (void)u;
    static s16 buf[OUT_FRAMES * 2];
    plat_audio_open();
    int t = 0;
    for (;;){
        mix(buf, OUT_FRAMES); plat_audio_out(buf, OUT_FRAMES);
        if (++t % (94 * 10) == 0){
            if (n_wait_events){ host_log("[audio] voces que esperaron datos de la tarjeta: %d\n", n_wait_events); n_wait_events = 0; }
            /* estado de la musica cada 10 s (para el caso "se fue la musica") */
            char b[512]; int n = 0, nse = 0;
            for (int i = 0; i < MAXV; i++){
                Voice *v = &V[i];
                if (!v->used) continue;
                if (v->e->len <= CHUNK && v->b->f){ nse++; continue; }
                n += snprintf(b + n, sizeof b - n, " [pista %d pos %.1f s%s%s trozos %d/%d,%d/%d]", v->track, v->pos / (v->e->rate ? v->e->rate : 1),
                              v->paused ? " PAUSADA" : "", v->waits ? " esperando" : "", v->ch[0].idx, v->ch[0].state, v->ch[1].idx, v->ch[1].state);
                if (n > 400) break;
            }
            host_log("[audio] musica:%s | efectos sonando %d | volumen musica %.2f efectos %.2f | pausa %d/%d/%d/%d\n", n ? b : " (nada)", nse,
                     CATVOL[2], CATVOL[3], CATPAUSE[0], CATPAUSE[1], CATPAUSE[2], CATPAUSE[3]);
        }
    }
    return NULL;
}
static void audio_start(void){
    if (audio_started) return;
    audio_started = 1;
    pthread_t t; pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setstacksize(&a, 128 << 10);
    pthread_create(&t, &a, audio_thread, NULL);
    pthread_t t2; pthread_create(&t2, &a, loader_thread, NULL);
    host_log("[audio] mezclador iniciado (%d Hz)\n", OUT_RATE);
}

/* ================= XACT3 ================= */
static u32 vt_engine, vt_sbank, vt_wbank, vt_cue, vt_wave;
typedef struct { int used, sb, cue, voice, state; } CueObj;
#define MAXCUE 512
static CueObj CO[MAXCUE];

#define CUE_PREPARED 4
#define CUE_PLAYING 8
#define CUE_STOPPED 0x20
static int next_vid_g = 1;
static int cue_state(CueObj *c){
    if (c->state != CUE_PLAYING) return c->state;
    if (FIN[c->voice % FINN] == c->voice) c->state = CUE_STOPPED;
    return c->state;
}
static void cue_play(CueObj *c){
    SBank *s = &SB[c->sb]; XCue *x = &s->c[c->cue];
    WBank *b = NULL;
    /* el banco de ondas se busca por nombre (tabla de bancos del .xsb) */
    if (x->track >= 0 && x->wb < s->nwb)
        for (int i = 0; i < MAXWB && !b; i++) if (WB[i].used && !strcmp(WB[i].name, s->wbname[x->wb])) b = &WB[i];
    Cmd m = { CMD_PLAY, next_vid_g++, 0, x->track, x->loop, x->cat, x->vol, b };
    if (next_vid_g <= 0) next_vid_g = 1;
    c->voice = m.id;
    push_cmd(&m);
    c->state = CUE_PLAYING;
    ALOG("[audio] cue %s (pista %d banco %s bucle %d)\n", s->names[c->cue], x->track, b ? b->name : "-", x->loop);
}
static void cue_stop(CueObj *c){
    if (c->state == CUE_PLAYING){ Cmd m = { CMD_STOP, c->voice, 0, 0, 0, 0, 0, NULL }; push_cmd(&m); }
    c->state = CUE_STOPPED;
}
static int new_cue(int sb, int cue){
    for (int i = 1; i < MAXCUE; i++) if (!CO[i].used){ memset(&CO[i], 0, sizeof CO[i]); CO[i].used = 1; CO[i].sb = sb; CO[i].cue = cue; CO[i].state = CUE_PREPARED; return i; }
    /* sin espacio: reciclar el primero que ya termino */
    for (int i = 1; i < MAXCUE; i++) if (cue_state(&CO[i]) == CUE_STOPPED){ memset(&CO[i], 0, sizeof CO[i]); CO[i].used = 1; CO[i].sb = sb; CO[i].cue = cue; CO[i].state = CUE_PREPARED; return i; }
    return 0;
}

static u32 notif_cb, notif_ctx_wbprep; static int want_wbprep;
static u32 wb_objs[MAXWB]; static int wb_notified[MAXWB];
/* --- IXACT3Engine --- */
static void E_QI(void){ WR32(ARG(2), ARG(0)); RET(0, 3); }
static void E_AddRef(void){ RET(1, 1); }
static void E_Release(void){ RET(0, 1); }
static void E_GetRendererCount(void){ WR16(ARG(1), 1); RET(0, 2); }
static void E_GetRendererDetails(void){ u32 p = ARG(2); for (int i = 0; i < 0x208; i += 4) WR32(p + i, 0); WR16(p, 'V'); WR32(p + 0x200, 1); RET(0, 3); }
static void E_GetFinalMixFormat(void){ u32 p = ARG(1); for (int i = 0; i < 40; i += 4) WR32(p + i, 0);
    WR16(p, 0xFFFE); WR16(p + 2, 2); WR32(p + 4, OUT_RATE); WR32(p + 8, OUT_RATE * 4); WR16(p + 12, 4); WR16(p + 14, 16); WR16(p + 16, 22); RET(0, 2); }
static void E_Initialize(void){
    u32 p = ARG(1);
    notif_cb = RD32(p + 28);
    host_log("[audio] XACT Initialize: callback de avisos %08x\n", notif_cb);
    audio_start(); RET(0, 2);
}
static void E_ShutDown(void){ RET(0, 1); }
static void E_DoWork(void){
    /* aviso WAVEBANKPREPARED para los bancos en streaming (el juego espera este aviso para usar la musica) */
    if (want_wbprep && notif_cb) for (int i = 0; i < MAXWB; i++) if (WB[i].used && WB[i].f && wb_objs[i] && !wb_notified[i]){
        wb_notified[i] = 1;
        static u32 nbuf; if (!nbuf) nbuf = galloc(64);
        for (int k = 0; k < 64; k += 4) WR32(nbuf + k, 0);
        MEM[nbuf] = 17; WR32(nbuf + 5, notif_ctx_wbprep); WR32(nbuf + 9, wb_objs[i]);
        ALOG("[audio] aviso: banco %d listo\n", i);
        u32 self = ARG(0);
        guest_call(notif_cb, 1, nbuf);
        (void)self;
    }
    RET(0, 1);
}
static void E_CreateSoundBank(void){
    u32 buf = ARG(1), size = ARG(2), pp = ARG(5);
    for (int i = 0; i < MAXSB; i++) if (!SB[i].used){
        if (!parse_xsb(&SB[i], MEM + buf, size)){ host_log("[audio] banco de sonido no valido\n"); RET(0x80004005u, 6); }
        SB[i].used = 1;
        host_log("[audio] banco de sonido %d: %d cues\n", i, SB[i].n);
        WR32(pp, new_obj(vt_sbank, i)); RET(0, 6);
    }
    RET(0x8007000Eu, 6);
}
static void E_CreateInMemoryWaveBank(void){
    u32 buf = ARG(1), size = ARG(2), pp = ARG(5);
    for (int i = 0; i < MAXWB; i++) if (!WB[i].used){
        if (!parse_xwb(&WB[i], MEM + buf, size, 0)){ host_log("[audio] banco de ondas no valido\n"); RET(0x80004005u, 6); }
        WB[i].mem = buf; WB[i].f = NULL; WB[i].used = 1;
        { /* el juego solo cargo la cabecera (ver CreateFileA): los datos se leen del archivo */
            u32 doff = RD32(buf + 44), dlen = RD32(buf + 48);
            extern char W32_LIMITED_PATH[1024];
            if (doff + dlen > size && W32_LIMITED_PATH[0]){
                long base;
                WB[i].f = game_open(W32_LIMITED_PATH, &base, 0);
                if (WB[i].f){ wb_shift(&WB[i], base); arena_init(&WB[i]); }
                host_log("[audio] datos del banco '%s' leidos de %s (%s)\n", WB[i].name, W32_LIMITED_PATH, WB[i].f ? "ok" : "ERROR");
            }
        }
        host_log("[audio] banco de ondas en memoria %d '%s': %d ondas\n", i, WB[i].name, WB[i].n);
        WR32(pp, new_obj(vt_wbank, i)); RET(0, 6);
    }
    RET(0x8007000Eu, 6);
}
FILE *w32_handle_file(u32 h);
long w32_handle_base(u32 h);
static void E_CreateStreamingWaveBank(void){
    u32 p = ARG(1), pp = ARG(2);
    u32 hfile = RD32(p), off = RD32(p + 4);
    FILE *f = w32_handle_file(hfile);
    if (!f){ host_log("[audio] streaming: archivo no valido\n"); RET(0x80004005u, 3); }
    static u8 hdr[256 * 1024];
    long base = w32_handle_base(hfile);
    fseek(f, base + off, SEEK_SET); size_t n = fread(hdr, 1, sizeof hdr, f);
    for (int i = 0; i < MAXWB; i++) if (!WB[i].used){
        if (!parse_xwb(&WB[i], hdr, (u32)n, off)){ host_log("[audio] banco streaming no valido\n"); RET(0x80004005u, 3); }
        /* archivo propio para el hilo cargador (compartir el FILE del juego entre dos hilos
           podia dejar la musica en silencio para siempre) */
        { extern const char *w32_handle_path(u32); const char *pth = w32_handle_path(hfile); long b2 = 0; FILE *f2 = pth && pth[0] ? game_open(pth, &b2, 0) : NULL;
          if (f2){ f = f2; base = b2; } host_log("[audio] streaming: archivo propio %s\n", f2 ? "si" : "NO"); }
        wb_shift(&WB[i], base);
        WB[i].f = f; WB[i].used = 1;
        host_log("[audio] banco de ondas streaming %d '%s': %d ondas\n", i, WB[i].name, WB[i].n);
        wb_objs[i] = new_obj(vt_wbank, i);
        WR32(pp, wb_objs[i]); RET(0, 3);
    }
    RET(0x8007000Eu, 3);
}
static void E_PrepareWave(void){ WR32(ARG(7), 0); RET(0x80004001u, 8); }
static void E_PrepareInMemoryWave(void){ RET(0x80004001u, 12); }
static void E_PrepareStreamingWave(void){ RET(0x80004001u, 12); }
static void E_RegisterNotification(void){
    u32 d = ARG(1);
    if (MEM[d] == 17){ want_wbprep = 1; notif_ctx_wbprep = RD32(d + 22); }
    host_log("[audio] RegisterNotification tipo %u flags %u sb %08x wb %08x cue %08x idx %u ctx %08x\n", MEM[d], MEM[d + 1], RD32(d + 2), RD32(d + 6), RD32(d + 10), RD16(d + 18), RD32(d + 22));
    RET(0, 2);
}
static void E_UnRegisterNotification(void){ RET(0, 2); }
static void E_GetCategory(void){
    char nm[64]; u32 s = ARG(1); int k = 0; while (k < 63 && MEM[s + k]){ nm[k] = MEM[s + k]; k++; } nm[k] = 0;
    int c = !strcmp(nm, "Global") ? 0 : !strcmp(nm, "Default") ? 1 : !strcmp(nm, "Music") ? 2 : !strcmp(nm, "SE") ? 3 : 0xFFFF;
    ALOG("[audio] GetCategory(%s) = %d\n", nm, c);
    RET(c, 2);
}
static void E_Stop(void){
    u32 cat = ARG(1) & 0xFFFF;
    ALOG("[audio] E_Stop categoria %u flags %x\n", cat, ARG(2));
    { Cmd m = { CMD_STOPCAT, 0, 0, 0, 0, (int)cat, 0, NULL }; push_cmd(&m); }
    for (int i = 1; i < MAXCUE; i++) if (CO[i].used && CO[i].state == CUE_PLAYING && (cat == 0 || SB[CO[i].sb].c[CO[i].cue].cat == (int)cat)) CO[i].state = CUE_STOPPED;
    RET(0, 3);
}
static void E_SetVolume(void){
    u32 cat = ARG(1) & 0xFFFF; float v = RDF32(R.esp + 12);
    if (cat < 16){ if (cat == 0) for (int i = 0; i < 16; i++) CATVOL[i] = v; else CATVOL[cat] = v; }
    ALOG("[audio] volumen categoria %u = %.2f\n", cat, v);
    RET(0, 3);
}
static void E_Pause(void){ u32 cat = ARG(1) & 0xFFFF; ALOG("[audio] E_Pause categoria %u = %u\n", cat, ARG(2)); if (cat < 16){ if (cat == 0) for (int i = 0; i < 16; i++) CATPAUSE[i] = ARG(2) != 0; else CATPAUSE[cat] = ARG(2) != 0; } RET(0, 3); }
static float GVAR[64];
static void E_GetGlobalVariableIndex(void){ RET(0, 2); }
static void E_SetGlobalVariable(void){ u32 i = ARG(1) & 63; GVAR[i] = RDF32(R.esp + 12); RET(0, 3); }
static void E_GetGlobalVariable(void){ u32 i = ARG(1) & 63; WRF32(ARG(2), GVAR[i]); RET(0, 3); }

/* --- IXACT3SoundBank (sin IUnknown) --- */
static void S_GetCueIndex(void){
    SBank *s = &SB[THIS_ID & 7]; u32 p = ARG(1);
    char nm[128]; int k = 0; while (k < 127 && MEM[p + k]){ nm[k] = MEM[p + k]; k++; } nm[k] = 0;
    for (int i = 0; i < s->n; i++) if (!strcmp(s->names[i], nm)) RET(i, 2);
    ALOG("[audio] cue '%s' no existe\n", nm);
    RET(0xFFFF, 2);
}
static void S_GetNumCues(void){ WR16(ARG(1), SB[THIS_ID & 7].n); RET(0, 2); }
static void S_GetCueProperties(void){ u32 p = ARG(2); for (int i = 0; i < 0xA0; i += 4) WR32(p + i, 0); RET(0, 3); }
/* K9999 (version alterna de Nameless, ver fast.c): usa el codigo de Nameless, asi que pide las
 * voces de Nameless; se cambian por las de K9999 que hacen lo mismo */
#include "k9_voces.h"
static u32 k9_voice(int sb, u32 idx){
    extern int k9_voice_on;
    if (!k9_voice_on || !SB[sb].names || idx >= (u32)SB[sb].n) return idx;
    static int *map; static int map_sb = -1;
    if (map_sb != sb){
        map_sb = sb; free(map); map = malloc(sizeof(int) * SB[sb].n);
        for (int i = 0; i < SB[sb].n; i++) map[i] = i;
        for (int k = 0; K9_VOCES[k][0]; k++){
            int a = -1, b = -1;
            for (int i = 0; i < SB[sb].n; i++){
                if (!strcmp(SB[sb].names[i], K9_VOCES[k][0])) a = i;
                if (!strcmp(SB[sb].names[i], K9_VOCES[k][1])) b = i;
            }
            if (a >= 0 && b >= 0) map[a] = b;
        }
    }
    return (u32)map[idx];
}
static void S_PrepareOrPlay(int play){
    int sb = THIS_ID & 7; u32 idx = ARG(1) & 0xFFFF, pp = ARG(4);
    if (getenv("KOF_CUEDUMP")){ static int done; if (!done && SB[sb].names){ done = 1;
        for (int i = 0; i < SB[sb].n; i++){ XCue *x = &SB[sb].c[i]; WBank *b = 0;
            for (int k = 0; k < MAXWB && !b; k++) if (WB[k].used && x->wb < SB[sb].nwb && !strcmp(WB[k].name, SB[sb].wbname[x->wb])) b = &WB[k];
            WEntry *e = (b && x->track >= 0 && x->track < b->n) ? &b->e[x->track] : 0;
            host_log("[cue] %s %d %u %d %d %d\n", SB[sb].names[i], x->track, e ? e->len : 0, e ? e->rate : 0, e ? e->codec : -1, e ? e->ch : 0); } } }
    if (idx >= (u32)SB[sb].n){ if (pp) WR32(pp, 0); RET(0x80004005u, 5); }
    idx = k9_voice(sb, idx);
    int c = new_cue(sb, idx);
    ALOG("[audio] %s sb %d idx %u (%s) -> cue %d\n", play ? "S_Play" : "S_Prepare", sb, idx, (idx < (u32)SB[sb & 7].n && SB[sb & 7].names) ? SB[sb & 7].names[idx] : "?", c);
    if (!c){ if (pp) WR32(pp, 0); RET(0x8007000Eu, 5); }
    if (play) cue_play(&CO[c]);
    if (pp){
        static u32 cue_objs[MAXCUE];
        if (!cue_objs[c]) cue_objs[c] = new_obj(vt_cue, c);
        WR32(pp, cue_objs[c]);
    }
    RET(0, 5);
}
static void S_Prepare(void){ S_PrepareOrPlay(0); }
static void S_Play(void){ S_PrepareOrPlay(1); }
static void S_Stop(void){
    ALOG("[audio] S_Stop indice %u flags %x\n", ARG(1) & 0xFFFF, ARG(2));
    int sb = THIS_ID & 7; u32 idx = ARG(1) & 0xFFFF;
    for (int i = 1; i < MAXCUE; i++) if (CO[i].used && CO[i].sb == sb && CO[i].cue == (int)idx) cue_stop(&CO[i]);
    RET(0, 3);
}
static void S_Destroy(void){ RET(0, 1); }
static void S_GetState(void){ WR32(ARG(1), 2 /* PREPARED */); RET(0, 2); }

/* --- IXACT3WaveBank --- */
static void W_Destroy(void){ RET(0, 1); }
static void W_GetNumWaves(void){ WR16(ARG(1), WB[THIS_ID & 7].n); RET(0, 2); }
static void W_GetWaveIndex(void){ RET(0xFFFF, 2); }
static void W_GetWaveProperties(void){ RET(0x80004001u, 3); }
static void W_Prepare(void){ WR32(ARG(5), 0); RET(0x80004001u, 6); }
static void W_Play(void){ WR32(ARG(5), 0); RET(0x80004001u, 6); }
static void W_Stop(void){ RET(0, 3); }
static void W_GetState(void){ WR32(ARG(1), 2 /* XACT_WAVEBANKSTATE_PREPARED */); RET(0, 2); }

/* --- IXACT3Cue --- */
static void C_Play(void){
    CueObj *c = &CO[THIS_ID % MAXCUE];
    int st = cue_state(c);
    { extern int SW_FRAME; ALOG("[audio] C_Play cue %d estado %x cuadro %d\n", (int)(THIS_ID % MAXCUE), st, SW_FRAME); }
    if (st != CUE_PLAYING) cue_play(c);
    RET(0, 1);
}
static void C_Stop(void){ ALOG("[audio] C_Stop cue %d\n", (int)(THIS_ID % MAXCUE)); cue_stop(&CO[THIS_ID % MAXCUE]); RET(0, 2); }
static void C_GetState(void){ WR32(ARG(1), cue_state(&CO[THIS_ID % MAXCUE])); RET(0, 2); }
static void C_Destroy(void){ CueObj *c = &CO[THIS_ID % MAXCUE]; { extern int SW_FRAME; ALOG("[audio] C_Destroy cue %d estado %x cuadro %d\n", (int)(THIS_ID % MAXCUE), cue_state(c), SW_FRAME); } cue_stop(c); c->used = 0; RET(0, 1); }
static void C_SetMatrixCoefficients(void){ RET(0, 4); }
static void C_GetVariableIndex(void){ RET(0, 2); }
static void C_SetVariable(void){ RET(0, 3); }
static void C_GetVariable(void){ WRF32(ARG(2), 0); RET(0, 3); }
static void C_Pause(void){
    CueObj *c = &CO[THIS_ID % MAXCUE];
    ALOG("[audio] C_Pause cue %d = %u (estado %x)\n", (int)(THIS_ID % MAXCUE), ARG(1), c->state);
    if (c->state == CUE_PLAYING){ Cmd m = { CMD_PAUSE, c->voice, ARG(1) != 0, 0, 0, 0, 0, NULL }; push_cmd(&m); }
    RET(0, 2);
}
static void C_GetProperties(void){ WR32(ARG(1), 0); RET(0x80004001u, 2); }
static void C_SetOutputVoices(void){ RET(0, 2); }
static void C_SetOutputVoiceMatrix(void){ RET(0, 5); }

/* ================= XAudio2 2.7 (solo lo necesario para que XACT arranque) ================= */
static u32 vt_xa2, vt_xvoice;
static void X_QI(void){ WR32(ARG(2), ARG(0)); RET(0, 3); }
static void X_AddRef(void){ RET(1, 1); }
static void X_Release(void){ RET(0, 1); }
static void X_GetDeviceCount(void){ WR32(ARG(1), 1); RET(0, 2); }
static void X_GetDeviceDetails(void){ u32 p = ARG(2); for (int i = 0; i < 0x23C; i += 4) WR32(p + i, 0); WR16(p, 'V'); WR32(p + 0x200, 1);
    u32 f = p + 0x204; WR16(f, 0xFFFE); WR16(f + 2, 2); WR32(f + 4, OUT_RATE); WR32(f + 8, OUT_RATE * 4); WR16(f + 12, 4); WR16(f + 14, 16); WR16(f + 16, 22); RET(0, 3); }
static void X_Initialize(void){ ALOG("[audio] XAudio2 Initialize\n"); RET(0, 3); }
static void X_RegisterForCallbacks(void){ RET(0, 2); }
static void X_UnregisterForCallbacks(void){ RET(0, 2); }
static void X_CreateSourceVoice(void){ host_log("[audio] aviso: XAudio2 CreateSourceVoice (sin implementar)\n"); WR32(ARG(1), new_obj(vt_xvoice, 0)); RET(0, 8); }
static void X_CreateSubmixVoice(void){ WR32(ARG(1), new_obj(vt_xvoice, 0)); RET(0, 8); }
static void X_CreateMasteringVoice(void){ ALOG("[audio] XAudio2 CreateMasteringVoice\n"); WR32(ARG(1), new_obj(vt_xvoice, 0)); RET(0, 7); }
static void X_StartEngine(void){ RET(0, 1); }
static void X_StopEngine(void){ RET(0, 1); }
static void X_CommitChanges(void){ RET(0, 2); }
static void X_GetPerformanceData(void){ u32 p = ARG(1); for (int i = 0; i < 0x40; i += 4) WR32(p + i, 0); RET(0, 2); }
static void X_SetDebugConfiguration(void){ RET(0, 3); }
/* IXAudio2Voice / SourceVoice: todos devuelven S_OK */
#define VS(n, a) static void n(void){ RET(0, a); }
VS(V_GetVoiceDetails0, 2) VS(V_SetOutputVoices, 2) VS(V_SetEffectChain, 2) VS(V_EnableEffect, 3) VS(V_DisableEffect, 3)
VS(V_GetEffectState, 3) VS(V_SetEffectParameters, 5) VS(V_GetEffectParameters, 4) VS(V_SetFilterParameters, 3)
VS(V_GetFilterParameters, 2) VS(V_SetOutputFilterParameters, 4) VS(V_GetOutputFilterParameters, 3) VS(V_SetVolume, 3)
VS(V_GetVolume, 2) VS(V_SetChannelVolumes, 4) VS(V_GetChannelVolumes, 3) VS(V_SetOutputMatrix, 6) VS(V_GetOutputMatrix, 5)
VS(V_DestroyVoice, 1) VS(V_Start, 3) VS(V_Stop, 3) VS(V_SubmitSourceBuffer, 3) VS(V_FlushSourceBuffers, 1) VS(V_Discontinuity, 1)
VS(V_ExitLoop, 2) VS(V_GetState, 2) VS(V_SetFrequencyRatio, 3) VS(V_GetFrequencyRatio, 2)
static void V_GetVoiceDetails(void){ u32 p = ARG(1); WR32(p, 0); WR32(p + 4, 2); WR32(p + 8, OUT_RATE); RET(0, 2); }

static void init_vt(void){
    if (vt_engine) return;
    if (alog < 0){ alog = getenv("KOF_LOG") != NULL || getenv("KOF_ALOG") != NULL;
#ifdef __vita__
        alog = 1;   /* temporal: diagnostico del sonido */
#endif
    }
    static const gfn e[] = { E_QI, E_AddRef, E_Release, E_GetRendererCount, E_GetRendererDetails, E_GetFinalMixFormat, E_Initialize,
        E_ShutDown, E_DoWork, E_CreateSoundBank, E_CreateInMemoryWaveBank, E_CreateStreamingWaveBank, E_PrepareWave,
        E_PrepareInMemoryWave, E_PrepareStreamingWave, E_RegisterNotification, E_UnRegisterNotification, E_GetCategory,
        E_Stop, E_SetVolume, E_Pause, E_GetGlobalVariableIndex, E_SetGlobalVariable, E_GetGlobalVariable };
    vt_engine = make_vt("XACTEngine", sizeof e / sizeof e[0], e);
    static const gfn s[] = { S_GetCueIndex, S_GetNumCues, S_GetCueProperties, S_Prepare, S_Play, S_Stop, S_Destroy, S_GetState };
    vt_sbank = make_vt("XACTSoundBank", 8, s);
    static const gfn w[] = { W_Destroy, W_GetNumWaves, W_GetWaveIndex, W_GetWaveProperties, W_Prepare, W_Play, W_Stop, W_GetState };
    vt_wbank = make_vt("XACTWaveBank", 8, w);
    static const gfn c[] = { C_Play, C_Stop, C_GetState, C_Destroy, C_SetMatrixCoefficients, C_GetVariableIndex, C_SetVariable,
        C_GetVariable, C_Pause, C_GetProperties, C_SetOutputVoices, C_SetOutputVoiceMatrix };
    vt_cue = make_vt("XACTCue", 12, c);
    static const gfn x[] = { X_QI, X_AddRef, X_Release, X_GetDeviceCount, X_GetDeviceDetails, X_Initialize, X_RegisterForCallbacks,
        X_UnregisterForCallbacks, X_CreateSourceVoice, X_CreateSubmixVoice, X_CreateMasteringVoice, X_StartEngine, X_StopEngine,
        X_CommitChanges, X_GetPerformanceData, X_SetDebugConfiguration };
    vt_xa2 = make_vt("XAudio2", 16, x);
    static const gfn v[] = { V_GetVoiceDetails, V_SetOutputVoices, V_SetEffectChain, V_EnableEffect, V_DisableEffect, V_GetEffectState,
        V_SetEffectParameters, V_GetEffectParameters, V_SetFilterParameters, V_GetFilterParameters, V_SetOutputFilterParameters,
        V_GetOutputFilterParameters, V_SetVolume, V_GetVolume, V_SetChannelVolumes, V_GetChannelVolumes, V_SetOutputMatrix,
        V_GetOutputMatrix, V_DestroyVoice, V_Start, V_Stop, V_SubmitSourceBuffer, V_FlushSourceBuffers, V_Discontinuity,
        V_ExitLoop, V_GetState, V_SetFrequencyRatio, V_GetFrequencyRatio };
    vt_xvoice = make_vt("XAudio2Voice", sizeof v / sizeof v[0], v);
    (void)V_GetVoiceDetails0; (void)vt_wave;
}

/* llamado desde CoCreateInstance: devuelve 1 si el CLSID es de audio y deja el objeto en *out */
int audio_cocreate(u32 clsid, u32 *out){
    u32 a = RD32(clsid);
    if (a == 0x5a508685u || a == 0xdb05ea35u){ init_vt(); *out = new_obj(vt_xa2, 0); host_log("[audio] XAudio2 creado\n"); return 1; }
    if (a == 0xbcc782bcu || a == 0x02860630u || a == 0x9ecdd80du){ init_vt(); *out = new_obj(vt_engine, 0); host_log("[audio] motor XACT creado\n"); return 1; }
    return 0;
}
