"""sse_ext.py - instrucciones SSE/SSE2 extra (exe 2022, compilado con /arch:SSE2).
Escalares 'ss' en linea; empaquetadas -> funciones de rt/sse.c."""
import re


class Unsupported(Exception):
    pass


def _src32f(s):
    return 'X[%d].f[0]' % s.idx if s.kind == 'xmm' else 'RDF32(%s)' % s.addr


def _src128(s):
    """(prefijo, puntero) para la fuente de 128 bits"""
    if s.kind == 'xmm':
        return '', '&X[%d]' % s.idx
    if s.kind == 'mem':
        return 'XMM _t; memcpy(&_t,MEM+%s,16); ' % s.addr, '&_t'
    raise Unsupported('src128')


# instrucciones empaquetadas: d, s  -> sse_<mn>(&X[d], src, imm)
PACKED = set('''
addps subps mulps divps minps maxps sqrtps rcpps rsqrtps andps andnps orps xorps
cvtdq2ps cvttps2dq cvtps2dq cvtdq2pd cvtpd2ps cvtps2pd cvttpd2dq cvtpd2dq
shufps unpcklps unpckhps movlhps movhlps
paddb paddw paddd paddq psubb psubw psubd psubq paddusb paddusw psubusb psubusw paddsb paddsw psubsb psubsw
pcmpeqb pcmpeqw pcmpeqd pcmpgtb pcmpgtw pcmpgtd
pshufd pshuflw pshufhw pshufb palignr
psrldq pslldq psrlw psrld psllw pslld psraw psrad psrlq psllq
punpcklbw punpcklwd punpckldq punpcklqdq punpckhbw punpckhwd punpckhdq punpckhqdq
packuswb packsswb packssdw pmullw pmulhw pmulhuw pmuludq pmulld pmaddwd
pminub pmaxub pminsw pmaxsw pminsd pmaxsd pminud pmaxud pavgb pavgw psadbw
cmpeqps cmpltps cmpleps cmpunordps cmpneqps cmpnltps cmpnleps cmpordps
'''.split())


def sse_ext(ins, ops, wr, rd):
    mn = ins.mn
    # ---------------- escalares float
    if mn == 'movss':
        d, s = ops
        if d.kind == 'xmm' and s.kind == 'xmm':
            return 'X[%d].u[0]=X[%d].u[0];' % (d.idx, s.idx)
        if d.kind == 'xmm':
            return 'X[%d].q[1]=0; X[%d].u[1]=0; X[%d].u[0]=RD32(%s);' % (d.idx, d.idx, d.idx, s.addr)
        return 'WR32(%s,X[%d].u[0]);' % (d.addr, s.idx)
    m = re.match(r'^(add|sub|mul|div|min|max|sqrt|rcp|rsqrt)ss$', mn)
    if m:
        op = m.group(1)
        d, s = ops
        src = _src32f(s)
        dst = 'X[%d].f[0]' % d.idx
        e = {'add': '%s+%s' % (dst, src), 'sub': '%s-%s' % (dst, src), 'mul': '%s*%s' % (dst, src),
             'div': '%s/%s' % (dst, src),
             'min': '(_d<_s?_d:_s)', 'max': '(_d>_s?_d:_s)',
             'sqrt': 'sqrtf(%s)' % src, 'rcp': '1.0f/(%s)' % src, 'rsqrt': '1.0f/sqrtf(%s)' % src}[op]
        if op in ('min', 'max'):
            return '{float _d=%s,_s=%s; %s=%s;}' % (dst, src, dst, e)
        return '%s=%s;' % (dst, e)
    if mn in ('comiss', 'ucomiss'):
        d, s = ops
        return '{float a=X[%d].f[0],b=%s; if(a!=a||b!=b){ZF=PF=CF=1;}else{ZF=(a==b);PF=0;CF=(a<b);} OF=SF=0;}' % (d.idx, _src32f(s))
    if mn in ('cvttss2si', 'cvtss2si'):
        d, s = ops
        f = 'sse_f2i_t' if mn == 'cvttss2si' else 'sse_f2i_r'
        return wr(d, '%s((double)%s)' % (f, _src32f(s)))
    if mn in ('cvttsd2si', 'cvtsd2si'):
        d, s = ops
        src = 'X[%d].d[0]' % s.idx if s.kind == 'xmm' else 'RDF64(%s)' % s.addr
        f = 'sse_f2i_t' if mn == 'cvttsd2si' else 'sse_f2i_r'
        return wr(d, '%s(%s)' % (f, src))
    if mn == 'cvtsi2ss':
        d, s = ops
        return 'X[%d].f[0]=(float)(s32)%s;' % (d.idx, rd(s, 32))
    m = re.match(r'^cmp(eq|lt|le|unord|neq|nlt|nle|ord)ss$', mn)
    if m:
        c = m.group(1)
        d, s = ops
        cexp = {'eq': 'a==b', 'lt': 'a<b', 'le': 'a<=b', 'unord': '(a!=a||b!=b)', 'neq': '!(a==b)',
                'nlt': '!(a<b)', 'nle': '!(a<=b)', 'ord': '!(a!=a||b!=b)'}[c]
        return '{float a=X[%d].f[0],b=%s; X[%d].u[0]=(%s)?~0u:0;}' % (d.idx, _src32f(s), d.idx, cexp)
    # ---------------- mascaras -> registro
    if mn in ('pmovmskb', 'movmskps', 'movmskpd'):
        d, s = ops
        return wr(d, 'sse_%s(&X[%d])' % (mn, s.idx))
    if mn in ('movntdq', 'movntps', 'movntpd', 'lddqu', 'movdqa', 'movdqu'):
        d, s = ops
        if d.kind == 'xmm' and s.kind == 'xmm':
            return 'X[%d]=X[%d];' % (d.idx, s.idx)
        if d.kind == 'xmm':
            return 'memcpy(&X[%d],MEM+%s,16);' % (d.idx, s.addr)
        return 'memcpy(MEM+%s,&X[%d],16);' % (d.addr, s.idx)
    if mn == 'movnti':
        d, s = ops
        return wr(d, rd(s, 32))
    if mn == 'pinsrb':
        d, s, i = ops
        v = rd(s, 32) if s.kind != 'mem' else 'RD8(%s)' % s.addr
        return 'X[%d].b[%d]=(u8)%s;' % (d.idx, i.imm & 15, v)
    if mn in ('sfence', 'lfence', 'mfence', 'prefetcht1', 'prefetcht2', 'prefetchw', 'emms'):
        return ';'
    # ---------------- empaquetadas genericas
    if mn in PACKED:
        d = ops[0]
        if d.kind != 'xmm':
            raise Unsupported(mn + ' dst')
        imm = 0
        if len(ops) == 3:
            imm = ops[2].imm
        s = ops[1]
        if s.kind == 'imm':
            return 'sse_%s(&X[%d],0,%d);' % (mn, d.idx, s.imm)
        pre, p = _src128(s)
        return '{%ssse_%s(&X[%d],%s,%d);}' % (pre, mn, d.idx, p, imm)
    raise Unsupported(mn)
