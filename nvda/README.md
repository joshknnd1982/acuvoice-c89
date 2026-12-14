# AcuVoice add-on for NVDA

An NVDA synthesizer driver for avlib, the portable C reimplementation of the
AcuVoice 3.02 engine.

```
nvda/
  build_addon.bat            builds both DLLs and acuvoice-<version>.nvda-addon
  dll/acuvoicedll.c          flat C (cdecl) interface: PCM conversion, volume, time stretching
  addon/manifest.ini
  addon/doc/en/readme.html   user documentation shown by the add-on store/manager
  addon/synthDrivers/acuvoice/__init__.py     the driver
  test/                      Linux test harness with stand-in NVDA modules
```

## Building

1. Copy the AcuVoice voice and dictionary files into `data/` in the root of
   the repository (`data/Ulaw08Sb`, `data/Dictfls`; see `data/README.md`).
2. Install both MinGW-w64 toolchains. With MSYS2, open the MSYS2 shell and
   run `pacman -S mingw-w64-i686-gcc mingw-w64-x86_64-gcc`.
3. From a normal command prompt:

```bat
cd nvda
build_addon.bat
```

If your toolchains are not in `C:\msys64\mingw32\bin` and `C:\msys64\mingw64\bin`,
set `MINGW32` / `MINGW64` first. The script checks the data files, stages the
add-on in `nvda\build\addon`, compiles avlib plus the wrapper into
`lib\x86\acuvoice.dll` and `lib\x64\acuvoice.dll` (statically linked; each takes
a few minutes because the translated engine is large), and zips everything with
the `tar.exe` that comes with Windows 10 and later. The package is about
150 MB, almost all of it voice data, which does not compress.

## Compatibility

* 32-bit NVDA 2023.1 – 2025.x (Python 3.7/3.11) loads `lib\x86\acuvoice.dll`.
* 64-bit NVDA 2026.1 and later (Python 3.13) loads `lib\x64\acuvoice.dll`.

The driver picks the DLL by pointer size and uses only long-standing NVDA APIs
(`nvwave.WavePlayer`, `synthDriverHandler` notifications). The 32-bit DLL is
built with SSE2 floating point so both DLLs compute identically.

## Behaviour

* **Audio**: the engine produces 8 kHz G.711 mu-law; the DLL decodes it to
  16-bit PCM and the driver plays it with `nvwave.WavePlayer` (mono, 8000 Hz)
  on the output device NVDA is configured for.
* **Rate**: time stretching in the DLL (WSOLA: 32 ms frames, 16 ms hop,
  ±10 ms similarity search), so the voice's pitch does not change.
  Rate 50 is the engine's own speed and bypasses the stretcher completely;
  0 is half speed, 75 double and 100 four times as fast
  (speed = 2^((rate−50)/50) below 50, 2^((rate−50)/25) above).
* **Volume**: scales the samples in the DLL (linear, 100 = unchanged). At rate
  50 and volume 100 the audio is exactly the decoded output of the original
  engine; the tests check this.
* **Indexing / say all**: all text of one `speak()` call is spoken as a single
  utterance; indexes never split it (one word per line in say all is spoken
  as one phrase). An index is reported exactly where the engine starts the
  sound of the word that follows it:
  - avlib observes the engine's sound stage through a read-only probe (see
    `src/probes.txt`): every spoken word begins with a `C<digit>` token in the
    phonetic string, and the probe records the output position at that token.
  - The DLL finds which word follows each index by counting the words the
    engine speaks for each piece of text between indexes (spoken alone; about
    0.2 ms per piece, so 80 indexes add some 40 ms before speech starts).
    Numbers, amounts and abbreviations count as the engine speaks them.
  - With time stretching, positions are mapped to the stretched audio.
  - The driver attaches `synthIndexReached` (`onDone`) to the audio just before
    the marker, so it fires when playback reaches the word. Indexes at the end
    fire after the last sample; `synthDoneSpeaking` follows `player.idle()`.
* **Long text**: the original engine livelocks on some inputs (about 1% of
  long prose paragraphs, past roughly 900 characters), and records word
  positions for at most 149 words per call. The driver therefore sends text
  in utterances of at most 400 characters, split at sentence ends (then
  commas, then spaces), carrying each index with the text it precedes; avlib's
  work limit stops anything that still stalls (logged, the indexes are still
  reported). Every stalling input of the
  avlib test corpus is spoken completely this way.
* **Commands**: Index, Break (silence), Rate and Volume (Break, Rate and
  Volume start a new utterance).
* **Cancel** stops the DLL (`avd_abort`), drops queued utterances and stops the
  player. **Pause** pauses the player.
* **Text**: Unicode is reduced to the ASCII the engine reads: curly quotes and
  dashes become ASCII, accented letters lose their accents, a few symbols are
  spelled out (€, £, °, ½ ...). Inline engine tags are not enabled, so text
  cannot change the voice.
* **Threading**: speech runs on a worker thread. The engine is single-instance,
  so only that thread calls it; rate and volume are passed per utterance.
* **Files**: the engine is given virtual directories that the DLL maps to the
  add-on's data folder with `_wfopen`, so installation paths with non-ASCII
  characters work. The engine's error log goes to `%TEMP%\nvda-acuvoice`.

## Testing without Windows

`test/run.sh` builds avlib and the wrapper as a shared library and runs the
driver against minimal stand-ins for NVDA's modules (`AVDATA` can point at the
data folder; the default is `../../data`). It checks: say all with one word per
line is a single utterance (audio identical to the joined text) with every
index exactly at its word's start; the same for sentences; rate 50 / volume
100 audio equal to the engine's output; index positions under time stretching; volume scaling; stretched lengths for rates 0, 25, 75
and 100; Rate/Volume/Break commands; cancel; Unicode; all 14 stalling texts of
the avlib corpus; a 40-paragraph document; and 300 random speak / cancel /
setting changes. It cannot check the real NVDA GUI, audio stack or the MinGW
build.
