/* plat.h - lo que cambia entre PC (pruebas) y PS Vita */
#ifndef KOF_PLAT_H
#define KOF_PLAT_H
#include "rt.h"

u8  *plat_guest_alloc(u32 *size);              /* reserva el espacio del juego; puede achicar *size */
u64  plat_time_us(void);
void plat_sleep_us(u32 us);
void plat_yield(void);
void plat_present(const u8 *argb, u32 w, u32 h, u32 pitch);   /* muestra el cuadro (formato X8R8G8B8) */
u16  plat_pad(s16 *lx, s16 *ly);               /* botones en formato XInput */
const char *plat_game_dir(void);
int  plat_fs_case_insensitive(void);
void plat_init_log(void);
int  plat_mode2002(void);      /* 1 = KOF 2002 original (escondido en el UM) */
void plat_gfx_init(void);                      /* inicia la GPU antes de reservar la memoria del juego */
#endif
