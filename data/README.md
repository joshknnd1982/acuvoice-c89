# data

The AcuVoice voice and dictionary files, copied from an AcuVoice installation.
They are not part of the source tree; `nvda/build_addon.bat` packages them
into the add-on, and `nvda/test/run.sh` uses them for the tests.

```
data/Ulaw08Sb/   hashsnds.ply  hashfon1.cmp  hashfon2.cmp  hashfon3.cmp  hashfon4.cmp
                 (sndfmt.dat, if your installation has one)
data/Dictfls/    dict.fle  hash.tab  hash.dvl
                 auxdict1.fle  auxdict2.fle  auxhash1.tab  auxhash1.dvl  auxhash2.tab  auxhash2.dvl
                 sufdict1.fle  sufdict2.fle  sufdict3.fle
                 sufhash1.tab  sufhash1.dvl  sufhash2.tab  sufhash2.dvl  sufhash3.tab  sufhash3.dvl
                 userdict.fle  userhash.tab  userhash.dvl
                 prtable.srt  ptableex.srt  tstamp.srt
```

File-name case does not matter. Only these files are copied into the add-on
(the UserDict tool's sounds, backups and `userdict.txt` are not needed).
