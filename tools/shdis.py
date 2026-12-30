#!/usr/bin/env python3
"""shdis.py - desensamblador de bytecode de shaders Direct3D 9 (vs/ps 2.0 y 3.0)."""
import struct, sys

OPS = {0: 'nop', 1: 'mov', 2: 'add', 3: 'sub', 4: 'mad', 5: 'mul', 6: 'rcp', 7: 'rsq', 8: 'dp3', 9: 'dp4',
       10: 'min', 11: 'max', 12: 'slt', 13: 'sge', 14: 'exp', 15: 'log', 16: 'lit', 17: 'dst', 18: 'lrp',
       19: 'frc', 20: 'm4x4', 21: 'm4x3', 22: 'm3x4', 23: 'm3x3', 24: 'm3x2', 25: 'call', 26: 'callnz',
       27: 'loop', 28: 'ret', 29: 'endloop', 30: 'label', 31: 'dcl', 32: 'pow', 33: 'crs', 34: 'sgn',
       35: 'abs', 36: 'nrm', 37: 'sincos', 38: 'rep', 39: 'endrep', 40: 'if', 41: 'ifc', 42: 'else',
       43: 'endif', 44: 'break', 45: 'breakc', 46: 'mova', 47: 'defb', 48: 'defi', 64: 'texcoord',
       65: 'texkill', 66: 'texld', 78: 'expp', 79: 'logp', 80: 'cnd', 81: 'def', 88: 'cmp', 89: 'bem',
       90: 'dp2add', 91: 'dsx', 92: 'dsy', 93: 'texldd', 94: 'setp', 95: 'texldl', 96: 'breakp'}
RT = {0: 'r', 1: 'v', 2: 'c', 3: 'a', 4: 'rast', 5: 'attr', 6: 'o', 7: 'i', 8: 'oC', 9: 'oDepth',
      10: 's', 11: 'c2', 12: 'c3', 13: 'c4', 14: 'b', 15: 'aL', 16: 'h', 17: 'misc', 18: 'l', 19: 'p'}
USAGE = {0: 'position', 1: 'blendweight', 2: 'blendindices', 3: 'normal', 4: 'psize', 5: 'texcoord',
         6: 'tangent', 7: 'binormal', 8: 'tessfactor', 9: 'positiont', 10: 'color', 11: 'fog', 12: 'depth', 13: 'sample'}


def rtype(t):
    return ((t >> 28) & 7) | ((t >> 8) & 0x18)


def dst(t, ps):
    s = '%s%d' % (RT.get(rtype(t), '?'), t & 0x7ff)
    if rtype(t) == 4:
        s = ['oPos', 'oFog', 'oPts'][t & 3]
    if rtype(t) == 5:
        s = 'oD%d' % (t & 0x7ff)
    m = (t >> 16) & 15
    if m != 15:
        s += '.' + ''.join('xyzw'[i] for i in range(4) if m & (1 << i))
    mod = (t >> 20) & 15
    if mod & 1:
        s += '_sat'
    if mod & 2:
        s += '_pp'
    return s


def src(t, rel=None):
    sw = (t >> 16) & 0xff
    s = '%s%d' % (RT.get(rtype(t), '?'), t & 0x7ff)
    if rel is not None:
        s = '%s[%s%d.%s + %d]' % (RT.get(rtype(t), '?'), RT.get(rtype(rel), '?'), rel & 0x7ff, 'xyzw'[(rel >> 16) & 3], t & 0x7ff)
    sws = ''.join('xyzw'[(sw >> (2 * i)) & 3] for i in range(4))
    if sws != 'xyzw':
        if len(set(sws)) == 1:
            sws = sws[0]
        s += '.' + sws
    mod = (t >> 24) & 15
    return {0: '%s', 1: '-%s', 2: '%s_bias', 3: '-%s_bias', 4: '%s_bx2', 5: '-%s_bx2', 6: '1-%s', 7: '%s_x2',
            8: '-%s_x2', 9: '%s_dz', 10: '%s_dw', 11: 'abs(%s)', 12: '-abs(%s)', 13: '!%s'}.get(mod, '%s?') % s


def disasm(d):
    toks = struct.unpack('<%dI' % (len(d) // 4), d)
    ver = toks[0]
    ps = (ver >> 16) == 0xffff
    out = ['%s_%d_%d' % ('ps' if ps else 'vs', (ver >> 8) & 255, ver & 255)]
    i = 1
    used = set()
    while i < len(toks):
        t = toks[i]
        if t == 0x0000FFFF:
            break
        op = t & 0xffff
        if op == 0xFFFE:
            n = (t >> 16) & 0x7fff
            i += 1 + n
            continue
        n = (t >> 24) & 15
        args = toks[i + 1:i + 1 + n]
        name = OPS.get(op, 'op%d' % op)
        used.add(name)
        if op == 31:
            u = args[0]
            if rtype(args[1]) == 10:
                out.append('dcl_%s %s' % (['?', '?', '2d', 'cube', 'volume'][(u >> 27) & 15], dst(args[1], ps)))
            else:
                out.append('dcl_%s%d %s' % (USAGE.get(u & 31, '?'), (u >> 16) & 15, dst(args[1], ps)))
        elif op == 81:
            out.append('def %s, %s' % (dst(args[0], ps), ', '.join('%g' % struct.unpack('<f', struct.pack('<I', a))[0] for a in args[1:5])))
        elif op in (47, 48):
            out.append('%s %s, %s' % (name, dst(args[0], ps), ', '.join(str(a) for a in args[1:])))
        else:
            parts = []
            k = 0
            first = True
            while k < len(args):
                a = args[k]
                if first and op not in (40, 41, 26, 27, 38, 25, 45, 96, 65):
                    parts.append(dst(a, ps))
                    first = False
                    k += 1
                    continue
                first = False
                rel = None
                if a & (1 << 13) and k + 1 < len(args):
                    rel = args[k + 1]
                    parts.append(src(a, rel))
                    k += 2
                    continue
                parts.append(src(a))
                k += 1
            ctl = (t >> 16) & 0xff
            cn = {1: '_gt', 2: '_eq', 3: '_ge', 4: '_lt', 5: '_ne', 6: '_le'}.get(ctl, '') if op in (41, 45, 94) else ''
            out.append('%s%s %s' % (name, cn, ', '.join(parts)))
        i += 1 + n
    return out, used


if __name__ == '__main__':
    allused = set()
    for f in sys.argv[1:]:
        d = open(f, 'rb').read()
        if struct.unpack('<I', d[:4])[0] >> 16 not in (0xfffe, 0xffff):
            print('==', f, '(no es shader)')
            continue
        lines, used = disasm(d)
        allused |= used
        print('==', f)
        print('\n'.join('  ' + l for l in lines))
    print('INSTRUCCIONES USADAS:', ' '.join(sorted(allused)))
