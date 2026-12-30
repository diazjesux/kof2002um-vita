#ifndef KOF_SHADER_CG_H
#define KOF_SHADER_CG_H
#include "shader.h"
typedef struct {
    int nin, in_usage[16], in_uidx[16], in_reg[16];   /* atributos del shader de vertices (a0..) */
    int nvc, npc;                                      /* constantes usadas */
    int samplers;                                      /* mascara de s# usados (pixeles) */
    int vs2_wr;
    int tc_samp[8];                                    /* pixeles: slot de coordenada -> sampler leido directo (-1) */
    int error;
} CgInfo;
char *cg_vertex(const Shader *s, u32 color_attr_mask, CgInfo *info);
char *cg_pixel(const Shader *s, CgInfo *info);
#endif
