/* prepare_data.c - KOF 2002 UM for PS Vita: prepare the game data (Windows)
 *
 * Drop the game folder on the window. Next to this .exe it creates:
 *   kof2002um\kof.pak                                 all the game data, uncompressed (format: see rt/pak.c)
 *   kof2002um\KingOfFighters2002UM.exe.unpacked.exe   the user's own .exe
 * The .wmv videos are converted to .mp4 with a small ffmpeg embedded as a resource.
 * Nothing from the game is included here.
 */
#ifndef UNICODE
#define UNICODE
#endif
#define _UNICODE
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincrypt.h>
#include <process.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define IDR_FFMPEG 10
#define IDI_APP 1
#define EXE_IN  L"KingOfFighters2002UM.exe"
#define EXE_OUT L"KingOfFighters2002UM.exe.unpacked.exe"
#define MD5_GOOD "2d178b9377c7aca6d6e568a8ea6bf53a"   /* 2015 build without the Steam protection */
#define MD5_ORIG "e7a78eb4f724f65f12084bfc6e12420b"   /* 2015 build as Steam installs it */
#define PATHN 1024
#define ALIGN 512
#define WM_STEP (WM_APP + 1)
#define WM_DONE (WM_APP + 2)

/* ---------------- texts ---------------- */
enum { T_TITLE, T_DROP, T_OR, T_WORKING, T_CHECK, T_VIDEO, T_PAK, T_DONE, T_DONE2, T_OPEN, T_ERROR, T_AGAIN, T_NOGAME, T_WRONG, T_PROT,
       T_NOEXE, T_WRITE, T_SPACE, T_CONV, T_READ, T_QUIT, T_PICK, T_N };
static const wchar_t *EN[T_N] = {
    L"KOF 2002 UM for PS Vita - Prepare data",
    L"Drop the game folder here",
    L"or click to choose it",
    L"Please wait. This can take a few minutes.",
    L"Checking the game...",
    L"Converting videos: %d of %d",
    L"Creating kof.pak: %d%%",
    L"Done!",
    L"Copy the kof2002um folder to ux0:data/ on your Vita",
    L"Click to open the folder",
    L"Something went wrong",
    L"Drop the folder again to retry",
    L"This is not the game folder. It must contain the Data folder and the .exe of the game.",
    L"This version of the game does not work. You need the 2015 build: see \"Which game version do I need?\" in the README.",
    L"The version is right, but the .exe still has the Steam protection. Put the one without it in the game folder, named " EXE_OUT L".",
    L"The game .exe is missing from this folder.",
    L"Could not write next to this program. Move it to another folder, such as the Desktop, and try again.",
    L"There is not enough free space. About 1.5 GB are needed on this drive.",
    L"Could not convert the video %s.",
    L"Could not read %s.",
    L"The data is not ready yet. Quit anyway?",
    L"Choose the folder of The King of Fighters 2002 Unlimited Match",
};
static const wchar_t *ES[T_N] = {
    L"KOF 2002 UM para PS Vita - Preparar datos",
    L"Arrastra aqu\u00ed la carpeta del juego",
    L"o haz clic para elegirla",
    L"Espera, puede tardar unos minutos.",
    L"Revisando el juego...",
    L"Convirtiendo videos: %d de %d",
    L"Creando kof.pak: %d%%",
    L"\u00a1Listo!",
    L"Copia la carpeta kof2002um a ux0:data/ en tu Vita",
    L"Haz clic para abrir la carpeta",
    L"Algo sali\u00f3 mal",
    L"Arrastra la carpeta otra vez para reintentar",
    L"Esta no es la carpeta del juego. Debe tener la carpeta Data y el .exe del juego.",
    L"Esta versi\u00f3n del juego no funciona. Necesitas la de 2015: lee \"Which game version do I need?\" en el README.",
    L"La versi\u00f3n es correcta, pero el .exe todav\u00eda tiene la protecci\u00f3n de Steam. Pon el que no la tiene en la carpeta del juego, con el nombre " EXE_OUT L".",
    L"Falta el .exe del juego en esta carpeta.",
    L"No se pudo escribir junto a este programa. Mu\u00e9velo a otra carpeta, como el Escritorio, e int\u00e9ntalo otra vez.",
    L"No hay espacio suficiente. Se necesitan unos 1.5 GB libres en este disco.",
    L"No se pudo convertir el video %s.",
    L"No se pudo leer %s.",
    L"Los datos todav\u00eda no est\u00e1n listos. \u00bfSalir de todos modos?",
    L"Elige la carpeta de The King of Fighters 2002 Unlimited Match",
};
static const wchar_t **TX = EN;

/* ---------------- state ---------------- */
enum { S_IDLE, S_WORK, S_DONE, S_ERROR };
static HWND g_wnd;
static int g_state = S_IDLE, g_hover;
static double g_prog;
static wchar_t g_line[256], g_err[700], g_src[PATHN], g_out[PATHN];
static HANDLE g_job;
static volatile LONG g_cancel;
static CRITICAL_SECTION g_cs;

static void step(double p, const wchar_t *fmt, ...){
    va_list ap; va_start(ap, fmt);
    EnterCriticalSection(&g_cs);
    _vsnwprintf(g_line, 255, fmt, ap); g_line[255] = 0; g_prog = p;
    LeaveCriticalSection(&g_cs);
    va_end(ap);
    PostMessage(g_wnd, WM_STEP, 0, 0);
}
static int fail(int t, const wchar_t *arg){
    EnterCriticalSection(&g_cs);
    _snwprintf(g_err, 699, TX[t], arg ? arg : L""); g_err[699] = 0;
    LeaveCriticalSection(&g_cs);
    return 0;
}

/* ---------------- files ---------------- */
static void join(wchar_t *o, const wchar_t *a, const wchar_t *b){
    size_t n = wcslen(a);
    _snwprintf(o, PATHN - 1, n && a[n - 1] == L'\\' ? L"%s%s" : L"%s\\%s", a, b); o[PATHN - 1] = 0;
}
static int is_file(const wchar_t *p){ DWORD a = GetFileAttributes(p); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
static int64_t file_size(const wchar_t *p){
    WIN32_FILE_ATTRIBUTE_DATA d;
    return GetFileAttributesEx(p, GetFileExInfoStandard, &d) ? ((int64_t)d.nFileSizeHigh << 32) | d.nFileSizeLow : -1;
}
static char *read_all(const wchar_t *p, DWORD *len){
    int64_t n = file_size(p);
    if (n < 0 || n > (64 << 20)) return NULL;
    HANDLE f = CreateFile(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    char *b = malloc((size_t)n + 1);
    if (b && (!ReadFile(f, b, (DWORD)n, len, NULL) || *len != (DWORD)n)){ free(b); b = NULL; }
    if (b) b[n] = 0;
    CloseHandle(f);
    return b;
}
static int write_all(const wchar_t *p, const void *b, DWORD n){
    DWORD w = 0;
    HANDLE f = CreateFile(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    BOOL ok = WriteFile(f, b, n, &w, NULL);
    CloseHandle(f);
    return ok && w == n;
}
static int md5_file(const wchar_t *p, char hex[33]){
    DWORD n; char *b = read_all(p, &n);
    if (!b) return 0;
    HCRYPTPROV pr = 0; HCRYPTHASH h = 0; BYTE d[16]; DWORD dn = 16; int ok = 0;
    if (CryptAcquireContext(&pr, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)){
        if (CryptCreateHash(pr, CALG_MD5, 0, 0, &h)){
            ok = CryptHashData(h, (BYTE *)b, n, 0) && CryptGetHashParam(h, HP_HASHVAL, d, &dn, 0);
            CryptDestroyHash(h);
        }
        CryptReleaseContext(pr, 0);
    }
    free(b);
    if (ok) for (int i = 0; i < 16; i++) sprintf(hex + 2 * i, "%02x", d[i]);
    return ok;
}
static void delete_tmp(const wchar_t *dir){       /* only our own flat temporary folder */
    wchar_t pat[PATHN], p[PATHN]; WIN32_FIND_DATA fd;
    join(pat, dir, L"*");
    HANDLE h = FindFirstFile(pat, &fd);
    if (h != INVALID_HANDLE_VALUE){
        do if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)){ join(p, dir, fd.cFileName); DeleteFile(p); } while (FindNextFile(h, &fd));
        FindClose(h);
    }
    RemoveDirectory(dir);
}

/* ---------------- list of files for kof.pak ---------------- */
typedef struct { char *name; wchar_t *src; uint32_t size, off; } Ent;
static Ent *E; static int EN_N, EN_CAP;
static void ent_add(const wchar_t *rel, const wchar_t *src){
    if (EN_N == EN_CAP){ EN_CAP = EN_CAP ? EN_CAP * 2 : 2048; E = realloc(E, EN_CAP * sizeof *E); }
    char u[PATHN * 3]; int k = WideCharToMultiByte(CP_UTF8, 0, rel, -1, u, sizeof u, NULL, NULL);
    if (k <= 0) return;
    for (char *c = u; *c; c++){ if (*c == '\\') *c = '/'; else if (*c >= 'A' && *c <= 'Z') *c += 32; }
    Ent *e = &E[EN_N++]; e->name = _strdup(u); e->src = _wcsdup(src); e->off = 0; e->size = 0;
}
static int starts(const char *s, const char *p){ return !strncmp(s, p, strlen(p)); }
static int ends(const char *s, const char *p){ size_t a = strlen(s), b = strlen(p); return a >= b && !strcmp(s + a - b, p); }
static void walk(const wchar_t *root, const wchar_t *rel){
    wchar_t dir[PATHN], pat[PATHN], r[PATHN], full[PATHN]; WIN32_FIND_DATA fd;
    join(dir, root, rel); join(pat, dir, L"*");
    HANDLE h = FindFirstFile(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        join(r, rel, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY){ walk(root, r); continue; }
        join(full, root, r);
        ent_add(r, full);
        const char *n = E[EN_N - 1].name;
        if ((starts(n, "data/movie/") && ends(n, ".wmv"))                                         /* replaced by the .mp4 */
            || starts(n, "data/atlas/3x-") || (starts(n, "data/logos/") && strstr(n, "-3x."))     /* 4096x4096 art, not used on the Vita */
            || starts(n, "data/~")) EN_N--;                                                       /* PC settings: the Vita creates its own */
    } while (FindNextFile(h, &fd));
    FindClose(h);
}

/* ---------------- menus: move controls (lines "name",x,y,... between "<name:>" and "</name:>") ---------------- */
typedef struct { const char *name; int dx, dy; } Move;
static const char *num_end(const char *p){ if (*p == '-') p++; const char *d = p; while (*p >= '0' && *p <= '9') p++; return p > d ? p : NULL; }
static int move_controls(const wchar_t *in, const wchar_t *out, const Move *mv, int nmv){
    DWORD n; char *b = read_all(in, &n);
    if (!b) return 0;
    char *o = malloc(n * 2 + 65536), *w = o; const Move *cur = NULL;
    for (char *p = b; p < b + n;){
        char *e = memchr(p, '\n', b + n - p), *next = e ? e + 1 : b + n;
        const char *s = p; while (s < next && (*s == ' ' || *s == '\t')) s++;
        char tag[96];
        for (int i = 0; i < nmv; i++){ int k = sprintf(tag, "\"<%s:>", mv[i].name); if (!strncmp(s, tag, k)) cur = &mv[i]; }
        const char *q, *c1, *c2; int done = 0;
        if (cur && strncmp(s, "\"<", 2) && *p == '"' && (q = memchr(p + 1, '"', next - p - 1)) && q[1] == ',' && (c1 = num_end(q + 2)) && *c1 == ','){
            if (!cur->dy){ memcpy(w, p, q + 2 - p); w += q + 2 - p; w += sprintf(w, "%d", atoi(q + 2) + cur->dx); memcpy(w, c1, next - c1); w += next - c1; done = 1; }
            else if ((c2 = num_end(c1 + 1)) && *c2 == ','){
                memcpy(w, p, q + 2 - p); w += q + 2 - p; w += sprintf(w, "%d,%d", atoi(q + 2) + cur->dx, atoi(c1 + 1) + cur->dy);
                memcpy(w, c2, next - c2); w += next - c2; done = 1;
            }
        }
        if (!done){ memcpy(w, p, next - p); w += next - p; }
        if (cur){ int k = sprintf(tag, "\"</%s:>", cur->name); if (!strncmp(s, tag, k)) cur = NULL; }
        p = next;
    }
    int ok = write_all(out, o, (DWORD)(w - o));
    free(b); free(o);
    return ok;
}

/* ---------------- work ---------------- */
static int run(wchar_t *cmd){
    STARTUPINFO si; PROCESS_INFORMATION pi; DWORD code = 1;
    memset(&si, 0, sizeof si); si.cb = sizeof si;
    if (!CreateProcess(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS, NULL, NULL, &si, &pi)) return 0;
    AssignProcessToJobObject(g_job, pi.hProcess);        /* closing the window also stops the conversion */
    ResumeThread(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return code == 0;
}
static int is_game(const wchar_t *p){ wchar_t t[PATHN]; join(t, p, L"Data\\ui\\xuimainmenu.csv"); return is_file(t); }
/* accepts the game folder, anything inside it, or the folder that contains it */
static int find_game(const wchar_t *in, wchar_t *game){
    wchar_t p[PATHN], pat[PATHN]; WIN32_FIND_DATA fd;
    wcsncpy(p, in, PATHN - 1); p[PATHN - 1] = 0;
    for (int up = 0; up < 4; up++){
        if (is_game(p)){ wcscpy(game, p); return 1; }
        wchar_t *s = wcsrchr(p, L'\\');
        if (!s || s - p < 3) break;
        *s = 0;
    }
    join(pat, in, L"*");
    HANDLE h = FindFirstFile(pat, &fd); int ok = 0;
    if (h == INVALID_HANDLE_VALUE) return 0;
    do if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != L'.'){ join(p, in, fd.cFileName); if (is_game(p)){ wcscpy(game, p); ok = 1; } } while (!ok && FindNextFile(h, &fd));
    FindClose(h);
    return ok;
}
static int find_exe(const wchar_t *game, wchar_t *exe){
    static const wchar_t *const N[] = { EXE_OUT, EXE_IN };
    char hex[33]; int seen = 0, orig = 0;
    for (int i = 0; i < 2; i++){
        join(exe, game, N[i]);
        if (!is_file(exe) || !md5_file(exe, hex)) continue;
        if (!strcmp(hex, MD5_GOOD)) return 1;
        seen = 1; if (!strcmp(hex, MD5_ORIG)) orig = 1;
    }
    return fail(orig ? T_PROT : seen ? T_WRONG : T_NOEXE, NULL);
}
typedef struct { wchar_t name[128]; } Vid;
static int vid_cmp(const void *a, const void *b){ return _wcsicmp(((const Vid *)a)->name, ((const Vid *)b)->name); }

static int make_pak(const wchar_t *pak){
    uint32_t isz = 0; uint64_t pos, total = 0, done = 0; int ok = 0;
    for (int i = 0; i < EN_N; i++){
        int64_t z = file_size(E[i].src);
        if (z < 0 || z > 0x7fffffff) return fail(T_READ, E[i].src);
        E[i].size = (uint32_t)z; total += z; isz += 14 + (uint32_t)strlen(E[i].name);
    }
    pos = (16 + (uint64_t)isz + ALIGN - 1) / ALIGN * ALIGN;
    uint32_t hsz = (uint32_t)pos;
    for (int i = 0; i < EN_N; i++){ E[i].off = (uint32_t)pos; pos = (pos + E[i].size + ALIGN - 1) / ALIGN * ALIGN; if (pos > 0x7fffffff) return fail(T_WRITE, NULL); }
    unsigned char *hd = calloc(1, hsz), *p = hd + 16;
    uint32_t cnt = (uint32_t)EN_N;
    memcpy(hd, "KOFPAK1", 8); memcpy(hd + 8, &cnt, 4); memcpy(hd + 12, &isz, 4);
    for (int i = 0; i < EN_N; i++){
        uint16_t L = (uint16_t)strlen(E[i].name);
        memcpy(p, &E[i].off, 4); memcpy(p + 8, &E[i].size, 4); memcpy(p + 12, &L, 2); memcpy(p + 14, E[i].name, L); p += 14 + L;
    }
    wchar_t part[PATHN]; _snwprintf(part, PATHN - 1, L"%s.part", pak); part[PATHN - 1] = 0;
    HANDLE o = CreateFile(part, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    const DWORD BUF = 4 << 20; char *buf = malloc(BUF + ALIGN); DWORD r, w; int last = -1;
    if (o == INVALID_HANDLE_VALUE){ free(hd); free(buf); return fail(T_WRITE, NULL); }
    if (!WriteFile(o, hd, hsz, &w, NULL) || w != hsz){ fail(T_WRITE, NULL); goto end; }
    for (int i = 0; i < EN_N; i++){
        HANDLE f = CreateFile(E[i].src, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
        if (f == INVALID_HANDLE_VALUE){ fail(T_READ, E[i].src); goto end; }
        uint32_t left = E[i].size;
        while (left){
            if (g_cancel || !ReadFile(f, buf, left < BUF ? left : BUF, &r, NULL) || !r){ CloseHandle(f); fail(T_READ, E[i].src); goto end; }
            left -= r; done += r;
            DWORD n = r;
            if (!left){ DWORD pad = (ALIGN - E[i].size % ALIGN) % ALIGN; memset(buf + n, 0, pad); n += pad; }
            if (!WriteFile(o, buf, n, &w, NULL) || w != n){ CloseHandle(f); fail(GetLastError() == ERROR_DISK_FULL ? T_SPACE : T_WRITE, NULL); goto end; }
            int pc = (int)(total ? done * 100 / total : 100);
            if (pc != last){ last = pc; step(0.8 + 0.2 * pc / 100, TX[T_PAK], pc); }
        }
        CloseHandle(f);
    }
    ok = 1;
end:
    CloseHandle(o); free(hd); free(buf);
    if (ok && !MoveFileEx(part, pak, MOVEFILE_REPLACE_EXISTING)) ok = fail(T_WRITE, NULL);
    if (!ok) DeleteFile(part);
    return ok;
}

static int work(void){
    wchar_t game[PATHN], exe[PATHN], tmp[PATHN], ff[PATHN], movie[PATHN], a[PATHN], b[PATHN], c[PATHN], rel[PATHN];
    step(0, L"%s", TX[T_CHECK]);
    if (!find_game(g_src, game)) return fail(T_NOGAME, NULL);
    if (!find_exe(game, exe)) return 0;

    join(tmp, g_out, L"_temp");
    CreateDirectory(g_out, NULL); CreateDirectory(tmp, NULL);
    HRSRC rs = FindResource(NULL, MAKEINTRESOURCE(IDR_FFMPEG), RT_RCDATA);
    join(ff, tmp, L"ffmpeg.exe");
    if (!write_all(ff, LockResource(LoadResource(NULL, rs)), SizeofResource(NULL, rs))) return fail(T_WRITE, NULL);
    ULARGE_INTEGER fr;
    if (GetDiskFreeSpaceEx(g_out, &fr, NULL, NULL) && fr.QuadPart < 1500ull << 20) return fail(T_SPACE, NULL);

    /* videos: H.264 baseline 640x480 + AAC 48 kHz, what the Vita can play */
    static Vid V[512]; int nv = 0; WIN32_FIND_DATA fd;
    join(movie, game, L"Data\\movie"); join(a, movie, L"*.wmv");
    HANDLE h = FindFirstFile(a, &fd);
    if (h != INVALID_HANDLE_VALUE){ do if (nv < 512 && wcslen(fd.cFileName) < 120) wcscpy(V[nv++].name, fd.cFileName); while (FindNextFile(h, &fd)); FindClose(h); }
    qsort(V, nv, sizeof *V, vid_cmp);
    for (int i = 0; i < nv; i++){
        static wchar_t cmd[PATHN * 4];
        wchar_t base[128]; wcscpy(base, V[i].name); *wcsrchr(base, L'.') = 0;
        step(0.8 * i / nv, TX[T_VIDEO], i + 1, nv);
        join(a, movie, V[i].name);
        _snwprintf(rel, PATHN - 1, L"%s.mp4", base); join(b, tmp, rel);
        _snwprintf(c, PATHN - 1, L"%s.part", b); c[PATHN - 1] = 0;
        if (file_size(b) > 0) continue;                  /* already converted by a previous run that stopped */
        _snwprintf(cmd, PATHN * 4 - 1, L"\"%s\" -nostdin -v error -y -i \"%s\" -vf scale=640:480:flags=lanczos,setsar=1 -c:v libx264 -profile:v baseline -level 3.0 "
                   L"-pix_fmt yuv420p -preset veryfast -crf 20 -bf 0 -c:a aac -b:a 128k -ar 48000 -ac 2 -movflags +faststart -f mp4 \"%s\"", ff, a, c);
        if (!run(cmd) || file_size(c) <= 0 || !MoveFileEx(c, b, MOVEFILE_REPLACE_EXISTING)) return fail(T_CONV, V[i].name);
        if (g_cancel) return 0;
    }

    /* menus: 2P VS and GRAPHIC SETTING do not work on the Vita */
    static const Move M1[] = { {"btnteam2pvs", -4000, 0}, {"btnsingle2pvs", -4000, 0} };
    static const Move M2[] = { {"btngraphicsetting", -4000, 0}, {"btnnetworksetting", 0, -30}, {"btnvibration", 0, -30} };
    wchar_t menu[PATHN], sett[PATHN];
    join(menu, tmp, L"xuimainmenu.csv"); join(sett, tmp, L"xuisettings.csv");
    join(a, game, L"Data\\ui\\xuimainmenu.csv"); if (!move_controls(a, menu, M1, 2)) return fail(T_READ, a);
    join(a, game, L"Data\\ui\\xuisettings.csv"); if (!move_controls(a, sett, M2, 3)) return fail(T_READ, a);

    for (int i = 0; i < EN_N; i++){ free(E[i].name); free(E[i].src); }
    EN_N = 0;
    walk(game, L"Data");
    for (int i = 0; i < EN_N; i++){
        const wchar_t *r = !strcmp(E[i].name, "data/ui/xuimainmenu.csv") ? menu : !strcmp(E[i].name, "data/ui/xuisettings.csv") ? sett : NULL;
        if (r){ free(E[i].src); E[i].src = _wcsdup(r); }
    }
    for (int i = 0; i < nv; i++){
        wchar_t base[128]; wcscpy(base, V[i].name); *wcsrchr(base, L'.') = 0;
        _snwprintf(rel, PATHN - 1, L"%s.mp4", base); join(b, tmp, rel); join(a, L"Data\\movie", rel);
        ent_add(a, b);
    }
    join(a, g_out, L"kof.pak");
    if (!make_pak(a)) return 0;
    join(a, g_out, EXE_OUT);
    if (!CopyFile(exe, a, FALSE)) return fail(T_WRITE, NULL);
    SetFileAttributes(a, FILE_ATTRIBUTE_NORMAL);
    delete_tmp(tmp);
    return 1;
}
static unsigned __stdcall worker(void *u){ (void)u; int ok = work(); PostMessage(g_wnd, WM_DONE, ok, 0); return 0; }
static void start(const wchar_t *path){
    if (g_state == S_WORK) return;
    wcsncpy(g_src, path, PATHN - 1); g_src[PATHN - 1] = 0;
    size_t n = wcslen(g_src); if (n > 3 && g_src[n - 1] == L'\\') g_src[n - 1] = 0;
    g_state = S_WORK; g_prog = 0; g_line[0] = 0; g_err[0] = 0;
    InvalidateRect(g_wnd, NULL, FALSE);
    HANDLE t = (HANDLE)_beginthreadex(NULL, 0, worker, NULL, 0, NULL);
    if (t) CloseHandle(t);
}

/* ---------------- window ---------------- */
#define BG    RGB(24, 24, 28)
#define PANEL RGB(36, 36, 42)
#define PANEH RGB(46, 46, 54)
#define EDGE  RGB(104, 104, 118)
#define RED   RGB(214, 40, 48)
#define GREEN RGB(64, 176, 104)
#define WHITE RGB(240, 240, 244)
#define GRAY  RGB(168, 168, 180)
static int g_dpi = 96;
static HFONT F_BIG, F_MID, F_SMALL;
#define SC(x) MulDiv((x), g_dpi, 96)
static HFONT mkfont(int px, int weight){ return CreateFont(-SC(px), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI"); }
static void text(HDC dc, HFONT f, COLORREF c, int y, int h, int W, const wchar_t *s){
    RECT r = { SC(48), SC(y), W - SC(48), SC(y + h) };
    SelectObject(dc, f); SetTextColor(dc, c); SetBkMode(dc, TRANSPARENT);
    DrawText(dc, s, -1, &r, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
}
static void fill(HDC dc, int l, int t, int r, int b, COLORREF c){ RECT q = { l, t, r, b }; HBRUSH br = CreateSolidBrush(c); FillRect(dc, &q, br); DeleteObject(br); }
static void paint(HDC out, int W, int H){
    HDC dc = CreateCompatibleDC(out); HBITMAP bm = CreateCompatibleBitmap(out, W, H); HGDIOBJ old = SelectObject(dc, bm);
    fill(dc, 0, 0, W, H, BG);
    COLORREF edge = g_state == S_DONE ? GREEN : g_state == S_ERROR ? RED : g_hover ? WHITE : EDGE;
    HPEN pen = CreatePen(g_state == S_IDLE ? PS_DASH : PS_SOLID, 1, edge); HBRUSH br = CreateSolidBrush(g_hover && g_state != S_WORK ? PANEH : PANEL);
    HGDIOBJ op = SelectObject(dc, pen), ob = SelectObject(dc, br); SetBkColor(dc, PANEL);
    RoundRect(dc, SC(20), SC(20), W - SC(20), H - SC(20), SC(14), SC(14));
    SelectObject(dc, op); SelectObject(dc, ob); DeleteObject(pen); DeleteObject(br);
    EnterCriticalSection(&g_cs);
    if (g_state == S_IDLE){
        /* folder icon */
        int x = W / 2; fill(dc, x - SC(34), SC(62), x - SC(4), SC(74), RED); fill(dc, x - SC(34), SC(70), x + SC(34), SC(114), RED);
        fill(dc, x - SC(34), SC(80), x + SC(34), SC(82), PANEL);
        text(dc, F_BIG, WHITE, 134, 40, W, TX[T_DROP]);
        text(dc, F_SMALL, GRAY, 174, 30, W, TX[T_OR]);
    } else if (g_state == S_WORK){
        text(dc, F_MID, WHITE, 84, 30, W, g_line);
        int l = SC(60), r = W - SC(60), t = SC(130), b = SC(142);
        fill(dc, l, t, r, b, RGB(62, 62, 72)); fill(dc, l, t, l + (int)((r - l) * g_prog), b, RED);
        text(dc, F_SMALL, GRAY, 162, 40, W, TX[T_WORKING]);
    } else if (g_state == S_DONE){
        text(dc, F_BIG, GREEN, 72, 40, W, TX[T_DONE]);
        text(dc, F_MID, WHITE, 120, 30, W, TX[T_DONE2]);
        text(dc, F_SMALL, GRAY, 174, 30, W, TX[T_OPEN]);
    } else {
        text(dc, F_BIG, RED, 44, 40, W, TX[T_ERROR]);
        text(dc, F_SMALL, WHITE, 92, 90, W, g_err);
        text(dc, F_SMALL, GRAY, 194, 26, W, TX[T_AGAIN]);
    }
    LeaveCriticalSection(&g_cs);
    BitBlt(out, 0, 0, W, H, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old); DeleteObject(bm); DeleteDC(dc);
}
static void pick(void){
    BROWSEINFO bi; memset(&bi, 0, sizeof bi);
    bi.hwndOwner = g_wnd; bi.lpszTitle = TX[T_PICK]; bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_NONEWFOLDERBUTTON;
    LPITEMIDLIST id = SHBrowseForFolder(&bi);
    wchar_t p[PATHN];
    if (id){ if (SHGetPathFromIDList(id, p)) start(p); CoTaskMemFree(id); }
}
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp){
    switch (m){
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(w, &ps); RECT r; GetClientRect(w, &r); paint(dc, r.right, r.bottom); EndPaint(w, &ps); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_STEP: InvalidateRect(w, NULL, FALSE); return 0;
    case WM_DONE: g_state = wp ? S_DONE : S_ERROR; InvalidateRect(w, NULL, FALSE); FlashWindow(w, TRUE); return 0;
    case WM_DROPFILES: { wchar_t p[PATHN]; UINT n = DragQueryFile((HDROP)wp, 0, p, PATHN); DragFinish((HDROP)wp); SetForegroundWindow(w); if (n) start(p); return 0; }
    case WM_MOUSEMOVE: if (!g_hover){ g_hover = 1; TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, w, 0 }; TrackMouseEvent(&t); InvalidateRect(w, NULL, FALSE); } return 0;
    case WM_MOUSELEAVE: g_hover = 0; InvalidateRect(w, NULL, FALSE); return 0;
    case WM_SETCURSOR: if (LOWORD(lp) == HTCLIENT){ SetCursor(LoadCursor(NULL, g_state == S_WORK ? IDC_ARROW : IDC_HAND)); return TRUE; } break;
    case WM_LBUTTONUP:
        if (g_state == S_DONE) ShellExecute(w, L"open", g_out, NULL, NULL, SW_SHOWNORMAL);
        else if (g_state != S_WORK) pick();
        return 0;
    case WM_CLOSE:
        if (g_state == S_WORK && MessageBox(w, TX[T_QUIT], TX[T_TITLE], MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return 0;
        g_cancel = 1; DestroyWindow(w); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProc(w, m, wp, lp);
}
int WINAPI wWinMain(HINSTANCE hi, HINSTANCE prev, LPWSTR cl, int show){
    (void)prev; (void)cl;
    if (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_SPANISH) TX = ES;
    InitializeCriticalSection(&g_cs);
    OleInitialize(NULL);
    g_job = CreateJobObject(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION jl; memset(&jl, 0, sizeof jl);
    jl.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &jl, sizeof jl);
    wchar_t me[PATHN]; GetModuleFileName(NULL, me, PATHN); *wcsrchr(me, L'\\') = 0; join(g_out, me, L"kof2002um");
    HDC dc = GetDC(NULL); g_dpi = GetDeviceCaps(dc, LOGPIXELSX); ReleaseDC(NULL, dc);
    F_BIG = mkfont(24, FW_SEMIBOLD); F_MID = mkfont(17, FW_NORMAL); F_SMALL = mkfont(14, FW_NORMAL);
    WNDCLASSEX wc; memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc; wc.lpfnWndProc = proc; wc.hInstance = hi; wc.lpszClassName = L"kofprep";
    wc.hIcon = wc.hIconSm = LoadIcon(hi, MAKEINTRESOURCE(IDI_APP));
    RegisterClassEx(&wc);
    DWORD st = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT r = { 0, 0, SC(560), SC(260) }; AdjustWindowRect(&r, st, FALSE);
    int W = r.right - r.left, H = r.bottom - r.top;
    g_wnd = CreateWindowEx(WS_EX_ACCEPTFILES, L"kofprep", TX[T_TITLE], st, (GetSystemMetrics(SM_CXSCREEN) - W) / 2, (GetSystemMetrics(SM_CYSCREEN) - H) / 2, W, H, NULL, NULL, hi, NULL);
    ShowWindow(g_wnd, show);
    int ac = 0; LPWSTR *av = CommandLineToArgvW(GetCommandLine(), &ac);       /* folder dropped on the .exe icon */
    if (av && ac > 1) start(av[1]);
    MSG ms; while (GetMessage(&ms, NULL, 0, 0) > 0){ TranslateMessage(&ms); DispatchMessage(&ms); }
    return 0;
}
