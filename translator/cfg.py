"""Control-flow recovery for avcore.dll.

Produces functions (entry -> blocks), jump tables and data-read ranges in .text.
"""
import os
import re, sys, pickle, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from x86dis import Decoder
from pe import PE

pe = PE(os.environ.get('AVCORE_DLL', 'avcore.dll'))
BASE = pe.base
TEXT_LO = BASE + 0x1000
TEXT_HI = BASE + 0x1000 + 0x4f0b0

def rd32(a):
    return pe.u32(a - BASE)

def rd8(a):
    return pe.data[pe.rva2off(a - BASE)]

COND_J = {'jo', 'jno', 'jb', 'jae', 'je', 'jne', 'jbe', 'ja', 'js', 'jns', 'jp', 'jnp',
          'jl', 'jge', 'jle', 'jg', 'jecxz', 'loop'}

def mnem(txt):
    t = txt.split(' ')
    if t[0] in ('rep', 'repz', 'repnz', 'repe', 'repne', 'lock'):
        return t[0] + ' ' + t[1]
    return t[0]

HEX = re.compile(r'^0x([0-9a-f]+)$')

class CFG:
    def __init__(self, roots, extra_func_roots=()):
        self.d = Decoder()
        self.funcs = set(roots) | set(extra_func_roots)
        self.jtables = {}      # jmp addr -> list of targets (indexed)
        self.jt_index = {}     # jmp addr -> (index-kind info)
        self.text_reads = set()  # (addr,len) ranges of .text read as data
        self.insns = {}
        self._discover()

    def ins(self, a):
        if a not in self.insns:
            self.insns[a] = self.d.decode(a)
        return self.insns[a]

    def prev_insns(self, a, n):
        """Walk back n instructions in linear sweep order."""
        res = []
        sweep = self.d.sweep
        b = a
        for _ in range(n):
            for back in range(1, 16):
                c = b - back
                if c in sweep and c + sweep[c][0] == b:
                    res.append((c, sweep[c][1]))
                    b = c
                    break
            else:
                break
        return res

    def jump_table(self, a, txt):
        m = re.match(r'jmp DWORD PTR \[(e[a-z]{2})\*4\+0x([0-9a-f]+)\]$', txt)
        if not m:
            raise Exception('unhandled indirect jump %x: %s' % (a, txt))
        reg, tab = m.group(1), int(m.group(2), 16)
        prev = self.prev_insns(a, 8)
        count = None; btab = None; bcount = None
        for pa, pt in prev:
            mb = re.match(r'(?:mov|movzx) (\w+),BYTE PTR \[(e[a-z]{2})\+0x([0-9a-f]+)\]$', pt)
            if mb and btab is None:
                btab = int(mb.group(3), 16)
                breg = mb.group(2)
            mc = re.match(r'cmp (e[a-z]{2}),0x([0-9a-f]+)$', pt)
            if mc:
                count = int(mc.group(2), 16) + 1
                break
            mc = re.match(r'and (e[a-z]{2}),0x([0-9a-f]+)$', pt)
            if mc and mc.group(1) == reg:
                count = int(mc.group(2), 16) + 1
                break
        if count is None:
            raise Exception('no bound for jump table at %x' % a)
        if btab is not None:
            bvals = [rd8(btab + i) for i in range(count)]
            self.text_reads.add((btab, count))
            n = max(bvals) + 1
            self.jt_index[a] = ('byte', btab, count)
        else:
            n = count
            self.jt_index[a] = ('direct', None, count)
        targets = [rd32(tab + 4 * i) for i in range(n)]
        self.text_reads.add((tab, 4 * n))
        for t in targets:
            assert TEXT_LO <= t < TEXT_HI, (hex(a), hex(t))
        self.jtables[a] = targets
        return targets

    def succ(self, a):
        """returns (fallthrough or None, [branch targets], [call targets], kind)"""
        ln, txt, bs = self.ins(a)
        m = mnem(txt)
        nxt = a + ln
        ops = txt[len(m):].strip()
        if m == 'ret' or m == 'hlt':
            return None, [], [], 'ret'
        if m == 'jmp':
            h = HEX.match(ops)
            if h:
                return None, [int(h.group(1), 16)], [], 'jmp'
            if re.match(r'jmp DWORD PTR ds:0x1006[0-9a-f]{4}$', txt):
                return None, [], [], 'jmpimp'
            if re.match(r'jmp (e[a-z]{2}|DWORD PTR \[e[a-z]{2}[^*]*\])$', txt):
                return None, [], [], 'ijmp'
            try:
                return None, self.jump_table(a, txt), [], 'jmptab'
            except Exception as e:
                self.jtables.pop(a, None)
                return None, [], [], 'bad'
        if m in COND_J:
            return nxt, [int(HEX.match(ops).group(1), 16)], [], 'jcc'
        if m == 'call':
            h = HEX.match(ops)
            if h:
                return nxt, [], [int(h.group(1), 16)], 'call'
            return nxt, [], [], 'icall'
        if '(bad)' in txt:
            return None, [], [], 'bad'
        return nxt, [], [], 'seq'

    def _discover(self):
        work = list(self.funcs)
        seen_code = set()
        while work:
            a = work.pop()
            if a in seen_code:
                continue
            seen_code.add(a)
            f, br, calls, kind = self.succ(a)
            for c in calls:
                if c not in self.funcs:
                    self.funcs.add(c)
                work.append(c)
            work += br
            if f is not None:
                work.append(f)
        self.code = seen_code

    def function_blocks(self, entry):
        """Instruction addresses belonging to the function starting at entry.
        Direct jumps to other function entries are tail calls."""
        res = set(); work = [entry]; leaders = {entry}
        while work:
            a = work.pop()
            if a in res:
                continue
            res.add(a)
            f, br, calls, kind = self.succ(a)
            for t in br:
                if t in self.funcs and t != entry:
                    continue  # tail call
                leaders.add(t)
                work.append(t)
            if f is not None:
                if kind == 'jcc':
                    leaders.add(f)
                work.append(f)
        return res, leaders

def address_taken(g):
    """code addresses referenced as immediates in code or as dwords in data sections"""
    cands = set()
    for a in g.code:
        txt = g.insns[a][1]
        if txt.startswith(('call', 'j')):
            continue
        for h in re.findall(r'0x(100[0-4][0-9a-f]{4})\b', txt):
            cands.add(int(h, 16))
    for name, va, vs, rp, rs in pe.sections:
        if name in ('.rdata', '.data'):
            for o in range(rp, rp + min(vs, rs) - 3):
                v = struct.unpack_from('<I', pe.data, o)[0]
                if TEXT_LO <= v < TEXT_HI:
                    cands.add(v)
    jt = set()
    for ts in g.jtables.values():
        jt |= set(ts)
    sweep = g.d.sweep
    def in_tables(c):
        return any(a <= c < a + n for a, n in g.text_reads)
    return {c for c in cands if TEXT_LO <= c < TEXT_HI and c in sweep and c not in jt and c not in g.code and not in_tables(c)}

if __name__ == '__main__':
    roots = [BASE + v for v in pe.exports.values()] + [BASE + pe.entry]
    extra = [int(x, 16) for x in sys.argv[1:]]
    g = CFG(roots, extra)
    for it in range(5):
        at = address_taken(g)
        print('address-taken roots added:', len(at))
        if not at:
            break
        g = CFG(roots, set(extra) | at | (g.funcs - set(roots)))
    import collections
    mn = collections.Counter(mnem(g.ins(a)[1]) for a in g.code)
    print('functions', len(g.funcs), 'insns', len(g.code), 'jtables', len(g.jtables))
    print(sorted(mn.items(), key=lambda x: -x[1]))
    pickle.dump(dict(funcs=sorted(g.funcs), insns=g.insns, jtables=g.jtables, jt_index=g.jt_index,
                     text_reads=sorted(g.text_reads), code=g.code), open(os.path.join(os.environ.get('AVWORK', '.'), 'cfg.pkl'), 'wb'))
