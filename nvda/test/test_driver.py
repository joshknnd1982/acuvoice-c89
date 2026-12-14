import os, sys, time, threading, subprocess, tempfile, struct, glob
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [os.path.join(HERE, "fakenvda"), os.path.join(HERE, "build")]
import nvwave, synthDriverHandler as sdh, logHandler
from speech.commands import *
import acuvoice, ctypes

AVSAY = os.environ["AVSAY"]
AVDATA = os.environ["AVDATA"]
warnings = []
logHandler.log.debugWarning = lambda m, exc_info=False: warnings.append(m)

events = []
def _idx(synth, index):
    events.append(("index", index)); nvwave.LOG.append(("index", len(synth._player.audio)))
sdh.synthIndexReached.register(_idx)
done = threading.Event()
sdh.synthDoneSpeaking.register(lambda synth: (events.append(("done",)), done.set()))

def ulaw(u):
    u = ~u & 0xff
    mag = (((u & 0x0f) << 3) + 0x84) << ((u >> 4) & 7)
    mag -= 0x84
    return -mag if u & 0x80 else mag
ULAW = [ulaw(i) for i in range(256)]

def reference(text):
    """16-bit PCM of the engine's raw output for text (avsay -r: avlib, verified
    byte-identical to the original avcore.dll)"""
    with tempfile.TemporaryDirectory() as d:
        open(os.path.join(d, "t.txt"), "wb").write(text.encode("ascii"))
        subprocess.run([AVSAY, "-s", AVDATA + "/Ulaw08Sb/", "-d", AVDATA + "/Dictfls/", "-t", d + "/", "-r",
                        "-f", os.path.join(d, "t.txt"), os.path.join(d, "o.raw")], check=True)
        raw = open(os.path.join(d, "o.raw"), "rb").read()
    return struct.pack("<%dh" % len(raw), *[ULAW[b] for b in raw])

def say(s, seq, timeout=30):
    events.clear(); done.clear(); nvwave.LOG.clear(); s._player.audio = bytearray()
    s.speak(seq); ok = done.wait(timeout)
    return ok, bytes(s._player.audio)

assert acuvoice.SynthDriver.check()
s = acuvoice.SynthDriver()
import speech.commands as sc; sc._Prosody.synth = s
assert (s.rate, s.volume) == (50, 100)

# word starts (samples) of a text, straight from the library (the .so exports avlib too)
lib = s._dll
lib.av_stream_begin.argtypes = [ctypes.c_char_p, ctypes.c_int]
lib.av_stream_next.argtypes = [ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(ctypes.c_ulong)]
lib.av_stream_words.argtypes = [ctypes.POINTER(ctypes.POINTER(ctypes.c_ulong))]
def word_starts(text):
    assert lib.av_stream_begin(text.encode(), 0) == 0
    seg, n, w, out, base = ctypes.c_void_p(), ctypes.c_ulong(), ctypes.POINTER(ctypes.c_ulong)(), [], 0
    while lib.av_stream_next(ctypes.byref(seg), ctypes.byref(n)) == 1:
        k = lib.av_stream_words(ctypes.byref(w)); out += [base + w[i] for i in range(k)]; base += n.value
    lib.av_stream_end()
    return out

# 1. say all with one word per line: ONE utterance, each index where its word starts
seq = []
for i, word in enumerate(["this", "is", "a", "test"]):
    seq += [word, IndexCommand(i + 1)]
ok, audio = say(s, seq)
pos = [v // 2 for k, v in nvwave.LOG if k == "index"]
ws = word_starts("this is a test")
print("one word per line:", events, "index samples", pos, "word starts", ws)
assert ok and events == [("index", 1), ("index", 2), ("index", 3), ("index", 4), ("done",)]
assert audio == reference("this is a test"), "must be a single utterance"
assert pos == ws[1:] + [len(audio) // 2]

# say all by sentence: one utterance, indexes at the start of the next sentence
lines = ["Hello world, this is a test.", "The quick brown fox jumps over the lazy dog.", "I have 123 apples and $4.50."]
seq = []
for i, line in enumerate(lines):
    seq += [line, IndexCommand(i + 1)]
t0 = time.time(); ok, audio = say(s, seq)
joined = " ".join(lines)
pos = [v // 2 for k, v in nvwave.LOG if k == "index"]
ws = word_starts(joined)
print("say all:", events, "index samples", pos, "%.2fs" % (time.time() - t0))
assert ok and events == [("index", 1), ("index", 2), ("index", 3), ("done",)], events
assert audio == reference(joined), "rate 50 / volume 100 must be the exact engine output"
assert pos == [ws[6], ws[6 + 9], len(audio) // 2], (pos, ws)

# 2. strings without an index between them are one utterance
ok, audio = say(s, ["Start", "button", IndexCommand(4)])
assert ok and audio == reference("Start button") and events == [("index", 4), ("done",)]

# 3. volume is scaled in the DLL (rate 50: no stretching)
ref = reference("Volume test.")
s.volume = 50
ok, audio = say(s, ["Volume test."])
a = struct.unpack("<%dh" % (len(audio) // 2), audio); r = struct.unpack("<%dh" % (len(ref) // 2), ref)
assert len(a) == len(r) and all(abs(x - y * 0.5) <= 0.5 for x, y in zip(a, r))
s.volume = 0
ok, audio = say(s, ["Volume test."])
assert not any(audio)
s.volume = 100

# 4. rate is time stretching: 50 = unchanged, length scales with 1/speed
text = "The rain in Spain stays mainly in the plain, said the professor."
base = len(reference(text)) // 2
mid = word_starts(text)[len(text[:text.index("said")].split())]
for rate, speed in ((0, 0.5), (25, 2 ** -0.5), (75, 2.0), (100, 4.0)):
    s.rate = rate
    half = text.index("said")
    ok, audio = say(s, [text[:half], IndexCommand(6), text[half:], IndexCommand(7)])
    n = len(audio) // 2
    p6 = [v // 2 for k, v in nvwave.LOG if k == "index"][0]
    print("rate %3d: %6d samples, expected ~%d; mid index at %d, expected ~%d" % (rate, n, base / speed, p6, mid / speed))
    assert ok and abs(n - base / speed) <= 2 and events == [("index", 6), ("index", 7), ("done",)]
    assert abs(p6 - mid / speed) <= 600 / speed + 64
    peak = max(abs(x) for x in struct.unpack("<%dh" % n, audio))
    assert 8000 < peak <= 32767
s.rate = 50
ok, audio = say(s, [text]); assert audio == reference(text)

# 5. rate / volume commands inside a sequence start a new utterance
ok, audio = say(s, ["Normal", RateCommand(offset=30), "faster", RateCommand(), "normal", IndexCommand(1)])
assert ok and events == [("index", 1), ("done",)]
assert len(audio) < len(reference("Normal")) + len(reference("faster")) + len(reference("normal"))

# 6. break = silence of the given length
ok, audio = say(s, ["One", BreakCommand(500), "two", IndexCommand(2)])
assert ok and len(audio) == len(reference("One")) + 2 * 4000 + len(reference("two"))

# 7. cancel in the middle
events.clear(); done.clear()
s.speak(["This is a long sentence that will be interrupted before it ends. " * 5, IndexCommand(9)])
time.sleep(0.05); s.cancel(); time.sleep(0.5)
print("after cancel:", events)
assert ("done",) not in events and ("index", 9) not in events

# 8. only an index; empty text; unicode
ok, _a = say(s, [IndexCommand(7)]); assert ok and events == [("index", 7), ("done",)]
ok, _a = say(s, ["", "   ", IndexCommand(8)]); assert ok and events == [("index", 8), ("done",)]
ok, audio = say(s, ["Café “quoted” — naïve 中文 50€ \\pit=200\\ end.", IndexCommand(1)])
assert ok and events == [("index", 1), ("done",)] and len(audio) > 0

# 9. inputs on which the original engine stalls: split into shorter utterances, all indexes arrive
hangs = [l.split()[0] for l in open(os.path.join(HERE, "..", "..", "tests", "expected.txt")) if l.rstrip().endswith("HANG")]
warnings.clear()
t0 = time.time()
for i, h in enumerate(hangs):
    text = open(os.path.join(HERE, "..", "..", "tests", "corpus", h + ".txt"), "rb").read().decode("latin-1")
    ok, audio = say(s, [text, IndexCommand(1000 + i)], timeout=60)
    assert ok and events == [("index", 1000 + i), ("done",)] and len(audio) > 8000 * 20, (h, events)
print("%d stalling texts spoken in %.1fs, warnings: %s" % (len(hangs), time.time() - t0, warnings))
assert not any("1001" in w for w in warnings)

# 10. a whole paragraph per index (say all through a long document)
paras = [open(f, "rb").read().decode("latin-1") for f in sorted(glob.glob(os.path.join(HERE, "..", "..", "tests", "corpus", "b02*.txt")))[:40]]
seq = []
for i, p in enumerate(paras):
    seq += [p, IndexCommand(i)]
t0 = time.time(); ok, audio = say(s, seq, timeout=120)
idx = [e[1] for e in events if e[0] == "index"]
pos = [v for k, v in nvwave.LOG if k == "index"]
print("document: %d paragraphs, %.0f s of audio, %.2fs" % (len(paras), len(audio) / 16000.0, time.time() - t0))
assert ok and idx == list(range(len(paras))) and pos == sorted(pos) and pos[-1] == len(audio)

s.terminate()
print("OK")
