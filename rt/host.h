/* host.h - utilidades para escribir las APIs de Windows reimplementadas */
#ifndef KOF_HOST_H
#define KOF_HOST_H
#include <stdio.h>
#include <stdlib.h>
#include "rt.h"

/* argumentos stdcall: al entrar, R.esp apunta a la direccion de retorno */
#define ARG(i)   RD32(R.esp + 4 + 4 * (i))
#define RET(v, nargs) do { R.eax = (u32)(v); R.esp += 4 + 4 * (nargs); return; } while (0)
#define RETC(v)  do { R.eax = (u32)(v); R.esp += 4; return; } while (0)   /* cdecl */

u32 host_register(const char *name, gfn fn);
extern int HOST_CUR;
extern const char *HOST_NAME[];

/* memoria del juego */
u32  galloc(u32 size);              /* malloc dentro de la memoria del juego */
void gfree(u32 p);
u32  gsize(u32 p);
u32  grealloc(u32 p, u32 size);
u32  gstrdup(const char *s);
static inline char *gptr(u32 a){ return a ? (char *)(MEM + a) : NULL; }

/* llamar codigo del juego desde el host (callbacks, WndProc...) */
u32 guest_call(u32 fn, int nargs, ...);

/* objetos COM falsos: vtable con funciones del host */
u32 com_make(const char *iface, int nmethods, const gfn *methods, u32 extra_bytes);

void host_log(const char *fmt, ...);
extern int LOG_API;

void win32_init(void);
gfn  win32_lookup(const char *dll_fn);

#endif
