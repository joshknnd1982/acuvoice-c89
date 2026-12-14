# AcuVoice synthesizer driver for NVDA.
# Speech engine: avlib, a portable C reimplementation of AcuVoice avcore.dll 3.02,
# loaded from lib/x86/acuvoice.dll (32-bit NVDA) or lib/x64/acuvoice.dll (64-bit NVDA).
# Voice and dictionary data are in the data folder next to this file.
# Written for Python 3.7 syntax (32-bit NVDA 2023.x) through Python 3.13 (64-bit NVDA 2026.x).

import ctypes
import os
import queue
import re
import tempfile
import threading
import unicodedata

import config
import nvwave
from logHandler import log
from synthDriverHandler import SynthDriver as BaseSynthDriver, synthIndexReached, synthDoneSpeaking
from speech.commands import IndexCommand, BreakCommand, RateCommand, VolumeCommand

try:
	import addonHandler
	addonHandler.initTranslation()
except Exception:
	pass
try:
	_
except NameError:
	def _(s):
		return s

SAMPLE_RATE = 8000
HERE = os.path.dirname(os.path.abspath(__file__))
DATA_DIR = os.path.join(HERE, "data")
SNDBANK_DIR = os.path.join(DATA_DIR, "Ulaw08Sb")
DICT_DIR = os.path.join(DATA_DIR, "Dictfls")

# The original engine stalls on some long inputs (about 1% of long prose
# paragraphs). Text is therefore sent in pieces of at most this many
# characters, split at sentence ends where possible; the library also stops a
# stalled call after a work limit (status -1001).
MAX_UTTERANCE = 400
ERR_WORKLIMIT = -1001

# the engine starts a new utterance at most every MAX_MARKS indexes
MAX_MARKS = 4000

AUDIO_CALLBACK = ctypes.CFUNCTYPE(
	ctypes.c_int, ctypes.c_void_p, ctypes.POINTER(ctypes.c_short), ctypes.c_int, ctypes.c_int)

_dll = None


def _loadDll():
	global _dll
	if _dll is not None:
		return _dll
	arch = "x64" if ctypes.sizeof(ctypes.c_void_p) == 8 else "x86"
	dll = ctypes.CDLL(os.path.join(HERE, "lib", arch, "acuvoice.dll"))
	dll.avd_version.restype = ctypes.c_int
	if dll.avd_version() < 0x0200:
		raise RuntimeError("acuvoice.dll is too old")
	dll.avd_open.restype = ctypes.c_int
	dll.avd_open.argtypes = [ctypes.c_wchar_p, ctypes.c_wchar_p, ctypes.c_wchar_p]
	dll.avd_close.restype = None
	dll.avd_close.argtypes = []
	dll.avd_abort.restype = None
	dll.avd_abort.argtypes = []
	dll.avd_last_error.restype = ctypes.c_char_p
	dll.avd_last_error.argtypes = []
	dll.avd_speak.restype = ctypes.c_int
	dll.avd_speak.argtypes = [
		ctypes.c_char_p, ctypes.c_int, ctypes.c_int, AUDIO_CALLBACK, ctypes.c_void_p,
		ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int), ctypes.c_int]
	_dll = dll
	return dll


def _outputDevice():
	try:
		return config.conf["audio"]["outputDevice"]
	except KeyError:
		return config.conf["speech"]["outputDevice"]


# characters the engine cannot read, mapped to ASCII
_PUNCT_MAP = {
	"‘": "'", "’": "'", "‚": "'", "‛": "'",
	"“": '"', "”": '"', "„": '"', "″": '"',
	"–": "-", "—": " - ", "―": " - ", "−": "-",
	"…": "...", " ": " ", " ": " ", " ": " ", " ": " ", " ": " ",
	"€": " euros ", "£": " pounds ", "¢": " cents ", "¥": " yen ",
	"•": " ", "·": " ", "°": " degrees ", "½": " one half ", "¼": " one quarter ",
	"¾": " three quarters ", "×": " times ", "÷": " divided by ", "±": " plus or minus ",
}


def _encodeText(text):
	"""Unicode -> the ASCII text the engine reads (accents dropped)."""
	out = []
	for ch in text:
		if ch in _PUNCT_MAP:
			out.append(_PUNCT_MAP[ch])
			continue
		o = ord(ch)
		if o < 0x20 or o == 0x7f:
			out.append(" ")
		elif o < 0x80:
			out.append(ch)
		else:
			base = "".join(c for c in unicodedata.normalize("NFKD", ch) if 0x20 <= ord(c) < 0x7f)
			out.append(base if base else " ")
	return "".join(out)


_SENTENCE_END = re.compile(r'[.!?;:]["\')\]]*\s+')


def _splitSpans(text):
	"""(start, end) spans of text, each at most MAX_UTTERANCE characters,
	cut after sentence ends where possible, then after commas, then at spaces."""
	if len(text) <= MAX_UTTERANCE:
		return [(0, len(text))]
	cuts = [m.end() for m in _SENTENCE_END.finditer(text)]
	spans = []
	start = 0
	while len(text) - start > MAX_UTTERANCE:
		limit = start + MAX_UTTERANCE
		best = max([c for c in cuts if start < c <= limit] or [0])
		if best <= start + MAX_UTTERANCE // 4:
			for sep in (", ", " "):
				i = text.rfind(sep, start + MAX_UTTERANCE // 4, limit)
				if i > start:
					best = i + len(sep)
					break
			else:
				best = limit
		spans.append((start, best))
		start = best
	spans.append((start, len(text)))
	return spans


def _clamp(v, lo, hi):
	return lo if v < lo else hi if v > hi else v


class _Segment(object):
	"""Text spoken as one utterance, with the indexes inside it."""
	def __init__(self, rate, volume):
		self.rate = rate
		self.volume = volume
		self.text = b""
		self.offsets = []   # byte offsets of indexes inside the text
		self.indexes = []   # NVDA index numbers, same order
		self.trailing = []  # indexes after the last text


class _Job(object):
	"""One speak() call: a list of ("segment", _Segment), ("index", n) and
	("break", ms) items."""
	def __init__(self, items, generation):
		self.items = items
		self.generation = generation


def _splitSegment(seg):
	"""Long segments become several utterances (the original engine can stall
	on long text); every index stays with the text it precedes."""
	spans = _splitSpans(seg.text.decode("ascii"))
	if len(spans) == 1:
		return [seg]
	out = []
	marks = list(zip(seg.offsets, seg.indexes))
	for start, end in spans:
		part = _Segment(seg.rate, seg.volume)
		part.text = seg.text[start:end]
		while marks and marks[0][0] < end:
			off, index = marks.pop(0)
			part.offsets.append(max(off - start, 0))
			part.indexes.append(index)
		out.append(part)
	out[-1].trailing = [i for _o, i in marks] + seg.trailing
	return out


class SynthDriver(BaseSynthDriver):
	name = "acuvoice"
	# Translators: name of the synthesizer in the synthesizer selection dialog
	description = _("AcuVoice")

	supportedSettings = (
		BaseSynthDriver.RateSetting(),
		BaseSynthDriver.VolumeSetting(),
	)
	supportedCommands = {
		IndexCommand,
		BreakCommand,
		RateCommand,
		VolumeCommand,
	}
	supportedNotifications = {synthIndexReached, synthDoneSpeaking}

	@classmethod
	def check(cls):
		try:
			_loadDll()
		except Exception:
			log.debugWarning("AcuVoice: engine DLL could not be loaded", exc_info=True)
			return False
		if not (os.path.isdir(SNDBANK_DIR) and os.path.isdir(DICT_DIR)):
			log.debugWarning("AcuVoice: data folder missing: %s" % DATA_DIR)
			return False
		return True

	def __init__(self):
		super(SynthDriver, self).__init__()
		self._dll = _loadDll()
		tempDir = os.path.join(tempfile.gettempdir(), "nvda-acuvoice")
		try:
			os.makedirs(tempDir)
		except OSError:
			pass
		if self._dll.avd_open(SNDBANK_DIR, DICT_DIR, tempDir) != 0:
			raise RuntimeError("AcuVoice engine failed to start: %s" % self._dll.avd_last_error().decode("latin-1"))
		self._rate = 50
		self._volume = 100
		self._generation = 0          # incremented by cancel()
		self._job = None
		self._pending = None          # last audio block not yet fed
		self._marks = []
		self._marksDone = 0
		self._player = nvwave.WavePlayer(
			channels=1,
			samplesPerSec=SAMPLE_RATE,
			bitsPerSample=16,
			outputDevice=_outputDevice(),
		)
		self._queue = queue.Queue()
		self._callback = AUDIO_CALLBACK(self._onAudio)   # keep a reference
		self._thread = threading.Thread(target=self._worker, name="AcuVoice speech")
		self._thread.daemon = True
		self._thread.start()

	def terminate(self):
		self.cancel()
		self._queue.put(None)
		self._thread.join(10)
		self._player.close()
		if not self._thread.is_alive():
			self._dll.avd_close()
		super(SynthDriver, self).terminate()

	# ------------------------------------------------------------------
	# speech

	def speak(self, speechSequence):
		rate, volume = self._rate, self._volume
		items = []
		seg = None

		def closeSegment():
			if seg is not None:
				for part in _splitSegment(seg):
					items.append(("segment", part))
					items.extend(("index", i) for i in part.trailing)

		for item in speechSequence:
			if isinstance(item, str):
				data = _encodeText(item).strip().encode("ascii", "replace")
				if not data:
					continue
				if seg is not None and len(seg.indexes) + len(seg.trailing) > MAX_MARKS:
					closeSegment()
					seg = None
				if seg is None:
					seg = _Segment(rate, volume)
				# indexes so far become markers before this text
				if seg.text:
					seg.text += b" "
				for i in seg.trailing:
					seg.offsets.append(len(seg.text))
					seg.indexes.append(i)
				seg.trailing = []
				seg.text += data
			elif isinstance(item, IndexCommand):
				if seg is None:
					items.append(("index", item.index))
				else:
					seg.trailing.append(item.index)
			elif isinstance(item, BreakCommand):
				closeSegment()
				seg = None
				items.append(("break", item.time))
			elif isinstance(item, (RateCommand, VolumeCommand)):
				if isinstance(item, RateCommand):
					newRate, newVolume = _clamp(int(round(item.newValue)), 0, 100), volume
				else:
					newRate, newVolume = rate, _clamp(int(round(item.newValue)), 0, 100)
				if (newRate, newVolume) != (rate, volume):
					closeSegment()
					seg = None
					rate, volume = newRate, newVolume
		closeSegment()
		self._queue.put(_Job(items, self._generation))

	def cancel(self):
		self._generation += 1
		# drop jobs that have not started
		try:
			while True:
				job = self._queue.get_nowait()
				if job is None:
					self._queue.put(None)
					break
		except queue.Empty:
			pass
		self._dll.avd_abort()
		self._player.stop()

	def pause(self, switch):
		self._player.pause(switch)

	# ------------------------------------------------------------------
	# worker thread

	def _cancelled(self, job):
		return job.generation != self._generation

	def _feedPending(self, onDone=None):
		data = self._pending
		self._pending = None
		if data is None:
			if onDone is None:
				return
			data = b"\0\0\0\0"            # two silent samples to carry the callback
		self._player.feed(data, onDone=onDone)

	def _onAudio(self, user, samples, count, mark):
		job = self._job
		if self._cancelled(job):
			return 1
		if count > 0:
			data = ctypes.string_at(samples, count * 2)
			# keep one block back, so an index can be attached to its end
			self._feedPending()
			self._pending = data
		elif 0 <= mark < len(self._marks):
			# indexes are reported in order; any skipped one goes with the next
			for index in self._marks[self._marksDone:mark + 1]:
				self._notifyIndex(index)
			self._marksDone = max(self._marksDone, mark + 1)
		return 1 if self._cancelled(job) else 0

	def _notifyIndex(self, index):
		self._feedPending(onDone=lambda: synthIndexReached.notify(synth=self, index=index))

	def _speakSegment(self, job, seg):
		n = len(seg.indexes)
		offs = (ctypes.c_int * max(n, 1))(*seg.offsets)
		vals = (ctypes.c_int * max(n, 1))(*range(n))
		self._marks = seg.indexes
		self._marksDone = 0
		rc = self._dll.avd_speak(seg.text, seg.rate, seg.volume, self._callback, None, offs, vals, n)
		if rc < 0 and rc != -2870:     # 2870: nothing to say
			log.debugWarning("AcuVoice: status %d %s" % (
				-rc if rc != ERR_WORKLIMIT else rc, self._dll.avd_last_error().decode("latin-1")))
		# indexes the engine never reached must still be reported, or say all stops
		if not self._cancelled(job):
			for index in self._marks[self._marksDone:]:
				self._notifyIndex(index)
			self._marksDone = len(self._marks)

	def _worker(self):
		while True:
			job = self._queue.get()
			if job is None:
				break
			self._job = job
			self._pending = None
			try:
				for item in job.items:
					if self._cancelled(job):
						break
					kind = item[0]
					if kind == "segment":
						self._speakSegment(job, item[1])
					elif kind == "index":
						self._notifyIndex(item[1])
					elif kind == "break":
						self._feedPending()
						self._pending = b"\0\0" * int(SAMPLE_RATE * item[1] / 1000)
				if not self._cancelled(job):
					self._feedPending()
					self._player.idle()
				self._pending = None
				if not self._cancelled(job):
					synthDoneSpeaking.notify(synth=self)
			except Exception:
				log.error("AcuVoice speech thread", exc_info=True)

	# ------------------------------------------------------------------
	# settings (applied by the DLL: rate as time stretching, 50 = unchanged)

	def _get_rate(self):
		return self._rate

	def _set_rate(self, value):
		self._rate = _clamp(int(value), 0, 100)

	def _get_volume(self):
		return self._volume

	def _set_volume(self, value):
		self._volume = _clamp(int(value), 0, 100)
