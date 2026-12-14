/* avrt.c - execution runtime for the translated AcuVoice core (C89). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <setjmp.h>
#include "avrt.h"

u32 av_eax, av_ecx, av_edx, av_ebx, av_esp, av_ebp, av_esi, av_edi;
u32 av_df, av_eflags_hi, av_ovf;
u8 *av_mem;
u32 av_memsize;

u32 av_steps, av_step_limit = 0xffffffffu;
int av_trap_kind;              /* 1 = step limit exceeded */
jmp_buf *av_trap_jmp;          /* set by the API layer; traps longjmp here */
char av_trap_msg[256];
unsigned long av_inexact_fpu;  /* count of x87 transcendental ops (not bit-exact) */

void av_trap(u32 addr, const char *what)
{
    sprintf(av_trap_msg, "avlib: trap at %08lx: %.200s", (unsigned long)addr, what);
    if (av_trap_jmp) longjmp(*av_trap_jmp, 1);
    fprintf(stderr, "%s\n", av_trap_msg);
    abort();
}

void av_step_limit_hit(u32 a)
{
    av_trap_kind = 1;
    av_trap(a, "work limit exceeded (the original engine does not terminate on this input)");
}

void av_fault(u32 addr, int n, int write)
{
    char b[96];
    sprintf(b, "memory %s fault at %08lx (%d bytes)", write ? "write" : "read", (unsigned long)addr, n);
    av_trap(addr, b);
}

void av_badjump(u32 addr, u32 target)
{
    char b[64];
    sprintf(b, "bad jump-table target %08lx", (unsigned long)target);
    av_trap(addr, b);
}

#ifdef AV_CHECK_TEXT
int av_text_ok(u32 a, int n)
{
    const av_range *r;
    for (r = av_textdata; r->len; r++)
        if (a - r->addr < r->len && a + n - r->addr <= r->len) return 1;
    return 0;
}
#endif

u8 *av_ptr(u32 addr, u32 n)
{
    u32 off = addr - AV_MEMLO;
    if (off > av_memsize || n > av_memsize - off) av_fault(addr, (int)n, 0);
    return av_mem + off;
}

u32 av_rd8(u32 a)
{
    if (AV_BAD(a, 1)) av_fault(a, 1, 0);
    return av_mem[a - AV_MEMLO];
}
u32 av_rd16(u32 a)
{
    const u8 *p;
    if (AV_BAD(a, 2)) av_fault(a, 2, 0);
    p = av_mem + (a - AV_MEMLO);
    return (u32)p[0] | (u32)p[1] << 8;
}
u32 av_rd32(u32 a)
{
    const u8 *p;
    if (AV_BAD(a, 4)) av_fault(a, 4, 0);
    p = av_mem + (a - AV_MEMLO);
    return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}
void av_wr8(u32 a, u32 v)
{
    if (AV_BAD(a, 1)) av_fault(a, 1, 1);
    av_mem[a - AV_MEMLO] = (u8)v;
}
void av_wr16(u32 a, u32 v)
{
    u8 *p;
    if (AV_BAD(a, 2)) av_fault(a, 2, 1);
    p = av_mem + (a - AV_MEMLO);
    p[0] = (u8)v; p[1] = (u8)(v >> 8);
}
void av_wr32(u32 a, u32 v)
{
    u8 *p;
    if (AV_BAD(a, 4)) av_fault(a, 4, 1);
    p = av_mem + (a - AV_MEMLO);
    p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}

/* ---------------- flags ---------------- */
enum { OP_ADD = 1, OP_SUB, OP_LOGIC, OP_INC, OP_DEC, OP_SHL, OP_SHR, OP_SAR, OP_9, OP_ADC, OP_SBB, OP_MUL, OP_EXPL };
#define F_CF 0x1u
#define F_PF 0x4u
#define F_ZF 0x40u
#define F_SF 0x80u
#define F_OF 0x800u

static u32 szmask(int sz) { return sz == 1 ? 0xffu : sz == 2 ? 0xffffu : 0xffffffffu; }
static u32 szmsb(int sz) { return sz == 1 ? 0x80u : sz == 2 ? 0x8000u : 0x80000000u; }

static u32 parity(u32 v)
{
    v &= 0xff; v ^= v >> 4; v ^= v >> 2; v ^= v >> 1;
    return (v & 1) ? 0 : F_PF;
}

static u32 szp(u32 r, int sz)
{
    u32 f = parity(r);
    r &= szmask(sz);
    if (!r) f |= F_ZF;
    if (r & szmsb(sz)) f |= F_SF;
    return f;
}

u32 av_flags(u32 fo, u32 fa, u32 fb, u32 fr, u32 fc)
{
    int op = (int)(fo >> 3), sz = (int)(fo & 7);
    u32 msb, m, f = 0;
    unsigned bits;
    if (op == OP_EXPL || op == 0) return fr;
    msb = szmsb(sz); m = szmask(sz); bits = 8u * (unsigned)sz;
    f = szp(fr, sz);
    switch (op) {
    case OP_ADD:
        if ((fr & m) < (fa & m)) f |= F_CF;
        if ((fa ^ fr) & (fb ^ fr) & msb) f |= F_OF;
        break;
    case OP_ADC:
        if (fc ? (fr & m) <= (fa & m) : (fr & m) < (fa & m)) f |= F_CF;
        if ((fa ^ fr) & (fb ^ fr) & msb) f |= F_OF;
        break;
    case OP_SUB:
        if ((fa & m) < (fb & m)) f |= F_CF;
        if ((fa ^ fb) & (fa ^ fr) & msb) f |= F_OF;
        break;
    case OP_SBB:
        if (fc ? (fa & m) <= (fb & m) : (fa & m) < (fb & m)) f |= F_CF;
        if ((fa ^ fb) & (fa ^ fr) & msb) f |= F_OF;
        break;
    case OP_LOGIC:
        break;
    case OP_INC:
        if (fc) f |= F_CF;
        if ((fr & m) == msb) f |= F_OF;
        break;
    case OP_DEC:
        if (fc) f |= F_CF;
        if ((fr & m) == msb - 1) f |= F_OF;
        break;
    case OP_SHL:
        if (fb <= bits && ((fa >> (bits - fb)) & 1)) f |= F_CF;
        if (((fr & msb) != 0) ^ ((f & F_CF) != 0)) f |= F_OF;
        break;
    case OP_SHR:
        if (fb <= bits ? ((fa & m) >> (fb - 1)) & 1 : 0) f |= F_CF;
        if (fb == 1 && (fa & msb)) f |= F_OF;
        break;
    case OP_SAR:
        if (fb - 1 >= bits) { if (fa & msb) f |= F_CF; }
        else if ((((fa & msb) ? (fa | ~m) : (fa & m)) >> (fb - 1)) & 1) f |= F_CF;
        break;
    }
    return f;
}

int av_cond(int cc, u32 fo, u32 fa, u32 fb, u32 fr, u32 fc)
{
    u32 f = av_flags(fo, fa, fb, fr, fc);
    int cf = (f & F_CF) != 0, zf = (f & F_ZF) != 0, sf = (f & F_SF) != 0, of = (f & F_OF) != 0, pf = (f & F_PF) != 0;
    switch (cc) {
    case 0: return of;
    case 1: return !of;
    case 2: return cf;
    case 3: return !cf;
    case 4: return zf;
    case 5: return !zf;
    case 6: return cf || zf;
    case 7: return !cf && !zf;
    case 8: return sf;
    case 9: return !sf;
    case 10: return pf;
    case 11: return !pf;
    case 12: return sf != of;
    case 13: return sf == of;
    case 14: return zf || sf != of;
    case 15: return !zf && sf == of;
    }
    return 0;
}

u32 av_shl(u32 v, u32 n, int sz)
{
    if (n >= 8u * (u32)sz) return 0;
    return (v << n) & szmask(sz);
}
u32 av_shr(u32 v, u32 n, int sz)
{
    if (n >= 8u * (u32)sz) return 0;
    return (v & szmask(sz)) >> n;
}
u32 av_sar(u32 v, u32 n, int sz)
{
    u32 m = szmask(sz), x = v & m, neg = (x & szmsb(sz)) != 0;
    if (neg) x |= ~m;               /* sign-extend to 32 */
    if (n > 31) n = 31;
    x = (x >> n) | (neg ? ~(0xffffffffu >> n) : 0u);
    return x & m;
}

static u32 rot_flags(u32 fl, u32 r, int cf, int of)
{
    fl &= ~(F_CF | F_OF);
    if (cf) fl |= F_CF;
    if (of) fl |= F_OF;
    (void)r;
    return fl;
}
u32 av_rol(u32 v, u32 n, int sz, u32 *fl)
{
    unsigned bits = 8u * (unsigned)sz; u32 m = szmask(sz), r;
    n &= 31; v &= m;
    if (!n) return v;
    n %= bits;
    r = n ? ((v << n) | (v >> (bits - n))) & m : v;
    *fl = rot_flags(*fl, r, (int)(r & 1), (int)(((r & szmsb(sz)) != 0) ^ (r & 1)));
    return r;
}
u32 av_ror(u32 v, u32 n, int sz, u32 *fl)
{
    unsigned bits = 8u * (unsigned)sz; u32 m = szmask(sz), r, msb = szmsb(sz);
    n &= 31; v &= m;
    if (!n) return v;
    n %= bits;
    r = n ? ((v >> n) | (v << (bits - n))) & m : v;
    *fl = rot_flags(*fl, r, (r & msb) != 0, ((r & msb) != 0) ^ ((r & (msb >> 1)) != 0));
    return r;
}
u32 av_rcr(u32 v, u32 n, int sz, u32 *fl)
{
    unsigned bits = 8u * (unsigned)sz; u32 m = szmask(sz), cf = *fl & F_CF, nc;
    int of;
    n = (n & 31) % (bits + 1);
    v &= m;
    if (!n) return v;
    of = ((v & szmsb(sz)) != 0) ^ (cf != 0);
    while (n--) {
        nc = v & 1;
        v = (v >> 1) | (cf ? szmsb(sz) : 0);
        cf = nc;
    }
    *fl = rot_flags(*fl, v, (int)cf, of);
    return v;
}
u32 av_rcl(u32 v, u32 n, int sz, u32 *fl)
{
    unsigned bits = 8u * (unsigned)sz; u32 m = szmask(sz), cf = *fl & F_CF, nc;
    n = (n & 31) % (bits + 1);
    v &= m;
    if (!n) return v;
    while (n--) {
        nc = (v & szmsb(sz)) != 0;
        v = ((v << 1) | cf) & m;
        cf = nc;
    }
    *fl = rot_flags(*fl, v, (int)cf, (int)(((v & szmsb(sz)) != 0) ^ (cf != 0)));
    return v;
}
u32 av_shld(u32 d, u32 s, u32 n, u32 *fl)
{
    u32 r;
    n &= 31;
    if (!n) return d;
    r = (d << n) | (s >> (32 - n));
    *fl = szp(r, 4) | (((d >> (32 - n)) & 1) ? F_CF : 0) | ((((r ^ d) & 0x80000000u) != 0) ? F_OF : 0);
    return r;
}

/* ---------------- multiply / divide ---------------- */
u32 av_mul64(u32 a, u32 b, u32 *hi)
{
    u32 al = a & 0xffff, ah = a >> 16, bl = b & 0xffff, bh = b >> 16;
    u32 ll = al * bl, lh = al * bh, hl = ah * bl, hh = ah * bh;
    u32 mid = (ll >> 16) + (lh & 0xffff) + (hl & 0xffff);
    *hi = hh + (lh >> 16) + (hl >> 16) + (mid >> 16);
    return (mid << 16) | (ll & 0xffff);
}

static void neg64(u32 *hi, u32 *lo)
{
    *lo = ~*lo + 1u;
    *hi = ~*hi + (*lo == 0 ? 1u : 0u);
}

u32 av_imul64(u32 a, u32 b, u32 *hi)
{
    int na = (a & 0x80000000u) != 0, nb = (b & 0x80000000u) != 0;
    u32 ua = na ? 0u - a : a, ub = nb ? 0u - b : b, h, l;
    l = av_mul64(ua, ub, &h);
    if (na != nb) neg64(&h, &l);
    *hi = h;
    av_ovf = h != ((l & 0x80000000u) ? 0xffffffffu : 0u);
    return l;
}

/* unsigned 64/32 -> 32 quotient, remainder; returns 0 on overflow */
static int udiv64(u32 hi, u32 lo, u32 d, u32 *q, u32 *r)
{
    u32 rem = hi, quo = 0;
    int i;
    if (d == 0 || hi >= d) return 0;
    for (i = 31; i >= 0; i--) {
        u32 top = rem >> 31;
        rem = (rem << 1) | ((lo >> i) & 1);
        if (top || rem >= d) { rem -= d; quo |= 1u << i; }
    }
    *q = quo; *r = rem;
    return 1;
}

void av_div64(u32 d)
{
    u32 q, r;
    if (!udiv64(EDX, EAX, d, &q, &r)) av_trap(0, "divide error");
    EAX = q; EDX = r;
}

void av_idiv64(u32 d)
{
    u32 hi = EDX, lo = EAX, q, r, ud;
    int nn = (hi & 0x80000000u) != 0, nd = (d & 0x80000000u) != 0;
    if (nn) neg64(&hi, &lo);
    ud = nd ? 0u - d : d;
    if (!udiv64(hi, lo, ud, &q, &r)) av_trap(0, "divide error");
    if (nn != nd) { if (q > 0x80000000u) av_trap(0, "divide overflow"); q = 0u - q; }
    else if (q > 0x7fffffffu) av_trap(0, "divide overflow");
    if (nn) r = 0u - r;
    EAX = q; EDX = r;
}

/* ---------------- string instructions ---------------- */
#define STEP(n) (av_df ? 0u - (u32)(n) : (u32)(n))
static u32 rdn(u32 a, int n) { return n == 1 ? av_rd8(a) : n == 2 ? av_rd16(a) : av_rd32(a); }
static void wrn(u32 a, u32 v, int n) { if (n == 1) av_wr8(a, v); else if (n == 2) av_wr16(a, v); else av_wr32(a, v); }
static u32 accn(int n) { return EAX & szmask(n); }

static void stos(int n) { wrn(EDI, accn(n), n); EDI += STEP(n); }
static void stos_rep(int n)
{
    if (!av_df && n == 4 && ECX) {          /* fast path */
        u32 cnt = ECX, v = EAX, i; u8 *p = av_ptr(EDI, cnt * 4u);
        for (i = 0; i < cnt; i++, p += 4) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }
        EDI += cnt * 4u; ECX = 0; return;
    }
    if (!av_df && n == 1 && ECX) {
        memset(av_ptr(EDI, ECX), (int)(EAX & 0xff), ECX);
        EDI += ECX; ECX = 0; return;
    }
    while (ECX) { stos(n); ECX--; }
}
static void movs(int n) { wrn(EDI, rdn(ESI, n), n); EDI += STEP(n); ESI += STEP(n); }
static void movs_rep(int n)
{
    if (!av_df && ECX && (EDI + ECX * (u32)n <= ESI || ESI + ECX * (u32)n <= EDI)) {
        u32 len = ECX * (u32)n;
        memcpy(av_ptr(EDI, len), av_ptr(ESI, len), len);
        EDI += len; ESI += len; ECX = 0; return;
    }
    while (ECX) { movs(n); ECX--; }
}
static void lods(int n)
{
    u32 v = rdn(ESI, n);
    EAX = n == 4 ? v : (EAX & ~szmask(n)) | v;
    ESI += STEP(n);
}
static int scas(int n, int rep, u32 *a, u32 *b)
{
    int did = 0;
    if (!rep) { *a = accn(n); *b = rdn(EDI, n); EDI += STEP(n); return 1; }
    while (ECX) {
        *a = accn(n); *b = rdn(EDI, n); EDI += STEP(n); ECX--; did = 1;
        if (rep == 1 && *a != *b) break;
        if (rep == 2 && *a == *b) break;
    }
    return did;
}
static int cmps(int n, int rep, u32 *a, u32 *b)
{
    int did = 0;
    if (!rep) { *a = rdn(ESI, n); *b = rdn(EDI, n); ESI += STEP(n); EDI += STEP(n); return 1; }
    while (ECX) {
        *a = rdn(ESI, n); *b = rdn(EDI, n); ESI += STEP(n); EDI += STEP(n); ECX--; did = 1;
        if (rep == 1 && *a != *b) break;
        if (rep == 2 && *a == *b) break;
    }
    return did;
}
void av_stos1(void) { stos(1); } void av_stos2(void) { stos(2); } void av_stos4(void) { stos(4); }
void av_stos1_rep(void) { stos_rep(1); } void av_stos2_rep(void) { stos_rep(2); } void av_stos4_rep(void) { stos_rep(4); }
void av_movs1(void) { movs(1); } void av_movs2(void) { movs(2); } void av_movs4(void) { movs(4); }
void av_movs1_rep(void) { movs_rep(1); } void av_movs2_rep(void) { movs_rep(2); } void av_movs4_rep(void) { movs_rep(4); }
void av_lods1(void) { lods(1); } void av_lods2(void) { lods(2); } void av_lods4(void) { lods(4); }
int av_scas1(int r, u32 *a, u32 *b) { return scas(1, r, a, b); }
int av_scas2(int r, u32 *a, u32 *b) { return scas(2, r, a, b); }
int av_scas4(int r, u32 *a, u32 *b) { return scas(4, r, a, b); }
int av_cmps1(int r, u32 *a, u32 *b) { return cmps(1, r, a, b); }
int av_cmps2(int r, u32 *a, u32 *b) { return cmps(2, r, a, b); }
int av_cmps4(int r, u32 *a, u32 *b) { return cmps(4, r, a, b); }

/* ---------------- x87 ---------------- */
u32 av_fcw = 0x027F, av_fsw = 0;
static double fst[8];
static unsigned ftop;

static double rnd(double v) { volatile double x = v; return x; }

double av_st(int i) { return fst[(ftop + (unsigned)i) & 7]; }
void av_setst(int i, double v) { fst[(ftop + (unsigned)i) & 7] = rnd(v); }
void av_fld(double v) { ftop = (ftop - 1) & 7; fst[ftop] = v; }
void av_fpop(void) { ftop = (ftop + 1) & 7; }
void av_fxch(int i) { double t = av_st(0); av_setst(0, av_st(i)); av_setst(i, t); }
void av_fninit(void) { av_fcw = 0x037F; av_fsw = 0; ftop = 0; }

double av_farith(int k, double x, double y)
{
    volatile double r;
    switch (k) {
    case 0: r = x + y; break;
    case 1: r = x * y; break;
    case 4: r = x - y; break;
    case 5: r = y - x; break;
    case 6: r = x / y; break;
    case 7: r = y / x; break;
    default: r = 0; av_trap(0, "farith");
    }
    return r;
}

void av_fcom(double a, double b)
{
    av_fsw &= ~0x4500u;
    if (a != a || b != b) av_fsw |= 0x4500u;
    else if (a < b) av_fsw |= 0x0100u;
    else if (a == b) av_fsw |= 0x4000u;
}
u32 av_fsw_get(void) { return (av_fsw & ~0x3800u) | ((ftop & 7) << 11); }

double av_i2d(u32 v)
{
    if (v & 0x80000000u) return -(double)(0u - v);
    return (double)v;
}

static double two32 = 4294967296.0;

double av_rdf32(u32 a)
{
    u32 b = av_rd32(a), e = (b >> 23) & 0xff, m = b & 0x7fffff;
    double v;
    if (e == 0) v = ldexp((double)m, -149);
    else if (e == 255) v = m ? (HUGE_VAL - HUGE_VAL) : HUGE_VAL;
    else v = ldexp((double)(m | 0x800000u), (int)e - 150);
    return (b & 0x80000000u) ? -v : v;
}
double av_rdf64(u32 a)
{
    u32 lo = av_rd32(a), hi = av_rd32(a + 4), e = (hi >> 20) & 0x7ff;
    double m = (double)(hi & 0xfffffu) * two32 + (double)lo, v;
    if (e == 0) v = ldexp(m, -1074);
    else if (e == 0x7ff) v = m != 0 ? (HUGE_VAL - HUGE_VAL) : HUGE_VAL;
    else v = ldexp(m + 4503599627370496.0, (int)e - 1075);
    return (hi & 0x80000000u) ? -v : v;
}
double av_rdf80(u32 a)
{
    u32 lo = av_rd32(a), hi = av_rd32(a + 4), se = av_rd16(a + 8), e = se & 0x7fff;
    double v;
    if (e == 0x7fff) v = (hi & 0x7fffffffu) || lo ? (HUGE_VAL - HUGE_VAL) : HUGE_VAL;
    else v = ldexp((double)hi * two32 + (double)lo, (int)e - 16383 - 63);
    return (se & 0x8000u) ? -v : v;
}
double av_rdi64(u32 a)
{
    u32 lo = av_rd32(a), hi = av_rd32(a + 4);
    if (hi & 0x80000000u) {
        neg64(&hi, &lo);
        return -((double)hi * two32 + (double)lo);
    }
    return (double)hi * two32 + (double)lo;
}

/* encode helpers: split a non-negative integral double < 2^64 into hi/lo */
static void split64(double v, u32 *hi, u32 *lo)
{
    double h = floor(v / two32);
    *hi = (u32)h;
    *lo = (u32)(v - h * two32);
}

void av_wrf64(u32 a, double v)
{
    u32 hi, lo, s = 0;
    int e;
    double m;
    if (v != v) { av_wr32(a, 0); av_wr32(a + 4, 0xfff80000u); return; }
    if (v < 0 || (v == 0 && 1.0 / v < 0)) { s = 0x80000000u; v = -v; }
    if (v == 0) { hi = 0; lo = 0; }
    else if (v > 1.79769313486231570815e308) { hi = 0x7ff00000u; lo = 0; }
    else {
        m = frexp(v, &e);           /* v = m * 2^e, m in [0.5,1) */
        if (e - 1 + 1023 <= 0) {    /* subnormal */
            split64(ldexp(v, 1074), &hi, &lo);
        } else {
            split64(ldexp(m, 53) - 4503599627370496.0, &hi, &lo);
            hi |= (u32)(e - 1 + 1023) << 20;
        }
    }
    av_wr32(a, lo);
    av_wr32(a + 4, hi | s);
}
void av_wrf32(u32 a, double v)
{
    volatile float f = (float)v;
    double d = f;
    u32 s = 0, bits;
    int e;
    double m;
    if (d != d) { av_wr32(a, 0xffc00000u); return; }
    if (d < 0 || (d == 0 && 1.0 / d < 0)) { s = 0x80000000u; d = -d; }
    if (d == 0) bits = 0;
    else if (d > 3.40282346638528859812e38) bits = 0x7f800000u;
    else {
        m = frexp(d, &e);
        if (e - 1 + 127 <= 0) bits = (u32)ldexp(d, 149);
        else bits = ((u32)(e - 1 + 127) << 23) | ((u32)(ldexp(m, 24)) & 0x7fffffu);
    }
    av_wr32(a, bits | s);
}
void av_wrf80(u32 a, double v)
{
    u32 s = 0, hi, lo;
    int e;
    double m;
    if (v < 0 || (v == 0 && 1.0 / v < 0)) { s = 0x8000u; v = -v; }
    if (v == 0) { av_wr32(a, 0); av_wr32(a + 4, 0); av_wr16(a + 8, s); return; }
    if (v != v || v > 1.79769313486231570815e308) av_trap(0, "fstp m80 of non-finite");
    m = frexp(v, &e);
    split64(ldexp(m, 64), &hi, &lo);
    av_wr32(a, lo); av_wr32(a + 4, hi); av_wr16(a + 8, s | (u32)(e - 1 + 16383));
}

static double round_rc(double v)
{
    double f;
    switch ((av_fcw >> 10) & 3) {
    case 0:
        f = floor(v);
        if (v - f > 0.5) f += 1;
        else if (v - f == 0.5 && fmod(f, 2.0) != 0) f += 1;
        return f;
    case 1: return floor(v);
    case 2: return ceil(v);
    default: return v < 0 ? ceil(v) : floor(v);
    }
}
double av_frndint(double v) { return round_rc(v); }
void av_fist16(u32 a)
{
    double r = round_rc(av_st(0));
    av_wr16(a, (r >= -32768.0 && r <= 32767.0) ? (u32)(r < 0 ? 0u - (u32)(-r) : (u32)r) & 0xffffu : 0x8000u);
}
void av_fist32(u32 a)
{
    double r = round_rc(av_st(0));
    if (r >= -2147483648.0 && r <= 2147483647.0)
        av_wr32(a, r < 0 ? 0u - (u32)(-r) : (u32)r);
    else
        av_wr32(a, 0x80000000u);
}
void av_fist64(u32 a)
{
    double r = round_rc(av_st(0));
    u32 hi, lo;
    if (r >= -9223372036854775808.0 && r < 9223372036854775808.0) {
        split64(r < 0 ? -r : r, &hi, &lo);
        if (r < 0) neg64(&hi, &lo);
    } else { hi = 0x80000000u; lo = 0; }
    av_wr32(a, lo); av_wr32(a + 4, hi);
}
double av_fabs(double v) { return v < 0 ? -v : v; }
double av_fsqrt(double v) { return sqrt(v); }
double av_fscale(double a, double b) { return ldexp(a, (int)(b < 0 ? ceil(b) : floor(b))); }
double av_fsin(double v) { av_inexact_fpu++; return sin(v); }
double av_fcos(double v) { av_inexact_fpu++; return cos(v); }
double av_fpatan(double y, double x) { av_inexact_fpu++; return atan2(y, x); }
double av_fyl2x(double y, double x) { av_inexact_fpu++; return y * (log(x) / log(2.0)); }
double av_f2xm1(double x) { av_inexact_fpu++; return pow(2.0, x) - 1.0; }
double av_const(int k)
{
    av_inexact_fpu++;
    switch (k) {
    case 0: return 3.14159265358979323846;
    case 1: return 0.69314718055994530942;
    default: return 1.44269504088896340736;
    }
}

/* ---------------- control transfer ---------------- */
void av_icall(u32 target)
{
    unsigned lo = 0, hi = av_nfn;
    if (target >= AV_IMPFAKE) {
        unsigned i = (target - AV_IMPFAKE) / 4u;
        if (i < av_nimp) { av_imptab[i].fn(); return; }
    }
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if (av_fntab[mid].addr < target) lo = mid + 1; else hi = mid;
    }
    if (lo < av_nfn && av_fntab[lo].addr == target) { av_fntab[lo].fn(); return; }
    av_trap(target, "indirect call to unknown target");
}

u32 av_call(u32 target, int nargs, const u32 *args)
{
    u32 sp = ESP;
    int i;
    for (i = nargs - 1; i >= 0; i--) { ESP -= 4; av_wr32(ESP, args[i]); }
    ESP -= 4; av_wr32(ESP, 0);  /* return address */
    av_icall(target);
    ESP = sp;
    return EAX;
}

/* 16- and 8-bit divides */
void av_div16(u32 d)
{
    u32 n = ((EDX & 0xffffu) << 16) | (EAX & 0xffffu), q;
    d &= 0xffffu;
    if (!d) av_trap(0, "divide error");
    q = n / d;
    if (q > 0xffffu) av_trap(0, "divide overflow");
    EAX = (EAX & 0xffff0000u) | q;
    EDX = (EDX & 0xffff0000u) | (n % d);
}
void av_idiv16(u32 d)
{
    u32 n = ((EDX & 0xffffu) << 16) | (EAX & 0xffffu), un, ud, q, r;
    int nn = (n & 0x80000000u) != 0, nd = (d & 0x8000u) != 0;
    un = nn ? 0u - n : n;
    ud = nd ? (0u - SX16(d)) & 0xffffu : d & 0xffffu;
    if (!ud) av_trap(0, "divide error");
    q = un / ud; r = un % ud;
    if (nn != nd) { if (q > 0x8000u) av_trap(0, "divide overflow"); q = 0u - q; }
    else if (q > 0x7fffu) av_trap(0, "divide overflow");
    if (nn) r = 0u - r;
    EAX = (EAX & 0xffff0000u) | (q & 0xffffu);
    EDX = (EDX & 0xffff0000u) | (r & 0xffffu);
}
void av_div8(u32 d)
{
    u32 n = EAX & 0xffffu, q;
    d &= 0xffu;
    if (!d) av_trap(0, "divide error");
    q = n / d;
    if (q > 0xffu) av_trap(0, "divide overflow");
    EAX = (EAX & 0xffff0000u) | ((n % d) << 8) | q;
}
void av_idiv8(u32 d)
{
    u32 n = SX16(EAX & 0xffffu), un, ud, q, r;
    int nn = (n & 0x80000000u) != 0, nd = (d & 0x80u) != 0;
    un = nn ? 0u - n : n;
    ud = nd ? (0u - SX8(d)) & 0xffu : d & 0xffu;
    if (!ud) av_trap(0, "divide error");
    q = un / ud; r = un % ud;
    if (nn != nd) { if (q > 0x80u) av_trap(0, "divide overflow"); q = 0u - q; }
    else if (q > 0x7fu) av_trap(0, "divide overflow");
    if (nn) r = 0u - r;
    EAX = (EAX & 0xffff0000u) | ((r & 0xffu) << 8) | (q & 0xffu);
}

#ifdef AV_COVERAGE
static unsigned char covmap[(AV_TEXTHI - AV_TEXTLO + 7) / 8];
void av_cov_hit(u32 a)
{
    u32 o = a - AV_TEXTLO;
    if (o < AV_TEXTHI - AV_TEXTLO) covmap[o >> 3] |= (unsigned char)(1u << (o & 7));
}
/* append hit block addresses to the file named by AVLIB_COVFILE */
void av_cov_dump(void)
{
    const char *fn = getenv("AVLIB_COVFILE");
    FILE *f;
    u32 o;
    if (!fn || !(f = fopen(fn, "a"))) return;
    for (o = 0; o < AV_TEXTHI - AV_TEXTLO; o++)
        if (covmap[o >> 3] & (1u << (o & 7))) fprintf(f, "%08lx\n", (unsigned long)(o + AV_TEXTLO));
    fclose(f);
}
#endif

void av_push(u32 v) { av_esp -= 4u; av_wr32(av_esp, v); }
u32 av_pop(void) { u32 v = av_rd32(av_esp); av_esp += 4u; return v; }
