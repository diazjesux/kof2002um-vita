/* game_addr.h - direcciones fijas del .exe usadas por el runtime (GOG, 2018, sin DRM).
 * Las funciones listadas en native_fn.txt se generan como f_XXXX_x86. */
#ifndef KOF_GAME_ADDR_H
#define KOF_GAME_ADDR_H
#define A_stricmp     0x6c9378u
#define fn_stricmp    f_6c9378
#define fn_stricmp_x86 f_6c9378_x86
#define A_locale      0x1bd6484u        /* != 0: el juego cambio el locale del CRT */
#define A_xuistate    0x40ffe0u
#define fn_xuistate   f_40ffe0
#define fn_xuistate_x86 f_40ffe0_x86
#define A_memcpy      0x6c5aa0u
#define fn_memcpy     f_6c5aa0
#define fn_memcpy_x86 f_6c5aa0_x86
#define A_memcpy2     0x6c6f80u         /* este CRT trae memcpy y memmove por separado */
#define fn_memcpy2    f_6c6f80
#define fn_memcpy2_x86 f_6c6f80_x86
#define A_strstr      0x6c60f0u
#define fn_strstr     f_6c60f0
#define fn_strstr_x86 f_6c60f0_x86
#define A_movie       0x426380u
#define fn_movie      f_426380
#define fn_movie_x86  f_426380_x86
#define A_movietab    0x75a000u
#define A_movieflag   0x2d3570cu
#define fn_inputrefresh f_6c0910
#define fn_moviestop  f_426270
#define fn_actions    f_417630
#define fn_actions_x86 f_417630_x86
#define A_mode2002    0x1bf3630u
#define fn_xuilist    f_4504d0
#define fn_xuilist_x86 f_4504d0_x86
#define fn_xuifocus   f_4512a0
#define fn_xuifocus_x86 f_4512a0_x86
#define A_gfxvt       0x704bc4u         /* vtable de la pantalla GRAPHIC SETTING */
#define fn_xuishow    f_40dcd0
#define fn_xuishow_x86 f_40dcd0_x86
#define fn_xuifind    f_40f2b0
#define fn_xuifind_x86 f_40f2b0_x86
#define fn_xuicolor   f_40c920
#define fn_xuicolor_x86 f_40c920_x86
#define A_text        0x413210u         /* linea de texto; el contorno se agrupa en outline.c */
#define fn_text       f_413210
#define fn_text_x86   f_413210_x86
#define A_textout1    0x40d92fu         /* vuelta de las 8 pasadas del contorno (dos variantes) */
#define A_textout2    0x40d967u
#define A_textret     0x40da1cu         /* vuelta del texto normal */
#define A_textmain    0x1bd6e66u
#define A_textg30     0x1bd6f30u
#define A_textg34     0x1bd6f34u
#define A_pages       0x435ed0u         /* paginas de sprites 256x256: se conservan en pages.c */
#define fn_page       f_435ed0
#define fn_page_x86   f_435ed0_x86
#define A_pagetex     0xbe7a48u         /* [24] texturas de indices */
#define A_pagepal     0xbe7aa8u         /* [24] texturas de colores */
#define A_pagesrc     0x1c102a0u        /* [24] pagina que tiene cada una (0 = vacia) */
#define A_pageorder   0x75c648u         /* orden de los 256 colores */
#endif
