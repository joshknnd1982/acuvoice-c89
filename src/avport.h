/* avport.h - helpers for hand-ported engine functions.
 *
 * A hand-ported function keeps the original calling convention (arguments on
 * the emulated stack, result in EAX, callee-saved registers preserved) so the
 * translated code can call it unchanged. To stay faithful even where the
 * engine reads stale stack memory, ports keep every buffer they pass by
 * address at the same stack offset the original frame used:
 *
 *   PORT_ENTER(framesize)  - remember the entry ESP and reserve the frame
 *   ARG(i)                 - i-th argument (1-based)
 *   ARGP(i)                - address of the i-th argument slot
 *   LOC(off)               - address of the local at entry ESP - off
 *   PORT_RETURN_CDECL(v)   - return v to a cdecl caller
 *   PORT_RETURN_STD(n, v)  - return v, popping n argument words (stdcall)
 */
#ifndef AVPORT_H
#define AVPORT_H
#include "avcore_fns.h"

#define PORT_ENTER(fs)  u32 fr_ = ESP; ESP = fr_ - (u32)(fs)
#define ARG(i)          av_rd32(fr_ + 4u * (u32)(i))
#define ARGP(i)         (fr_ + 4u * (u32)(i))
#define LOC(off)        (fr_ - (u32)(off))
#define PORT_RETURN_CDECL(v)  do { EAX = (v); ESP = fr_ + 4u; return; } while (0)
#define PORT_RETURN_STD(n, v) do { EAX = (v); ESP = fr_ + 4u + 4u * (u32)(n); return; } while (0)

/* call translated/ported code: retaddr is the original return address
   (written to the stack like the original call would) */
u32 av_callv(u32 target, u32 retaddr, int nargs, ...);
/* call an emulated OS import (stdcall unless it is wsprintfA) */
u32 av_impv(av_fn imp, int nargs, ...);

#define GENERIC_READ_    0x80000000u
#define GENERIC_WRITE_   0x40000000u
#endif
