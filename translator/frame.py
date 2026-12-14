"""Frame-annotated listing of a function: rewrites [esp+N] as arg/local names.

usage: python3 frame.py ADDR [ADDR...]
"""
import os
import sys, re, pickle, json
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift import IAT
from cfg import CFG

g = pickle.load(open(os.path.join(os.environ.get('AVWORK', '.'), 'cfg.pkl'), 'rb'))
ins = g['insns']
FN = json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'fnames.json')))
from pe import PE
pe = PE(os.environ.get('AVCORE_DLL', 'avcore.dll'))

STD_ARGS = {'CreateFileA': 7, 'CloseHandle': 1, 'SetFilePointer': 4, 'GetFileSize': 2, 'WriteFile': 5, 'ReadFile': 5,
            'LocalFree': 1, 'LocalLock': 1, 'LocalAlloc': 2, 'LocalUnlock': 1, 'LocalHandle': 1,
            'GetPrivateProfileStringA': 6, 'WritePrivateProfileStringA': 4, 'lstrcpyA': 2, 'lstrcatA': 2,
            'lstrlenA': 1, 'lstrcmpA': 2, 'MessageBoxA': 4, 'GetFileAttributesA': 1, 'GetLastError': 0,
            'EnterCriticalSection': 1, 'LeaveCriticalSection': 1, 'InitializeCriticalSection': 1,
            'DeleteCriticalSection': 1, 'HeapAlloc': 3, 'HeapFree': 3, 'HeapReAlloc': 4, 'wsprintfA': 0}

class Lite(CFG):
    def __init__(self, d):
        from x86dis import Decoder
        self.d = Decoder(); self.insns = d['insns']; self.jtables = d['jtables']; self.jt_index = d['jt_index']
        self.text_reads = set(d['text_reads']); self.funcs = set(d['funcs'])
L = Lite(g)

_retn = {}
def callee_pops(f):
    if f in _retn:
        return _retn[f]
    _retn[f] = 0
    try:
        code, _ = L.function_blocks(f)
    except Exception:
        return 0
    for a in code:
        t = ins[a][1]
        m = re.match(r'^ret 0x([0-9a-f]+)$', t)
        if m:
            _retn[f] = int(m.group(1), 16)
            break
    return _retn[f]

def name(a):
    n = FN.get('%08x' % a)
    return n or ('sub_%08x' % a)

def depth_map(entry):
    code, leaders = L.function_blocks(entry)
    depth = {entry: 0}
    regimp = {}
    for a in code:
        m = re.match(r'^mov (e[a-z]{2}),DWORD PTR ds:0x([0-9a-f]+)$', ins[a][1])
        if m and int(m.group(2), 16) in IAT:
            regimp[m.group(1)] = IAT[int(m.group(2), 16)]
    work = [entry]
    while work:
        a = work.pop()
        d = depth[a]
        l, t, b = ins[a]
        nd = d
        m = re.match(r'^push ', t)
        if m: nd = d + 4
        if t.startswith('pop '): nd = d - 4
        m = re.match(r'^sub esp,0x([0-9a-f]+)$', t)
        if m: nd = d + int(m.group(1), 16)
        m = re.match(r'^add esp,0x([0-9a-f]+)$', t)
        if m: nd = d - int(m.group(1), 16)
        m = re.match(r'^call 0x([0-9a-f]+)$', t)
        if m:
            tg = int(m.group(1), 16)
            nd = d - callee_pops(tg)
            if name(tg) == 'crt_chkstk':
                nd = None  # frame size in eax; handled below
        m = re.match(r'^call DWORD PTR ds:0x([0-9a-f]+)$', t)
        if m and int(m.group(1), 16) in IAT:
            nd = d - 4 * STD_ARGS.get(IAT[int(m.group(1), 16)], 0)
        m = re.match(r'^call (e[a-z]{2})$', t)
        if m and m.group(1) in regimp:
            nd = d - 4 * STD_ARGS.get(regimp[m.group(1)], 0)
        if nd is None:
            # mov eax,N ; call _chkstk  -> esp -= N
            prev = [x for x in code if x < a]
            pa = max(prev)
            mm = re.match(r'^mov eax,0x([0-9a-f]+)$', ins[pa][1])
            nd = d + int(mm.group(1), 16)
        succ = []
        f, br, calls, kind = L.succ(a)
        for x in br:
            if x in code: succ.append(x)
        if f is not None and f in code: succ.append(f)
        for x in succ:
            if x not in depth:
                depth[x] = nd
                work.append(x)
    return code, depth

def annotate(entry):
    code, depth = depth_map(entry)
    out = ['%08x <%s>:' % (entry, name(entry))]
    for a in sorted(code):
        l, t, b = ins[a]
        d = depth.get(a, 0)
        def rep(m):
            off = int(m.group(1), 16) if m.group(1) else 0
            x = off - d   # relative to entry esp (return address at 0)
            if x >= 4:
                return '[arg%d%s]' % ((x - 4) // 4 + 1, '+%d' % ((x - 4) % 4) if (x - 4) % 4 else '')
            if x == 0:
                return '[retaddr]'
            return '[local_%x]' % (-x)
        t2 = re.sub(r'\[esp(?:\+0x([0-9a-f]+))?\]', rep, t)
        m = re.match(r'^(call|jmp) 0x([0-9a-f]+)$', t2)
        if m and int(m.group(2), 16) in L.funcs:
            t2 += '   ; ' + name(int(m.group(2), 16))
        for h in re.findall(r'0x(100[5-6][0-9a-f]{4})', t2):
            v = int(h, 16)
            if v in IAT:
                t2 += '   ; ' + IAT[v]
            else:
                try:
                    s = pe.cstr(v - pe.base)
                    if 2 <= len(s) < 60 and all(32 <= ord(c) < 127 or c in '\r\n' for c in s):
                        t2 += '   ; %r' % s
                except Exception:
                    pass
        if t2 == 'nop':
            continue
        out.append('  %08x [%3x] %s' % (a, d, t2))
    return '\n'.join(out)

if __name__ == '__main__':
    for x in sys.argv[1:]:
        print(annotate(int(x, 16)))
        print()
