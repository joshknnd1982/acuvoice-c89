# translator

Regenerates `src/avcore_code*.c`, `src/avcore_data.c` and `src/avcore_fns.h`
from `avcore.dll` (needs python3 and GNU binutils `objdump`):

    make regen AVCORE_DLL=/path/to/Lib/avcore.dll

* `cfg.py`   control-flow recovery: recursive descent from the exports, the DLL
             entry point and address-taken code; jump tables (incl. two-level
             byte-indexed ones). Writes `cfg.pkl`.
* `lift.py`  instruction translator (x86 -> C89), flag liveness and cmp/jcc fusion.
* `gen.py`   emits the C files; skips functions listed in `src/ported.txt`.
* `frame.py` stack-frame-annotated listing (`[esp+N]` -> `argK` / `local_X`),
             used when hand-porting:  `AVCORE_DLL=... AVWORK=. python3 frame.py 1000cdc0`
* `fnames.json` names given to functions (exports, the engine's own error
             strings, identified C-runtime routines, hand-assigned names).
* `pe.py`, `x86dis.py` PE parsing and objdump-based decoding.
