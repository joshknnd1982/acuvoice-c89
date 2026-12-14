/* avrt.h - execution runtime for the translated AcuVoice core (C89).
 *
 * The translated code (avcore_lifted.c) manipulates a small register file and
 * a byte-addressed little-endian memory arena. Nothing here depends on host
 * endianness, pointer size, or 64-bit integer support.
 */
#ifndef AVRT_H
#define AVRT_H

#include <limits.h>

#if UINT_MAX == 0xFFFFFFFFUL
typedef unsigned int u32;
typedef int s32;
#elif ULONG_MAX == 0xFFFFFFFFUL
typedef unsigned long u32;
typedef long s32;
#else
#error "avlib needs a 32-bit unsigned integer type"
#endif

typedef unsigned short u16;
typedef unsigned char u8;

/* ---- CPU state ---- */
extern u32 av_eax, av_ecx, av_edx, av_ebx, av_esp, av_ebp, av_esi, av_edi;
extern u32 av_df, av_eflags_hi, av_ovf;
#define EAX av_eax
#define ECX av_ecx
#define EDX av_edx
#define EBX av_ebx
#define ESP av_esp
#define EBP av_ebp
#define ESI av_esi
#define EDI av_edi

/* ---- memory arena ----
 * One contiguous byte array covers [AV_MEMLO, AV_MEMLO + av_memsize).
 * Layout: stack below the image, image at 0x10000000, heap above. */
#define AV_MEMLO   0x0FF00000u
#define AV_STACKTOP 0x0FFFFFF0u
#define AV_IMGBASE 0x10000000u
#define AV_IMGSIZE 0x00066000u
#define AV_HEAPLO  0x10070000u
#define AV_TEXTLO  0x10001000u
#define AV_TEXTHI  0x100500B0u

extern u8 *av_mem;
extern u32 av_memsize;

void av_fault(u32 addr, int n, int write);
u8 *av_ptr(u32 addr, u32 n);   /* host pointer to n bytes at addr (bounds checked) */

#ifdef AV_CHECK_TEXT
int av_text_ok(u32 a, int n);
#define AV_TCHK(a, n) ((a) - AV_TEXTLO < AV_TEXTHI - AV_TEXTLO && !av_text_ok((a), (n)))
#else
#define AV_TCHK(a, n) 0
#endif


#define AV_OFF(a, n) ((u32)((a) - AV_MEMLO))
#define AV_BAD(a, n) (AV_OFF(a, n) > av_memsize - (n) || AV_TCHK(a, n))

u32 av_rd8(u32 a);
u32 av_rd16(u32 a);
u32 av_rd32(u32 a);
void av_wr8(u32 a, u32 v);
void av_wr16(u32 a, u32 v);
void av_wr32(u32 a, u32 v);
#define RD8(a) av_rd8(a)
#define RD16(a) av_rd16(a)
#define RD32(a) av_rd32(a)
#define WR8(a, v) av_wr8((a), (v))
#define WR16(a, v) av_wr16((a), (v))
#define WR32(a, v) av_wr32((a), (v))

void av_probe(u32 addr);   /* observation hooks (src/probes.txt), defined in avlib.c */
void av_push(u32 v);
u32 av_pop(void);

/* sign extension to 32 bits, two's complement, portable */
#define SX8(v)  ((u32)((((u32)(v) & 0xffu) ^ 0x80u) - 0x80u))
#define SX16(v) ((u32)((((u32)(v) & 0xffffu) ^ 0x8000u) - 0x8000u))

/* ---- flags ---- */
u32 av_flags(u32 fo, u32 fa, u32 fb, u32 fr, u32 fc);
int av_cond(int cc, u32 fo, u32 fa, u32 fb, u32 fr, u32 fc);
u32 av_shl(u32 v, u32 n, int sz);
u32 av_shr(u32 v, u32 n, int sz);
u32 av_sar(u32 v, u32 n, int sz);
u32 av_rol(u32 v, u32 n, int sz, u32 *fl);
u32 av_ror(u32 v, u32 n, int sz, u32 *fl);
u32 av_rcr(u32 v, u32 n, int sz, u32 *fl);
u32 av_rcl(u32 v, u32 n, int sz, u32 *fl);
u32 av_shld(u32 d, u32 s, u32 n, u32 *fl);

/* ---- arithmetic without 64-bit types ---- */
u32 av_mul64(u32 a, u32 b, u32 *hi);
u32 av_imul64(u32 a, u32 b, u32 *hi);   /* sets av_ovf */
void av_div64(u32 d);
void av_idiv64(u32 d);
void av_div16(u32 d); void av_idiv16(u32 d); void av_div8(u32 d); void av_idiv8(u32 d);

/* ---- string instructions ---- */
void av_stos1(void); void av_stos2(void); void av_stos4(void);
void av_stos1_rep(void); void av_stos2_rep(void); void av_stos4_rep(void);
void av_movs1(void); void av_movs2(void); void av_movs4(void);
void av_movs1_rep(void); void av_movs2_rep(void); void av_movs4_rep(void);
void av_lods1(void); void av_lods2(void); void av_lods4(void);
int av_scas1(int rep, u32 *a, u32 *b); int av_scas2(int rep, u32 *a, u32 *b); int av_scas4(int rep, u32 *a, u32 *b);
int av_cmps1(int rep, u32 *a, u32 *b); int av_cmps2(int rep, u32 *a, u32 *b); int av_cmps4(int rep, u32 *a, u32 *b);

/* ---- x87 (modelled with IEEE double; exact under the Windows 53-bit precision default) ---- */
extern u32 av_fcw, av_fsw;
double av_st(int i);
void av_setst(int i, double v);
void av_fld(double v);
void av_fpop(void);
void av_fxch(int i);
double av_farith(int k, double x, double y);
void av_fcom(double a, double b);
u32 av_fsw_get(void);
double av_rdf32(u32 a);
double av_rdf64(u32 a);
double av_rdf80(u32 a);
double av_rdi64(u32 a);
double av_i2d(u32 v);
void av_wrf32(u32 a, double v);
void av_wrf64(u32 a, double v);
void av_wrf80(u32 a, double v);
void av_fist16(u32 a);
void av_fist32(u32 a);
void av_fist64(u32 a);
double av_fabs(double v);
double av_fsqrt(double v);
double av_frndint(double v);
double av_fscale(double a, double b);
double av_fsin(double v);
double av_fcos(double v);
double av_fpatan(double y, double x);
double av_fyl2x(double y, double x);
double av_f2xm1(double x);
double av_const(int k);
void av_fninit(void);

/* ---- control transfer ---- */
typedef void (*av_fn)(void);
typedef struct { u32 addr; av_fn fn; } av_fnent;
typedef struct { u32 addr; av_fn fn; const char *name; } av_impent;
typedef struct { u32 addr; unsigned len; const unsigned char *data; } av_blob;
typedef struct { u32 addr; unsigned len; } av_range;
extern const av_fnent av_fntab[];
extern const unsigned av_nfn;
extern const av_impent av_imptab[];
extern const unsigned av_nimp;
extern const av_blob av_blobs[];
extern const unsigned av_nblob;
extern const av_range av_textdata[];

void av_icall(u32 target);
void av_trap(u32 addr, const char *what);
void av_badjump(u32 addr, u32 target);
u32 av_call(u32 target, int nargs, const u32 *args); /* call translated code from host */

/* fake addresses stored in the IAT for imported functions */
#define AV_IMPFAKE 0xFFF00000u



/* work counter (livelock guard) and optional basic-block coverage */
extern u32 av_steps, av_step_limit;
void av_step_limit_hit(u32 a);
#ifdef AV_COVERAGE
void av_cov_hit(u32 a);
#define AV_COV(a) do { av_cov_hit(a); if (++av_steps > av_step_limit) av_step_limit_hit(a); } while (0)
#else
#define AV_COV(a) do { if (++av_steps > av_step_limit) av_step_limit_hit(a); } while (0)
#endif

#endif
