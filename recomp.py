#!/usr/bin/env python3
"""recomp.py - recompilador estatico x86 (PE32) -> C para KOF 2002 UM.

Uso: python3 recomp.py in/kof.exe out/
Genera: out/funcs.h, out/code_NNN.c, out/functable.c, out/imports.c, out/report.txt
NATIVE_FN = {0x6d0724, 0x6ac300, 0x6ce2a0, 0x6d1990, 0x6b5f30, 0x676460, 0x6b3270, 0x6b2280, 0x6aae30, 0x6abc20, 0x6a9fe0}   # versiones nativas en rt/fast.c
"""
import re, sys, os, struct, subprocess, collections, bisect
TAG = os.environ.get('RECOMP_TAG', '')          # modulo extra (p. ej. 'enh' para enhance.dll)
SUF = ('_' + TAG) if TAG else ''
_HERE = os.path.dirname(os.path.abspath(__file__))
_NF = os.path.join(_HERE, 'native_fn%s.txt' % SUF)
NATIVE_FN = set(int(l.split()[0], 16) for l in open(_NF) if l.strip() and not l.startswith('#')) if os.path.exists(_NF) else set()

EXE = sys.argv[1]
OUT = sys.argv[2]
os.makedirs(OUT, exist_ok=True)
DATA = open(EXE, 'rb').read()

# ------------------------------------------------------------------ PE
pe = struct.unpack_from('<I', DATA, 0x3c)[0]
nsec = struct.unpack_from('<H', DATA, pe + 6)[0]
opt = pe + 24
ENTRY_RVA = struct.unpack_from('<I', DATA, opt + 16)[0]
BASE = struct.unpack_from('<I', DATA, opt + 28)[0]
ENTRY = BASE + ENTRY_RVA
so = opt + struct.unpack_from('<H', DATA, pe + 20)[0]
SECTIONS = []
for i in range(nsec):
    o = so + 40 * i
    name = DATA[o:o + 8].rstrip(b'\0').decode()
    vs, va, rs, ro = struct.unpack_from('<IIII', DATA, o + 8)
    SECTIONS.append((name, BASE + va, vs, ro, rs))
TEXT = [s for s in SECTIONS if s[0] == '.text'][0]
TEXT_LO, TEXT_HI = TEXT[1], TEXT[1] + TEXT[2]


def va2off(va):
    for name, sva, vs, ro, rs in SECTIONS:
        if sva <= va < sva + rs:
            return ro + va - sva
    return None


def rd32(va):
    o = va2off(va)
    if o is None or o + 4 > len(DATA):
        return None
    return struct.unpack_from('<I', DATA, o)[0]


def rd8(va):
    o = va2off(va)
    return None if o is None else DATA[o]


# imports: IAT va -> "dll!func"
IMPORTS = {}
imp_rva = struct.unpack_from('<I', DATA, opt + 104)[0]
p = BASE + imp_rva
while True:
    ilt, ts, fc, name_rva, iat = [rd32(p + 4 * k) for k in range(5)]
    if not name_rva:
        break
    o = va2off(BASE + name_rva)
    dll = DATA[o:DATA.index(b'\0', o)].decode()
    t = BASE + (ilt or iat)
    slot = BASE + iat
    while True:
        e = rd32(t)
        if not e:
            break
        if e & 0x80000000:
            fn = 'ord%d' % (e & 0xffff)
        else:
            o = va2off(BASE + e + 2)
            fn = DATA[o:DATA.index(b'\0', o)].decode()
        IMPORTS[slot] = dll + '!' + fn
        t += 4
        slot += 4
    p += 20

# ------------------------------------------------------------------ desensamblado
LINE = re.compile(r'^\s*([0-9a-f]+):\t(.*)$')
PREFIXES = {'bnd', 'notrack', 'rep', 'repz', 'repnz', 'repe', 'repne', 'lock', 'data16', 'addr16'}


class Ins:
    __slots__ = ('addr', 'mn', 'prefix', 'ops', 'text', 'length')


def split_ops(s):
    out, depth, cur = [], 0, ''
    for ch in s:
        if ch == '[':
            depth += 1
        elif ch == ']':
            depth -= 1
        if ch == ',' and depth == 0:
            out.append(cur.strip())
            cur = ''
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def parse_lines(lines):
    res = []
    for line in lines:
        m = LINE.match(line)
        if not m:
            continue
        txt = m.group(2).strip()
        ins = Ins()
        ins.addr = int(m.group(1), 16)
        ins.text = txt
        ins.prefix = ''
        toks = txt.split(None, 1)
        if not toks:
            continue
        while toks[0] in PREFIXES and len(toks) > 1:
            if toks[0] not in ('bnd', 'notrack') and not (toks[0] == 'data16' and ins.prefix == 'data16'):
                ins.prefix = toks[0]
            toks = toks[1].split(None, 1)
        ins.mn = toks[0]
        ins.ops = split_ops(toks[1]) if len(toks) > 1 else []
        ins.length = None
        res.append(ins)
    for a, b in zip(res, res[1:]):
        a.length = b.addr - a.addr
    return res


def objdump(start=None, stop=None):
    cmd = ['objdump', '-d', '-M', 'intel', '--no-show-raw-insn', '-j', '.text']
    if start is not None:
        cmd += ['--start-address=0x%x' % start, '--stop-address=0x%x' % stop]
    cmd.append(EXE)
    return subprocess.run(cmd, capture_output=True, text=True).stdout.splitlines()


print('desensamblando...')
DB = {}
for ins in parse_lines(objdump()):
    if ins.length:
        DB[ins.addr] = ins
LINEAR = sorted(DB)
redecodes = 0


def decode(a):
    global redecodes
    ins = DB.get(a)
    if ins is not None:
        return ins
    if not (TEXT_LO <= a < TEXT_HI):
        return None
    redecodes += 1
    for i in parse_lines(objdump(a, min(a + 0x200, TEXT_HI))):
        if i.length and i.addr not in DB:
            DB[i.addr] = i
    return DB.get(a)


# ------------------------------------------------------------------ semillas
def is_text(v):
    return v is not None and TEXT_LO <= v < TEXT_HI


HEX = re.compile(r'^0x([0-9a-f]+)$')


def direct_target(op):
    m = HEX.match(op)
    return int(m.group(1), 16) if m else None


STRONG = {ENTRY}
for a in LINEAR:
    ins = DB[a]
    if ins.mn == 'call' and ins.ops:
        t = direct_target(ins.ops[0])
        if is_text(t):
            STRONG.add(t)


def plausible_start(v):
    """direccion a la que no se llega 'cayendo' desde la instruccion anterior"""
    if v not in DB:
        return False
    if rd8(v - 1) == 0xCC:
        return True
    i = bisect.bisect_left(LINEAR, v)
    if i == 0:
        return True
    k = i - 1
    while k >= 0:
        prev = DB[LINEAR[k]]
        if prev.addr + prev.length != (DB[LINEAR[k + 1]].addr if k + 1 < len(LINEAR) else v):
            return False
        # relleno entre funciones (MSVC alinea con lea r,[r+0] / nop / int3)
        if prev.mn == 'nop' or prev.mn == 'int3' or (prev.mn == 'lea' and re.match(r'^(\w+),\[\1\+(0x)?0\]$', ''.join(prev.ops).replace(' ', '')) is not None) \
           or (prev.mn == 'lea' and len(prev.ops) == 2 and prev.ops[1].replace(' ', '') in ('[%s+0x0]' % prev.ops[0], '[%s+eiz*1+0x0]' % prev.ops[0], '[%s]' % prev.ops[0])) \
           or (prev.mn == 'mov' and len(prev.ops) == 2 and prev.ops[0] == prev.ops[1]) or (prev.mn == 'xchg' and prev.ops == ['ax', 'ax']):
            if prev.mn == 'int3':
                return True
            k -= 1
            continue
        return prev.mn in ('ret', 'jmp', 'int3')
    return True


JTARGETS = set()
for a in LINEAR:
    ins = DB[a]
    if ins.mn.startswith('j') or ins.mn.startswith('loop'):
        if ins.ops:
            t = direct_target(ins.ops[0])
            if t is not None:
                JTARGETS.add(t)


def after_ret(v):
    i = bisect.bisect_left(LINEAR, v)
    if i == 0 or v not in DB:
        return False
    prev = DB[LINEAR[i - 1]]
    return prev.addr + prev.length == v and prev.mn in ('ret', 'int3')


def good_seed(v):
    if not is_text(v):
        return False
    if v not in DB:
        b = rd8(v - 1)
        if b in (0xC3, 0xCC) or is_text(rd32(v - 4)):
            return decode(v) is not None
        return False
    if not plausible_start(v):
        return False
    if v % 16 == 0:
        return True
    return after_ret(v) and v not in JTARGETS


WEAK = set()
_ES = os.path.join(_HERE, 'extra_seeds%s.txt' % SUF)
if os.path.exists(_ES):
    for l in open(_ES):
        l = l.split('#')[0].strip()
        if l:
            STRONG.add(int(l, 16))
for name, sva, vs, ro, rs in SECTIONS:
    if name in ('.rdata', '.data'):
        for off in range(0, min(vs, rs) - 3, 4):
            v = struct.unpack_from('<I', DATA, ro + off)[0]
            if good_seed(v):
                WEAK.add(v)
            elif is_text(v) and v in DB and plausible_start(v) and off >= 4 and off + 8 <= min(vs, rs):
                # tabla de punteros a codigo (p. ej. despachos de la libreria matematica x87)
                a = struct.unpack_from('<I', DATA, ro + off - 4)[0]
                b = struct.unpack_from('<I', DATA, ro + off + 4)[0]
                if is_text(a) or is_text(b):
                    WEAK.add(v)
# tablas empaquetadas (sin alinear) de 3+ punteros seguidos a codigo
for name, sva, vs, ro, rs in SECTIONS:
    if name in ('.rdata', '.data'):
        n = min(vs, rs)
        for off in range(0, n - 12):
            if off % 4 == 0:
                continue
            v0, v1, v2 = struct.unpack_from('<III', DATA, ro + off)
            if is_text(v0) and is_text(v1) and is_text(v2):
                for v in (v0, v1, v2):
                    if v in DB and plausible_start(v):
                        WEAK.add(v)
for a in LINEAR:
    for o in DB[a].ops:
        for h in re.findall(r'0x([0-9a-f]{6,8})', o):
            v = int(h, 16)
            if good_seed(v):
                WEAK.add(v)
WEAK -= STRONG
BOUND = STRONG | WEAK
print('semillas: %d fuertes (call directo), %d debiles (punteros en datos)' % (len(STRONG), len(WEAK)))

# ------------------------------------------------------------------ operandos
R32 = ['eax', 'ecx', 'edx', 'ebx', 'esp', 'ebp', 'esi', 'edi']
R16 = {'ax': 'eax', 'cx': 'ecx', 'dx': 'edx', 'bx': 'ebx', 'sp': 'esp', 'bp': 'ebp', 'si': 'esi', 'di': 'edi'}
R8L = {'al': 'eax', 'cl': 'ecx', 'dl': 'edx', 'bl': 'ebx'}
R8H = {'ah': 'eax', 'ch': 'ecx', 'dh': 'edx', 'bh': 'ebx'}
SIZES = {'BYTE': 8, 'WORD': 16, 'DWORD': 32, 'QWORD': 64, 'TBYTE': 80, 'XMMWORD': 128,
         'FWORD': 48, 'MMWORD': 64}
SEGS = {'es', 'cs', 'ss', 'ds', 'fs', 'gs'}
UT = {8: 'u8', 16: 'u16', 32: 'u32', 64: 'u64'}
STY = {8: 's8', 16: 's16', 32: 's32', 64: 's64'}
MASK = {8: 0xff, 16: 0xffff, 32: 0xffffffff}


class Unsupported(Exception):
    pass


class Op:
    __slots__ = ('kind', 'size', 'reg', 'addr', 'imm', 'idx')

    def __init__(self, kind, size=None):
        self.kind = kind
        self.size = size
        self.reg = self.addr = self.imm = self.idx = None


def parse_addr(s):
    seg = None
    m = re.match(r'^([a-z]s):(.*)$', s)
    if m:
        seg, s = m.group(1), m.group(2)
    if s.startswith('['):
        inner = s[1:-1]
        terms = re.findall(r'([+-]?)([^+-]+)', inner)
        parts = []
        for sign, t in terms:
            t = t.strip()
            if '*' in t:
                r, sc = t.split('*')
                if r not in R32:
                    raise Unsupported('addr ' + s)
                parts.append(('-' if sign == '-' else '+') + '%s*%s' % (r, sc))
            elif t in R32:
                parts.append(('-' if sign == '-' else '+') + t)
            elif HEX.match(t):
                parts.append(('-' if sign == '-' else '+') + t + 'u')
            else:
                raise Unsupported('addr ' + s)
        e = ''.join(parts).lstrip('+')
    elif HEX.match(s):
        e = s + 'u'
    else:
        raise Unsupported('addr ' + s)
    if seg == 'fs':
        e = 'FS_BASE+' + e
    elif seg == 'gs':
        raise Unsupported('gs')
    return '(u32)(' + e + ')'


def parse_op(s):
    s = s.strip()
    if s == 'st':
        o = Op('st', 80); o.idx = 0; return o
    m = re.match(r'^st\((\d)\)$', s)
    if m:
        o = Op('st', 80); o.idx = int(m.group(1)); return o
    m = re.match(r'^xmm(\d)$', s)
    if m:
        o = Op('xmm', 128); o.idx = int(m.group(1)); return o
    if re.match(r'^mm\d$', s):
        raise Unsupported('mmx')
    if s in R32:
        o = Op('reg', 32); o.reg = s; return o
    if s in R16:
        o = Op('reg', 16); o.reg = s; return o
    if s in R8L or s in R8H:
        o = Op('reg', 8); o.reg = s; return o
    if s in SEGS:
        raise Unsupported('segreg')
    m = re.match(r'^(\w+) PTR (.*)$', s)
    if m:
        o = Op('mem', SIZES[m.group(1)])
        o.addr = parse_addr(m.group(2))
        return o
    if HEX.match(s):
        o = Op('imm'); o.imm = int(s, 16); return o
    if re.match(r'^\d+$', s):
        o = Op('imm'); o.imm = int(s); return o
    if s.startswith('[') or re.match(r'^[a-z]s:', s):
        o = Op('mem', None); o.addr = parse_addr(s); return o
    raise Unsupported('op ' + s)


def rd(o, size=None):
    size = size or o.size
    if o.kind == 'reg':
        r = o.reg
        if r in R32: return r
        if r in R16: return '(u16)' + R16[r]
        if r in R8L: return '(u8)' + R8L[r]
        if r in R8H: return '(u8)(%s>>8)' % R8H[r]
    if o.kind == 'imm':
        return '0x%xu' % (o.imm & MASK.get(size, 0xffffffff))
    if o.kind == 'mem':
        if size in (8, 16, 32, 64):
            return 'RD%d(%s)' % (size, o.addr)
    raise Unsupported('rd')


def wr(o, v):
    if o.kind == 'reg':
        r = o.reg
        if r in R32: return '%s=(u32)(%s);' % (r, v)
        if r in R16: R = R16[r]; return '%s=(%s&0xffff0000u)|(u16)(%s);' % (R, R, v)
        if r in R8L: R = R8L[r]; return '%s=(%s&0xffffff00u)|(u8)(%s);' % (R, R, v)
        if r in R8H: R = R8H[r]; return '%s=(%s&0xffff00ffu)|((u32)(u8)(%s)<<8);' % (R, R, v)
    if o.kind == 'mem' and o.size in (8, 16, 32, 64):
        return 'WR%d(%s,(%s)(%s));' % (o.size, o.addr, UT[o.size], v)
    raise Unsupported('wr')


def opsize(ops):
    for o in ops:
        if o.kind in ('reg', 'mem') and o.size:
            return o.size
    raise Unsupported('size')


def fix_sizes(ops):
    sz = None
    for o in ops:
        if o.kind in ('reg',) or (o.kind == 'mem' and o.size):
            sz = o.size
            break
    for o in ops:
        if o.kind == 'mem' and o.size is None:
            o.size = sz
        if o.kind == 'imm':
            o.size = sz
    return sz


COND = {
    'o': 'OF', 'no': '!OF', 'b': 'CF', 'c': 'CF', 'nae': 'CF', 'ae': '!CF', 'nb': '!CF', 'nc': '!CF',
    'e': 'ZF', 'z': 'ZF', 'ne': '!ZF', 'nz': '!ZF', 'be': '(CF|ZF)', 'na': '(CF|ZF)',
    'a': '(!CF&&!ZF)', 'nbe': '(!CF&&!ZF)', 's': 'SF', 'ns': '!SF', 'p': 'PF', 'pe': 'PF',
    'np': '!PF', 'po': '!PF', 'l': '(SF!=OF)', 'nge': '(SF!=OF)', 'ge': '(SF==OF)', 'nl': '(SF==OF)',
    'le': '(ZF||SF!=OF)', 'ng': '(ZF||SF!=OF)', 'g': '(!ZF&&SF==OF)', 'nle': '(!ZF&&SF==OF)',
}


def szp(sz):
    return 'ZF=(r==0); SF=(r>>%d)&1; PF=PAR(r);' % (sz - 1)


# ------------------------------------------------------------------ semantica
def alu(mn, ops):
    sz = fix_sizes(ops)
    d, s = ops
    t = UT[sz]
    a, b = rd(d), rd(s)
    top = sz - 1
    if mn == 'add':
        return '{%s a=%s,b=%s,r=a+b; CF=r<a; OF=(((a^r)&(b^r))>>%d)&1; %s %s}' % (t, a, b, top, szp(sz), wr(d, 'r'))
    if mn in ('sub', 'cmp'):
        w = '' if mn == 'cmp' else wr(d, 'r')
        return '{%s a=%s,b=%s,r=a-b; CF=a<b; OF=(((a^b)&(a^r))>>%d)&1; %s %s}' % (t, a, b, top, szp(sz), w)
    if mn == 'adc':
        return '{%s a=%s,b=%s; u64 w=(u64)a+b+CF; %s r=(%s)w; CF=(w>>%d)&1; OF=(((a^r)&(b^r))>>%d)&1; %s %s}' % (
            t, a, b, t, t, sz, top, szp(sz), wr(d, 'r'))
    if mn == 'sbb':
        return '{%s a=%s,b=%s; %s r=(%s)(a-b-CF); CF=((u64)b+CF)>a; OF=(((a^b)&(a^r))>>%d)&1; %s %s}' % (
            t, a, b, t, t, top, szp(sz), wr(d, 'r'))
    if mn in ('and', 'or', 'xor', 'test'):
        c = {'and': '&', 'or': '|', 'xor': '^', 'test': '&'}[mn]
        w = '' if mn == 'test' else wr(d, 'r')
        if mn == 'xor' and d.kind == 'reg' and s.kind == 'reg' and d.reg == s.reg:
            return '{%s r=0; CF=0; OF=0; ZF=1; SF=0; PF=1; %s}' % (t, w)
        return '{%s r=%s%s%s; CF=0; OF=0; %s %s}' % (t, a, c, b, szp(sz), w)
    raise Unsupported(mn)


def shift(mn, ops):
    d = ops[0]
    sz = d.size if d.kind == 'mem' else fix_sizes([d])
    if d.kind == 'mem' and d.size is None:
        raise Unsupported('shift size')
    if len(ops) == 1:
        cnt = '1u'
        static = 1
    elif ops[1].kind == 'imm':
        static = ops[1].imm & 31
        cnt = '%du' % static
    else:
        cnt = '(ecx&31)'
        static = None
    if static == 0:
        return ';'
    t, st = UT[sz], STY[sz]
    a = rd(d)
    top = sz - 1
    if mn in ('shl', 'sal'):
        body = '%s r=(%s)((u32)a<<c); CF=(c<=%d)?(((u32)a>>(%d-c))&1):0; OF=((r>>%d)&1)^CF; %s' % (t, t, sz, sz, top, szp(sz))
    elif mn == 'shr':
        body = '%s r=(%s)((u32)a>>c); CF=((u32)a>>(c-1))&1; OF=(a>>%d)&1; %s' % (t, t, top, szp(sz))
    elif mn == 'sar':
        body = '%s r=(%s)((s32)(%s)a>>c); CF=((s32)(%s)a>>(c-1))&1; OF=0; %s' % (t, t, st, st, szp(sz))
    elif mn in ('rol', 'ror'):
        if mn == 'rol':
            body = 'u32 k=c%%%d; %s r=(%s)(k?(((u32)a<<k)|((u32)a>>(%d-k))):a); CF=r&1; OF=((r>>%d)&1)^CF;' % (sz, t, t, sz, top)
        else:
            body = 'u32 k=c%%%d; %s r=(%s)(k?(((u32)a>>k)|((u32)a<<(%d-k))):a); CF=(r>>%d)&1; OF=((r>>%d)^(r>>%d))&1;' % (sz, t, t, sz, top, top, top - 1)
    elif mn in ('rcl', 'rcr'):
        if mn == 'rcl':
            body = '%s r=a; for(u32 k=0;k<c%%%d;k++){u32 nc=(r>>%d)&1; r=(%s)((r<<1)|CF); CF=nc;} OF=((r>>%d)&1)^CF;' % (t, sz + 1, top, t, top)
        else:
            body = '%s r=a; for(u32 k=0;k<c%%%d;k++){u32 nc=r&1; r=(%s)((r>>1)|((u32)CF<<%d)); CF=nc;} OF=0;' % (t, sz + 1, t, top)
    else:
        raise Unsupported(mn)
    code = '{%s a=%s; u32 c=%s; %s %s}' % (t, a, cnt, body, wr(d, 'r'))
    if static is None:
        code = 'if(ecx&31)' + code
    return code


def emit_ins(ins, ctx):
    """devuelve codigo C para una instruccion que NO es de control de flujo"""
    mn, pfx = ins.mn, ins.prefix
    nxt = ins.addr + ins.length
    if pfx in ('lock', 'data16', 'addr16') and mn not in ('nop', 'mov','cmpxchg', 'xadd', 'xchg', 'inc', 'dec', 'add', 'sub', 'or', 'and'):
        raise Unsupported('prefix ' + pfx)
    if pfx in ('rep', 'repz', 'repe', 'repnz', 'repne') and mn not in ('movs', 'stos', 'lods', 'cmps', 'scas', 'ret'):
        raise Unsupported('rep ' + mn)
    ops = [parse_op(o) for o in ins.ops if not (mn == 'mov' and o in SEGS)]

    if mn in ('nop', 'fwait', 'wait', 'fnclex', 'fclex', 'prefetchnta', 'prefetcht0', 'pause'):
        return ';'
    if mn == 'mov' and len(ins.ops) == 2 and ins.ops[1] in SEGS:
        d = parse_op(ins.ops[0]) if ins.ops[0] not in SEGS else None
        if d is None: return ';'
        if d.size is None: d.size = 16
        return wr(d, {'cs': '0x23', 'ss': '0x2b', 'ds': '0x2b', 'es': '0x2b', 'fs': '0x53', 'gs': '0x2b'}[ins.ops[1]])
    if mn == 'mov' and len(ins.ops) == 2 and ins.ops[0] in SEGS:
        return ';'
    if mn == 'mov':
        fix_sizes(ops)
        return wr(ops[0], rd(ops[1]))
    if mn in ('movzx', 'movsx'):
        d, s = ops
        if s.kind == 'mem' and s.size is None:
            raise Unsupported('movx size')
        v = rd(s)
        if mn == 'movsx':
            v = '(%s)(%s)(%s)' % (UT[d.size], STY[s.size], v)
        return wr(d, v)
    if mn == 'lea':
        return wr(ops[0], ops[1].addr)
    if mn in ('add', 'sub', 'cmp', 'adc', 'sbb', 'and', 'or', 'xor', 'test'):
        return alu(mn, ops)
    if mn in ('inc', 'dec'):
        d = ops[0]
        sz = d.size
        if sz is None:
            raise Unsupported('incdec size')
        t = UT[sz]
        if mn == 'inc':
            return '{%s r=(%s)(%s+1); OF=(r==0x%x); %s %s}' % (t, t, rd(d), 1 << (sz - 1), szp(sz), wr(d, 'r'))
        return '{%s r=(%s)(%s-1); OF=(r==0x%x); %s %s}' % (t, t, rd(d), (1 << (sz - 1)) - 1, szp(sz), wr(d, 'r'))
    if mn == 'neg':
        d = ops[0]; sz = d.size; t = UT[sz]
        return '{%s a=%s; %s r=(%s)(0-a); CF=a!=0; OF=(a==0x%x); %s %s}' % (t, rd(d), t, t, 1 << (sz - 1), szp(sz), wr(d, 'r'))
    if mn == 'not':
        d = ops[0]
        return wr(d, '~%s' % rd(d))
    if mn in ('shl', 'sal', 'shr', 'sar', 'rol', 'ror', 'rcl', 'rcr'):
        return shift(mn, ops)
    if mn in ('shld', 'shrd'):
        d, s = ops[0], ops[1]
        cnt = ('%du' % (ops[2].imm & 31)) if ops[2].kind == 'imm' else '(ecx&31)'
        if mn == 'shld':
            body = 'r=(u32)((((u64)a<<32)|b)<<c>>32); CF=(a>>(32-c))&1;'
        else:
            body = 'r=(u32)((((u64)b<<32)|a)>>c); CF=(a>>(c-1))&1;'
        return '{u32 a=%s,b=%s,c=%s,r; if(c){%s %s %s}}' % (rd(d), rd(s), cnt, body, szp(32), wr(d, 'r'))
    if mn == 'push':
        o = ops[0]
        if o.kind == 'imm':
            return 'esp-=4; WR32(esp,0x%xu);' % (o.imm & 0xffffffff)
        if o.size == 16:
            return '{u16 v=%s; esp-=2; WR16(esp,v);}' % rd(o)
        return '{u32 v=%s; esp-=4; WR32(esp,v);}' % rd(o, 32)
    if mn == 'pop':
        o = ops[0]
        if o.size == 16:
            return '{u16 v=RD16(esp); esp+=2; %s}' % wr(o, 'v')
        if o.kind == 'reg' and o.reg == 'esp':
            return 'esp=RD32(esp);'
        return '{u32 v=RD32(esp); esp+=4; %s}' % wr(o, 'v')
    if mn == 'pusha':
        return '{u32 t=esp; esp-=32; WR32(esp+28,eax);WR32(esp+24,ecx);WR32(esp+20,edx);WR32(esp+16,ebx);WR32(esp+12,t);WR32(esp+8,ebp);WR32(esp+4,esi);WR32(esp,edi);}'
    if mn == 'popa':
        return '{edi=RD32(esp);esi=RD32(esp+4);ebp=RD32(esp+8);ebx=RD32(esp+16);edx=RD32(esp+20);ecx=RD32(esp+24);eax=RD32(esp+28);esp+=32;}'
    if mn == 'pushf':
        return 'esp-=4; WR32(esp, 2|CF|(PF<<2)|(ZF<<6)|(SF<<7)|(R.DF<<10)|(OF<<11));'
    if mn == 'popf':
        return '{u32 f=RD32(esp); esp+=4; CF=f&1; PF=(f>>2)&1; ZF=(f>>6)&1; SF=(f>>7)&1; R.DF=(f>>10)&1; OF=(f>>11)&1;}'
    if mn == 'lahf':
        return 'eax=(eax&0xffff00ffu)|((u32)(2|CF|(PF<<2)|(ZF<<6)|(SF<<7))<<8);'
    if mn == 'sahf':
        return '{u32 f=(eax>>8)&0xff; CF=f&1; PF=(f>>2)&1; ZF=(f>>6)&1; SF=(f>>7)&1;}'
    if mn == 'leave':
        return 'esp=ebp; ebp=RD32(esp); esp+=4;'
    if mn == 'enter':
        if ops[1].imm != 0:
            raise Unsupported('enter nivel')
        return 'esp-=4; WR32(esp,ebp); ebp=esp; esp-=0x%xu;' % ops[0].imm
    if mn == 'xchg':
        fix_sizes(ops)
        a, b = ops
        t = UT[a.size]
        return '{%s x=%s, y=%s; %s %s}' % (t, rd(a), rd(b), wr(a, 'y'), wr(b, 'x'))
    if mn == 'cmpxchg':
        fix_sizes(ops)
        d, s = ops
        if d.size != 32:
            raise Unsupported('cmpxchg')
        return '{u32 a=eax,b=%s,r=a-b; CF=a<b; OF=(((a^b)&(a^r))>>31)&1; %s if(ZF){%s}else{eax=b;}}' % (rd(d), szp(32), wr(d, rd(s)))
    if mn == 'xadd':
        fix_sizes(ops)
        d, s = ops
        return '{u32 a=%s,b=%s,r=a+b; CF=r<a; OF=(((a^r)&(b^r))>>31)&1; %s %s %s}' % (rd(d), rd(s), szp(32), wr(s, 'a'), wr(d, 'r'))
    if mn == 'bswap':
        r = ops[0].reg
        return '%s=__builtin_bswap32(%s);' % (r, r)
    if mn == 'cdq':
        return 'edx=(u32)((s32)eax>>31);'
    if mn == 'cwde':
        return 'eax=(u32)(s32)(s16)eax;'
    if mn == 'cbw':
        return 'eax=(eax&0xffff0000u)|(u16)(s16)(s8)eax;'
    if mn == 'cwd':
        return 'edx=(edx&0xffff0000u)|(u16)((s16)eax>>15);'
    if mn in ('mul', 'imul') and len(ops) == 1:
        s = ops[0]; sz = s.size
        if sz is None:
            raise Unsupported('mul size')
        sg = mn == 'imul'
        if sz == 32:
            if sg:
                return '{s64 t=(s64)(s32)eax*(s32)%s; eax=(u32)t; edx=(u32)((u64)t>>32); CF=OF=(t!=(s32)t);}' % rd(s)
            return '{u64 t=(u64)eax*%s; eax=(u32)t; edx=(u32)(t>>32); CF=OF=(edx!=0);}' % rd(s)
        if sz == 16:
            if sg:
                return '{s32 t=(s32)(s16)eax*(s16)%s; eax=(eax&0xffff0000u)|(u16)t; edx=(edx&0xffff0000u)|(u16)(t>>16); CF=OF=(t!=(s16)t);}' % rd(s)
            return '{u32 t=(u32)(u16)eax*%s; eax=(eax&0xffff0000u)|(u16)t; edx=(edx&0xffff0000u)|(u16)(t>>16); CF=OF=((t>>16)!=0);}' % rd(s)
        if sg:
            return '{s32 t=(s32)(s8)eax*(s8)%s; eax=(eax&0xffff0000u)|(u16)t; CF=OF=(t!=(s8)t);}' % rd(s)
        return '{u32 t=(u32)(u8)eax*%s; eax=(eax&0xffff0000u)|(u16)t; CF=OF=((t>>8)!=0);}' % rd(s)
    if mn == 'imul':
        if len(ops) == 2:
            d, s = ops[0], ops[1]
            fix_sizes(ops)
            a, b = rd(d), rd(s)
        else:
            d, s, i = ops
            fix_sizes(ops)
            a, b = rd(s), rd(i)
        sz = d.size
        st = STY[sz]
        return '{s64 t=(s64)(%s)%s*(s64)(%s)%s; CF=OF=(t!=(%s)t); %s}' % (st, a, st, b, st, wr(d, 't'))
    if mn in ('div', 'idiv'):
        s = ops[0]; sz = s.size
        if sz == 32:
            if mn == 'div':
                return '{u64 n=((u64)edx<<32)|eax; u32 d=%s; eax=(u32)(n/d); edx=(u32)(n%%d);}' % rd(s)
            return '{s64 n=(s64)(((u64)edx<<32)|eax); s32 d=(s32)%s; eax=(u32)(s32)(n/d); edx=(u32)(s32)(n%%d);}' % rd(s)
        if sz == 16:
            if mn == 'div':
                return '{u32 n=((edx&0xffff)<<16)|(eax&0xffff); u16 d=%s; eax=(eax&0xffff0000u)|(u16)(n/d); edx=(edx&0xffff0000u)|(u16)(n%%d);}' % rd(s)
            return '{s32 n=(s32)(((edx&0xffff)<<16)|(eax&0xffff)); s16 d=(s16)%s; eax=(eax&0xffff0000u)|(u16)(n/d); edx=(edx&0xffff0000u)|(u16)(n%%d);}' % rd(s)
        if mn == 'div':
            return '{u16 n=(u16)eax; u8 d=%s; eax=(eax&0xffff0000u)|(u16)(((u8)(n%%d)<<8)|(u8)(n/d));}' % rd(s)
        return '{s16 n=(s16)eax; s8 d=(s8)%s; eax=(eax&0xffff0000u)|(u16)(((u8)(n%%d)<<8)|(u8)(n/d));}' % rd(s)
    if mn.startswith('set') and mn[3:] in COND:
        return wr(ops[0], COND[mn[3:]])
    if mn.startswith('cmov') and mn[4:] in COND:
        fix_sizes(ops)
        return 'if(%s){%s}' % (COND[mn[4:]], wr(ops[0], rd(ops[1])))
    if mn in ('bt', 'bts', 'btr', 'btc'):
        fix_sizes(ops)
        d, s = ops
        if d.kind == 'mem' and s.kind == 'reg':
            code = '{s32 o=(s32)%s; u32 ad=%s+4*(o>>5); u32 k=o&31; u32 v=RD32(ad); CF=(v>>k)&1;' % (rd(s), d.addr)
            if mn == 'bts': code += 'WR32(ad,v|(1u<<k));'
            if mn == 'btr': code += 'WR32(ad,v&~(1u<<k));'
            if mn == 'btc': code += 'WR32(ad,v^(1u<<k));'
            return code + '}'
        sz = d.size
        code = '{u32 k=%s%%%d; %s v=%s; CF=(v>>k)&1;' % (rd(s), sz, UT[sz], rd(d))
        if mn == 'bts': code += wr(d, 'v|(1u<<k)')
        if mn == 'btr': code += wr(d, 'v&~(1u<<k)')
        if mn == 'btc': code += wr(d, 'v^(1u<<k)')
        return code + '}'
    if mn in ('bsf', 'bsr'):
        fix_sizes(ops)
        d, s = ops
        f = '__builtin_ctz(v)' if mn == 'bsf' else '(31-__builtin_clz(v))'
        return '{u32 v=%s; ZF=(v==0); if(v){%s}}' % (rd(s), wr(d, f))
    if mn == 'xlat':
        return 'eax=(eax&0xffffff00u)|RD8(ebx+(u8)eax);'
    if mn == 'cld':
        return 'R.DF=0;'
    if mn == 'std':
        return 'R.DF=1;'
    if mn == 'clc':
        return 'CF=0;'
    if mn == 'stc':
        return 'CF=1;'
    if mn == 'cmc':
        return 'CF^=1;'
    if mn == 'cpuid':
        return 'SAVE; cpuid_impl(); LOAD;'
    if mn == 'rdtsc':
        return '{static u64 t; t+=1000; eax=(u32)t; edx=(u32)(t>>32);}'
    if mn in ('movs', 'stos', 'lods', 'cmps', 'scas'):
        return string_op(ins, ops)
    if mn.startswith('f'):
        return fpu(ins, ops)
    try:
        return sse(ins, ops)
    except Unsupported:
        import sse_ext
        try:
            return sse_ext.sse_ext(ins, ops, wr, rd)
        except sse_ext.Unsupported as e:
            raise Unsupported(str(e))


def string_op(ins, ops):
    mn, pfx = ins.mn, ins.prefix
    sz = ops[0].size or ops[1].size
    if sz is None:
        raise Unsupported('str size')
    n = sz // 8
    t = UT[sz]
    step = '(R.DF?-%d:%d)' % (n, n)
    rep = pfx in ('rep', 'repz', 'repe', 'repnz', 'repne')
    if mn == 'movs':
        one = 'WR%d(edi,RD%d(esi)); esi+=%s; edi+=%s;' % (sz, sz, step, step)
    elif mn == 'stos':
        one = 'WR%d(edi,(%s)eax); edi+=%s;' % (sz, t, step)
    elif mn == 'lods':
        one = '%s esi+=%s;' % (wr(Op_reg(sz, 'eax'), 'RD%d(esi)' % sz), step)
    elif mn in ('cmps', 'scas'):
        if mn == 'cmps':
            ab = '%s a=RD%d(esi),b=RD%d(edi); esi+=%s; edi+=%s;' % (t, sz, sz, step, step)
        else:
            ab = '%s a=(%s)eax,b=RD%d(edi); edi+=%s;' % (t, t, sz, step)
        one = '{%s %s r=(%s)(a-b); CF=a<b; OF=(((a^b)&(a^r))>>%d)&1; %s}' % (ab, t, t, sz - 1, szp(sz))
        if rep:
            stop = '!ZF' if pfx in ('repz', 'repe') else 'ZF'
            return 'while(ecx){ecx--; %s if(%s) break;}' % (one, stop)
        return one
    else:
        raise Unsupported(mn)
    if rep:
        if mn == 'movs' and sz == 8:
            return 'if(!R.DF && (edi>=esi+ecx || edi+ecx<=esi)){memmove(MEM+edi,MEM+esi,ecx); edi+=ecx; esi+=ecx; ecx=0;} else while(ecx){%s ecx--;}' % one
        if mn == 'movs' and sz == 32:
            return 'if(!R.DF && (edi>=esi+ecx*4 || edi+ecx*4<=esi)){memmove(MEM+edi,MEM+esi,ecx*4); edi+=ecx*4; esi+=ecx*4; ecx=0;} else while(ecx){%s ecx--;}' % one
        return 'while(ecx){%s ecx--;}' % one
    return one


def Op_reg(sz, base):
    o = Op('reg', sz)
    o.reg = {32: 'eax', 16: 'ax', 8: 'al'}[sz]
    return o


def fmem_rd(o, integer=False):
    if integer:
        return {16: '(double)(s16)RD16(%s)', 32: '(double)(s32)RD32(%s)', 64: '(double)(s64)RD64(%s)'}[o.size] % o.addr
    return {32: '(double)RDF32(%s)', 64: 'RDF64(%s)', 80: 'RDF80(%s)'}[o.size] % o.addr


def fpu(ins, ops):
    mn = ins.mn
    K = {'fldz': '0.0', 'fld1': '1.0', 'fldpi': 'M_PI', 'fldl2e': 'M_LOG2E', 'fldln2': 'M_LN2',
         'fldlg2': '0.30102999566398119521', 'fldl2t': '3.32192809488736234787'}
    if mn in K:
        return 'FPUSH(%s);' % K[mn]
    if mn == 'fld':
        o = ops[0]
        if o.kind == 'st':
            return '{double v=ST(%d); FPUSH(v);}' % o.idx
        return 'FPUSH(%s);' % fmem_rd(o)
    if mn == 'fild':
        return 'FPUSH(%s);' % fmem_rd(ops[0], True)
    if mn in ('fst', 'fstp'):
        o = ops[0]
        pop = ' FPOP();' if mn == 'fstp' else ''
        if o.kind == 'st':
            return 'ST(%d)=ST(0);%s' % (o.idx, pop)
        f = {32: 'WRF32(%s,(float)ST(0));', 64: 'WRF64(%s,ST(0));', 80: 'WRF80(%s,ST(0));'}[o.size] % o.addr
        return f + pop
    if mn in ('fist', 'fistp', 'fisttp'):
        o = ops[0]
        v = 'FIST(ST(0))' if mn != 'fisttp' else '(s64)trunc(ST(0))'
        pop = ' FPOP();' if mn != 'fist' else ''
        f = {16: 'WR16(%s,(u16)(s16)%s);', 32: 'WR32(%s,(u32)(s32)%s);', 64: 'WR64(%s,(u64)%s);'}[o.size] % (o.addr, v)
        return f + pop
    if mn == 'fxch':
        i = ops[0].idx if ops else 1
        return '{double t=ST(0); ST(0)=ST(%d); ST(%d)=t;}' % (i, i)
    ar = {'add': '+', 'sub': '-', 'mul': '*', 'div': '/', 'subr': 'r-', 'divr': 'r/'}
    m = re.match(r'^f(i?)(add|sub|subr|mul|div|divr)(p?)$', mn)
    if m:
        integer, op, pop = m.group(1) == 'i', ar[m.group(2)], m.group(3) == 'p'
        rev = op.startswith('r')
        c = op[-1]
        if len(ops) == 1 and ops[0].kind == 'mem':
            src = fmem_rd(ops[0], integer)
            e = '(%s)%s(ST(0))' % (src, c) if rev else '(ST(0))%s(%s)' % (c, src)
            return 'ST(0)=%s;' % e
        if len(ops) == 0:  # faddp sin operandos = st(1),st
            dst, srci = 1, 0
        else:
            dst, srci = ops[0].idx, ops[1].idx
        e = '(ST(%d))%s(ST(%d))' % (srci, c, dst) if rev else '(ST(%d))%s(ST(%d))' % (dst, c, srci)
        return 'ST(%d)=%s;%s' % (dst, e, ' FPOP();' if pop else '')
    if mn == 'fchs':
        return 'ST(0)=-ST(0);'
    if mn == 'fabs':
        return 'ST(0)=fabs(ST(0));'
    if mn == 'fsqrt':
        return 'ST(0)=sqrt(ST(0));'
    if mn == 'fsin':
        return 'ST(0)=sin(ST(0)); F.sw&=~0x400;'
    if mn == 'fcos':
        return 'ST(0)=cos(ST(0)); F.sw&=~0x400;'
    if mn == 'fsincos':
        return '{double v=ST(0); ST(0)=sin(v); FPUSH(cos(v)); F.sw&=~0x400;}'
    if mn == 'fptan':
        return 'ST(0)=tan(ST(0)); FPUSH(1.0); F.sw&=~0x400;'
    if mn == 'fpatan':
        return 'ST(1)=atan2(ST(1),ST(0)); FPOP();'
    if mn == 'fyl2x':
        return 'ST(1)=ST(1)*log2(ST(0)); FPOP();'
    if mn == 'fyl2xp1':
        return 'ST(1)=ST(1)*log2(ST(0)+1.0); FPOP();'
    if mn == 'f2xm1':
        return 'ST(0)=exp2(ST(0))-1.0;'
    if mn == 'fscale':
        return 'ST(0)=ldexp(ST(0),(int)trunc(ST(1)));'
    if mn == 'frndint':
        return 'ST(0)=fpu_round(ST(0));'
    if mn in ('fprem', 'fprem1'):
        return 'fpu_prem(%d);' % (mn == 'fprem1')
    if mn == 'fxam':
        return 'fpu_xam();'
    if mn == 'ftst':
        return 'FCOM(ST(0),0.0);'
    m = re.match(r'^f(u?)com(p{0,2})$', mn)
    if m:
        pops = len(m.group(2))
        if mn.endswith('pp'):
            src = 'ST(1)'
        elif not ops:
            src = 'ST(1)'
        elif ops[0].kind == 'st':
            src = 'ST(%d)' % ops[0].idx
        else:
            src = fmem_rd(ops[0])
        return 'FCOM(ST(0),%s);%s' % (src, ' FPOP();' * pops)
    m = re.match(r'^ficom(p?)$', mn)
    if m:
        return 'FCOM(ST(0),%s);%s' % (fmem_rd(ops[0], True), ' FPOP();' if m.group(1) else '')
    m = re.match(r'^f(u?)comi(p?)$', mn)
    if m:
        i = ops[1].idx
        return '{double a=ST(0),b=ST(%d); if(a!=a||b!=b){ZF=PF=CF=1;}else{ZF=(a==b);PF=0;CF=(a<b);} OF=SF=0;}%s' % (i, ' FPOP();' if m.group(2) else '')
    m = re.match(r'^fcmov(n?)(b|e|be|u)$', mn)
    if m:
        c = {'b': 'CF', 'e': 'ZF', 'be': '(CF|ZF)', 'u': 'PF'}[m.group(2)]
        if m.group(1):
            c = '!' + c
        return 'if(%s) ST(0)=ST(%d);' % (c, ops[1].idx)
    if mn in ('fnstsw', 'fstsw'):
        o = ops[0]
        if o.kind == 'reg':
            return 'eax=(eax&0xffff0000u)|FSTSW();'
        return 'WR16(%s,FSTSW());' % o.addr
    if mn in ('fnstcw', 'fstcw'):
        return 'WR16(%s,F.cw);' % ops[0].addr
    if mn == 'fldcw':
        return 'F.cw=RD16(%s);' % ops[0].addr
    if mn in ('fninit', 'finit'):
        return 'F.top=0; F.sw=0; F.cw=0x27f;'
    if mn == 'ffree':
        return ';'
    if mn in ('fnstenv', 'fstenv', 'fnsave', 'fsave'):
        return '{u32 a=%s; memset(MEM+a,0,28); WR16(a,F.cw); WR16(a+4,FSTSW()); WR16(a+8,0xffff);}' % ops[0].addr + (
            ' F.top=0; F.sw=0; F.cw=0x27f;' if 'save' in mn else '')
    if mn in ('fldenv', 'frstor'):
        return 'F.cw=RD16(%s);' % ops[0].addr
    if mn == 'fdecstp':
        return 'F.top=(F.top-1)&7;'
    if mn == 'fincstp':
        return 'F.top=(F.top+1)&7;'
    raise Unsupported(mn)


def xsrc(o, kind):
    """lee escalar/vector de un operando xmm o memoria"""
    if o.kind == 'xmm':
        return 'X[%d].%s' % (o.idx, kind)
    return None


def sse(ins, ops):
    mn = ins.mn
    if mn in ('stmxcsr',):
        return 'WR32(%s,R.mxcsr);' % ops[0].addr
    if mn in ('ldmxcsr',):
        return 'R.mxcsr=RD32(%s);' % ops[0].addr
    if mn in ('movapd', 'movaps', 'movdqa', 'movdqu', 'movups', 'movupd'):
        d, s = ops
        if d.kind == 'xmm' and s.kind == 'xmm':
            return 'X[%d]=X[%d];' % (d.idx, s.idx)
        if d.kind == 'xmm':
            return 'memcpy(&X[%d],MEM+%s,16);' % (d.idx, s.addr)
        return 'memcpy(MEM+%s,&X[%d],16);' % (d.addr, s.idx)
    if mn in ('movsd', 'movq'):
        d, s = ops
        if d.kind == 'xmm' and s.kind == 'xmm':
            return 'X[%d].q[0]=X[%d].q[0];' % (d.idx, s.idx) + ('X[%d].q[1]=0;' % d.idx if mn == 'movq' else '')
        if d.kind == 'xmm':
            return 'X[%d].q[0]=RD64(%s); X[%d].q[1]=0;' % (d.idx, s.addr, d.idx)
        return 'WR64(%s,X[%d].q[0]);' % (d.addr, s.idx)
    if mn in ('movlpd', 'movlps'):
        d, s = ops
        if d.kind == 'xmm':
            return 'X[%d].q[0]=RD64(%s);' % (d.idx, s.addr)
        return 'WR64(%s,X[%d].q[0]);' % (d.addr, s.idx)
    if mn in ('movhpd', 'movhps'):
        d, s = ops
        if d.kind == 'xmm':
            return 'X[%d].q[1]=RD64(%s);' % (d.idx, s.addr)
        return 'WR64(%s,X[%d].q[1]);' % (d.addr, s.idx)
    if mn == 'movd':
        d, s = ops
        if d.kind == 'xmm':
            return 'X[%d].q[1]=0; X[%d].q[0]=(u32)%s;' % (d.idx, d.idx, rd(s, 32))
        return wr(d, 'X[%d].u[0]' % s.idx)
    m = re.match(r'^(add|sub|mul|div|min|max|sqrt)(sd|pd)$', mn)
    if m:
        op, ty = m.groups()
        d, s = ops
        n = 1 if ty == 'sd' else 2
        code = ''
        for i in range(n):
            src = 'X[%d].d[%d]' % (s.idx, i) if s.kind == 'xmm' else 'RDF64(%s+%d)' % (s.addr, 8 * i)
            dst = 'X[%d].d[%d]' % (d.idx, i)
            e = {'add': '%s+%s', 'sub': '%s-%s', 'mul': '%s*%s', 'div': '%s/%s',
                 'min': '(%s<%s?' + dst + ':' + src + ')', 'max': '(%s>%s?' + dst + ':' + src + ')',
                 'sqrt': 'sqrt(%s)'}[op]
            e = e % ((src,) if op == 'sqrt' else (dst, src))
            code += '%s=%s;' % (dst, e)
        return '{' + code + '}'
    m = re.match(r'^(and|andn|or|xor)(pd|ps)$', mn) or (re.match(r'^p(and|andn|or|xor)$', mn))
    if m:
        op = m.group(1)
        d, s = ops
        code = ''
        for i in range(2):
            src = 'X[%d].q[%d]' % (s.idx, i) if s.kind == 'xmm' else 'RD64(%s+%d)' % (s.addr, 8 * i)
            dst = 'X[%d].q[%d]' % (d.idx, i)
            e = {'and': '%s&%s', 'andn': '(~%s)&%s', 'or': '%s|%s', 'xor': '%s^%s'}[op] % (dst, src)
            code += '%s=%s;' % (dst, e)
        return '{' + code + '}'
    if mn in ('comisd', 'ucomisd'):
        d, s = ops
        src = 'X[%d].d[0]' % s.idx if s.kind == 'xmm' else 'RDF64(%s)' % s.addr
        return '{double a=X[%d].d[0],b=%s; if(a!=a||b!=b){ZF=PF=CF=1;}else{ZF=(a==b);PF=0;CF=(a<b);} OF=SF=0;}' % (d.idx, src)
    if mn in ('cvttsd2si', 'cvtsd2si'):
        d, s = ops
        src = 'X[%d].d[0]' % s.idx if s.kind == 'xmm' else 'RDF64(%s)' % s.addr
        f = 'trunc' if mn == 'cvttsd2si' else 'nearbyint'
        return wr(d, '(u32)(s32)%s(%s)' % (f, src))
    if mn == 'cvtsi2sd':
        d, s = ops
        return 'X[%d].d[0]=(double)(s32)%s;' % (d.idx, rd(s, 32))
    if mn == 'cvtsd2ss':
        d, s = ops
        src = 'X[%d].d[0]' % s.idx if s.kind == 'xmm' else 'RDF64(%s)' % s.addr
        return 'X[%d].f[0]=(float)%s;' % (d.idx, src)
    if mn == 'cvtss2sd':
        d, s = ops
        src = 'X[%d].f[0]' % s.idx if s.kind == 'xmm' else 'RDF32(%s)' % s.addr
        return 'X[%d].d[0]=(double)%s;' % (d.idx, src)
    if mn == 'unpcklpd':
        d, s = ops
        src = 'X[%d].q[0]' % s.idx if s.kind == 'xmm' else 'RD64(%s)' % s.addr
        return 'X[%d].q[1]=%s;' % (d.idx, src)
    if mn == 'unpckhpd':
        d, s = ops
        src = 'X[%d].q[1]' % s.idx if s.kind == 'xmm' else 'RD64(%s+8)' % s.addr
        return '{u64 h=%s; X[%d].q[0]=X[%d].q[1]; X[%d].q[1]=h;}' % (src, d.idx, d.idx, d.idx)
    if mn == 'shufpd':
        d, s, i = ops
        if s.kind != 'xmm':
            raise Unsupported('shufpd mem')
        im = i.imm
        return '{u64 a=X[%d].q[%d], b=X[%d].q[%d]; X[%d].q[0]=a; X[%d].q[1]=b;}' % (d.idx, im & 1, s.idx, (im >> 1) & 1, d.idx, d.idx)
    if mn in ('psrlq', 'psllq'):
        d, s = ops
        op = '>>' if mn == 'psrlq' else '<<'
        if s.kind == 'xmm':
            return '{u64 k=X[%d].q[0]; if(k>63){X[%d].q[0]=X[%d].q[1]=0;}else{X[%d].q[0]%s=k; X[%d].q[1]%s=k;}}' % (s.idx, d.idx, d.idx, d.idx, op, d.idx, op)
        if s.kind != 'imm':
            raise Unsupported(mn)
        k = s.imm
        if k > 63:
            return 'X[%d].q[0]=X[%d].q[1]=0;' % (d.idx, d.idx)
        return 'X[%d].q[0]%s=%d; X[%d].q[1]%s=%d;' % (d.idx, op, k, d.idx, op, k)
    if mn == 'pextrw':
        d, s, i = ops
        return wr(d, 'X[%d].w[%d]' % (s.idx, i.imm & 7))
    if mn == 'pinsrw':
        d, s, i = ops
        return 'X[%d].w[%d]=(u16)%s;' % (d.idx, i.imm & 7, rd(s, 32) if s.kind != 'mem' else 'RD16(%s)' % s.addr)
    if mn == 'psubd':
        d, s = ops
        return '{for(int i=0;i<4;i++) X[%d].u[i]-=%s;}' % (d.idx, 'X[%d].u[i]' % s.idx if s.kind == 'xmm' else 'RD32(%s+4*i)' % s.addr)
    if mn == 'punpckldq':
        d, s = ops
        src = ('X[%d]' % s.idx) if s.kind == 'xmm' else None
        if not src:
            raise Unsupported(mn)
        return '{u32 a0=X[%d].u[0],a1=X[%d].u[1],b0=%s.u[0],b1=%s.u[1]; X[%d].u[0]=a0;X[%d].u[1]=b0;X[%d].u[2]=a1;X[%d].u[3]=b1;}' % (
            d.idx, d.idx, src, src, d.idx, d.idx, d.idx, d.idx)
    m = re.match(r'^cmp(eq|lt|le|unord|neq|nlt|nle|ord)(sd|pd)$', mn)
    if m:
        c, ty = m.groups()
        d, s = ops
        n = 1 if ty == 'sd' else 2
        cexp = {'eq': 'a==b', 'lt': 'a<b', 'le': 'a<=b', 'unord': '(a!=a||b!=b)', 'neq': '!(a==b)',
                'nlt': '!(a<b)', 'nle': '!(a<=b)', 'ord': '!(a!=a||b!=b)'}[c]
        code = ''
        for i in range(n):
            src = 'X[%d].d[%d]' % (s.idx, i) if s.kind == 'xmm' else 'RDF64(%s+%d)' % (s.addr, 8 * i)
            code += '{double a=X[%d].d[%d],b=%s; X[%d].q[%d]=(%s)?~0ull:0;}' % (d.idx, i, src, d.idx, i, cexp)
        return code
    raise Unsupported(mn)


# ------------------------------------------------------------------ control de flujo y funciones
JCC = re.compile(r'^j(' + '|'.join(COND) + r')$')
FUNCS = {}            # entry -> lista de instrucciones
FAILS = collections.Counter()
FAIL_EX = {}
TABLES = 0


def jump_table(ins, idx_addr):
    """lee una tabla de saltos del switch de MSVC; devuelve lista de destinos"""
    m = re.match(r'^DWORD PTR \[(e\w\w)\*4\+0x([0-9a-f]+)\]$', ins.ops[0])
    if not m:
        return None
    reg, tab = m.group(1), int(m.group(2), 16)
    size = None
    # buscar 'cmp reg,N' y posible tabla de bytes en las instrucciones previas
    i = bisect.bisect_left(LINEAR, ins.addr)
    prev = [DB[LINEAR[j]] for j in range(max(0, i - 8), i)]
    btab = None
    for p in reversed(prev):
        if p.mn == 'movzx' and len(p.ops) == 2 and p.ops[0] == reg:
            mm = re.match(r'^BYTE PTR \[(e\w\w)\+0x([0-9a-f]+)\]$', p.ops[1])
            if mm:
                btab = (mm.group(1), int(mm.group(2), 16))
            break
    want = btab[0] if btab else reg
    for p in reversed(prev):
        if p.mn == 'cmp' and len(p.ops) == 2 and p.ops[0] == want and HEX.match(p.ops[1]):
            size = int(p.ops[1], 16) + 1
            break
    if btab and size:
        vals = [rd8(btab[1] + k) for k in range(size)]
        if None not in vals:
            size = max(vals) + 1
        else:
            size = None
    out = []
    if size and size < 4096:
        for k in range(size):
            v = rd32(tab + 4 * k)
            if is_text(v):
                out.append(v)
        return out
    # sin limite conocido (asm a mano): destinos validos cercanos alrededor de la tabla
    near = lambda v: is_text(v) and abs(v - ins.addr) < 0x1000
    for k in range(-4, 0):
        v = rd32(tab + 4 * k)
        if near(v):
            out.append(v)
    bad = 0
    for k in range(512):
        v = rd32(tab + 4 * k)
        if near(v):
            out.append(v); bad = 0
        else:
            bad += 1
            if bad >= 3:
                break
    return out


FL_KILL = {'add', 'sub', 'cmp', 'test', 'and', 'or', 'xor', 'neg', 'imul', 'mul', 'comiss', 'ucomiss', 'comisd',
           'ucomisd', 'fcomi', 'fcomip', 'fucomi', 'fucomip', 'sahf', 'popf', 'xadd', 'cmpxchg'}
FL_USE = re.compile(r'^(j(?!mp|ecxz|cxz)\w+|set\w+|cmov\w+|fcmov\w+|adc|sbb|pushf\w?|lahf|rcl|rcr|loope|loopne|into|cmc|salc)$')
_FL = {}


def flags_live(t):
    """True si el codigo en t puede leer banderas (CF, ZF...) puestas antes de llegar a t"""
    if t in _FL:
        return _FL[t]
    seen, work, live = set(), [t], False
    while work and not live:
        a = work.pop()
        while a not in seen:
            seen.add(a)
            ins = decode(a) if is_text(a) else None
            if ins is None or ins.length is None or len(seen) > 200 or FL_USE.match(ins.mn):
                live = True
                break
            if ins.mn in FL_KILL or ins.mn in ('call', 'ret', 'retf', 'int3', 'hlt', 'ud2', 'int', 'iret', 'int1', '(bad)'):
                break
            if ins.prefix in ('repz', 'repnz', 'repe', 'repne') and ins.mn.startswith(('cmps', 'scas')):
                live = True          # con ecx = 0 no cambia las banderas
                break
            if ins.mn == 'jmp':
                a = direct_target(ins.ops[0])
                if a is None:
                    break
                continue
            if ins.mn in ('jecxz', 'loop'):
                work.append(direct_target(ins.ops[0]))
            a += ins.length
    _FL[t] = live
    return live


def tail_ok(t):
    """un salto a t puede ser una llamada final a f_t: las banderas no cruzan funciones, asi que a una
    entrada debil (puntero en datos, quiza una etiqueta interna) solo se salta si no las necesita.
    Si no, el codigo de t se copia dentro de la funcion (correcto, pero ocupa mas)."""
    return t in BOUND and (t in STRONG or not flags_live(t))


def build(entry):
    seen = {}
    labels = set()
    tails = set()
    work = [entry]
    jt = {}
    while work:
        a = work.pop()
        while True:
            if a in seen:
                break
            ins = decode(a)
            if ins is None or ins.length is None:
                seen[a] = None
                break
            seen[a] = ins
            mn = ins.mn
            nxt = a + ins.length
            if mn in ('ret', 'retf', 'iret', 'int3', 'hlt', 'int', 'into', 'int1', '(bad)', 'ud2'):
                break
            if mn == 'jmp':
                t = direct_target(ins.ops[0])
                if t is not None:
                    if t != entry and tail_ok(t):
                        tails.add(t)
                    elif is_text(t):
                        labels.add(t); work.append(t)
                else:
                    tabl = jump_table(ins, a)
                    if tabl:
                        jt[a] = tabl
                        for t in tabl:
                            labels.add(t); work.append(t)
                break
            if JCC.match(mn) or mn in ('loop', 'loope', 'loopne', 'jecxz'):
                t = direct_target(ins.ops[0])
                if t is not None:
                    if t != entry and tail_ok(t):
                        tails.add(t)
                    elif is_text(t):
                        labels.add(t); work.append(t)
            if nxt != entry and tail_ok(nxt):
                tails.add(nxt)
                break
            a = nxt
    return seen, labels, tails, jt



def gen_function(entry, out, imm_seeds):
    global TABLES
    seen, labels, tails, jt = build(entry)
    addrs = sorted(seen)
    # funciones con version nativa en rt/fast.c: la original queda como f_XXXX_x86
    lines = ['void f_%x%s(void){' % (entry, '_x86' if entry in NATIVE_FN else ''), ' DECL; FN_ENTER(0x%xu);' % entry]
    order = addrs
    if order and order[0] != entry:
        labels.add(entry)
        lines.append(' goto L_%x;' % entry)
    # pre-pasada: etiquetas para caidas a instrucciones no contiguas
    for k, a in enumerate(order):
        ins = seen[a]
        if ins is None or ins.mn in ('ret', 'jmp', 'int3', 'hlt', 'ud2', 'retf', 'iret', 'int', 'into', 'int1', '(bad)'):
            continue
        nxt = a + ins.length
        if nxt in seen and (k + 1 >= len(order) or order[k + 1] != nxt):
            labels.add(nxt)
    for k, a in enumerate(order):
        ins = seen[a]
        if a in labels:
            lines.append('L_%x:;' % a)
        if ins is None:
            lines.append(' unimpl(0x%x,"no decodificable"); SAVE; return;' % a)
            continue
        mn = ins.mn
        nxt = a + ins.length
        c = '/*%x %s*/ ' % (a, ins.text.replace('*/', '* /')) if False else ''
        try:
            # inmediatos que apuntan a codigo -> posibles callbacks
            for o in ins.ops:
                for h in re.findall(r'0x([0-9a-f]{6,8})', o):
                    v = int(h, 16)
                    if v not in BOUND and good_seed(v):
                        imm_seeds.add(v)
            if mn in ('ret',):
                n = int(ins.ops[0], 16) if ins.ops else 0
                code = 'esp+=%d; SAVE; return;' % (4 + n)
            elif mn in ('int3', 'hlt', 'ud2'):
                code = 'trap(0x%x); SAVE; return;' % a
            elif mn in ('retf', 'iret', 'int', 'into', 'int1', '(bad)'):
                raise Unsupported(mn)
            elif mn == 'call':
                t = direct_target(ins.ops[0])
                if t is not None:
                    if t in BOUND:
                        code = 'esp-=4; WR32(esp,0x%xu); SAVE; f_%x(); LOAD;' % (nxt, t)
                    else:
                        raise Unsupported('call fuera de .text')
                else:
                    o = parse_op(ins.ops[0])
                    code = '{u32 t=%s; esp-=4; WR32(esp,0x%xu); SAVE; call_ind(t); LOAD;}' % (rd(o, 32), nxt)
            elif mn == 'jmp':
                t = direct_target(ins.ops[0])
                if t is not None:
                    if t in tails:
                        code = 'SAVE; f_%x(); return;' % t
                    elif t in seen:
                        code = 'goto L_%x;' % t
                    else:
                        code = 'unimpl(0x%x,"salto fuera de codigo"); SAVE; return;' % a
                elif a in jt:
                    TABLES += 1
                    o = parse_op(ins.ops[0])
                    cases = ' '.join('case 0x%xu: goto L_%x;' % (t, t) for t in sorted(set(jt[a])))
                    code = '{u32 t=%s; switch(t){%s default: SAVE; call_ind(t); return;}}' % (rd(o, 32), cases)
                else:
                    o = parse_op(ins.ops[0])
                    code = '{u32 t=%s; SAVE; call_ind(t); return;}' % rd(o, 32)
            elif JCC.match(mn) or mn in ('loop', 'loope', 'loopne', 'jecxz'):
                t = direct_target(ins.ops[0])
                if mn == 'loop':
                    cond, pre = 'ecx', 'ecx--; '
                elif mn == 'loope':
                    cond, pre = '(ecx&&ZF)', 'ecx--; '
                elif mn == 'loopne':
                    cond, pre = '(ecx&&!ZF)', 'ecx--; '
                elif mn == 'jecxz':
                    cond, pre = '!ecx', ''
                else:
                    cond, pre = COND[mn[1:]], ''
                if t in tails:
                    code = '%sif(%s){SAVE; f_%x(); return;}' % (pre, cond, t)
                elif t in seen:
                    code = '%sif(%s) goto L_%x;' % (pre, cond, t)
                else:
                    code = '%sif(%s){unimpl(0x%x,"salto fuera de codigo"); SAVE; return;}' % (pre, cond, a)
            else:
                code = emit_ins(ins, None)
        except (Unsupported, KeyError, AttributeError, TypeError, IndexError, ValueError) as e:
            key = '%s %s' % (ins.prefix, ins.mn)
            FAILS[key.strip()] += 1
            FAIL_EX.setdefault(key.strip(), '%x: %s (%s)' % (a, ins.text, e))
            code = 'unimpl(0x%x,"%s"); SAVE; return;' % (a, ins.text.replace('"', "'"))
        lines.append(' ' + code)
        # caida a la siguiente instruccion
        ends = mn in ('ret', 'jmp', 'int3', 'hlt', 'ud2') or code.endswith('return;')
        if not ends:
            if nxt in tails and nxt not in seen:
                lines.append(' SAVE; f_%x(); return;' % nxt)
            elif k + 1 >= len(order) or order[k + 1] != nxt:
                if nxt in seen:
                    labels.add(nxt)
                    lines.append(' goto L_%x;' % nxt)
                else:
                    lines.append(' unimpl(0x%x,"fin de flujo"); SAVE; return;' % nxt)
    lines.append(' SAVE;\n}')
    text = '\n'.join(lines)
    out.append((entry, text, len(addrs)))


# primera pasada para fijar etiquetas: generamos dos veces si hace falta
print('traduciendo funciones...')
entries = sorted(STRONG | WEAK)
done = set()
imm_seeds = set()
results = []
queue = list(entries)
while queue:
    e = queue.pop()
    if e in done:
        continue
    done.add(e)
    gen_function(e, results, imm_seeds)
    for s in imm_seeds - done:
        queue.append(s)
    imm_seeds.clear()

results.sort()
ALL = [e for e, _, _ in results]

fixed = results

# ------------------------------------------------------------------ salida

import io as _io
class _WIC(_io.StringIO):
    """escribe el archivo solo si cambio (para que make no recompile todo)"""
    def __init__(self, path): super().__init__(); self.path = path
    def __enter__(self): return self
    def __exit__(self, *a):
        new = self.getvalue()
        try:
            old = open(self.path).read()
        except OSError:
            old = None
        if old != new:
            open(self.path, 'w').write(new)

with _WIC(os.path.join(OUT, 'funcs.h')) as f:
    f.write('#include "rt.h"\n')
    for e in ALL:
        f.write('void f_%x(void);\n' % e)

BIN = 0x8000   # un archivo por cada 32 KB de .text: agregar una funcion solo cambia su archivo
bins = collections.defaultdict(list)
for e, text, n in fixed:
    bins[(e - TEXT_LO) // BIN].append(text)
for fn in os.listdir(OUT):
    if fn.startswith('code_') and fn.endswith('.c') and int(fn[5:-2]) not in bins:
        os.remove(os.path.join(OUT, fn))
for b, texts in bins.items():
    with _WIC(os.path.join(OUT, 'code_%03d.c' % b)) as f:
        f.write('#include "funcs.h"\n#pragma GCC diagnostic ignored "-Wunused-label"\n')
        for text in texts:
            f.write(text + '\n\n')

with _WIC(os.path.join(OUT, 'functable.c')) as f:
    f.write('#include "funcs.h"\nconst u32 FT_ADDR%s[] = {\n' % SUF)
    f.write(',\n'.join('0x%xu' % e for e in ALL))
    f.write('};\nconst gfn FT_FN%s[] = {\n' % SUF)
    f.write(',\n'.join('f_%x' % e for e in ALL))
    f.write('};\nconst int FT_N%s = %d;\nconst u32 ENTRY_POINT%s = 0x%xu;\n' % (SUF, len(ALL), SUF, ENTRY))

with open(os.path.join(OUT, 'imports.txt'), 'w') as f:
    for slot in sorted(IMPORTS):
        f.write('%x %s\n' % (slot, IMPORTS[slot]))

total = sum(n for _, _, n in results)
with open(os.path.join(OUT, 'report.txt'), 'w') as f:
    f.write('funciones: %d\ninstrucciones traducidas: %d\nre-decodificaciones: %d\ntablas de salto: %d\n' % (
        len(ALL), total, redecodes, TABLES))
    f.write('no soportadas:\n')
    for k, v in FAILS.most_common():
        f.write('  %6d %-20s ej: %s\n' % (v, k, FAIL_EX[k]))
print(open(os.path.join(OUT, 'report.txt')).read()[:3000])
