# oracle - run the original avcore.dll natively on i386 Linux

A freestanding loader (no libc needed; builds with `gcc -m32` and no 32-bit
runtime) that maps `avcore.dll` at its preferred base, provides the Win32
functions it imports, sets the x87 control word to the Windows default (0x27F)
and calls its exports. It was the reference for all comparisons.

    sh build.sh
    ./avoracle -d Lib/avcore.dll -i acuvoice.ini sndfil text.txt out.wav 0
    ./avoracle ... sndbuf text.txt out.raw 0      # txtstr_to_sndbuf
    ./avoracle ... txtfil text.txt out.wav 0      # txtfil_to_sndfil

`-f BYTE` sets the fill byte of fresh heap memory (used to check that output
does not depend on uninitialised memory); `-t` traces file and profile calls.
`acuvoice.ini` needs [AcuVoiceAppDir] SNDBANK/DICTFLSDIR/TEMPDIR (with trailing
'/'), [AcuVoiceSettings] PAUSE1..4 (650/500/300/7), [AcuVoiceDictionary]
CUSTOM and [AcuVoiceErrFlag] ERRORFILE.
