/* pak.h - lectura de kof.pak (ver pak.c) */
#ifndef KOF_PAK_H
#define KOF_PAK_H
#include <stdio.h>
#include "rt.h"
void pak_init(void);
/* abre un archivo del .pak: FILE propio colocado en su inicio; ocupa [*base, *base + *size). bufsize 0 = sin bufer */
FILE *pak_open(const char *path, long *base, long *size, int bufsize);
/* archivo suelto o, si no existe, dentro del .pak; los datos empiezan en *base */
FILE *game_open(const char *path, long *base, int bufsize);
/* recorre los archivos de una carpeta del .pak; *it empieza en 0; devuelve 0 al terminar */
int pak_list(const char *dir, u32 *it, const char **name, u32 *size);
#endif
