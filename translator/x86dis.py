"""Instruction decoding via objdump, with recursive-descent re-sync.

decode(addr) -> (length, mnemonic_text, bytes) for the instruction at addr.
"""
import os
import subprocess, re

DLL = os.environ.get('AVCORE_DLL', 'avcore.dll')
LINE = re.compile(r'^\s*([0-9a-f]+):\t([0-9a-f ]+?)\s*\t(.*)$')

def _run(start=None, stop=None):
    cmd = ['objdump', '-d', '-M', 'intel', '--insn-width=16']
    if start is not None:
        cmd += ['--start-address=0x%x' % start, '--stop-address=0x%x' % stop]
    cmd.append(DLL)
    out = subprocess.run(cmd, capture_output=True, text=True).stdout
    res = {}
    for l in out.splitlines():
        m = LINE.match(l)
        if not m:
            continue
        a = int(m.group(1), 16)
        bs = bytes(int(x, 16) for x in m.group(2).split())
        txt = re.sub(r'\s+', ' ', m.group(3).strip())
        txt = re.sub(r'\s*<[^>]*>$', '', txt)
        res[a] = (len(bs), txt, bs)
    return res

class Decoder:
    def __init__(self):
        self.sweep = _run()
        self.extra = {}

    def decode(self, a):
        if a in self.sweep:
            return self.sweep[a]
        if a in self.extra:
            return self.extra[a]
        r = _run(a, a + 64)
        for k, v in r.items():
            self.extra.setdefault(k, v)
        return self.extra[a]
