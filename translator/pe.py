"""Minimal PE32 parser: sections, exports, imports. Usage as module."""
import struct, sys

class PE:
    def __init__(self, path):
        self.data = open(path, 'rb').read()
        d = self.data
        e_lfanew = struct.unpack_from('<I', d, 0x3c)[0]
        self.nsec = struct.unpack_from('<H', d, e_lfanew + 6)[0]
        opt = e_lfanew + 24
        self.entry = struct.unpack_from('<I', d, opt + 16)[0]
        self.base = struct.unpack_from('<I', d, opt + 28)[0]
        self.sizeimage = struct.unpack_from('<I', d, opt + 56)[0]
        dd = opt + 96
        self.dirs = [struct.unpack_from('<II', d, dd + 8 * i) for i in range(16)]
        szopt = struct.unpack_from('<H', d, e_lfanew + 20)[0]
        sh = opt + szopt
        self.sections = []
        for i in range(self.nsec):
            name = d[sh:sh + 8].rstrip(b'\0').decode()
            vsize, va, rawsize, rawptr = struct.unpack_from('<IIII', d, sh + 8)
            self.sections.append((name, va, vsize, rawptr, rawsize))
            sh += 40
        self.exports = self._exports()
        self.imports = self._imports()

    def rva2off(self, rva):
        for name, va, vs, rp, rs in self.sections:
            if va <= rva < va + max(vs, rs):
                return rva - va + rp
        raise ValueError(hex(rva))

    def cstr(self, rva):
        o = self.rva2off(rva)
        return self.data[o:self.data.index(b'\0', o)].decode('latin1')

    def u32(self, rva):
        return struct.unpack_from('<I', self.data, self.rva2off(rva))[0]

    def _exports(self):
        rva, sz = self.dirs[0]
        if not rva:
            return {}
        o = self.rva2off(rva)
        (_, _, _, _, nameRva, ordBase, nFunc, nNames, aFunc, aNames, aOrd) = struct.unpack_from('<IIHHIIIIIII', self.data, o)
        res = {}
        for i in range(nNames):
            nm = self.cstr(self.u32(aNames + 4 * i))
            ordi = struct.unpack_from('<H', self.data, self.rva2off(aOrd + 2 * i))[0]
            res[nm] = self.u32(aFunc + 4 * ordi)
        return res

    def _imports(self):
        """returns list of (dll, name, iat_rva)"""
        rva, sz = self.dirs[1]
        res = []
        o = self.rva2off(rva)
        while True:
            oft, ts, fc, nameRva, ft = struct.unpack_from('<IIIII', self.data, o)
            if not nameRva:
                break
            dll = self.cstr(nameRva)
            t = oft or ft
            i = 0
            while True:
                v = self.u32(t + 4 * i)
                if not v:
                    break
                if v & 0x80000000:
                    nm = '#%d' % (v & 0xffff)
                else:
                    nm = self.cstr(v + 2)
                res.append((dll, nm, ft + 4 * i))
                i += 1
            o += 20
        return res

if __name__ == '__main__':
    p = PE(sys.argv[1])
    print('base %x entry %x' % (p.base, p.entry))
    for s in p.sections: print('sec', s[0], hex(s[1]), hex(s[2]))
    for k, v in sorted(p.exports.items(), key=lambda x: x[1]): print('exp %08x %s' % (p.base + v, k))
    for dll, nm, a in p.imports: print('imp %08x %s!%s' % (p.base + a, dll, nm))
