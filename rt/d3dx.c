/* d3dx.c - funciones matematicas de d3dx9_43.dll que usa el juego (matrices fila-mayor de D3D) */
#include "host.h"
#include "d3d9_int.h"

typedef struct { float m[16]; } M4;
static M4 rdm(u32 a){ M4 r; memcpy(r.m, MEM + a, 64); return r; }
static void wrm(u32 a, const M4 *m){ memcpy(MEM + a, m->m, 64); }
static float AF(int i){ return RDF32(R.esp + 4 + 4 * i); }
static M4 ident(void){ M4 r; memset(&r, 0, sizeof r); r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1; return r; }
static M4 mul(const M4 *a, const M4 *b){
    M4 r;
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++){
        float s = 0; for (int k = 0; k < 4; k++) s += a->m[i * 4 + k] * b->m[k * 4 + j];
        r.m[i * 4 + j] = s;
    }
    return r;
}

static void D3DXMatrixScaling(void){ M4 r = ident(); r.m[0] = AF(1); r.m[5] = AF(2); r.m[10] = AF(3); wrm(ARG(0), &r); RET(ARG(0), 4); }
static void D3DXMatrixTranslation(void){ M4 r = ident(); r.m[12] = AF(1); r.m[13] = AF(2); r.m[14] = AF(3); wrm(ARG(0), &r); RET(ARG(0), 4); }
static void D3DXMatrixRotationX(void){ float a = AF(1), c = cosf(a), s = sinf(a); M4 r = ident(); r.m[5] = c; r.m[6] = s; r.m[9] = -s; r.m[10] = c; wrm(ARG(0), &r); RET(ARG(0), 2); }
static void D3DXMatrixRotationY(void){ float a = AF(1), c = cosf(a), s = sinf(a); M4 r = ident(); r.m[0] = c; r.m[2] = -s; r.m[8] = s; r.m[10] = c; wrm(ARG(0), &r); RET(ARG(0), 2); }
static void D3DXMatrixRotationZ(void){ float a = AF(1), c = cosf(a), s = sinf(a); M4 r = ident(); r.m[0] = c; r.m[1] = s; r.m[4] = -s; r.m[5] = c; wrm(ARG(0), &r); RET(ARG(0), 2); }
static void D3DXMatrixRotationAxis(void){
    u32 v = ARG(1); float x = RDF32(v), y = RDF32(v + 4), z = RDF32(v + 8), a = AF(2);
    float l = sqrtf(x * x + y * y + z * z); if (l > 0){ x /= l; y /= l; z /= l; }
    float c = cosf(a), s = sinf(a), t = 1 - c;
    M4 r = ident();
    r.m[0] = t * x * x + c;     r.m[1] = t * x * y + s * z; r.m[2] = t * x * z - s * y;
    r.m[4] = t * x * y - s * z; r.m[5] = t * y * y + c;     r.m[6] = t * y * z + s * x;
    r.m[8] = t * x * z + s * y; r.m[9] = t * y * z - s * x; r.m[10] = t * z * z + c;
    wrm(ARG(0), &r); RET(ARG(0), 3);
}
static void D3DXMatrixMultiply(void){ M4 a = rdm(ARG(1)), b = rdm(ARG(2)); M4 r = mul(&a, &b); wrm(ARG(0), &r); RET(ARG(0), 3); }
static void D3DXMatrixTranspose(void){ M4 a = rdm(ARG(1)), r; for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) r.m[i * 4 + j] = a.m[j * 4 + i]; wrm(ARG(0), &r); RET(ARG(0), 2); }
static void D3DXMatrixInverse(void){
    M4 a = rdm(ARG(2)); float inv[16], *m = a.m;
    inv[0] = m[5]*m[10]*m[15]-m[5]*m[11]*m[14]-m[9]*m[6]*m[15]+m[9]*m[7]*m[14]+m[13]*m[6]*m[11]-m[13]*m[7]*m[10];
    inv[4] = -m[4]*m[10]*m[15]+m[4]*m[11]*m[14]+m[8]*m[6]*m[15]-m[8]*m[7]*m[14]-m[12]*m[6]*m[11]+m[12]*m[7]*m[10];
    inv[8] = m[4]*m[9]*m[15]-m[4]*m[11]*m[13]-m[8]*m[5]*m[15]+m[8]*m[7]*m[13]+m[12]*m[5]*m[11]-m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14]+m[4]*m[10]*m[13]+m[8]*m[5]*m[14]-m[8]*m[6]*m[13]-m[12]*m[5]*m[10]+m[12]*m[6]*m[9];
    inv[1] = -m[1]*m[10]*m[15]+m[1]*m[11]*m[14]+m[9]*m[2]*m[15]-m[9]*m[3]*m[14]-m[13]*m[2]*m[11]+m[13]*m[3]*m[10];
    inv[5] = m[0]*m[10]*m[15]-m[0]*m[11]*m[14]-m[8]*m[2]*m[15]+m[8]*m[3]*m[14]+m[12]*m[2]*m[11]-m[12]*m[3]*m[10];
    inv[9] = -m[0]*m[9]*m[15]+m[0]*m[11]*m[13]+m[8]*m[1]*m[15]-m[8]*m[3]*m[13]-m[12]*m[1]*m[11]+m[12]*m[3]*m[9];
    inv[13] = m[0]*m[9]*m[14]-m[0]*m[10]*m[13]-m[8]*m[1]*m[14]+m[8]*m[2]*m[13]+m[12]*m[1]*m[10]-m[12]*m[2]*m[9];
    inv[2] = m[1]*m[6]*m[15]-m[1]*m[7]*m[14]-m[5]*m[2]*m[15]+m[5]*m[3]*m[14]+m[13]*m[2]*m[7]-m[13]*m[3]*m[6];
    inv[6] = -m[0]*m[6]*m[15]+m[0]*m[7]*m[14]+m[4]*m[2]*m[15]-m[4]*m[3]*m[14]-m[12]*m[2]*m[7]+m[12]*m[3]*m[6];
    inv[10] = m[0]*m[5]*m[15]-m[0]*m[7]*m[13]-m[4]*m[1]*m[15]+m[4]*m[3]*m[13]+m[12]*m[1]*m[7]-m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14]+m[0]*m[6]*m[13]+m[4]*m[1]*m[14]-m[4]*m[2]*m[13]-m[12]*m[1]*m[6]+m[12]*m[2]*m[5];
    inv[3] = -m[1]*m[6]*m[11]+m[1]*m[7]*m[10]+m[5]*m[2]*m[11]-m[5]*m[3]*m[10]-m[9]*m[2]*m[7]+m[9]*m[3]*m[6];
    inv[7] = m[0]*m[6]*m[11]-m[0]*m[7]*m[10]-m[4]*m[2]*m[11]+m[4]*m[3]*m[10]+m[8]*m[2]*m[7]-m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11]+m[0]*m[7]*m[9]+m[4]*m[1]*m[11]-m[4]*m[3]*m[9]-m[8]*m[1]*m[7]+m[8]*m[3]*m[5];
    inv[15] = m[0]*m[5]*m[10]-m[0]*m[6]*m[9]-m[4]*m[1]*m[10]+m[4]*m[2]*m[9]+m[8]*m[1]*m[6]-m[8]*m[2]*m[5];
    float det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (ARG(1)) WRF32(ARG(1), det);
    if (det == 0) RET(0, 3);
    M4 r; for (int i = 0; i < 16; i++) r.m[i] = inv[i] / det;
    wrm(ARG(0), &r); RET(ARG(0), 3);
}
static void lookat(int rh){
    u32 pe = ARG(1), pa = ARG(2), pu = ARG(3);
    float e[3], a[3], u[3], z[3], x[3], y[3];
    for (int i = 0; i < 3; i++){ e[i] = RDF32(pe + 4 * i); a[i] = RDF32(pa + 4 * i); u[i] = RDF32(pu + 4 * i); }
    for (int i = 0; i < 3; i++) z[i] = rh ? e[i] - a[i] : a[i] - e[i];
    float l = sqrtf(z[0] * z[0] + z[1] * z[1] + z[2] * z[2]); for (int i = 0; i < 3; i++) z[i] /= l;
    x[0] = u[1] * z[2] - u[2] * z[1]; x[1] = u[2] * z[0] - u[0] * z[2]; x[2] = u[0] * z[1] - u[1] * z[0];
    l = sqrtf(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]); for (int i = 0; i < 3; i++) x[i] /= l;
    y[0] = z[1] * x[2] - z[2] * x[1]; y[1] = z[2] * x[0] - z[0] * x[2]; y[2] = z[0] * x[1] - z[1] * x[0];
    M4 r = ident();
    for (int i = 0; i < 3; i++){ r.m[i * 4 + 0] = x[i]; r.m[i * 4 + 1] = y[i]; r.m[i * 4 + 2] = z[i]; }
    r.m[12] = -(x[0] * e[0] + x[1] * e[1] + x[2] * e[2]);
    r.m[13] = -(y[0] * e[0] + y[1] * e[1] + y[2] * e[2]);
    r.m[14] = -(z[0] * e[0] + z[1] * e[1] + z[2] * e[2]);
    wrm(ARG(0), &r);
}
static void D3DXMatrixLookAtRH(void){ lookat(1); RET(ARG(0), 4); }
static void D3DXMatrixLookAtLH(void){ lookat(0); RET(ARG(0), 4); }
static void persp(int rh){
    float fovy = AF(1), aspect = AF(2), zn = AF(3), zf = AF(4);
    float ys = 1.0f / tanf(fovy / 2), xs = ys / aspect;
    M4 r; memset(&r, 0, sizeof r);
    r.m[0] = xs; r.m[5] = ys;
    if (rh){ r.m[10] = zf / (zn - zf); r.m[11] = -1; r.m[14] = zn * zf / (zn - zf); }
    else   { r.m[10] = zf / (zf - zn); r.m[11] = 1;  r.m[14] = -zn * zf / (zf - zn); }
    wrm(ARG(0), &r);
}
static void D3DXMatrixPerspectiveFovRH(void){ persp(1); RET(ARG(0), 5); }
static void D3DXMatrixPerspectiveFovLH(void){ persp(0); RET(ARG(0), 5); }
static void D3DXVec4Transform(void){
    u32 pv = ARG(1); M4 m = rdm(ARG(2)); float v[4], o[4];
    for (int i = 0; i < 4; i++) v[i] = RDF32(pv + 4 * i);
    for (int j = 0; j < 4; j++) o[j] = v[0] * m.m[j] + v[1] * m.m[4 + j] + v[2] * m.m[8 + j] + v[3] * m.m[12 + j];
    for (int i = 0; i < 4; i++) WRF32(ARG(0) + 4 * i, o[i]);
    RET(ARG(0), 3);
}
static void D3DXVec3TransformCoord(void){
    u32 pv = ARG(1); M4 m = rdm(ARG(2)); float v[4] = { RDF32(pv), RDF32(pv + 4), RDF32(pv + 8), 1 }, o[4];
    for (int j = 0; j < 4; j++) o[j] = v[0] * m.m[j] + v[1] * m.m[4 + j] + v[2] * m.m[8 + j] + v[3] * m.m[12 + j];
    float w = o[3] != 0 ? o[3] : 1;
    for (int i = 0; i < 3; i++) WRF32(ARG(0) + 4 * i, o[i] / w);
    RET(ARG(0), 3);
}
static void D3DXCreateTexture(void){
    D3DObj *t = create_texture(ARG(1), ARG(2), ARG(3), ARG(4), ARG(5), ARG(6));
    extern int D3D_LOG;
    if (D3D_LOG) host_log("  [d3d] D3DXCreateTexture %ux%u lv=%u fmt=%u usage=%x\n", ARG(1), ARG(2), ARG(3), ARG(5), ARG(4));
    WR32(ARG(7), t->guest);
    RET(0, 8);
}

#define D(fn) { "d3dx9_43.dll!" #fn, fn }
const struct { const char *name; gfn fn; } TABLE3[] = {
    D(D3DXMatrixScaling), D(D3DXMatrixTranslation), D(D3DXMatrixRotationX), D(D3DXMatrixRotationY), D(D3DXMatrixRotationZ),
    D(D3DXMatrixRotationAxis), D(D3DXMatrixMultiply), D(D3DXMatrixTranspose), D(D3DXMatrixInverse), D(D3DXMatrixLookAtRH),
    D(D3DXMatrixLookAtLH), D(D3DXMatrixPerspectiveFovRH), D(D3DXMatrixPerspectiveFovLH), D(D3DXVec4Transform),
    D(D3DXVec3TransformCoord), D(D3DXCreateTexture),
};
const int TABLE3_N = sizeof TABLE3 / sizeof TABLE3[0];
