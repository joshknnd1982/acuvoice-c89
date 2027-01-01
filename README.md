# avlib — AcuVoice 3.02 text-to-speech core as a portable C89 library

`avlib` reproduces the text-to-speech engine of AcuVoice (`avcore.dll`, version
3.02, 1999) in portable ISO C89. For every input in the test corpus its output is
**byte-for-byte identical** to the original DLL's (WAV or raw 8 kHz μ-law,
status codes, and the engine's error log).

It needs the original voice and dictionary data at run time (`Ulaw08Sb/`,
`Dictfls/`); those files are read exactly as the original reads them.

## Build and use

```sh
make                       # build/libavlib.a and build/avsay (any C89 compiler)
make check SNDBANK=/path/AcuVoice/Ulaw08Sb/ DICT=/path/AcuVoice/Dictfls/
build/avsay -s /path/Ulaw08Sb/ -d /path/Dictfls/ -f text.txt out.wav
```

```c
#include "avlib.h"

av_config cfg = {0};
cfg.sndbank_dir = "/opt/acuvoice/Ulaw08Sb/";   /* trailing separator required */
cfg.dict_dir    = "/opt/acuvoice/Dictfls/";
cfg.temp_dir    = "/tmp/";
if (av_init(&cfg) == 0) {
    av_txtstr_to_sndfil("Hello world.", "hello.wav", 0);          /* WAV */
    av_txtstr_to_sndfil("Hello world.", "hello.ulaw", AV_RAW);     /* raw mu-law */
    /* AV_TAGS enables inline SAPI-style tags: \pau=500\ \spd=180\ \pit=120\ ... */
    av_shutdown();
}
```

The API mirrors the original exports: `av_txtstr_to_sndfil`, `av_txtfil_to_sndfil`,
`av_txtstr_to_sndbuf` and `av_version`. `av_stream_*` delivers the same audio
segment by segment, with the sample position where each spoken word starts. Return values are the original engine's
status codes (0 = success, e.g. 2700 bad argument/unwritable output, 2870 empty
text); the library adds `AV_ERR_NOTINIT`, `AV_ERR_INTERNAL` and `AV_ERR_WORKLIMIT`.
The configuration replaces `acuvoice.ini` (`PAUSE1..4` default to the original
built-in values 650/500/300/7; `errorfile = "ON"` enables the engine's
`ErrFile.tmp` log in `temp_dir`).

## How it was made

The DLL is binary-only, so the library was derived from its disassembly:

1. **Reference harness** (`oracle/`): a freestanding i386 Linux loader that maps
   the original `avcore.dll` and supplies the ~75 Win32 functions it imports, so
   the real engine runs natively as the reference (x87 set to the Windows
   default 53-bit precision). Output was confirmed independent of uninitialised
   heap contents.
2. **Static translation** (`translator/`): control flow of all 1,064 reachable
   functions (engine plus its statically linked MSVC runtime) is recovered by
   recursive descent, including jump tables; each function is translated to C89
   that operates on an explicit register file and a little-endian byte arena.
   Condition flags are computed lazily with a liveness pass, `cmp`/`test` +
   branch pairs become plain C comparisons, the x87 FPU is modelled with IEEE
   doubles, and 64-bit arithmetic is done in 32-bit halves (no `long long`).
   Function names come from the exports, from the engine's own error strings
   (`file_breaker`, `dsk_init`, `composite_bank_look_up`, ...) and from
   identification of the runtime routines.
3. **Hand-ported layer** (`src/port_api.c`, 18 functions): the public entry
   points, the engine's file layer, the WAV header writer and the error log are
   rewritten by hand in readable C. They keep the original calling convention
   and stack layout, so they interoperate with the translated code (see
   `src/avport.h`); `src/ported.txt` tells the generator to skip them.
   `src/probes.txt` lists read-only observation hooks the generator inserts;
   one records where each spoken word starts in the audio
   (`av_stream_words`), which the NVDA add-on uses for indexing.
4. **Runtime and host** (`src/avrt.c`, `src/host.c`): CPU-state helpers, memory,
   and the small set of operating-system services the engine expects (files,
   heap, profile strings, character tables), implemented on stdio.

Nothing in the library depends on host endianness, pointer size, `char`
signedness or 64-bit integer support; it needs a 32-bit `unsigned int` or
`unsigned long` and IEEE double arithmetic without excess precision (on
32-bit x86 compile with SSE2 math, e.g. `-msse2 -mfpmath=sse`).

## Verification

* `tests/` holds 1,838 inputs (hand-written edge cases for numbers, dates,
  currency, abbreviations, punctuation, tags, Latin-1 and control bytes, very
  long tokens; ~1,500 paragraphs of real English prose; random token soup)
  across all three text APIs and every flag combination, with the MD5 of the
  original engine's output. `make check` replays them: **1,838/1,838 identical**.
* Error paths (missing input, unwritable output, empty text, error log on)
  were compared separately (`verify/errtest.sh`): all identical.
* The full check passes identically with GCC -O0/-O2/-O3, Clang -O2, with
  `-fsigned-char` and `-funsigned-char`, and under GCC AddressSanitizer +
  UndefinedBehaviorSanitizer (no reports). Everything compiles with
  `-std=c89 -pedantic` without warnings.
* Coverage: the corpus enters 650 of the 818 translated engine functions and
  executes 66% of their basic blocks; the rest is mainly the exports not
  exposed here (see below) and error handling. All 18 hand-ported functions
  are exercised, including their error paths.
* Not tested here (no such machines available): big-endian and 32-bit hosts,
  and MSVC builds. The code is written for them, but they have not been run.

`verify/` contains the scripts used for oracle comparison (`difftest.sh`),
library-only rechecks (`libcheck.sh`), error paths and coverage.

## Known behaviour and limits

* **The original engine livelocks on some inputs** (about 1% of long prose
  paragraphs; it spins inside its text segmenter, typically once the input
  passes ~900 characters). The library reproduces this exactly, and by default
  stops such a call after a work budget well beyond anything a terminating
  input needs (≥10x the largest seen): it returns `AV_ERR_WORKLIMIT`, leaves the
  output file exactly as far as the original had written it, and
  re-initialises the engine. Set `no_work_limit` to wait forever like the
  original. Splitting text at sentence boundaries avoids the problem.
* Only the text-to-speech entry points are exposed and verified. The DLL's
  audio-effect and low-level exports (`voice_controls_*`, gain functions,
  `PhonSyl_to_Wav`, `synth_to_phon`, ...) are translated but not wrapped; some
  of them use x87 transcendental instructions (`fsin`, `fyl2x`, ...), which are
  approximated with the C library and are therefore not guaranteed
  bit-identical. None of these run on the text-to-speech path.
* Like the DLL, the library keeps global state: one engine per process, not
  thread-safe.
* `src/avcore_data.c` embeds the DLL's data sections (strings and lookup
  tables), extracted from your copy of `avcore.dll`.

## Layout

```
include/avlib.h      public API
src/port_api.c       hand-ported engine layer (API, file layer, WAV header, error log)
src/avcore_code*.c   translated engine (generated; do not edit, see make regen)
src/avcore_data.c    image data and dispatch tables (generated)
src/avrt.[ch]        execution runtime        src/host.c  OS services
src/avlib.c          library API / work guard tools/avsay.c  command-line tool
tests/               regression corpus + expected hashes, check.sh
translator/          disassembly -> C89 generator (python3 + GNU objdump)
oracle/              native i386 Linux harness that runs the original DLL
verify/              differential-testing scripts
```

## Sona Linux and NixOS

AcuVoice speaks on [Sona Linux](https://www.sonalinux.com) and NixOS (64-bit PCs) through Speech Dispatcher, so Linda, Orca and Fenrir can use it.

1. From the release named "Sona Linux and NixOS" on the [releases page](https://github.com/joshknnd1982/acuvoice-c89/releases), download `acuvoice-speechd-1.0.1-x86_64-linux.nix-closure.xz` and `acuvoice-speechd-1.0.1-x86_64-linux.store-path.txt`.
2. In a terminal, in the folder with both files:

   ```sh
   xz -dc acuvoice-speechd-1.0.1-x86_64-linux.nix-closure.xz | sudo nix-store --import
   nix profile add $(cat acuvoice-speechd-1.0.1-x86_64-linux.store-path.txt)
   acuvoice-voice-setup
   ```

   Instead of the last command you can use the new menu entry, "Set up the AcuVoice voice".

3. Choose the voice in Sona Manager, Speech, or try it: `spd-say -o acuvoice hello`

`acuvoice-voice-setup --remove` takes the voice out again.

Fenrir, the screen reader of the text consoles, runs as root and has a Speech Dispatcher of its own. `acuvoice-voice-setup --console` adds the voice there too; it asks for your password. On NixOS, [nixos-module.nix](nixos-module.nix) adds the voice for everybody on the computer.

Rate, pitch, volume, voice and language are set in the screen reader. The engine's own settings have a command, and a change is heard in the next words spoken:

```sh
acuvoice-settings                 # lists them, and what they are now
acuvoice-settings EndPause 100   # changes one
acuvoice-settings --help          # says the rest
```

To build it yourself instead, in this folder: `nix-build -E 'with import <nixpkgs> { config.allowUnfree = true; }; callPackage ./package.nix { }'`

## License

The code is free software under the [MIT License](LICENSE). The voice data built into it comes from the original program and is not covered by that license; [NOTICE](NOTICE) says more.
