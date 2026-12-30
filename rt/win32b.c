/* win32b.c - USER32, GDI, COM, Steam, XInput y esqueletos de graficos */
#include "host.h"

#define STUB(fn, nargs, val) static void fn(void){ if (LOG_API) host_log("    (stub) " #fn "\n"); RET(val, nargs); }

/* ---------------- ventana ---------------- */
u32 WNDPROC;               /* WndProc del juego */
u32 HWND_MAIN = 0x00001234;
#ifdef __vita__
/* 848x480 (16:9 como la Vita): el juego dibuja la pelea en 4:3 al centro y a los lados el borde
 * (BORDER en GRAPHIC SETTING: ART = dibujo, BLACK = negro, NONE = estirar). Los menus usan todo. */
int SCREEN_W = 848, SCREEN_H = 480;
#else
int SCREEN_W = 640, SCREEN_H = 480;
#endif

static void RegisterClassA(void){ WNDPROC = RD32(ARG(0) + 4); host_log("[KOF] RegisterClassA WndProc=%08x\n", WNDPROC); RET(0xC001, 1); }
static void CreateWindowExA(void){
    host_log("[KOF] CreateWindowExA '%s' %ux%u\n", ARG(2) ? gptr(ARG(2)) : "", ARG(6), ARG(7));
    RET(HWND_MAIN, 12);
}
static void GetClientRect(void){ u32 r = ARG(1); WR32(r, 0); WR32(r + 4, 0); WR32(r + 8, SCREEN_W); WR32(r + 12, SCREEN_H); RET(1, 2); }
static void AdjustWindowRect(void){ RET(1, 3); }
static void DefWindowProcA(void){ RET(0, 4); }
static void PeekMessageA(void){ RET(0, 5); }
static void MessageBoxA(void){ host_log("[KOF] MessageBox: [%s] %s\n", ARG(2) ? gptr(ARG(2)) : "", ARG(1) ? gptr(ARG(1)) : ""); RET(1, 4); }
static void MessageBoxW(void){
    char b[512]; u32 p = ARG(1); int i = 0;
    while (p && RD16(p + 2 * i) && i < 500){ b[i] = (char)RD16(p + 2 * i); i++; } b[i] = 0;
    host_log("[KOF] MessageBoxW: %s\n", b); RET(1, 4);
}
static void GetFocus(void){ RET(HWND_MAIN, 0); }
static void SetFocus(void){ RET(HWND_MAIN, 1); }
STUB(ShowWindow, 2, 1) STUB(UpdateWindow, 1, 1) STUB(SetWindowTextA, 2, 1) STUB(LoadCursorA, 2, 1) STUB(LoadIconA, 2, 1)
STUB(GetDC, 1, 0x2000) STUB(ReleaseDC, 2, 1) STUB(SetWindowPos, 7, 1) STUB(SetWindowLongA, 3, 0)
/* contador real: el juego hace "while (ShowCursor(FALSE) >= 0);" y con un 0 fijo se quedaba congelado */
static int cursor_count;
static void ShowCursor(void){ cursor_count += ARG(0) ? 1 : -1; RET((u32)cursor_count, 1); }
STUB(CreateMenu, 0, 0x3000) STUB(AppendMenuA, 4, 1) STUB(SetMenu, 2, 1) STUB(CheckMenuItem, 3, 0) STUB(EnableMenuItem, 3, 0)
STUB(IsWindow, 1, 1) STUB(RegisterWindowMessageA, 1, 0xC100) STUB(TranslateMessage, 1, 0) STUB(DispatchMessageA, 1, 0)
STUB(PostMessageA, 4, 1) STUB(PostThreadMessageA, 4, 1) STUB(GetQueueStatus, 1, 0) STUB(MsgWaitForMultipleObjects, 5, 0x102)
STUB(SetTimer, 4, 1) STUB(KillTimer, 2, 1) STUB(InvalidateRect, 3, 1) STUB(BeginPaint, 2, 0x2000) STUB(EndPaint, 2, 1)
STUB(GetKeyState, 1, 0) STUB(keybd_event, 4, 0) STUB(OpenClipboard, 1, 0) STUB(EmptyClipboard, 0, 0)
STUB(SetClipboardData, 2, 0) STUB(CloseClipboard, 0, 1)

/* ---------------- GDI (texto de la UI; se usa para fuentes) ---------------- */
extern void GetTextMetricsA(void), SelectObject(void), GetKerningPairsA(void), GetGlyphIndicesW(void), GetGlyphOutlineW(void), CreateFontIndirectW(void);
STUB(CreateCompatibleDC, 1, 0x2100)
STUB(CreateDIBSection, 6, 0) STUB(StretchBlt, 11, 1) STUB(BitBlt, 9, 1)
STUB(DeleteObject, 1, 1) STUB(DeleteDC, 1, 1)

/* ---------------- COM ---------------- */
int audio_cocreate(u32 clsid, u32 *out);
static void CoCreateInstance(void){
    u32 g = ARG(0);
    { u32 o; if (audio_cocreate(g, &o)){ WR32(ARG(4), o); RET(0, 5); } }
    host_log("[KOF] CoCreateInstance CLSID {%08x-%04x-%04x-...} (no disponible)\n", RD32(g), RD16(g + 4), RD16(g + 6));
    WR32(ARG(4), 0);
    RET(0x80040154u, 5);                   /* REGDB_E_CLASSNOTREG */
}
STUB(CoInitialize, 1, 0) STUB(CoUninitialize, 0, 0) STUB(StringFromGUID2, 3, 0) STUB(CoSetProxyBlanket, 8, 0)
static void SysAllocString(void){ RET(0, 1); }
static void SysFreeString(void){ RET(0, 1); }

/* ---------------- XInput: sin control conectado por ahora ---------------- */
/* XInput: control 0 conectado. En PC de prueba los botones vienen de un guion (KOF_INPUT="cuadro:botones_hex:duracion,...");
 * en la Vita vendran de sceCtrl. */
u16 PAD_BUTTONS; s16 PAD_LX, PAD_LY;
static u32 pad_packet, pad_last;
static void pad_script(void){
    extern int SW_FRAME;
    const char *e = getenv("KOF_INPUT");
    PAD_BUTTONS = 0;
    if (!e){ extern u16 plat_pad(s16 *, s16 *); PAD_BUTTONS = plat_pad(&PAD_LX, &PAD_LY); return; }
    while (*e){
        int f = 0, d = 0; unsigned b = 0;
        if (sscanf(e, "%d:%x:%d", &f, &b, &d) == 3 && SW_FRAME >= f && SW_FRAME < f + d) PAD_BUTTONS |= (u16)b;
        e = strchr(e, ','); if (!e) break; e++;
    }
}
static void XInputGetState(void){
    u32 idx = ARG(0), st = ARG(1);
    if (idx != 0) RET(1167, 2);                       /* ERROR_DEVICE_NOT_CONNECTED */
    pad_script();
    {   /* el numero de paquete debe cambiar con CUALQUIER cambio (tambien la palanca);
           si no, el juego se queda con la direccion anterior */
        u32 now = PAD_BUTTONS ^ ((u32)(u16)PAD_LX << 7) ^ ((u32)(u16)PAD_LY << 15);
        if (now != pad_last){ pad_packet++; pad_last = now; }
    }
    WR32(st, pad_packet);
    WR16(st + 4, PAD_BUTTONS); WR8(st + 6, 0); WR8(st + 7, 0);
    WR16(st + 8, PAD_LX); WR16(st + 10, PAD_LY); WR16(st + 12, 0); WR16(st + 14, 0);
    RET(0, 2);
}
static void XInputSetState(void){ RET(ARG(0) == 0 ? 0 : 1167, 2); }
static void XInputEnable(void){ RET(0, 1); }

/* ---------------- DirectInput / Direct3D: pendiente ---------------- */
static void DirectInput8Create(void){ host_log("[KOF] DirectInput8Create (pendiente)\n"); WR32(ARG(3), 0); RET(0x80004005u, 5); }
extern void Direct3DCreate9_impl(void);
static void Direct3DCreate9(void){ host_log("[KOF] Direct3DCreate9(%u)\n", ARG(0)); Direct3DCreate9_impl(); }

/* ---------------- Steam ---------------- */
/* funciones cdecl de steam_api.dll; sin Steam: interfaces nulas */
extern void SteamAPI_Init(void), SteamUser(void), SteamFriends(void), SteamUtils(void), SteamUserStats(void), SteamMatchmaking(void), SteamNetworking(void);
static void SteamAPI_Shutdown(void){ RETC(0); }
static void SteamAPI_RegisterCallback(void){ RETC(0); }
static void SteamAPI_UnregisterCallback(void){ RETC(0); }
static void SteamAPI_RegisterCallResult(void){ RETC(0); }
static void SteamAPI_UnregisterCallResult(void){ RETC(0); }
static void SteamAPI_RunCallbacks(void){ RETC(0); }

#define T(dll, fn) { dll "!" #fn, fn }
const struct { const char *name; gfn fn; } TABLE2[] = {
    T("USER32.dll", RegisterClassA), T("USER32.dll", CreateWindowExA), T("USER32.dll", GetClientRect), T("USER32.dll", AdjustWindowRect),
    T("USER32.dll", DefWindowProcA), T("USER32.dll", PeekMessageA), T("USER32.dll", MessageBoxA), T("USER32.dll", MessageBoxW),
    T("USER32.dll", GetFocus), T("USER32.dll", SetFocus), T("USER32.dll", ShowWindow), T("USER32.dll", UpdateWindow),
    T("USER32.dll", SetWindowTextA), T("USER32.dll", LoadCursorA), T("USER32.dll", LoadIconA), T("USER32.dll", ShowCursor),
    T("USER32.dll", GetDC), T("USER32.dll", ReleaseDC), T("USER32.dll", SetWindowPos), T("USER32.dll", SetWindowLongA),
    T("USER32.dll", CreateMenu), T("USER32.dll", AppendMenuA), T("USER32.dll", SetMenu), T("USER32.dll", CheckMenuItem),
    T("USER32.dll", EnableMenuItem), T("USER32.dll", IsWindow), T("USER32.dll", RegisterWindowMessageA),
    T("USER32.dll", TranslateMessage), T("USER32.dll", DispatchMessageA), T("USER32.dll", PostMessageA),
    T("USER32.dll", PostThreadMessageA), T("USER32.dll", GetQueueStatus), T("USER32.dll", MsgWaitForMultipleObjects),
    T("USER32.dll", SetTimer), T("USER32.dll", KillTimer), T("USER32.dll", InvalidateRect), T("USER32.dll", BeginPaint),
    T("USER32.dll", EndPaint), T("USER32.dll", GetKeyState), T("USER32.dll", keybd_event), T("USER32.dll", OpenClipboard),
    T("USER32.dll", EmptyClipboard), T("USER32.dll", SetClipboardData), T("USER32.dll", CloseClipboard),
    T("GDI32.dll", GetTextMetricsA), T("GDI32.dll", SelectObject), T("GDI32.dll", GetKerningPairsA), T("GDI32.dll", CreateCompatibleDC),
    T("GDI32.dll", CreateDIBSection), T("GDI32.dll", StretchBlt), T("GDI32.dll", BitBlt), T("GDI32.dll", GetGlyphIndicesW),
    T("GDI32.dll", GetGlyphOutlineW), T("GDI32.dll", CreateFontIndirectW), T("GDI32.dll", DeleteObject), T("GDI32.dll", DeleteDC),
    T("ole32.dll", CoCreateInstance), T("ole32.dll", CoInitialize), T("ole32.dll", CoUninitialize), T("ole32.dll", StringFromGUID2),
    T("ole32.dll", CoSetProxyBlanket),
    { "OLEAUT32.dll!ord2", SysAllocString }, { "OLEAUT32.dll!ord6", SysFreeString },
    { "XINPUT1_3.dll!ord2", XInputGetState }, { "XINPUT1_3.dll!ord3", XInputSetState }, { "XINPUT1_3.dll!ord5", XInputEnable },
    T("DINPUT8.dll", DirectInput8Create), T("d3d9.dll", Direct3DCreate9),
    T("steam_api.dll", SteamAPI_Init), T("steam_api.dll", SteamAPI_Shutdown),
    T("steam_api.dll", SteamAPI_RegisterCallback), T("steam_api.dll", SteamAPI_UnregisterCallback),
    T("steam_api.dll", SteamAPI_RegisterCallResult), T("steam_api.dll", SteamAPI_UnregisterCallResult),
    T("steam_api.dll", SteamAPI_RunCallbacks),
    T("steam_api.dll", SteamUser), T("steam_api.dll", SteamFriends), T("steam_api.dll", SteamUtils),
    T("steam_api.dll", SteamUserStats), T("steam_api.dll", SteamMatchmaking), T("steam_api.dll", SteamNetworking),
};
const int TABLE2_N = sizeof TABLE2 / sizeof TABLE2[0];
