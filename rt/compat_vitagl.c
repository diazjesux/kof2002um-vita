/* puentes entre la vitaGL de vdpm (compilada con GCC 15) y este VitaSDK (GCC 10) */
void _ZNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE7reserveEj(void *s, unsigned n);
void _ZNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE7reserveEv(void *s){ _ZNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE7reserveEj(s, 0); }
int sceSharedFbEnd(int id){ (void)id; return 0; }
