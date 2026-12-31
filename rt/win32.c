/* win32.c - reimplementacion de las APIs de Windows (KERNEL32, USER32, ...) que usa KOF 2002 UM.
 * Cada funcion lee sus argumentos de la pila del juego (ARG) y regresa con RET(valor, nargs).
 */
#include <time.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include "host.h"
#include "threads.h"
#include "plat.h"
static int screen_wide(void){ extern int SCREEN_W, SCREEN_H; return SCREEN_W * 3 > SCREEN_H * 4; }

extern const char *GAME_DIR;
#include "pak.h"

/* ---------------- handles ---------------- */
enum { H_FREE, H_FILE, H_FIND, H_EVENT, H_THREAD, H_SEM, H_HEAP, H_MISC };
typedef struct { int type; FILE *f; DIR *dir; char pattern[256]; char dirpath[512]; int signaled, manual; s32 count, maxcount; GThread *thr; int is_settings; long limit; long base; u32 pakit; } Handle;
#define MAXH 1024
static Handle H[MAXH];
static u32 h_new(int type){ for (int i = 1; i < MAXH; i++) if (H[i].type == H_FREE){ memset(&H[i], 0, sizeof H[i]); H[i].type = type; return 0x100 + 4 * i; } return 0; }
FILE *w32_handle_file(u32 h);
static Handle *h_get(u32 h){ u32 i = (h - 0x100) / 4; return (h >= 0x100 && i < MAXH && H[i].type) ? &H[i] : NULL; }

static u32 last_error;
#define SETERR(e) (last_error = (e))

/* ---------------- rutas: Windows -> archivo real (sin distinguir mayusculas) ---------------- */
static int find_ci(const char *dir, const char *name, char *out){
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d))) if (!strcasecmp(e->d_name, name)){ strcpy(out, e->d_name); closedir(d); return 1; }
    closedir(d);
    return 0;
}
void win_path(const char *in, char *out){
    char tmp[1024];
    strncpy(tmp, in, sizeof tmp - 1); tmp[sizeof tmp - 1] = 0;
    for (char *p = tmp; *p; p++) if (*p == '\\') *p = '/';
    char *s = tmp;
    if (isalpha((u8)s[0]) && s[1] == ':'){            /* C:\... -> relativo al juego */
        char *k = strstr(s, "Unlimited Match/");
        s = k ? k + 16 : s + 3;
    }
    while (s[0] == '.' && s[1] == '/') s += 2;
    strcpy(out, GAME_DIR);
    char *tok = strtok(s, "/");
    while (tok){
        char real[256];
        size_t l = strlen(out);
        if (!plat_fs_case_insensitive() && find_ci(out, tok, real)) snprintf(out + l, 1024 - l, "/%s", real);
        else snprintf(out + l, 1024 - l, "/%s", tok);
        tok = strtok(NULL, "/");
    }
}

/* ---------------- KERNEL32: proceso / memoria ---------------- */
static void GetVersionExA(void){
    u32 p = ARG(0);
    WR32(p + 4, 5); WR32(p + 8, 1); WR32(p + 12, 2600); WR32(p + 16, 2);   /* Windows XP */
    RET(1, 1);
}
static u32 cmdline_a, cmdline_w;
static void GetCommandLineA(void){ RET(cmdline_a, 0); }
#define FAKE_MOD 0x7C800000u
static void GetModuleHandleA(void){ RET(ARG(0) ? FAKE_MOD : 0x400000, 1); }
static void GetModuleHandleW(void){ RET(ARG(0) ? FAKE_MOD : 0x400000, 1); }
static void GetModuleFileNameA(void){
    const char *n = "C:\\KOF2002UM\\KingOfFighters2002UM.exe";
    u32 buf = ARG(1), sz = ARG(2);
    strncpy(gptr(buf), n, sz);
    RET(strlen(n), 3);
}
static void EncodePointer(void){ RET(ARG(0), 1); }
static void IsProcessorFeaturePresent(void){ RET(0, 1); }
static void GetProcAddress(void){
    const char *n = (ARG(1) & 0xffff0000) ? gptr(ARG(1)) : "(ordinal)";
    static const char *dlls[] = { "KERNEL32.dll", "USER32.dll", "GDI32.dll", "ADVAPI32.dll", "ole32.dll", "WINMM.dll", 0 };
    gfn fn = 0;
    if (!strcmp(n, "EncodePointer") || !strcmp(n, "DecodePointer")) fn = EncodePointer;
    else if (!strcmp(n, "IsProcessorFeaturePresent")) fn = IsProcessorFeaturePresent;
    for (int i = 0; !fn && dlls[i]; i++){ char full[256]; snprintf(full, sizeof full, "%s!%s", dlls[i], n); fn = win32_lookup(full); }
    if (LOG_API || !fn) host_log("[KOF] GetProcAddress(%s) -> %s\n", n, fn ? "ok" : "no");
    if (!fn){ SETERR(127); RET(0, 2); }
    RET(host_register(strdup(n), fn), 2);
}
static void LoadLibraryA(void){ host_log("[KOF] LoadLibraryA(%s)\n", gptr(ARG(0))); RET(FAKE_MOD, 1); }
static void FreeLibrary(void){ RET(1, 1); }
static void GetStartupInfoA(void){ u32 p = ARG(0); memset(MEM + p, 0, 68); WR32(p, 68); RET(0, 1); }
static void GetStdHandle(void){ u32 n = ARG(0); RET(n == 0xFFFFFFF6u ? 1 : n == 0xFFFFFFF5u ? 2 : 3, 1); }
static void GetFileType(void){ u32 h = ARG(0); RET(h >= 1 && h <= 3 ? 2 : 1, 1); }
static void SetHandleCount(void){ RET(ARG(0), 1); }
static void SetStdHandle(void){ RET(1, 2); }
static void GetEnvironmentStringsW(void){ u32 p = galloc(8); RET(p, 0); }
static void GetEnvironmentStrings(void){ u32 p = galloc(8); RET(p, 0); }
static void FreeEnvironmentStringsW(void){ RET(1, 1); }
static void FreeEnvironmentStringsA(void){ RET(1, 1); }
static void SetEnvironmentVariableA(void){ RET(1, 2); }
static void GetCurrentProcessId(void){ RET(1234, 0); }
static void GetCurrentThreadId(void){ RET(thread_id(), 0); }
static void GetCurrentProcess(void){ RET(0xFFFFFFFFu, 0); }
static void GetCurrentThread(void){ RET(0xFFFFFFFEu, 0); }
static void IsDebuggerPresent(void){ RET(0, 0); }
static void SetUnhandledExceptionFilter(void){ RET(0, 1); }
static void UnhandledExceptionFilter(void){ RET(1, 1); }
static void SetConsoleCtrlHandler(void){ RET(1, 2); }
static void ExitProcess(void){ host_log("[KOF] ExitProcess(%u)\n", ARG(0)); exit((int)ARG(0)); }
static void TerminateProcess(void){ host_log("[KOF] TerminateProcess(%u)\n", ARG(1)); exit((int)ARG(1)); }
static void FatalAppExitA(void){ host_log("[KOF] FatalAppExit: %s\n", gptr(ARG(1))); exit(8); }
static void DebugBreak(void){ host_log("[KOF] DebugBreak\n"); RET(0, 0); }
static void OutputDebugStringA(void){
    const char *m = gptr(ARG(0));
    /* miles de avisos de glifos faltantes: hacen lento el arranque en la Vita */
    if (!LOG_API && m && strstr(m, "unsupported by")) RET(0, 1);
    host_log("[dbg] %s", m);
    RET(0, 1);
}
static void GetLastError(void){ RET(last_error, 0); }
static void SetLastError(void){ last_error = ARG(0); RET(0, 1); }
static void RaiseException(void){
    host_log("[KOF] RaiseException codigo=%08x (excepciones aun no soportadas)\n", ARG(0));
    exit(9);
}
static void RtlUnwind(void){
    u32 target = ARG(0);
    if (target) WR32(FS_BASE, target);
    RET(0, 4);
}

static void HeapCreate(void){ RET(h_new(H_HEAP), 3); }
static void HeapDestroy(void){ RET(1, 1); }
static void GetProcessHeap(void){ static u32 h; if (!h) h = h_new(H_HEAP); RET(h, 0); }
static void HeapAlloc(void){ u32 p = galloc(ARG(2)); RET(p, 3); }
static void HeapFree(void){ gfree(ARG(2)); RET(1, 3); }
static void HeapReAlloc(void){ RET(grealloc(ARG(2), ARG(3)), 4); }
static void HeapSize(void){ RET(gsize(ARG(2)), 3); }
static void VirtualAlloc(void){
    u32 a = ARG(0), sz = ARG(1), type = ARG(2);
    if (a && !(type & 0x2000)) RET(a, 4);            /* MEM_COMMIT sobre reserva previa */
    u32 p = galloc(sz + 4096);
    p = (p + 4095) & ~4095u;
    RET(p, 4);
}
static void VirtualFree(void){ RET(1, 3); }
static void GlobalAlloc(void){ RET(galloc(ARG(1)), 2); }
static void GlobalLock(void){ RET(ARG(0), 1); }
static void GlobalUnlock(void){ RET(1, 1); }
static void CoTaskMemAlloc(void){ RET(galloc(ARG(0)), 1); }

/* TLS */
static int tls_used[64];
static void TlsAlloc(void){ for (int i = 0; i < 64; i++) if (!tls_used[i]){ tls_used[i] = 1; for (int t = 0; t < MAX_THREADS; t++) THREADS[t].tls[i] = 0; RET(i, 0); } RET(0xFFFFFFFFu, 0); }
static void TlsGetValue(void){ u32 i = ARG(0); SETERR(0); RET(i < 64 ? thread_self()->tls[i] : 0, 1); }
static void TlsSetValue(void){ u32 i = ARG(0); if (i < 64) thread_self()->tls[i] = ARG(1); RET(1, 2); }
static void TlsFree(void){ u32 i = ARG(0); if (i < 64) tls_used[i] = 0; RET(1, 1); }

/* sincronizacion (el juego corre en un solo hilo por ahora) */
static void InitializeCriticalSection(void){ memset(MEM + ARG(0), 0, 24); RET(0, 1); }
static void InitializeCriticalSectionAndSpinCount(void){ memset(MEM + ARG(0), 0, 24); RET(1, 2); }
static void DeleteCriticalSection(void){ RET(0, 1); }
static void EnterCriticalSection(void){
    u32 cs = ARG(0), me = thread_id();
    while (RD32(cs + 12) && RD32(cs + 12) != me){ u32 save = R.esp; gil_sleep_ms(0); R.esp = save; }
    WR32(cs + 12, me); WR32(cs + 8, RD32(cs + 8) + 1);
    RET(0, 1);
}
static void LeaveCriticalSection(void){
    u32 cs = ARG(0);
    u32 n = RD32(cs + 8);
    if (n > 0) n--;
    WR32(cs + 8, n);
    if (!n) WR32(cs + 12, 0);
    RET(0, 1);
}
static void InterlockedIncrement(void){ u32 p = ARG(0); u32 v = RD32(p) + 1; WR32(p, v); RET(v, 1); }
static void InterlockedDecrement(void){ u32 p = ARG(0); u32 v = RD32(p) - 1; WR32(p, v); RET(v, 1); }
static void InterlockedExchange(void){ u32 p = ARG(0); u32 v = RD32(p); WR32(p, ARG(1)); RET(v, 2); }
static void CreateEventA(void){ u32 h = h_new(H_EVENT); Handle *e = h_get(h); e->manual = ARG(1); e->signaled = ARG(2); RET(h, 4); }
static void CreateSemaphoreA(void){ u32 h = h_new(H_SEM); Handle *e = h_get(h); e->count = (s32)ARG(1); e->maxcount = (s32)ARG(2); RET(h, 4); }
static void SetEvent(void){ Handle *h = h_get(ARG(0)); if (h) h->signaled = 1; RET(1, 1); }
static void ResetEvent(void){ Handle *h = h_get(ARG(0)); if (h) h->signaled = 0; RET(1, 1); }

/* intenta "consumir" un objeto de espera; 1 si esta listo */
static int try_wait(u32 hh){
    Handle *h = h_get(hh);
    if (hh == 0xFFFFFFFFu || !h) return 1;
    switch (h->type){
        case H_EVENT: if (h->signaled){ if (!h->manual) h->signaled = 0; return 1; } return 0;
        case H_SEM: if (h->count > 0){ h->count--; return 1; } return 0;
        case H_THREAD: return h->thr ? h->thr->finished : 1;
        default: return 1;
    }
}
static u64 now_ms(void);
static void WaitForSingleObject(void){
    u32 hh = ARG(0), tmo = ARG(1), save = R.esp;
    u64 t_end = now_ms() + tmo;
    for (;;){
        if (try_wait(hh)){ R.esp = save; RET(0, 2); }
        if (tmo != 0xFFFFFFFFu && now_ms() >= t_end){ R.esp = save; RET(0x102, 2); }
        gil_sleep_ms(1); R.esp = save;
    }
}
static void WaitForMultipleObjects(void){
    u32 n = ARG(0), arr = ARG(1), all = ARG(2), tmo = ARG(3), save = R.esp;
    u64 t_end = now_ms() + tmo;
    for (;;){
        if (all){
            int ok = 1;
            for (u32 i = 0; i < n; i++){ Handle *h = h_get(RD32(arr + 4 * i)); if (h && h->type == H_EVENT && !h->signaled) ok = 0; if (h && h->type == H_THREAD && h->thr && !h->thr->finished) ok = 0; }
            if (ok){ for (u32 i = 0; i < n; i++) try_wait(RD32(arr + 4 * i)); R.esp = save; RET(0, 4); }
        } else {
            for (u32 i = 0; i < n; i++) if (try_wait(RD32(arr + 4 * i))){ R.esp = save; RET(i, 4); }
        }
        if (tmo != 0xFFFFFFFFu && now_ms() >= t_end){ R.esp = save; RET(0x102, 4); }
        gil_sleep_ms(1); R.esp = save;
    }
}
static void Sleep(void){ u32 ms = ARG(0), save = R.esp; gil_sleep_ms(ms); R.esp = save; RET(0, 1); }

static void CreateThread(void){
    u32 h = h_new(H_THREAD);
    Handle *t = h_get(h);
    u32 fn = ARG(2), arg = ARG(3), tidp = ARG(5);
    t->thr = thread_create(fn, arg);
    host_log("[KOF] CreateThread fn=%08x arg=%08x -> hilo %u\n", fn, arg, t->thr->id);
    if (tidp) WR32(tidp, t->thr->id);
    RET(h, 6);
}
static void SetThreadPriority(void){ RET(1, 2); }
static void GetThreadPriority(void){ RET(0, 1); }
static void SetThreadAffinityMask(void){ RET(1, 2); }
static void GetProcessAffinityMask(void){ WR32(ARG(1), 1); WR32(ARG(2), 1); RET(1, 3); }
static void CloseHandle(void){
    Handle *h = h_get(ARG(0));
    if (h){ if (h->f) fclose(h->f); if (h->dir) closedir(h->dir); h->type = H_FREE; }
    RET(1, 1);
}

/* tiempo */
/* KOF_VCLOCK (pruebas en PC): reloj virtual de 60 cuadros por segundo segun los cuadros dibujados,
   para que el juego avance igual aunque el dibujador por software sea lento */
static u64 vclk_extra; static int vclk = -1;
static u64 now_us(void){
    if (vclk < 0) vclk = getenv("KOF_VCLOCK") != NULL;
    if (!vclk) return plat_time_us();
    extern int SW_FRAME;
    u64 base = (u64)SW_FRAME * 16667u + 1000000u;
    vclk_extra += 20; if (vclk_extra < base) vclk_extra = base;
    return vclk_extra;
}
static u64 t0;
static u64 now_ms(void){ return now_us() / 1000; }
static void GetTickCount(void){ RET((now_us() - t0) / 1000, 0); }
static void timeGetTime(void){ u32 save = R.esp; gil_yield(); R.esp = save; RET((now_us() - t0) / 1000, 0); }
static void timeBeginPeriod(void){ RET(0, 1); }
static void timeEndPeriod(void){ RET(0, 1); }
static void timeSetEvent(void){ host_log("[KOF] timeSetEvent cada %u ms cb=%08x (no iniciado)\n", ARG(0), ARG(2)); RET(1, 5); }
static void QueryPerformanceFrequency(void){ WR64(ARG(0), 1000000); RET(1, 1); }
static void QueryPerformanceCounter(void){ u32 save = R.esp; gil_yield(); R.esp = save; WR64(ARG(0), now_us() - t0); RET(1, 1); }
static void GetSystemTimeAsFileTime(void){ WR64(ARG(0), (u64)time(NULL) * 10000000ull + 116444736000000000ull); RET(0, 1); }
static void GetTimeZoneInformation(void){ memset(MEM + ARG(0), 0, 172); RET(0, 1); }
static void GetDateFormatA(void){ RET(0, 6); }
static void GetTimeFormatA(void){ RET(0, 6); }

/* ---------------- texto / locale ---------------- */
static void GetACP(void){ RET(1252, 0); }
static void GetOEMCP(void){ RET(437, 0); }
static void IsValidCodePage(void){ RET(1, 1); }
static void GetCPInfo(void){ u32 p = ARG(1); memset(MEM + p, 0, 20); WR32(p, 1); WR8(p + 4, '?'); RET(1, 2); }
static void GetUserDefaultLCID(void){ RET(0x409, 0); }
static void GetSystemDefaultUILanguage(void){ RET(0x409, 0); }
static void IsValidLocale(void){ RET(1, 2); }
static void EnumSystemLocalesA(void){ RET(1, 2); }
static void GetLocaleInfoA(void){
    u32 type = ARG(1) & 0xfff, buf = ARG(2), n = ARG(3);
    const char *v = type == 0x1004 ? "1252" : type == 0xB ? "437" : "";
    if (!n) RET(strlen(v) + 1, 4);
    strncpy(gptr(buf), v, n);
    RET(strlen(v) + 1, 4);
}
static void GetLocaleInfoW(void){ RET(0, 4); }
static void MultiByteToWideChar(void){
    u32 src = ARG(2); s32 n = (s32)ARG(3); u32 dst = ARG(4), cap = ARG(5);
    if (n < 0) n = (s32)strlen(gptr(src)) + 1;
    if (!cap) RET(n, 6);
    s32 k = 0;
    for (; k < n && (u32)k < cap; k++) WR16(dst + 2 * k, RD8(src + k));
    RET(k, 6);
}
static void WideCharToMultiByte(void){
    u32 src = ARG(2); s32 n = (s32)ARG(3); u32 dst = ARG(4), cap = ARG(5);
    if (n < 0){ n = 0; while (RD16(src + 2 * n)) n++; n++; }
    if (!cap) RET(n, 8);
    s32 k = 0;
    for (; k < n && (u32)k < cap; k++){ u16 c = RD16(src + 2 * k); WR8(dst + k, c < 256 ? c : '?'); }
    RET(k, 8);
}
static void LCMapStringA(void){
    u32 flags = ARG(1), src = ARG(2); s32 n = (s32)ARG(3); u32 dst = ARG(4), cap = ARG(5);
    if (n < 0) n = (s32)strlen(gptr(src)) + 1;
    if (!cap) RET(n, 6);
    for (s32 k = 0; k < n && (u32)k < cap; k++){
        u8 c = RD8(src + k);
        WR8(dst + k, (flags & 0x100) ? toupper(c) : (flags & 0x200) ? tolower(c) : c);
    }
    RET(n, 6);
}
static void LCMapStringW(void){
    u32 flags = ARG(1), src = ARG(2); s32 n = (s32)ARG(3); u32 dst = ARG(4), cap = ARG(5);
    if (n < 0){ n = 0; while (RD16(src + 2 * n)) n++; n++; }
    if (!cap) RET(n, 6);
    for (s32 k = 0; k < n && (u32)k < cap; k++){
        u16 c = RD16(src + 2 * k);
        if (c < 128) c = (flags & 0x100) ? toupper(c) : (flags & 0x200) ? tolower(c) : c;
        WR16(dst + 2 * k, c);
    }
    RET(n, 6);
}
static u16 ctype1(u32 c){
    u16 t = 0;
    if (c < 128){
        if (isupper(c)) t |= 1; if (islower(c)) t |= 2; if (isdigit(c)) t |= 4; if (isspace(c)) t |= 8;
        if (ispunct(c)) t |= 0x10; if (iscntrl(c)) t |= 0x20; if (c == ' ' || c == '\t') t |= 0x40;
        if (isxdigit(c)) t |= 0x80; if (isalpha(c)) t |= 0x100;
    }
    return t;
}
static void GetStringTypeW(void){
    u32 src = ARG(1); s32 n = (s32)ARG(2); u32 out = ARG(3);
    if (n < 0){ n = 0; while (RD16(src + 2 * n)) n++; n++; }
    for (s32 k = 0; k < n; k++) WR16(out + 2 * k, ctype1(RD16(src + 2 * k)));
    RET(1, 4);
}
static void GetStringTypeA(void){
    u32 src = ARG(2); s32 n = (s32)ARG(3); u32 out = ARG(4);
    if (n < 0) n = (s32)strlen(gptr(src)) + 1;
    for (s32 k = 0; k < n; k++) WR16(out + 2 * k, ctype1(RD8(src + k)));
    RET(1, 5);
}
static void CompareStringA(void){ RET(2, 6); }
static void CompareStringW(void){ RET(2, 6); }
static void lstrlenA(void){ RET(ARG(0) ? strlen(gptr(ARG(0))) : 0, 1); }
static void lstrlenW(void){ u32 p = ARG(0), n = 0; if (p) while (RD16(p + 2 * n)) n++; RET(n, 1); }
static void lstrcpyA(void){ strcpy(gptr(ARG(0)), gptr(ARG(1))); RET(ARG(0), 2); }

/* wsprintfA / wvsprintfA: formato de Windows con argumentos en la pila del juego */
static int gformat(char *out, size_t cap, const char *fmt, u32 ap){
    size_t o = 0;
    while (*fmt && o + 1 < cap){
        if (*fmt != '%'){ out[o++] = *fmt++; continue; }
        char spec[32]; int k = 0; spec[k++] = *fmt++;
        while (*fmt && strchr("-+ #0123456789.lhI", *fmt) && k < 28){ if (*fmt != 'l' && *fmt != 'h' && *fmt != 'I') spec[k++] = *fmt; fmt++; }
        char c = *fmt++; spec[k++] = c; spec[k] = 0;
        char tmp[512];
        if (c == 's'){ u32 p = RD32(ap); ap += 4; snprintf(tmp, sizeof tmp, spec, p ? gptr(p) : "(null)"); }
        else if (c == 'c'){ snprintf(tmp, sizeof tmp, spec, (int)RD32(ap)); ap += 4; }
        else if (c == '%'){ strcpy(tmp, "%"); }
        else if (strchr("dixXuop", c)){ snprintf(tmp, sizeof tmp, spec, RD32(ap)); ap += 4; }
        else { tmp[0] = 0; }
        size_t l = strlen(tmp);
        if (o + l >= cap) l = cap - o - 1;
        memcpy(out + o, tmp, l); o += l;
    }
    out[o] = 0;
    return (int)o;
}
static void wsprintfA(void){
    char buf[1024];
    int n = gformat(buf, sizeof buf, gptr(ARG(1)), R.esp + 12);
    strcpy(gptr(ARG(0)), buf);
    RETC(n);
}
static void wvsprintfA(void){
    char buf[1024];
    int n = gformat(buf, sizeof buf, gptr(ARG(1)), ARG(2));
    strcpy(gptr(ARG(0)), buf);
    RET(n, 3);
}

/* ---------------- archivos ---------------- */
char LAST_FILE[1024];
char W32_LIMITED_PATH[1024];
static void CreateFileA(void){
    char path[1024];
    win_path(gptr(ARG(0)), path);
    strncpy(LAST_FILE, gptr(ARG(0)), sizeof LAST_FILE - 1);
    u32 access = ARG(1), disp = ARG(4);
    /* la interfaz "3x" (atlas de 4096x4096, 64 MB cada uno) no sirve en pantallas chicas: no existe */
    if (strstr(path, "atlas/3x-") || (strstr(path, "logos/") && strstr(path, "-3x."))){ SETERR(2); RET(0xFFFFFFFFu, 7); }
    { extern int k9_redirect(char *, size_t); if (k9_redirect(path, sizeof path)){ SETERR(2); RET(0xFFFFFFFFu, 7); } }
    const char *mode = "rb";
    if (access & 0x40000000u) mode = (disp == 2 || disp == 1) ? "w+b" : (disp == 4 ? "a+b" : "r+b");
    FILE *f = fopen(path, mode);
    if (!f && (access & 0x40000000u) && (disp == 4 || disp == 3)) f = fopen(path, "w+b");
    long pbase = 0, psize = 0;
    if (!f && !(access & 0x40000000u)) f = pak_open(path, &pbase, &psize, 128 * 1024);
    else if (f) setvbuf(f, NULL, _IOFBF, 128 * 1024);   /* lecturas pequenas: buffer grande (la tarjeta es lenta con bloques de 1 KB) */
    if (LOG_API || !f) host_log("[KOF] CreateFileA(%s) -> %s\n", gptr(ARG(0)), f ? "ok" : "NO EXISTE");
    if (!f){ SETERR(2); RET(0xFFFFFFFFu, 7); }
    u32 h = h_new(H_FILE);
    h_get(h)->f = f;
    h_get(h)->base = pbase;      /* dentro de kof.pak el archivo ocupa [pbase, pbase + psize) */
    h_get(h)->limit = psize;
    strncpy(h_get(h)->dirpath, path, sizeof h_get(h)->dirpath - 1);
    /* se_wavebank.xwb (46 MB) no cabe en la memoria del juego en Vita: el juego solo ve la cabecera
       (el archivo "termina" donde empiezan los datos) y xact.c lee las ondas directo del archivo */
    { size_t L = strlen(path);
      if (!(access & 0x40000000u) && L >= 15 && !strcasecmp(path + L - 15, "se_wavebank.xwb") && !getenv("KOF_SEMEM")){
        u8 hd[52];
        if (fread(hd, 1, 52, f) == 52 && !memcmp(hd, "WBND", 4)){
            u32 doff; memcpy(&doff, hd + 44, 4);
            h_get(h)->limit = doff;
            strncpy(W32_LIMITED_PATH, path, sizeof W32_LIMITED_PATH - 1);
            host_log("[KOF] %s: solo cabecera (%u bytes)\n", gptr(ARG(0)), doff);
        }
        fseek(f, pbase, SEEK_SET);
      } }
    { const char *b = strrchr(path, '/'); h_get(h)->is_settings = b && !strcasecmp(b + 1, "~settings.bin"); }
    SETERR(0);
    RET(h, 7);
}
u64 T_FILE, B_FILE;
/* se desactiva creando el archivo sin_lectura_directa en la carpeta del juego */
static int direct_read_ok(void){
    static int v = -1;
    if (v < 0){ char fn[600]; extern const char *plat_game_dir(void); snprintf(fn, sizeof fn, "%s/sin_lectura_directa", plat_game_dir()); FILE *k = fopen(fn, "rb"); v = !k; if (k) fclose(k);
        host_log("[KOF] lectura directa de archivos grandes: %s\n", v ? "si" : "no"); }
    return v;
}
static void ReadFile(void){
    u32 hh = ARG(0), buf = ARG(1), n = ARG(2), got = ARG(3);
    { extern volatile int FILE_READ_FRAME; extern int SW_FRAME; FILE_READ_FRAME = SW_FRAME; }
    Handle *h = h_get(hh);
    u32 r = 0;
    long pos = (h && h->f) ? ftell(h->f) - h->base : -1;
    { extern u64 plat_time_us(void); u64 tf = plat_time_us();
      if (h && h->f && (h->limit || h->base)){ long lim = h->limit - pos; if (lim < 0) lim = 0; if ((long)n > lim) n = (u32)lim; }
      if (h && h->f && n >= 65536 && direct_read_ok()){
          /* lecturas grandes directo del archivo (sin pasar por el bufer de stdio) */
          int fd = fileno(h->f);
          if (fd >= 0 && lseek(fd, h->base + pos, SEEK_SET) == h->base + pos){
              u32 tot = 0;
              while (tot < n){ int k = read(fd, MEM + buf + tot, n - tot); if (k <= 0) break; tot += k; }
              r = tot;
              fseek(h->f, h->base + pos + (long)r, SEEK_SET);
          } else r = (u32)fread(MEM + buf, 1, n, h->f);
      }
      else if (h && h->f) r = (u32)fread(MEM + buf, 1, n, h->f);
      T_FILE += plat_time_us() - tf; B_FILE += r;
      static int lr = -1; if (lr < 0) lr = getenv("KOF_LOGREAD") != NULL;
      if (lr) host_log("[read] %s pos %ld n %u -> %u\n", h ? h->dirpath : "?", pos, n, r); }
    /* ~settings.bin empieza con ancho y alto de la ventana: imponer el de esta plataforma */
    if (h && h->is_settings && pos == 0 && r >= 8){
        extern int SCREEN_W, SCREEN_H;
        WR32(buf, SCREEN_W); WR32(buf + 4, SCREEN_H);
    }
    /* BORDER (GRAPHIC SETTING) siempre en ART (0 negro, 1 dibujo, 2 estirar) en pantalla ancha */
    if (h && h->is_settings && screen_wide() && pos <= 82405 && pos + (long)r > 82405)
        MEM[buf + (82405 - pos)] = 1;
    if (got) WR32(got, r);
    RET(h ? 1 : 0, 5);
}
static void WriteFile(void){
    u32 hh = ARG(0), buf = ARG(1), n = ARG(2), put = ARG(3);
    Handle *h = h_get(hh);
    u32 w = n;
    if (hh == 2 || hh == 3) fwrite(MEM + buf, 1, n, stderr);
    else if (h && h->f) w = (u32)fwrite(MEM + buf, 1, n, h->f);
    if (put) WR32(put, w);
    RET(1, 5);
}
static void SetFilePointer(void){
    Handle *h = h_get(ARG(0));
    s32 dist = (s32)ARG(1); u32 method = ARG(3);
    if (!h || !h->f) RET(0xFFFFFFFFu, 4);
    if (method == 0) fseek(h->f, h->base + dist, SEEK_SET);
    else if (method == 2 && (h->limit || h->base)) fseek(h->f, h->base + h->limit + dist, SEEK_SET);
    else fseek(h->f, dist, method == 1 ? SEEK_CUR : SEEK_END);
    RET((u32)(ftell(h->f) - h->base), 4);
}
static void SetEndOfFile(void){ RET(1, 1); }
static void FlushFileBuffers(void){ Handle *h = h_get(ARG(0)); if (h && h->f) fflush(h->f); RET(1, 1); }
static void GetOverlappedResult(void){ RET(1, 4); }
static void DeleteFileA(void){ char p[1024]; win_path(gptr(ARG(0)), p); RET(remove(p) == 0, 1); }
static void CreateDirectoryA(void){ char p[1024]; win_path(gptr(ARG(0)), p); mkdir(p, 0755); RET(1, 2); }
static void SetCurrentDirectoryA(void){ RET(1, 1); }
static int wildmatch(const char *p, const char *s){
    if (!*p) return !*s;
    if (*p == '*') return wildmatch(p + 1, s) || (*s && wildmatch(p, s + 1));
    if (*s && (*p == '?' || tolower((u8)*p) == tolower((u8)*s))) return wildmatch(p + 1, s + 1);
    return 0;
}
static int find_fill(Handle *h, u32 out){
    struct dirent *e;
    while (h->dir && (e = readdir(h->dir))){
        if (!wildmatch(h->pattern, e->d_name)) continue;
        char full[1024]; struct stat st;
        snprintf(full, sizeof full, "%s/%s", h->dirpath, e->d_name);
        stat(full, &st);
        memset(MEM + out, 0, 320);
        WR32(out, S_ISDIR(st.st_mode) ? 0x10 : 0x80);
        WR32(out + 32, (u32)st.st_size);
        strncpy(gptr(out + 44), e->d_name, 259);
        return 1;
    }
    /* despues de los sueltos, los de kof.pak que no esten repetidos */
    const char *nm; u32 sz;
    while (pak_list(h->dirpath, &h->pakit, &nm, &sz)){
        char full[1024]; struct stat st;
        if (!wildmatch(h->pattern, nm)) continue;
        snprintf(full, sizeof full, "%s/%s", h->dirpath, nm);
        if (stat(full, &st) == 0) continue;
        memset(MEM + out, 0, 320);
        WR32(out, 0x80);
        WR32(out + 32, sz);
        strncpy(gptr(out + 44), nm, 259);
        return 1;
    }
    return 0;
}
static void FindFirstFileA(void){
    char path[1024];
    win_path(gptr(ARG(0)), path);
    char *sl = strrchr(path, '/');
    u32 h = h_new(H_FIND);
    Handle *hp = h_get(h);
    *sl = 0;
    strcpy(hp->dirpath, path); strcpy(hp->pattern, sl + 1);
    hp->dir = opendir(path);
    if (!find_fill(hp, ARG(1))){ if (hp->dir) closedir(hp->dir); hp->type = H_FREE; SETERR(2); RET(0xFFFFFFFFu, 2); }
    RET(h, 2);
}
static void FindNextFileA(void){ Handle *h = h_get(ARG(0)); RET(h && find_fill(h, ARG(1)), 2); }
static void FindClose(void){ Handle *h = h_get(ARG(0)); if (h){ if (h->dir) closedir(h->dir); h->type = H_FREE; } RET(1, 1); }

static void GetConsoleMode(void){ RET(0, 2); }
static void GetConsoleCP(void){ RET(437, 0); }
static void GetConsoleOutputCP(void){ RET(437, 0); }
static void WriteConsoleA(void){ RET(0, 5); }
static void WriteConsoleW(void){ RET(0, 5); }
static void CreateProcessA(void){ RET(0, 10); }

/* registro */
static void RegOpenKeyExA(void){ RET(2, 5); }
static void RegQueryValueExA(void){ RET(2, 6); }
static void RegCloseKey(void){ RET(0, 1); }

/* ---------------- APIs extra del exe de GOG (CRT de VS2013, versiones W) ---------------- */
static u32 wtmp(u32 w){          /* UTF-16 del juego -> cadena ASCII nueva en memoria del juego */
    if (!w) return 0;
    char b[1024]; int i = 0;
    for (; i < 1023; i++){ u16 c = RD16(w + 2 * i); if (!c) break; b[i] = c < 128 ? (char)c : '?'; }
    b[i] = 0;
    return gstrdup(b);
}
#define W2A_CALL(fnA) do { u32 _t = wtmp(ARG(0)); WR32(R.esp + 4, _t); fnA(); if (_t) gfree(_t); } while (0)
static void CreateFileW(void){ W2A_CALL(CreateFileA); }
static void DeleteFileW(void){ W2A_CALL(DeleteFileA); }
static void CreateDirectoryW(void){ W2A_CALL(CreateDirectoryA); }
static void CreateEventW(void){ CreateEventA(); }
static void CreateSemaphoreW(void){ CreateSemaphoreA(); }
static void OutputDebugStringW(void){ u32 t = wtmp(ARG(0)); if (t){ host_log("[dbg] %s", gptr(t)); gfree(t); } RET(0, 1); }
static void DecodePointer(void){ RET(ARG(0), 1); }
static void AreFileApisANSI(void){ RET(1, 0); }
static void GetModuleHandleExW(void){ u32 out = ARG(2); if (out) WR32(out, ARG(1) ? FAKE_MOD : 0x400000); RET(1, 3); }
static void GetModuleFileNameW(void){
    const char *n = "C:\\KOF2002UM\\KingOfFighters2002UM.exe";
    u32 buf = ARG(1), sz = ARG(2), i = 0;
    for (; n[i] && i + 1 < sz; i++) WR16(buf + 2 * i, (u8)n[i]);
    if (sz) WR16(buf + 2 * i, 0);
    RET(i, 3);
}
static void GetStartupInfoW(void){ u32 p = ARG(0); memset(MEM + p, 0, 68); WR32(p, 68); RET(0, 1); }
static void LoadLibraryExW(void){ u32 t = wtmp(ARG(0)); host_log("[KOF] LoadLibraryExW(%s)\n", t ? gptr(t) : "?"); if (t) gfree(t); SETERR(126); RET(0, 3); }
static void SetFilePointerEx(void){
    Handle *h = h_get(ARG(0));
    long dist = (long)(s32)ARG(1); u32 outp = ARG(3), method = ARG(4);
    if (!h || !h->f) RET(0, 5);
    if (method == 0) fseek(h->f, h->base + dist, SEEK_SET);
    else if (method == 2 && (h->limit || h->base)) fseek(h->f, h->base + h->limit + dist, SEEK_SET);
    else fseek(h->f, dist, method == 1 ? SEEK_CUR : SEEK_END);
    if (outp){ WR32(outp, (u32)(ftell(h->f) - h->base)); WR32(outp + 4, 0); }
    RET(1, 5);
}
static void ReadConsoleW(void){ RET(0, 5); }
static void EnumSystemLocalesW(void){ RET(1, 2); }
static void GetDateFormatW(void){ RET(0, 6); }
static void GetTimeFormatW(void){ RET(0, 6); }

/* ---------------- tabla ---------------- */
#define E(dll, fn) { dll "!" #fn, fn }
static const struct { const char *name; gfn fn; } TABLE[] = {
    E("KERNEL32.dll", GetVersionExA), E("KERNEL32.dll", GetCommandLineA), E("KERNEL32.dll", GetModuleHandleA),
    E("KERNEL32.dll", GetModuleHandleW), E("KERNEL32.dll", GetModuleFileNameA), E("KERNEL32.dll", GetProcAddress),
    E("KERNEL32.dll", LoadLibraryA), E("KERNEL32.dll", FreeLibrary), E("KERNEL32.dll", GetStartupInfoA),
    E("KERNEL32.dll", GetStdHandle), E("KERNEL32.dll", GetFileType), E("KERNEL32.dll", SetHandleCount),
    E("KERNEL32.dll", SetStdHandle), E("KERNEL32.dll", GetEnvironmentStringsW), E("KERNEL32.dll", GetEnvironmentStrings),
    E("KERNEL32.dll", FreeEnvironmentStringsW), E("KERNEL32.dll", FreeEnvironmentStringsA), E("KERNEL32.dll", SetEnvironmentVariableA),
    E("KERNEL32.dll", GetCurrentProcessId), E("KERNEL32.dll", GetCurrentThreadId), E("KERNEL32.dll", GetCurrentProcess),
    E("KERNEL32.dll", GetCurrentThread), E("KERNEL32.dll", IsDebuggerPresent), E("KERNEL32.dll", SetUnhandledExceptionFilter),
    E("KERNEL32.dll", UnhandledExceptionFilter), E("KERNEL32.dll", SetConsoleCtrlHandler), E("KERNEL32.dll", ExitProcess),
    E("KERNEL32.dll", TerminateProcess), E("KERNEL32.dll", FatalAppExitA), E("KERNEL32.dll", DebugBreak),
    E("KERNEL32.dll", OutputDebugStringA), E("KERNEL32.dll", GetLastError), E("KERNEL32.dll", SetLastError),
    E("KERNEL32.dll", RaiseException), E("KERNEL32.dll", RtlUnwind), E("KERNEL32.dll", HeapCreate),
    E("KERNEL32.dll", HeapDestroy), E("KERNEL32.dll", GetProcessHeap), E("KERNEL32.dll", HeapAlloc),
    E("KERNEL32.dll", HeapFree), E("KERNEL32.dll", HeapReAlloc), E("KERNEL32.dll", HeapSize),
    E("KERNEL32.dll", VirtualAlloc), E("KERNEL32.dll", VirtualFree), E("KERNEL32.dll", GlobalAlloc),
    E("KERNEL32.dll", GlobalLock), E("KERNEL32.dll", GlobalUnlock), E("ole32.dll", CoTaskMemAlloc),
    E("KERNEL32.dll", TlsAlloc), E("KERNEL32.dll", TlsGetValue), E("KERNEL32.dll", TlsSetValue), E("KERNEL32.dll", TlsFree),
    E("KERNEL32.dll", InitializeCriticalSection), E("KERNEL32.dll", InitializeCriticalSectionAndSpinCount),
    E("KERNEL32.dll", DeleteCriticalSection), E("KERNEL32.dll", EnterCriticalSection), E("KERNEL32.dll", LeaveCriticalSection),
    E("KERNEL32.dll", InterlockedIncrement), E("KERNEL32.dll", InterlockedDecrement), E("KERNEL32.dll", InterlockedExchange),
    E("KERNEL32.dll", CreateEventA), E("KERNEL32.dll", CreateSemaphoreA), E("KERNEL32.dll", SetEvent), E("KERNEL32.dll", ResetEvent),
    E("KERNEL32.dll", WaitForSingleObject), E("KERNEL32.dll", WaitForMultipleObjects), E("KERNEL32.dll", Sleep),
    E("KERNEL32.dll", CreateThread), E("KERNEL32.dll", SetThreadPriority), E("KERNEL32.dll", GetThreadPriority),
    E("KERNEL32.dll", SetThreadAffinityMask), E("KERNEL32.dll", GetProcessAffinityMask), E("KERNEL32.dll", CloseHandle),
    E("KERNEL32.dll", GetTickCount), E("WINMM.dll", timeGetTime), E("WINMM.dll", timeBeginPeriod), E("WINMM.dll", timeEndPeriod),
    E("WINMM.dll", timeSetEvent), E("KERNEL32.dll", QueryPerformanceFrequency), E("KERNEL32.dll", QueryPerformanceCounter),
    E("KERNEL32.dll", GetSystemTimeAsFileTime), E("KERNEL32.dll", GetTimeZoneInformation), E("KERNEL32.dll", GetDateFormatA),
    E("KERNEL32.dll", GetTimeFormatA), E("KERNEL32.dll", GetACP), E("KERNEL32.dll", GetOEMCP), E("KERNEL32.dll", IsValidCodePage),
    E("KERNEL32.dll", GetCPInfo), E("KERNEL32.dll", GetUserDefaultLCID), E("KERNEL32.dll", GetSystemDefaultUILanguage),
    E("KERNEL32.dll", IsValidLocale), E("KERNEL32.dll", EnumSystemLocalesA), E("KERNEL32.dll", GetLocaleInfoA),
    E("KERNEL32.dll", GetLocaleInfoW), E("KERNEL32.dll", MultiByteToWideChar), E("KERNEL32.dll", WideCharToMultiByte),
    E("KERNEL32.dll", LCMapStringA), E("KERNEL32.dll", LCMapStringW), E("KERNEL32.dll", GetStringTypeW),
    E("KERNEL32.dll", GetStringTypeA), E("KERNEL32.dll", CompareStringA), E("KERNEL32.dll", CompareStringW),
    E("KERNEL32.dll", lstrlenA), E("KERNEL32.dll", lstrlenW), E("KERNEL32.dll", lstrcpyA),
    E("USER32.dll", wsprintfA), E("USER32.dll", wvsprintfA),
    E("KERNEL32.dll", CreateFileA), E("KERNEL32.dll", ReadFile), E("KERNEL32.dll", WriteFile), E("KERNEL32.dll", SetFilePointer),
    E("KERNEL32.dll", SetEndOfFile), E("KERNEL32.dll", FlushFileBuffers), E("KERNEL32.dll", GetOverlappedResult),
    E("KERNEL32.dll", DeleteFileA), E("KERNEL32.dll", CreateDirectoryA), E("KERNEL32.dll", SetCurrentDirectoryA),
    E("KERNEL32.dll", FindFirstFileA), E("KERNEL32.dll", FindNextFileA), E("KERNEL32.dll", FindClose),
    E("KERNEL32.dll", GetConsoleMode), E("KERNEL32.dll", GetConsoleCP), E("KERNEL32.dll", GetConsoleOutputCP),
    E("KERNEL32.dll", WriteConsoleA), E("KERNEL32.dll", WriteConsoleW), E("KERNEL32.dll", CreateProcessA),
    E("ADVAPI32.dll", RegOpenKeyExA), E("ADVAPI32.dll", RegQueryValueExA), E("ADVAPI32.dll", RegCloseKey),
    E("KERNEL32.dll", CreateFileW), E("KERNEL32.dll", DeleteFileW), E("KERNEL32.dll", CreateDirectoryW), E("KERNEL32.dll", CreateEventW),
    E("KERNEL32.dll", CreateSemaphoreW), E("KERNEL32.dll", OutputDebugStringW), E("KERNEL32.dll", EncodePointer), E("KERNEL32.dll", DecodePointer),
    E("KERNEL32.dll", IsProcessorFeaturePresent), E("KERNEL32.dll", AreFileApisANSI), E("KERNEL32.dll", GetModuleHandleExW), E("KERNEL32.dll", GetModuleFileNameW),
    E("KERNEL32.dll", GetStartupInfoW), E("KERNEL32.dll", LoadLibraryExW), E("KERNEL32.dll", SetFilePointerEx), E("KERNEL32.dll", ReadConsoleW),
    E("KERNEL32.dll", EnumSystemLocalesW), E("KERNEL32.dll", GetDateFormatW), E("KERNEL32.dll", GetTimeFormatW),
};

extern const struct { const char *name; gfn fn; } TABLE2[], TABLE3[];
extern const int TABLE2_N, TABLE3_N;

extern gfn galaxy_lookup(const char *);
gfn win32_lookup(const char *n){
    for (size_t i = 0; i < sizeof TABLE / sizeof TABLE[0]; i++) if (!strcmp(TABLE[i].name, n)) return TABLE[i].fn;
    for (int i = 0; i < TABLE2_N; i++) if (!strcmp(TABLE2[i].name, n)) return TABLE2[i].fn;
    for (int i = 0; i < TABLE3_N; i++) if (!strcmp(TABLE3[i].name, n)) return TABLE3[i].fn;
    return galaxy_lookup(n);
}

void win32_init(void){
    t0 = now_us();
    cmdline_a = 0;   /* se crea al primer uso del heap: ver win32_late_init */
}

void win32_late_init(void){
    char cl[512];
    const char *args = getenv("KOF_ARGS");
#ifdef __vita__
    if (!args) args = "-user=nomovies";
#endif
    snprintf(cl, sizeof cl, "KingOfFighters2002UM.exe%s%s", args ? " " : "", args ? args : "");
    cmdline_a = gstrdup(cl);
}

FILE *w32_handle_file(u32 h){ Handle *x = h_get(h); return x ? x->f : NULL; }
const char *w32_handle_path(u32 h){ Handle *x = h_get(h); return x && x->type == H_FILE ? x->dirpath : NULL; }
long w32_handle_base(u32 h){ Handle *x = h_get(h); return x ? x->base : 0; }
