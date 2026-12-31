# AcuVoice in portable C89 (avlib)

A reimplementation of the AcuVoice 3.02 text-to-speech engine (1999) as a portable C89 library, with an NVDA synthesizer add-on. The project's tests report output identical byte for byte to the original `avcore.dll`.

- Concatenative 8 kHz voice
- C library and `avsay` command-line tool
- NVDA add-on for 32-bit and 64-bit NVDA, with indexing and time-stretched rate

## Download

Compiled packages are under [Releases](https://github.com/joshknnd1982/acuvoice-c89/releases). To install the NVDA add-on, open the `.nvda-addon` file while NVDA is running.

## Build

```sh
make
make check SNDBANK=/path/to/Ulaw08Sb/ DICT=/path/to/Dictfls/
```

The add-on is built on Windows with `nvda\build_addon.bat` and both MinGW-w64 toolchains.

## Original files needed

The original AcuVoice voice and dictionary files are needed to run the engine and to build the add-on. They are in `data/` (layout described in `data/README.md`).

## Documentation

- [Full technical README](https://github.com/joshknnd1982/acuvoice-c89/blob/main/README.md)
- [NVDA add-on notes](https://github.com/joshknnd1982/acuvoice-c89/blob/main/nvda/README.md)

## Rights

AcuVoice and its voice data belong to their respective rights holders. The code is under the [MIT License](https://github.com/joshknnd1982/acuvoice-c89/blob/main/LICENSE), which does not cover this data; [NOTICE](https://github.com/joshknnd1982/acuvoice-c89/blob/main/NOTICE) says more.
