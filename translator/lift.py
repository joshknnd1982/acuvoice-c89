"""x86 (MSVC6 i386) -> C89 static translator for avcore.dll.

Each recovered function becomes `static void F_xxxxxxxx(void)` operating on the
emulated CPU state (globals in avrt.h) and the little-endian byte arena.
"""
import os
import re, sys, pickle
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pe import PE

pe = PE(os.environ.get('AVCORE_DLL', 'avcore.dll'))
BASE = pe.base
IAT = {}  # iat address -> import name
for dll, nm, a in pe.imports:
    IAT[BASE + a] = nm

R32 = ['eax', 'ecx', 'edx', 'ebx', 'esp', 'ebp', 'esi', 'edi']
R16 = {'ax': 'eax', 'cx': 'ecx', 'dx': 'edx', 'bx': 'ebx', 'sp': 'esp', 'bp': 'ebp', 'si': 'esi', 'di': 'edi'}
R8L = {'al': 'eax', 'cl': 'ecx', 'dl': 'edx', 'bl': 'ebx'}
R8H = {'ah': 'eax', 'ch': 'ecx', 'dh': 'edx', 'bh': 'ebx'}
SIZES = {'BYTE': 1, 'WORD': 2, 'DWORD': 4, 'QWORD': 8, 'TBYTE': 10, 'FWORD': 6}
MASK = {1: '0xffu', 2: '0xffffu', 4: '0xffffffffu'}
MSB = {1: '0x80u', 2: '0x8000u', 4: '0x80000000u'}

class Unsupported(Exception):
    pass

def C(r):
    return r.upper()

class Op:
    def __init__(self, kind, size=None, reg=None, addr=None, val=None, sti=None):
        self.kind, self.size, self.reg, self.addr, self.val, self.sti = kind, size, reg, addr, val, sti

def parse_addr(s):
    """[eax+ecx*4+0x10] -> C expression"""
    s = s.strip()
    assert s[0] == '[' and s[-1] == ']', s
    inner = s[1:-1]
    terms = re.findall(r'[+-]?[^+-]+', inner)
    parts = []
    for t in terms:
        sign = '-' if t.startswith('-') else '+'
        t = t.lstrip('+-')
        m = re.match(r'^(e[a-z]{2})\*(\d)$', t)
        if m:
            parts.append((sign, '%s*%su' % (C(m.group(1)), m.group(2))))
        elif t in R32:
            parts.append((sign, C(t)))
        elif re.match(r'^0x[0-9a-f]+$', t):
            parts.append((sign, t + 'u'))
        else:
            raise Unsupported('addr term ' + t)
    e = ''
    for i, (sg, p) in enumerate(parts):
        e += (p if i == 0 and sg == '+' else (' %s %s' % (sg, p) if i else '0u - ' + p))
    return '(u32)(' + e + ')'

def parse_op(s, default_size=None):
    s = s.strip()
    m = re.match(r'^(BYTE|WORD|DWORD|QWORD|TBYTE|FWORD) PTR (.*)$', s)
    size = None
    if m:
        size = SIZES[m.group(1)]
        s = m.group(2)
    m = re.match(r'^(?:[cdefgs]s):(0x[0-9a-f]+)$', s)
    if m:
        return Op('mem', size, addr='(u32)%su' % m.group(1), val=int(m.group(1), 16))
    m = re.match(r'^(?:[cdefgs]s):(\[.*\])$', s)
    if m:
        return Op('mem', size, addr=parse_addr(m.group(1)))
    if s.startswith('['):
        return Op('mem', size, addr=parse_addr(s))
    if s in R32:
        return Op('reg', 4, reg=s)
    if s in R16:
        return Op('reg', 2, reg=s)
    if s in R8L or s in R8H:
        return Op('reg', 1, reg=s)
    if s == 'st':
        return Op('st', sti=0)
    m = re.match(r'^st\((\d)\)$', s)
    if m:
        return Op('st', sti=int(m.group(1)))
    m = re.match(r'^0x([0-9a-f]+)$', s)
    if m:
        return Op('imm', default_size, val=int(m.group(1), 16))
    if re.match(r'^[0-9]+$', s):
        return Op('imm', default_size, val=int(s))
    raise Unsupported('operand ' + s)

def split_ops(s):
    # split on commas not inside brackets
    res, depth, cur = [], 0, ''
    for ch in s:
        if ch == '[': depth += 1
        if ch == ']': depth -= 1
        if ch == ',' and depth == 0:
            res.append(cur); cur = ''
        else:
            cur += ch
    if cur.strip():
        res.append(cur)
    return res

def rd(op, size=None):
    size = size or op.size
    if op.kind == 'imm':
        return '0x%xu' % (op.val & ((1 << (8 * size)) - 1) if size else op.val)
    if op.kind == 'reg':
        r = op.reg
        if r in R32: return C(r)
        if r in R16: return '(%s & 0xffffu)' % C(R16[r])
        if r in R8L: return '(%s & 0xffu)' % C(R8L[r])
        if r in R8H: return '((%s >> 8) & 0xffu)' % C(R8H[r])
    if op.kind == 'mem':
        return {1: 'RD8', 2: 'RD16', 4: 'RD32'}[size] + '(' + op.addr + ')'
    raise Unsupported('rd ' + op.kind)

def wr(op, v, size=None):
    size = size or op.size
    if op.kind == 'reg':
        r = op.reg
        if r in R32: return '%s = %s;' % (C(r), v)
        if r in R16: return '%s = (%s & 0xffff0000u) | ((%s) & 0xffffu);' % (C(R16[r]), C(R16[r]), v)
        if r in R8L: return '%s = (%s & 0xffffff00u) | ((%s) & 0xffu);' % (C(R8L[r]), C(R8L[r]), v)
        if r in R8H: return '%s = (%s & 0xffff00ffu) | (((%s) & 0xffu) << 8);' % (C(R8H[r]), C(R8H[r]), v)
    if op.kind == 'mem':
        return {1: 'WR8', 2: 'WR16', 4: 'WR32'}[size] + '(' + op.addr + ', ' + v + ');'
    raise Unsupported('wr ' + op.kind)

def opsize(ops):
    for o in ops:
        if o.kind in ('reg', 'mem') and o.size:
            return o.size
    raise Unsupported('no size')

# flag op codes (must match avrt.h)
FO = dict(ADD=1, SUB=2, LOGIC=3, INC=4, DEC=5, SHL=6, SHR=7, SAR=8, ADC=10, SBB=11, MUL=12, EXPL=13)

CONDS = ['o', 'no', 'b', 'ae', 'e', 'ne', 'be', 'a', 's', 'ns', 'p', 'np', 'l', 'ge', 'le', 'g']
CC_ALIAS = {'c': 'b', 'nae': 'b', 'nb': 'ae', 'nc': 'ae', 'z': 'e', 'nz': 'ne', 'na': 'be', 'nbe': 'a',
            'pe': 'p', 'po': 'np', 'nge': 'l', 'nl': 'ge', 'ng': 'le', 'nle': 'g'}

FCF, FOTH, FALL = 1, 2, 3
CC_USE = {'b': FCF, 'ae': FCF, 'be': FALL, 'a': FALL}

def split_mn(txt):
    t = txt.split(' ', 1)
    mn = t[0]; rest = t[1] if len(t) > 1 else ''
    rep = None
    if mn in ('rep', 'repz', 'repe', 'repnz', 'repne', 'lock'):
        rep = mn if mn != 'lock' else None
        t = rest.split(' ', 1); mn = t[0]; rest = t[1] if len(t) > 1 else ''
    return mn, rest, rep

def flaginfo(txt):
    """(use, kill) flag sets of an instruction; FCF=carry, FOTH=zf/sf/of/pf"""
    mn, rest, rep = split_mn(txt)
    if mn.startswith('j') and mn not in ('jmp', 'jecxz'):
        cc = CC_ALIAS.get(mn[1:], mn[1:])
        return CC_USE.get(cc, FOTH), 0
    if mn.startswith('set'):
        cc = CC_ALIAS.get(mn[3:], mn[3:])
        return CC_USE.get(cc, FOTH), 0
    if mn in ('adc', 'sbb'):
        return FCF, FALL
    if mn in ('inc', 'dec'):
        return 0, FOTH
    if mn in ('add', 'sub', 'cmp', 'and', 'or', 'xor', 'test', 'neg', 'imul', 'mul', 'div', 'idiv', 'sahf', 'popf'):
        return 0, FALL
    if mn in ('shl', 'sal', 'shr', 'sar'):
        ops = split_ops(rest)
        if len(ops) == 2 and not re.match(r'^(0x[0-9a-f]+|[0-9]+)$', ops[1].strip()):
            return FALL, FALL   # count may be zero: flags may pass through
        return 0, FALL
    if mn in ('rol', 'ror', 'rcr', 'rcl', 'shld', 'shrd', 'bt', 'bts', 'btr', 'btc', 'cmc', 'lahf', 'pushf'):
        return FALL, FALL
    if mn in ('scas', 'cmps'):
        return (FALL, FALL) if rep else (0, FALL)
    if mn == 'call':
        return 0, FALL
    return 0, 0

class FnLifter:
    def __init__(self, cfg, entry, funcset, names):
        self.cfg, self.entry, self.funcset, self.names = cfg, entry, funcset, names
        self.out = []
        self.static = None  # statically known flag op: (op, size) or None
        self.uses_tmp = set()

    def fusable(self, kind):
        cc = self.fuse_cc
        if kind == 'cmp':
            return cc in ('e', 'ne', 'b', 'ae', 'be', 'a', 'l', 'ge', 'le', 'g', 's', 'ns')
        if kind == 'test':
            return cc in ('e', 'ne', 's', 'ns', 'l', 'ge', 'le', 'g', 'be', 'a', 'b', 'o', 'ae', 'no')
        return cc in ('e', 'ne', 's', 'ns')

    def fused_cond(self, cc):
        kind, sz, A, B = self.pending
        m, s_ = MASK[sz], MSB[sz]
        sx = lambda x: '(%s ^ %s)' % (x, s_)
        if kind == 'cmp':
            d = {'e': '%s == %s', 'ne': '%s != %s', 'b': '%s < %s', 'ae': '%s >= %s', 'be': '%s <= %s', 'a': '%s > %s'}
            if cc in d: return d[cc] % (A, B)
            d = {'l': '<', 'ge': '>=', 'le': '<=', 'g': '>'}
            if cc in d: return '%s %s %s' % (sx(A), d[cc], sx(B))
            if cc == 's': return '((%s - %s) & %s) != 0' % (A, B, s_)
            if cc == 'ns': return '((%s - %s) & %s) == 0' % (A, B, s_)
        if kind == 'test':
            v = A if A == B else '(%s & %s)' % (A, B)
            d = {'e': '%s == 0', 'ne': '%s != 0', 's': '(%s & ' + s_ + ') != 0', 'ns': '(%s & ' + s_ + ') == 0',
                 'l': '(%s & ' + s_ + ') != 0', 'ge': '(%s & ' + s_ + ') == 0',
                 'le': '(%s == 0 || (%s & ' + s_ + ') != 0)', 'g': '(%s != 0 && (%s & ' + s_ + ') == 0)',
                 'be': '%s == 0', 'a': '%s != 0'}
            if cc in d: return d[cc].replace('%s', v)
            if cc in ('b', 'o'): return '0'
            if cc in ('ae', 'no'): return '1'
        if kind == 'res':
            d = {'e': '%s == 0', 'ne': '%s != 0', 's': '(%s & ' + s_ + ') != 0', 'ns': '(%s & ' + s_ + ') == 0'}
            if cc in d: return d[cc].replace('%s', A)
        return None

    def cond(self, cc):
        cc = CC_ALIAS.get(cc, cc)
        if self.pending:
            r = self.fused_cond(cc)
            self.pending = None
            if r is None:
                raise Exception('fusion with unsupported condition ' + cc)
            return r
        st = self.static
        if st:
            op, sz = st
            m, s = MASK[sz], MSB[sz]
            sx = lambda x: '(%s ^ %s)' % (x, s)  # for signed compare at size
            if op == 'SUB':
                d = {'e': 'fr == 0', 'ne': 'fr != 0', 'b': 'fa < fb', 'ae': 'fa >= fb',
                     'be': 'fa <= fb', 'a': 'fa > fb', 'l': '%s < %s' % (sx('fa'), sx('fb')),
                     'ge': '%s >= %s' % (sx('fa'), sx('fb')), 'le': '%s <= %s' % (sx('fa'), sx('fb')),
                     'g': '%s > %s' % (sx('fa'), sx('fb')), 's': '(fr & %s) != 0' % s, 'ns': '(fr & %s) == 0' % s}
                if cc in d: return d[cc]
            if op == 'LOGIC':
                d = {'e': 'fr == 0', 'ne': 'fr != 0', 's': '(fr & %s) != 0' % s, 'ns': '(fr & %s) == 0' % s,
                     'l': '(fr & %s) != 0' % s, 'ge': '(fr & %s) == 0' % s,
                     'le': '(fr == 0 || (fr & %s) != 0)' % s, 'g': '(fr != 0 && (fr & %s) == 0)' % s,
                     'b': '0', 'ae': '1', 'be': 'fr == 0', 'a': 'fr != 0', 'o': '0', 'no': '1'}
                if cc in d: return d[cc]
            if op in ('ADD', 'INC', 'DEC', 'SHL', 'SHR', 'SAR', 'ADC', 'SBB'):
                d = {'e': 'fr == 0', 'ne': 'fr != 0', 's': '(fr & %s) != 0' % s, 'ns': '(fr & %s) == 0' % s}
                if cc in d: return d[cc]
        return 'av_cond(%d, fo, fa, fb, fr, fc)' % CONDS.index(cc)

    def cf(self):
        return self.cond('b')

    def setflags(self, op, sz, a, b, r, c=None):
        """emit lazy flag record; a,b,r are C expressions already masked"""
        self.static = (op, sz)
        if not self.live:
            return ''
        s = 'fo = %d; fa = %s; fb = %s; fr = %s;' % (FO[op] * 8 + sz, a, b, r)
        if c is not None:
            s += ' fc = %s;' % c
        self.static = (op, sz)
        return s

    def explicit(self, expr_flags):
        self.static = None
        return 'fo = %d; fr = %s;' % (FO['EXPL'] * 8 + 4, expr_flags)

    def lift_insn(self, a):
        ln, txt, bs = self.cfg['insns'][a]
        nxt = a + ln
        try:
            return self._lift(a, nxt, txt, bs)
        except Unsupported as e:
            self.static = None
            return 'av_trap(0x%08xu, "%s");' % (a, (txt + ' : ' + str(e)).replace('"', "'").replace('\\', '/'))

    def _lift(self, a, nxt, txt, bs):
        t = txt.split(' ', 1)
        mn = t[0]
        rest = t[1] if len(t) > 1 else ''
        rep = None
        if mn in ('rep', 'repz', 'repe', 'repnz', 'repne'):
            rep = mn
            t = rest.split(' ', 1); mn = t[0]; rest = t[1] if len(t) > 1 else ''
        if mn == 'lock':
            t = rest.split(' ', 1); mn = t[0]; rest = t[1] if len(t) > 1 else ''
        if mn in ('cs', 'ds', 'es', 'ss') and rest == 'mov eax,eax':
            return '/* nop */'
        ops_s = split_ops(rest)
        ops = [parse_op(o) for o in ops_s] if mn[0] != 'f' and mn not in ('stos', 'movs', 'lods', 'scas', 'cmps') else None
        if mn == 'nop' or mn == 'fwait':
            return ''
        if mn == 'mov':
            d, s_ = ops
            sz = d.size or s_.size
            if s_.kind == 'imm': s_.size = sz
            if d.kind == 'mem' and not d.size: d.size = sz
            if s_.kind == 'mem' and not s_.size: s_.size = sz
            return wr(d, rd(s_, sz), sz)
        if mn in ('movzx', 'movsx'):
            d, s_ = ops
            v = rd(s_)
            if mn == 'movsx':
                v = 'SX%d(%s)' % (8 * s_.size, v)
                if d.size < 4: v = '(%s & %s)' % (v, MASK[d.size])
            return wr(d, v)
        if mn == 'lea':
            d, s_ = ops
            return wr(d, s_.addr, d.size)
        if mn in ('add', 'sub', 'and', 'or', 'xor', 'cmp', 'test', 'adc', 'sbb'):
            d, s_ = ops
            sz = opsize(ops)
            if s_.kind == 'imm': s_.size = sz
            if d.kind == 'mem' and not d.size: d.size = sz
            A, B = rd(d, sz), rd(s_, sz)
            M = MASK[sz]
            if self.fuse and mn in ('cmp', 'test') and self.fusable(mn):
                self.pending = (mn, sz, A, B)
                return ''
            if mn == 'xor' and d.kind == 'reg' and s_.kind == 'reg' and d.reg == s_.reg and not self.live:
                self.static = ('LOGIC', sz)
                return wr(d, '0u')
            if not self.live and mn in ('add', 'sub', 'and', 'or', 'xor'):
                o = {'add': '+', 'sub': '-', 'and': '&', 'or': '|', 'xor': '^'}[mn]
                self.static = None
                if d.kind == 'reg' and sz == 4:
                    return '%s %s= %s;' % (C(d.reg), o, B)
                return wr(d, '%s %s %s' % (A, o, B), sz)
            if self.fuse and mn in ('add', 'sub', 'and', 'or', 'xor') and d.kind == 'reg' and self.fusable('res'):
                o = {'add': '+', 'sub': '-', 'and': '&', 'or': '|', 'xor': '^'}[mn]
                self.pending = ('res', sz, rd(d, sz), None)
                if sz == 4:
                    return '%s %s= %s;' % (C(d.reg), o, B)
                return wr(d, '%s %s %s' % (A, o, B), sz)
            code = 't = %s; t2 = %s; ' % (A, B)
            if mn in ('add',):
                code += 'tr = (t + t2) & %s; ' % M + self.setflags('ADD', sz, 't', 't2', 'tr') + ' ' + wr(d, 'tr', sz)
            elif mn in ('sub', 'cmp'):
                code += 'tr = (t - t2) & %s; ' % M + self.setflags('SUB', sz, 't', 't2', 'tr')
                if mn == 'sub': code += ' ' + wr(d, 'tr', sz)
            elif mn in ('adc', 'sbb'):
                c = self.cf()
                code += 'tc = %s ? 1u : 0u; ' % c
                if mn == 'adc':
                    code += 'tr = (t + t2 + tc) & %s; ' % M + self.setflags('ADC', sz, 't', 't2', 'tr', 'tc')
                else:
                    code += 'tr = (t - t2 - tc) & %s; ' % M + self.setflags('SBB', sz, 't', 't2', 'tr', 'tc')
                code += ' ' + wr(d, 'tr', sz)
            else:
                o = {'and': '&', 'test': '&', 'or': '|', 'xor': '^'}[mn]
                code += 'tr = t %s t2; ' % o + self.setflags('LOGIC', sz, 't', 't2', 'tr')
                if mn != 'test': code += ' ' + wr(d, 'tr', sz)
            return code
        if mn in ('inc', 'dec'):
            d, = ops
            sz = d.size
            o = '+' if mn == 'inc' else '-'
            fz = self.fuse and d.kind == 'reg' and self.fusable('res')
            if not (self.live & FALL) or (fz and not (self.live & FCF)):
                if fz:
                    self.pending = ('res', sz, rd(d, sz), None)
                else:
                    self.static = None
                if d.kind == 'reg' and sz == 4:
                    return '%s %s= 1u;' % (C(d.reg), o)
                return wr(d, '%s %s 1u' % (rd(d), o))
            c = self.cf() if (self.live & FCF) else '0' 
            code = 'tc = %s ? 1u : 0u; t = %s; tr = (t %s 1u) & %s; ' % (c, rd(d), '+' if mn == 'inc' else '-', MASK[sz])
            code += self.setflags('INC' if mn == 'inc' else 'DEC', sz, 't', '1u', 'tr', 'tc') + ' ' + wr(d, 'tr')
            return code
        if mn == 'neg':
            d, = ops
            sz = d.size
            return 't2 = %s; tr = (0u - t2) & %s; ' % (rd(d), MASK[sz]) + self.setflags('SUB', sz, '0u', 't2', 'tr') + ' ' + wr(d, 'tr')
        if mn == 'not':
            d, = ops
            return wr(d, '(~%s) & %s' % (rd(d), MASK[d.size]))
        if mn == 'push':
            s_, = ops
            if s_.kind == 'imm':
                v = '0x%xu' % s_.val
            else:
                if s_.size != 4: raise Unsupported('push size')
                v = rd(s_)
            return 'av_push(%s);' % v
        if mn == 'pop':
            d, = ops
            if d.size != 4: raise Unsupported('pop size')
            if d.kind == 'reg':
                return '%s = av_pop();' % C(d.reg)
            return 't = av_pop(); ' + wr(d, 't')
        if mn in ('shl', 'sal', 'shr', 'sar'):
            d = ops[0]
            sz = d.size
            if len(ops) == 1:
                cnt = '1u'
            else:
                cnt = rd(ops[1], 1) if ops[1].kind == 'reg' else '0x%xu' % (ops[1].val & 31)
            M = MASK[sz]
            k = {'shl': 'SHL', 'sal': 'SHL', 'shr': 'SHR', 'sar': 'SAR'}[mn]
            fn = {'SHL': 'av_shl', 'SHR': 'av_shr', 'SAR': 'av_sar'}[k]
            if ops[1:] and ops[1].kind == 'imm' and (ops[1].val & 31) == 0:
                return ''
            code = 'tc = (%s) & 31u; ' % cnt
            static_nonzero = not (ops[1:] and ops[1].kind == 'reg')
            body = 't = %s; tr = %s(t, tc, %d); ' % (rd(d), fn, sz)
            fl = self.setflags(k, sz, 't', 'tc', 'tr')
            if static_nonzero:
                return code + body + fl + ' ' + wr(d, 'tr')
            # count may be zero: flags unchanged
            self.static = None
            return code + 'if (tc) { ' + body + fl + ' ' + wr(d, 'tr') + ' }'
        if mn in ('rol', 'ror', 'rcr', 'rcl', 'shld', 'shrd', 'bt', 'bts', 'btr', 'btc'):
            # rare: implement through runtime helpers operating on explicit flags
            if mn in ('rol', 'ror', 'rcr', 'rcl'):
                d = ops[0]
                cnt = '1u' if len(ops) == 1 else (rd(ops[1], 1) if ops[1].kind == 'reg' else '0x%xu' % ops[1].val)
                self.static = None
                return 'tf = av_flags(fo, fa, fb, fr, fc); tr = av_%s(%s, %s, %d, &tf); fo = %d; fr = tf; %s' % (
                    mn, rd(d), cnt, d.size, FO['EXPL'] * 8 + 4, wr(d, 'tr'))
            if mn == 'shld':
                d, s_, c_ = ops
                cnt = rd(c_, 1) if c_.kind == 'reg' else '0x%xu' % c_.val
                self.static = None
                return 'tf = av_flags(fo, fa, fb, fr, fc); tr = av_shld(%s, %s, %s, &tf); fo = %d; fr = tf; %s' % (
                    rd(d), rd(s_), cnt, FO['EXPL'] * 8 + 4, wr(d, 'tr'))
            d, s_ = ops
            if d.kind == 'mem':
                # bit offset relative to address
                bit = rd(s_)
                addr = '(u32)(%s + ((%s) >> 3))' % (d.addr, bit) if s_.kind == 'reg' else d.addr
                bitn = '((%s) & 7u)' % bit if s_.kind == 'reg' else '%du' % (s_.val & 7)
                if s_.kind == 'imm':
                    addr = '(u32)(%s + %du)' % (d.addr, (s_.val & 31) >> 3)
                self.static = None
                code = 'ta = %s; t = RD8(ta); tf = av_flags(fo, fa, fb, fr, fc); tf = (tf & ~1u) | ((t >> %s) & 1u); fo = %d; fr = tf;' % (
                    addr, bitn, FO['EXPL'] * 8 + 4)
                if mn == 'bts': code += ' WR8(ta, t | (1u << %s));' % bitn
                elif mn == 'btr': code += ' WR8(ta, t & ~(1u << %s));' % bitn
                elif mn == 'btc': code += ' WR8(ta, t ^ (1u << %s));' % bitn
                return code
            raise Unsupported('bt reg')
        if mn == 'imul':
            if len(ops) == 1:
                s_, = ops
                if s_.size == 4:
                    self.static = None
                    return 't = av_imul64(EAX, %s, &EDX); EAX = t; fo = %d; fr = av_ovf ? 0x801u : 0u;' % (rd(s_), FO['EXPL'] * 8 + 4)
                if s_.size == 2:
                    self.static = None
                    return ('t = (SX16(EAX & 0xffffu) * SX16(%s)) & 0xffffffffu; EAX = (EAX & 0xffff0000u) | (t & 0xffffu); '
                            'EDX = (EDX & 0xffff0000u) | (t >> 16); fo = %d; fr = (SX16(t & 0xffffu) != t) ? 0x801u : 0u;') % (rd(s_), FO['EXPL'] * 8 + 4)
                self.static = None
                return ('t = (SX8(EAX & 0xffu) * SX8(%s)) & 0xffffu; EAX = (EAX & 0xffff0000u) | t; '
                        'fo = %d; fr = ((SX8(t & 0xffu) & 0xffffu) != t) ? 0x801u : 0u;') % (rd(s_), FO['EXPL'] * 8 + 4)
            if len(ops) == 2:
                d, s_ = ops; c_ = None
                A, B = rd(d), rd(s_, d.size)
            else:
                d, s_, c_ = ops
                A, B = rd(s_, d.size), '0x%xu' % c_.val
            self.static = None
            if d.size == 2:
                return ('t = (SX16(%s) * SX16(%s)) & 0xffffffffu; fo = %d; fr = (SX16(t & 0xffffu) != t) ? 0x801u : 0u; %s'
                        % (A, B, FO['EXPL'] * 8 + 4, wr(d, 't & 0xffffu')))
            return 't = av_imul64(%s, %s, &t2); fo = %d; fr = av_ovf ? 0x801u : 0u; %s' % (A, B, FO['EXPL'] * 8 + 4, wr(d, 't'))
        if mn == 'mul':
            s_, = ops
            self.static = None
            if s_.size == 4:
                return 't = av_mul64(EAX, %s, &EDX); EAX = t; fo = %d; fr = EDX ? 0x801u : 0u;' % (rd(s_), FO['EXPL'] * 8 + 4)
            if s_.size == 2:
                return ('t = (EAX & 0xffffu) * %s; EAX = (EAX & 0xffff0000u) | (t & 0xffffu); EDX = (EDX & 0xffff0000u) | (t >> 16); '
                        'fo = %d; fr = (t >> 16) ? 0x801u : 0u;') % (rd(s_), FO['EXPL'] * 8 + 4)
            return 't = (EAX & 0xffu) * %s; EAX = (EAX & 0xffff0000u) | t; fo = %d; fr = (t >> 8) ? 0x801u : 0u;' % (rd(s_), FO['EXPL'] * 8 + 4)
        if mn in ('div', 'idiv'):
            s_, = ops
            if s_.size == 4:
                return 'av_%s64(%s);' % (mn, rd(s_))
            return 'av_%s%d(%s);' % (mn, 8 * s_.size, rd(s_))
        if mn == 'cdq':
            return 'EDX = (EAX & 0x80000000u) ? 0xffffffffu : 0u;'
        if mn == 'cwde':
            return 'EAX = SX16(EAX & 0xffffu);'
        if mn == 'cbw':
            return 'EAX = (EAX & 0xffff0000u) | (SX8(EAX & 0xffu) & 0xffffu);'
        if mn == 'cwd':
            return 'EDX = (EDX & 0xffff0000u) | ((EAX & 0x8000u) ? 0xffffu : 0u);'
        if mn == 'xchg':
            d, s_ = ops
            return 't = %s; t2 = %s; %s %s' % (rd(d), rd(s_), wr(d, 't2'), wr(s_, 't'))
        if mn.startswith('set'):
            d, = ops
            return wr(d, '(%s) ? 1u : 0u' % self.cond(mn[3:]))
        if mn == 'leave':
            return 'ESP = EBP; EBP = RD32(ESP); ESP += 4u;'
        if mn == 'cld':
            return 'av_df = 0;'
        if mn == 'std':
            return 'av_df = 1;'
        if mn == 'cmc':
            self.static = None
            return 'tf = av_flags(fo, fa, fb, fr, fc) ^ 1u; fo = %d; fr = tf;' % (FO['EXPL'] * 8 + 4)
        if mn == 'sahf':
            self.static = None
            return 'fo = %d; fr = (EAX >> 8) & 0xd5u;' % (FO['EXPL'] * 8 + 4)
        if mn == 'lahf':
            return 'tf = av_flags(fo, fa, fb, fr, fc); EAX = (EAX & 0xffff00ffu) | (((tf & 0xd5u) | 2u) << 8);'
        if mn == 'pushf':
            return 'tf = av_flags(fo, fa, fb, fr, fc); ESP -= 4u; WR32(ESP, (tf & 0xfd5u) | 0x202u | (av_df ? 0x400u : 0u) | (av_eflags_hi));'
        if mn == 'popf':
            self.static = None
            return 't = RD32(ESP); ESP += 4u; fo = %d; fr = t & 0x8d5u; av_df = (t >> 10) & 1u; av_eflags_hi = t & 0x240000u;' % (FO['EXPL'] * 8 + 4)
        if mn in ('stos', 'movs', 'lods', 'scas', 'cmps'):
            return self.strop(mn, rest, rep)
        if mn[0] == 'f':
            return self.fpu(a, mn, rest, bs)
        raise Unsupported('mnemonic ' + mn)

    def strop(self, mn, rest, rep):
        m = re.search(r'(BYTE|WORD|DWORD) PTR', rest)
        sz = SIZES[m.group(1)]
        fn = 'av_%s%d' % (mn, sz)
        if mn in ('stos', 'movs', 'lods'):
            if rep and mn != 'lods':
                return '%s_rep();' % fn
            if rep: raise Unsupported('rep lods')
            return '%s();' % fn
        # scas/cmps set flags (as cmp of last compared elements)
        r = {'repz': 1, 'repe': 1, 'repnz': 2, 'repne': 2}.get(rep, 0)
        self.static = None
        return 'if (%s(%d, &fa, &fb)) { fo = %d; fr = (fa - fb) & %s; }' % (fn, r, FO['SUB'] * 8 + sz, MASK[sz])

    # ---------------- x87 ----------------
    def fpu(self, a, mn, rest, bs):
        ops_s = split_ops(rest)
        ops = [parse_op(o) for o in ops_s]
        # strip prefixes like 9b (fwait) for opcode decoding
        b = bs
        while b and b[0] in (0x9b, 0x66, 0x2e, 0x3e, 0x26):
            b = b[1:]
        def memop(o):
            return o.kind == 'mem'
        if mn in ('fld', 'fild'):
            o, = ops
            if o.kind == 'st':
                return 'av_fld(av_st(%d));' % o.sti
            if mn == 'fld':
                return {4: 'av_fld(av_rdf32(%s));', 8: 'av_fld(av_rdf64(%s));', 10: 'av_fld(av_rdf80(%s));'}[o.size] % o.addr
            return {2: 'av_fld((double)(int)SX16(RD16(%s)) );', 4: 'av_fld(av_i2d(RD32(%s)));', 8: 'av_fld(av_rdi64(%s));'}[o.size] % o.addr if o.size != 2 else 'av_fld(av_i2d(SX16(RD16(%s))));' % o.addr
        if mn in ('fst', 'fstp'):
            o, = ops
            p = ' av_fpop();' if mn == 'fstp' else ''
            if o.kind == 'st':
                return 'av_setst(%d, av_st(0));%s' % (o.sti, p)
            return {4: 'av_wrf32(%s, av_st(0));', 8: 'av_wrf64(%s, av_st(0));', 10: 'av_wrf80(%s, av_st(0));'}[o.size] % o.addr + p
        if mn in ('fist', 'fistp'):
            o, = ops
            p = ' av_fpop();' if mn == 'fistp' else ''
            return {2: 'av_fist16(%s);', 4: 'av_fist32(%s);', 8: 'av_fist64(%s);'}[o.size] % o.addr + p
        arith = {'fadd': 0, 'fmul': 1, 'fsub': 4, 'fsubr': 5, 'fdiv': 6, 'fdivr': 7}
        base = mn[:-1] if mn.endswith('p') and mn[:-1] in arith else mn
        if base in arith:
            pop = mn.endswith('p')
            if len(ops) == 1 and memop(ops[0]):
                o = ops[0]
                v = {4: 'av_rdf32(%s)', 8: 'av_rdf64(%s)'}[o.size] % o.addr
                return 'av_setst(0, av_farith(%d, av_st(0), %s));' % (arith[base], v)
            # register forms: decode from opcode bytes (objdump naming is unreliable)
            if len(b) != 2:
                raise Unsupported('fpu reg form bytes')
            op0, modrm = b[0], b[1]
            i = modrm & 7
            reg = (modrm >> 3) & 7
            # reg field: 0 add,1 mul,4 sub,5 subr,6 div,7 divr  (for D8: st0 = st0 op sti)
            # for DC/DE (dest sti): 4 -> subr semantics? per Intel: DC E0+i = FSUBR st(i),st0 ; DC E8+i = FSUB st(i),st0
            if op0 == 0xD8:
                return 'av_setst(0, av_farith(%d, av_st(0), av_st(%d)));' % (reg, i)
            if op0 in (0xDC, 0xDE):
                # dest = st(i); src = st0. Intel: E0 subr? -> DC E0+i: FSUBR ST(i),ST(0) => st(i) = st0 - st(i)
                #                                    DC E8+i: FSUB  ST(i),ST(0) => st(i) = st(i) - st0
                k = {0: 0, 1: 1, 4: 5, 5: 4, 6: 7, 7: 6}[reg]
                code = 'av_setst(%d, av_farith(%d, av_st(%d), av_st(0)));' % (i, k, i)
                if op0 == 0xDE: code += ' av_fpop();'
                return code
            raise Unsupported('fpu arith opcode %02x' % op0)
        iarith = {'fiadd': 0, 'fimul': 1, 'fisub': 4, 'fisubr': 5, 'fidiv': 6, 'fidivr': 7}
        if mn in iarith:
            o, = ops
            v = 'av_i2d(%s)' % ('SX16(RD16(%s))' % o.addr if o.size == 2 else 'RD32(%s)' % o.addr)
            return 'av_setst(0, av_farith(%d, av_st(0), %s));' % (iarith[mn], v)
        if mn in ('fcom', 'fcomp', 'fcompp', 'fucom', 'fucomp', 'fucompp'):
            if ops:
                o = ops[0]
                if o.kind == 'st': v = 'av_st(%d)' % o.sti
                else: v = {4: 'av_rdf32(%s)', 8: 'av_rdf64(%s)'}[o.size] % o.addr
            else:
                v = 'av_st(1)'
            n = mn.count('p')
            return 'av_fcom(av_st(0), %s);' % v + ' av_fpop();' * n
        if mn in ('fnstsw', 'fstsw'):
            o, = ops
            return wr(o, 'av_fsw_get()', 2)
        if mn in ('fnstcw', 'fstcw'):
            o, = ops
            return wr(o, 'av_fcw', 2)
        if mn == 'fldcw':
            o, = ops
            return 'av_fcw = RD16(%s);' % o.addr
        if mn == 'fxch':
            i = ops[0].sti if ops else 1
            return 'av_fxch(%d);' % i
        simple = {'fchs': 'av_setst(0, -av_st(0));', 'fabs': 'av_setst(0, av_fabs(av_st(0)));',
                  'fsqrt': 'av_setst(0, av_fsqrt(av_st(0)));', 'fld1': 'av_fld(1.0);', 'fldz': 'av_fld(0.0);',
                  'fldpi': 'av_fld(av_const(0));', 'fldln2': 'av_fld(av_const(1));', 'fldl2e': 'av_fld(av_const(2));',
                  'frndint': 'av_setst(0, av_frndint(av_st(0)));', 'fnclex': 'av_fsw &= 0x7f00u;',
                  'fscale': 'av_setst(0, av_fscale(av_st(0), av_st(1)));',
                  'fsin': 'av_setst(0, av_fsin(av_st(0)));', 'fcos': 'av_setst(0, av_fcos(av_st(0)));',
                  'fpatan': 'av_setst(1, av_fpatan(av_st(1), av_st(0))); av_fpop();',
                  'fyl2x': 'av_setst(1, av_fyl2x(av_st(1), av_st(0))); av_fpop();',
                  'f2xm1': 'av_setst(0, av_f2xm1(av_st(0)));',
                  'ftst': 'av_fcom(av_st(0), 0.0);', 'fninit': 'av_fninit();'}
        if mn in simple and not ops:
            return simple[mn]
        raise Unsupported('fpu ' + mn)

    def flow(self, a, nxt, txt):
        """control transfer instructions; returns C code"""
        t = txt.split(' ', 1)
        mn = t[0]
        rest = t[1] if len(t) > 1 else ''
        if mn == 'ret':
            n = int(rest, 16) if rest else 0
            return 'ESP += %du; return;' % (4 + n)
        if mn == 'call':
            pre = 'av_push(0x%08xu); ' % nxt
            m = re.match(r'^0x([0-9a-f]+)$', rest)
            if m:
                tgt = int(m.group(1), 16)
                return pre + 'F_%08x();' % tgt
            m = re.match(r'^DWORD PTR ds:0x([0-9a-f]+)$', rest)
            if m and int(m.group(1), 16) in IAT:
                return pre + 'IMP_%s();' % IAT[int(m.group(1), 16)]
            o = parse_op(rest)
            return 't = %s; ' % rd(o, 4) + pre + 'av_icall(t);'
        if mn == 'jmp':
            m = re.match(r'^0x([0-9a-f]+)$', rest)
            if m:
                tgt = int(m.group(1), 16)
                if tgt in self.funcset and tgt != self.entry:
                    return 'F_%08x(); return;' % tgt
                return 'goto L_%08x;' % tgt
            m = re.match(r'^DWORD PTR ds:0x([0-9a-f]+)$', rest)
            if m and int(m.group(1), 16) in IAT:
                return 'IMP_%s(); return;' % IAT[int(m.group(1), 16)]
            if a in self.cfg['jtables']:
                o = parse_op(rest)
                tg = sorted(set(self.cfg['jtables'][a]))
                cs = ' '.join('case 0x%08xu: goto L_%08x;' % (x, x) for x in tg)
                return 't = %s; switch (t) { %s default: av_badjump(0x%08xu, t); }' % (rd(o, 4), cs, a)
            o = parse_op(rest)
            return 't = %s; av_icall(t); return;' % rd(o, 4)
        if mn == 'jecxz':
            return 'if (ECX == 0) goto L_%08x;' % int(rest, 16)
        if mn == 'loop':
            return 'ECX -= 1u; if (ECX != 0) goto L_%08x;' % int(rest, 16)
        if mn == 'hlt':
            return 'av_trap(0x%08xu, "hlt");' % a
        if mn == '(bad)':
            return 'av_trap(0x%08xu, "bad instruction"); return;' % a
        # jcc
        cc = mn[1:]
        return 'if (%s) goto L_%08x;' % (self.cond(cc), int(rest, 16))

    def succs(self, a, code):
        ln, txt, bs = self.cfg['insns'][a]
        mn, rest, rep = split_mn(txt)
        nxt = a + ln
        if mn in ('ret', 'hlt', '(bad)'):
            return []
        if mn == 'jmp':
            m = re.match(r'^0x([0-9a-f]+)$', rest)
            if m:
                t = int(m.group(1), 16)
                return [t] if t in code and not (t in self.funcset and t != self.entry) else []
            if a in self.cfg['jtables']:
                return [t for t in set(self.cfg['jtables'][a]) if t in code]
            return []
        if (mn.startswith('j') or mn == 'loop'):
            t = int(rest, 16)
            return [x for x in (t, nxt) if x in code]
        return [nxt] if nxt in code else []

    def liveness(self, code):
        addrs = sorted(code)
        info = {}
        succ = {}
        for a in addrs:
            info[a] = flaginfo(self.cfg['insns'][a][1])
            succ[a] = self.succs(a, code)
        live_in = dict((a, 0) for a in addrs)
        live_out = dict((a, 0) for a in addrs)
        changed = True
        while changed:
            changed = False
            for a in reversed(addrs):
                lo = 0
                for b in succ[a]:
                    lo |= live_in[b]
                use, kill = info[a]
                li = (lo & ~kill) | use
                if lo != live_out[a] or li != live_in[a]:
                    live_out[a] = lo; live_in[a] = li; changed = True
        return live_out, info

    def lift(self, code, leaders):
        addrs = sorted(code)
        live_out, finfo = self.liveness(code)
        self.pending = None
        out = []
        out.append('static void F_%08x(void)\n{' % self.entry)
        out.append('    u32 t, t2, tr, tc, ta, tf; u32 fo = 0, fa = 0, fb = 0, fr = 0, fc = 0;')
        out.append('    (void)t; (void)t2; (void)tr; (void)tc; (void)ta; (void)tf; (void)fo; (void)fa; (void)fb; (void)fr; (void)fc;')
        if self.entry != addrs[0]:
            out.append('    goto L_%08x;' % self.entry)
        prev_falls = None
        jumped = set()
        for i, a in enumerate(addrs):
            ln, txt, bs = self.cfg['insns'][a]
            if prev_falls is not None and prev_falls != a:
                out.append('    goto L_%08x;' % prev_falls)
                jumped.add(prev_falls)
            if a in leaders or a == self.entry:
                out.append('L_%08x:' % a)
                out.append('    AV_COV(0x%08xu);' % a)
                self.static = None
            if a in getattr(self, 'probes', ()):
                out.append('    av_probe(0x%08xu); /* read-only observation hook, see src/probes.txt */' % a)
            mn = txt.split(' ')[0]
            flowk = mn in ('ret', 'call', 'jmp', 'hlt', 'jecxz', 'loop', '(bad)') or (mn.startswith('j'))
            self.live = live_out[a]
            self.fuse = False
            nx = a + ln
            if not flowk and nx in code and nx not in leaders and self.pending is None:
                nmn = split_mn(self.cfg['insns'][nx][1])[0]
                use_n, _ = finfo[nx]
                if (nmn.startswith('j') and nmn not in ('jmp', 'jecxz', 'loop')) or nmn.startswith('set'):
                    if not (live_out[nx] & finfo[a][1]) and use_n:
                        self.fuse = True
                        cc = nmn[1:] if nmn.startswith('j') else nmn[3:]
                        self.fuse_cc = CC_ALIAS.get(cc, cc)
            try:
                c = self.flow(a, a + ln, txt) if flowk else self.lift_insn(a)
            except Unsupported as e:
                c = 'av_trap(0x%08xu, "%s");' % (a, (txt + ' : ' + str(e)).replace('"', "'"))
            if mn == 'call':
                self.static = None
            if self.pending is not None and not self.fuse:
                raise Exception('dangling fused flags at %x' % a)
            out.append('    %s /* %08x: %s */' % (c, a, txt.replace('*/', '* /')))
            if mn in ('ret', 'jmp', 'hlt', '(bad)'):
                prev_falls = None
            else:
                prev_falls = a + ln
        if prev_falls is not None:
            out.append('    goto L_%08x;' % prev_falls)
        out.append('}')
        # labels needed
        text = '\n'.join(out)
        used = set(re.findall(r'goto L_([0-9a-f]{8})', text))
        defined = set(re.findall(r'^L_([0-9a-f]{8}):', text, re.M))
        missing = used - defined
        if missing:
            # target outside recovered code (e.g. fell into another function): treat as tail call
            for mm in missing:
                text = text.replace('goto L_%s;' % mm, 'F_%s(); return;' % mm)
                self.extra_funcs.add(int(mm, 16))
        # strip unused labels
        def keep(m):
            return m.group(0) if m.group(1) in used else ''
        text = re.sub(r'^L_([0-9a-f]{8}):\n', lambda m: m.group(0) if m.group(1) in used else '', text, flags=re.M)
        return text
