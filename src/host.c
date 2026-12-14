/* host.c - the operating-system services the AcuVoice core expects
 * (a small subset of Win32), implemented portably in C89 on top of stdio
 * and the emulated memory arena. Behaviour mirrors the reference harness. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "avrt.h"
#include "avhost.h"

#define ARG(i) av_rd32(ESP + 4u + 4u * (u32)(i))
#define RET(nargs, v) do { EAX = (v); ESP += 4u + 4u * (u32)(nargs); } while (0)
#define RETC(v) do { EAX = (v); ESP += 4u; } while (0)   /* cdecl */

av_hostcfg av_cfg;
u8 av_fillbyte = 0;
static u32 last_error;

/* ---------------- arena / heap ---------------- */
static u32 brk_ptr = AV_HEAPLO;

static void arena_need(u32 top)
{
    u32 need = top - AV_MEMLO;
    if (need > av_memsize) {
        u32 nsz = av_memsize;
        u8 *nm;
        while (nsz < need) nsz = nsz < 0x10000000u ? nsz * 2u : nsz + 0x10000000u;
        nm = (u8 *)realloc(av_mem, nsz);
        if (!nm) av_trap(top, "out of memory growing arena");
        memset(nm + av_memsize, 0, nsz - av_memsize);
        av_mem = nm; av_memsize = nsz;
    }
}

static u32 sbrk_arena(u32 n, u32 align)
{
    u32 a = (brk_ptr + align - 1) & ~(align - 1);
    arena_need(a + n);
    brk_ptr = a + n;
    return a;
}

/* size-class allocator; header (16 bytes): size, class, magic, link */
#define NCLASS 20
static u32 freelist[NCLASS];
#define HMAGIC 0x48454150u

static int sclass(u32 n) { int c = 0; u32 s = 16; while (s < n) { s <<= 1; c++; } return c; }

u32 av_halloc(u32 n, int zero)
{
    u32 h; int c = sclass(n + 16);
    if (c >= NCLASS) av_trap(0, "allocation too large");
    if (freelist[c]) { h = freelist[c]; freelist[c] = av_rd32(h + 12); }
    else h = sbrk_arena(16u << c, 16);
    av_wr32(h, n); av_wr32(h + 4, (u32)c); av_wr32(h + 8, HMAGIC); av_wr32(h + 12, 0);
    memset(av_ptr(h + 16, n), zero ? 0 : av_fillbyte, n);
    return h + 16;
}
void av_hfree(u32 p)
{
    u32 h, c;
    if (!p) return;
    h = p - 16;
    if (av_rd32(h + 8) != HMAGIC) av_trap(p, "heap: free of invalid block");
    c = av_rd32(h + 4);
    av_wr32(h + 8, 0);
    memset(av_ptr(p, (16u << c) - 16u), av_fillbyte, (16u << c) - 16u);
    av_wr32(h + 12, freelist[c]);
    freelist[c] = h;
}
static u32 hsize(u32 p) { return av_rd32(p - 16); }
u32 av_hrealloc(u32 p, u32 n, int zero)
{
    u32 q, old;
    if (!p) return av_halloc(n, zero);
    old = hsize(p);
    q = av_halloc(n, zero);
    memcpy(av_ptr(q, old < n ? old : n), av_ptr(p, old < n ? old : n), old < n ? old : n);
    av_hfree(p);
    return q;
}

void IMP_HeapCreate(void) { RET(3, 0x50000u); }
void IMP_HeapDestroy(void) { RET(1, 1); }
void IMP_HeapAlloc(void) { u32 fl = ARG(1), n = ARG(2); RET(3, av_halloc(n, (fl & 8) != 0)); }
void IMP_HeapFree(void) { av_hfree(ARG(2)); RET(3, 1); }
void IMP_HeapReAlloc(void)
{
    u32 fl = ARG(1), p = ARG(2), n = ARG(3), r;
    if (fl & 0x10) {
        if (n <= hsize(p)) { av_wr32(p - 16, n); r = p; } else r = 0;
    } else r = av_hrealloc(p, n, (fl & 8) != 0);
    RET(4, r);
}
void IMP_LocalAlloc(void) { u32 fl = ARG(0), n = ARG(1); RET(2, av_halloc(n ? n : 1, (fl & 0x40) != 0)); }
void IMP_LocalLock(void) { RET(1, ARG(0)); }
void IMP_LocalUnlock(void) { RET(1, 0); }
void IMP_LocalHandle(void) { RET(1, ARG(0)); }
void IMP_LocalFree(void) { av_hfree(ARG(0)); RET(1, 0); }

void IMP_VirtualAlloc(void)
{
    u32 addr = ARG(0), sz = ARG(1), r;
    if (addr) r = addr & ~4095u;
    else {
        sz = (sz + 0xffffu) & ~0xffffu;
        r = sbrk_arena(sz, 0x10000u);
        memset(av_ptr(r, sz), 0, sz);
    }
    RET(4, r);
}
void IMP_VirtualFree(void)
{
    u32 addr = ARG(0), sz = ARG(1), type = ARG(2);
    if (!(type & 0x8000u) && sz) memset(av_ptr(addr & ~4095u, (sz + 4095u) & ~4095u), 0, (sz + 4095u) & ~4095u);
    RET(3, 1);
}

/* ---------------- strings in the arena ---------------- */
static u32 a_strlen(u32 p) { u32 n = 0; while (av_rd8(p + n)) n++; return n; }
static char *a_str(u32 p, char *buf, u32 max)
{
    u32 i;
    for (i = 0; i + 1 < max; i++) { buf[i] = (char)av_rd8(p + i); if (!buf[i]) return buf; }
    buf[i] = 0;
    return buf;
}
static void a_put(u32 dst, const char *s, u32 max)
{
    u32 n = (u32)strlen(s);
    if (max && n > max - 1) n = max - 1;
    memcpy(av_ptr(dst, n + 1), s, n);
    av_wr8(dst + n, 0);
}

void IMP_lstrcpyA(void) { u32 d = ARG(0), s = ARG(1), n = a_strlen(s) + 1; memmove(av_ptr(d, n), av_ptr(s, n), n); RET(2, d); }
void IMP_lstrcatA(void)
{
    u32 d = ARG(0), s = ARG(1), n = a_strlen(s) + 1, dl = a_strlen(d);
    memmove(av_ptr(d + dl, n), av_ptr(s, n), n);
    RET(2, d);
}
void IMP_lstrlenA(void) { u32 s = ARG(0); RET(1, s ? a_strlen(s) : 0); }
void IMP_lstrcmpA(void)
{
    u32 a = ARG(0), b = ARG(1), ca, cb;
    for (;; a++, b++) {
        ca = av_rd8(a); cb = av_rd8(b);
        if (ca != cb || !ca) break;
    }
    RET(2, ca < cb ? 0xffffffffu : ca > cb ? 1u : 0u);
}

/* wsprintfA (cdecl, varargs on the emulated stack) */
void IMP_wsprintfA(void)
{
    u32 buf = ARG(0), fmt = ARG(1), ap = ESP + 12u, o = 0;
    char tmp[40];
    for (;;) {
        u32 c = av_rd8(fmt++);
        int left = 0, zero = 0, width = 0, len, i;
        const char *s; u32 sp = 0; int from_arena = 0;
        if (!c) break;
        if (c != '%') { av_wr8(buf + o++, c); continue; }
        c = av_rd8(fmt++);
        if (c == '-') { left = 1; c = av_rd8(fmt++); }
        if (c == '0') { zero = 1; c = av_rd8(fmt++); }
        while (c >= '0' && c <= '9') { width = width * 10 + (int)(c - '0'); c = av_rd8(fmt++); }
        while (c == 'l' || c == 'h') c = av_rd8(fmt++);
        switch (c) {
        case 's': sp = av_rd32(ap); ap += 4; from_arena = 1; s = 0; len = (int)a_strlen(sp); break;
        case 'c': tmp[0] = (char)av_rd32(ap); ap += 4; s = tmp; len = 1; break;
        case 'd': case 'i': { u32 v = av_rd32(ap); ap += 4;
            if (v & 0x80000000u) sprintf(tmp, "-%lu", (unsigned long)(0u - v)); else sprintf(tmp, "%lu", (unsigned long)v);
            s = tmp; len = (int)strlen(tmp); break; }
        case 'u': sprintf(tmp, "%lu", (unsigned long)av_rd32(ap)); ap += 4; s = tmp; len = (int)strlen(tmp); break;
        case 'x': sprintf(tmp, "%lx", (unsigned long)av_rd32(ap)); ap += 4; s = tmp; len = (int)strlen(tmp); break;
        case 'X': sprintf(tmp, "%lX", (unsigned long)av_rd32(ap)); ap += 4; s = tmp; len = (int)strlen(tmp); break;
        case '%': tmp[0] = '%'; s = tmp; len = 1; break;
        default: tmp[0] = '?'; s = tmp; len = 1;
        }
        if (!left) for (i = len; i < width; i++) av_wr8(buf + o++, zero ? '0' : ' ');
        for (i = 0; i < len; i++) av_wr8(buf + o++, from_arena ? av_rd8(sp + (u32)i) : (u32)(u8)s[i]);
        if (left) for (i = len; i < width; i++) av_wr8(buf + o++, ' ');
    }
    av_wr8(buf + o, 0);
    RETC(o);
}

void IMP_MessageBoxA(void)
{
    char t[512], c[128];
    if (av_cfg.verbose)
        fprintf(stderr, "[avlib] %s: %s\n", ARG(2) ? a_str(ARG(2), c, sizeof c) : "", ARG(1) ? a_str(ARG(1), t, sizeof t) : "");
    RET(4, 1);
}

/* ---------------- files ---------------- */
#define MAXF 64
static FILE *ftab[MAXF];
#define FH0 0x1000u

static void lower(char *s) { for (; *s; s++) if (*s >= 'A' && *s <= 'Z') *s += 32; }
static void upper(char *s) { for (; *s; s++) if (*s >= 'a' && *s <= 'z') *s -= 32; }

/* Open a file trying the name as given, then case variants of its base name
   (the engine asks for lower-case names; distributions vary in case). */
static FILE *open_ci(const char *path, const char *mode)
{
    char p[1024], *base;
    FILE *f;
    int v;
    size_t n = strlen(path);
    if (n >= sizeof p) return 0;
    strcpy(p, path);
#ifndef _WIN32
    { char *q; for (q = p; *q; q++) if (*q == '\\') *q = '/'; }
#endif
    if ((f = fopen(p, mode)) != 0) return f;
    if (mode[0] != 'r') return 0;
    base = p + strlen(p);
    while (base > p && base[-1] != '/' && base[-1] != '\\') base--;
    for (v = 0; v < 3; v++) {
        if (v == 0) lower(base);
        if (v == 1) { lower(base); if (base[0] >= 'a' && base[0] <= 'z') base[0] -= 32; }
        if (v == 2) upper(base);
        if ((f = fopen(p, mode)) != 0) return f;
    }
    return 0;
}

void IMP_CreateFileA(void)
{
    char name[1024];
    u32 acc = ARG(1), disp = ARG(4), i;
    const char *mode;
    FILE *f;
    a_str(ARG(0), name, sizeof name);
    if (disp == 2 || disp == 1) mode = (acc & 0x80000000u) ? "w+b" : "wb";
    else if (disp == 4) { mode = "r+b"; }
    else mode = (acc & 0x40000000u) ? "r+b" : "rb";
    f = av_cfg.open_file ? av_cfg.open_file(av_cfg.open_ctx, name, mode) : open_ci(name, mode);
    if (!f && disp == 4) f = av_cfg.open_file ? av_cfg.open_file(av_cfg.open_ctx, name, "w+b") : open_ci(name, "w+b");
    if (!f) { last_error = 2; RET(7, 0xffffffffu); return; }
    for (i = 0; i < MAXF && ftab[i]; i++) ;
    if (i == MAXF) { fclose(f); last_error = 4; RET(7, 0xffffffffu); return; }
    ftab[i] = f;
    RET(7, FH0 + i);
}
static FILE *hfile(u32 h) { return (h >= FH0 && h < FH0 + MAXF) ? ftab[h - FH0] : 0; }
void IMP_CloseHandle(void)
{
    u32 h = ARG(0);
    FILE *f = hfile(h);
    if (f) { fclose(f); ftab[h - FH0] = 0; }
    RET(1, 1);
}
void IMP_ReadFile(void)
{
    FILE *f = hfile(ARG(0));
    u32 buf = ARG(1), n = ARG(2), pgot = ARG(3), got = 0;
    if (f && n) got = (u32)fread(av_ptr(buf, n), 1, n, f);
    if (pgot) av_wr32(pgot, got);
    RET(5, 1);
}
void IMP_WriteFile(void)
{
    u32 h = ARG(0), buf = ARG(1), n = ARG(2), pput = ARG(3), put = 0;
    FILE *f = hfile(h);
    if (h == 0x11 || h == 0x12) { if (av_cfg.verbose) fwrite(av_ptr(buf, n), 1, n, stderr); put = n; }
    else if (f && n) put = (u32)fwrite(av_ptr(buf, n), 1, n, f);
    if (pput) av_wr32(pput, put);
    RET(5, 1);
}
void IMP_SetFilePointer(void)
{
    FILE *f = hfile(ARG(0));
    u32 lo = ARG(1), phi = ARG(2), how = ARG(3);
    long off;
    if (phi && av_rd32(phi) != ((lo & 0x80000000u) ? 0xffffffffu : 0u) && av_rd32(phi) != 0)
        av_trap(0, "SetFilePointer: 64-bit offset");
    off = (lo & 0x80000000u) && (!phi || av_rd32(phi)) ? -(long)(0u - lo) : (long)lo;
    if (!f || fseek(f, off, how == 0 ? SEEK_SET : how == 1 ? SEEK_CUR : SEEK_END) != 0) {
        last_error = 131; RET(4, 0xffffffffu); return;
    }
    if (phi) av_wr32(phi, 0);
    RET(4, (u32)ftell(f));
}
void IMP_GetFileSize(void)
{
    FILE *f = hfile(ARG(0));
    u32 phi = ARG(1);
    long cur, end;
    if (!f) { RET(2, 0xffffffffu); return; }
    cur = ftell(f); fseek(f, 0, SEEK_END); end = ftell(f); fseek(f, cur, SEEK_SET);
    if (phi) av_wr32(phi, 0);
    RET(2, (u32)end);
}
void IMP_GetFileAttributesA(void)
{
    char name[1024];
    FILE *f;
    a_str(ARG(0), name, sizeof name);
    f = av_cfg.open_file ? av_cfg.open_file(av_cfg.open_ctx, name, "rb") : open_ci(name, "rb");
    if (!f) { RET(1, 0xffffffffu); return; }
    fclose(f);
    RET(1, 0x80);
}
void IMP_FlushFileBuffers(void) { FILE *f = hfile(ARG(0)); if (f) fflush(f); RET(1, 1); }
void IMP_GetStdHandle(void) { u32 n = ARG(0); RET(1, n == 0xfffffff5u ? 0x11u : n == 0xfffffff4u ? 0x12u : 0x10u); }
void IMP_GetFileType(void) { RET(1, 2); }
void IMP_SetHandleCount(void) { RET(1, ARG(0)); }
void IMP_SetStdHandle(void) { RET(2, 1); }

/* ---------------- profile (acuvoice.ini) ---------------- */
static int ieq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        int x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return *a == *b;
}
static const char *profile_get(const char *sec, const char *key)
{
    static char num[16];
    int i;
    if (ieq(sec, "AcuVoiceAppDir")) {
        if (ieq(key, "SNDBANK")) return av_cfg.sndbank_dir;
        if (ieq(key, "DICTFLSDIR")) return av_cfg.dict_dir;
        if (ieq(key, "TEMPDIR")) return av_cfg.temp_dir;
    }
    if (ieq(sec, "AcuVoiceSettings")) {
        for (i = 0; i < 4; i++) {
            char k[8];
            sprintf(k, "PAUSE%d", i + 1);
            if (ieq(key, k)) { sprintf(num, "%d", av_cfg.pause[i]); return num; }
        }
    }
    if (ieq(sec, "AcuVoiceDictionary") && ieq(key, "CUSTOM")) return av_cfg.custom;
    if (ieq(sec, "AcuVoiceErrFlag") && ieq(key, "ERRORFILE")) return av_cfg.errorfile;
    return 0;
}
void IMP_GetPrivateProfileStringA(void)
{
    char sec[128], key[128], def[512];
    u32 out = ARG(3), size = ARG(4);
    const char *v;
    size_t l;
    a_str(ARG(0), sec, sizeof sec);
    a_str(ARG(1), key, sizeof key);
    v = profile_get(sec, key);
    if (!v) v = ARG(2) ? a_str(ARG(2), def, sizeof def) : "";
    l = strlen(v);
    if (l > size - 1) l = size - 1;
    memcpy(av_ptr(out, (u32)l + 1), v, l);
    av_wr8(out + (u32)l, 0);
    RET(6, (u32)l);
}
void IMP_WritePrivateProfileStringA(void)
{
    char sec[128], key[128], val[64];
    int i;
    a_str(ARG(0), sec, sizeof sec); a_str(ARG(1), key, sizeof key);
    if (ARG(2) && ieq(sec, "AcuVoiceSettings")) {
        a_str(ARG(2), val, sizeof val);
        for (i = 0; i < 4; i++) {
            char k[8];
            sprintf(k, "PAUSE%d", i + 1);
            if (ieq(key, k)) av_cfg.pause[i] = atoi(val);
        }
    }
    RET(4, 1);
}

/* ---------------- character sets (single-byte, code page 1252 as Latin-1) ---------------- */
static u32 ctype1(u32 c)
{
    u32 t = 0;
    if (c >= 'A' && c <= 'Z') t |= 0x1 | 0x100;
    if (c >= 'a' && c <= 'z') t |= 0x2 | 0x100;
    if (c >= '0' && c <= '9') t |= 0x4;
    if (c == ' ' || (c >= 9 && c <= 13)) t |= 0x8;
    if (c == ' ') t |= 0x40;
    if ((c >= 33 && c <= 47) || (c >= 58 && c <= 64) || (c >= 91 && c <= 96) || (c >= 123 && c <= 126)) t |= 0x10;
    if (c < 32 || c == 127) t |= 0x20;
    if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) t |= 0x80;
    return t;
}
void IMP_MultiByteToWideChar(void)
{
    u32 s = ARG(2), n = ARG(3), d = ARG(4), dn = ARG(5), i;
    if (n == 0xffffffffu) n = a_strlen(s) + 1;
    if (!dn) { RET(6, n); return; }
    for (i = 0; i < n && i < dn; i++) av_wr16(d + 2 * i, av_rd8(s + i));
    RET(6, i);
}
void IMP_WideCharToMultiByte(void)
{
    u32 s = ARG(2), n = ARG(3), d = ARG(4), dn = ARG(5), used = ARG(7), i, c;
    if (n == 0xffffffffu) { n = 0; while (av_rd16(s + 2 * n)) n++; n++; }
    if (!dn) { RET(8, n); return; }
    for (i = 0; i < n && i < dn; i++) { c = av_rd16(s + 2 * i); av_wr8(d + i, c < 256 ? c : '?'); }
    if (used) av_wr32(used, 0);
    RET(8, i);
}
void IMP_GetStringTypeA(void)
{
    u32 s = ARG(2), n = ARG(3), out = ARG(4), i;
    if (n == 0xffffffffu) n = a_strlen(s) + 1;
    for (i = 0; i < n; i++) av_wr16(out + 2 * i, ctype1(av_rd8(s + i)));
    RET(5, 1);
}
void IMP_GetStringTypeW(void)
{
    u32 s = ARG(1), n = ARG(2), out = ARG(3), i;
    if (n == 0xffffffffu) { n = 0; while (av_rd16(s + 2 * n)) n++; n++; }
    for (i = 0; i < n; i++) av_wr16(out + 2 * i, ctype1(av_rd16(s + 2 * i)));
    RET(4, 1);
}
static u32 mapc(u32 c, u32 fl)
{
    if ((fl & 0x100) && c >= 'A' && c <= 'Z') return c + 32;
    if ((fl & 0x200) && c >= 'a' && c <= 'z') return c - 32;
    return c;
}
void IMP_LCMapStringA(void)
{
    u32 fl = ARG(1), s = ARG(2), n = ARG(3), d = ARG(4), dn = ARG(5), i;
    if (n == 0xffffffffu) n = a_strlen(s) + 1;
    if (!dn) { RET(6, n); return; }
    for (i = 0; i < n && i < dn; i++) av_wr8(d + i, mapc(av_rd8(s + i), fl));
    RET(6, i);
}
void IMP_LCMapStringW(void)
{
    u32 fl = ARG(1), s = ARG(2), n = ARG(3), d = ARG(4), dn = ARG(5), i;
    if (n == 0xffffffffu) { n = 0; while (av_rd16(s + 2 * n)) n++; n++; }
    if (!dn) { RET(6, n); return; }
    for (i = 0; i < n && i < dn; i++) av_wr16(d + 2 * i, mapc(av_rd16(s + 2 * i), fl));
    RET(6, i);
}
void IMP_GetLocaleInfoA(void) { RET(4, 0); }
void IMP_GetLocaleInfoW(void) { RET(4, 0); }
void IMP_GetACP(void) { RET(0, 1252); }
void IMP_GetOEMCP(void) { RET(0, 437); }
void IMP_GetCPInfo(void)
{
    u32 p = ARG(1);
    memset(av_ptr(p, 20), 0, 20);
    av_wr32(p, 1); av_wr8(p + 4, '?');
    RET(2, 1);
}

/* ---------------- process / thread ---------------- */
void IMP_EnterCriticalSection(void) { RET(1, 0); }
void IMP_LeaveCriticalSection(void) { RET(1, 0); }
void IMP_InitializeCriticalSection(void) { RET(1, 0); }
void IMP_DeleteCriticalSection(void) { RET(1, 0); }
void IMP_InterlockedIncrement(void) { u32 p = ARG(0), v = av_rd32(p) + 1; av_wr32(p, v); RET(1, v); }
void IMP_InterlockedDecrement(void) { u32 p = ARG(0), v = av_rd32(p) - 1; av_wr32(p, v); RET(1, v); }
static u32 tls[64]; static u32 tls_used;
void IMP_TlsAlloc(void) { RET(0, tls_used < 64 ? tls_used++ : 0xffffffffu); }
void IMP_TlsFree(void) { RET(1, 1); }
void IMP_TlsGetValue(void) { last_error = 0; RET(1, tls[ARG(0) & 63]); }
void IMP_TlsSetValue(void) { tls[ARG(0) & 63] = ARG(1); RET(2, 1); }
void IMP_GetLastError(void) { RET(0, last_error); }
void IMP_SetLastError(void) { last_error = ARG(0); RET(1, 0); }
void IMP_GetCurrentThreadId(void) { RET(0, 1); }
void IMP_GetCurrentProcess(void) { RET(0, 0xffffffffu); }
void IMP_GetVersion(void) { RET(0, 0x0A280105u); }
static u32 a_cmdline, a_env;
void IMP_GetCommandLineA(void) { RET(0, a_cmdline); }
void IMP_GetEnvironmentStrings(void) { RET(0, a_env); }
void IMP_GetEnvironmentStringsW(void) { RET(0, 0); }
void IMP_FreeEnvironmentStringsA(void) { RET(1, 1); }
void IMP_FreeEnvironmentStringsW(void) { RET(1, 1); }
void IMP_GetStartupInfoA(void) { u32 p = ARG(0); memset(av_ptr(p, 68), 0, 68); av_wr32(p, 68); RET(1, 0); }
void IMP_GetModuleFileNameA(void)
{
    static const char nm[] = "C:\\AcuVoice\\avcore.dll";
    u32 buf = ARG(1), n = ARG(2), l = sizeof nm - 1;
    if (l > n - 1) l = n - 1;
    memcpy(av_ptr(buf, l), nm, l); av_wr8(buf + l, 0);
    RET(3, l);
}
void IMP_GetModuleHandleA(void) { RET(1, 0); }
void IMP_LoadLibraryA(void) { RET(1, 0); }
void IMP_GetProcAddress(void) { RET(2, 0); }
void IMP_ExitProcess(void) { av_trap(0, "ExitProcess called"); }
void IMP_TerminateProcess(void) { av_trap(0, "TerminateProcess called"); }
void IMP_RaiseException(void) { av_trap(0, "RaiseException called"); }

/* ---------------- setup ---------------- */
int av_host_setup(void)
{
    unsigned i;
    av_memsize = 0x01000000u;     /* initial 16 MB; grows on demand */
    av_mem = (u8 *)calloc(av_memsize, 1);
    if (!av_mem) return -1;
    brk_ptr = AV_HEAPLO;
    memset(freelist, 0, sizeof freelist);
    memset(ftab, 0, sizeof ftab);
    tls_used = 0;
    for (i = 0; i < av_nblob; i++)
        memcpy(av_ptr(av_blobs[i].addr, av_blobs[i].len), av_blobs[i].data, av_blobs[i].len);
    for (i = 0; i < av_nimp; i++)
        av_wr32(av_imptab[i].addr, AV_IMPFAKE + 4u * i);
    av_eax = av_ecx = av_edx = av_ebx = av_ebp = av_esi = av_edi = 0;
    av_esp = AV_STACKTOP;
    av_df = 0;
    /* command line and environment seen by the runtime start-up code (same as
       the reference harness; they do not influence synthesis) */
    a_cmdline = av_halloc(16, 1); a_put(a_cmdline, "avoracle", 16);
    a_env = av_halloc(16, 1); a_put(a_env, "AVORACLE=1", 16);
    return 0;
}

void av_host_teardown(void)
{
    unsigned i;
    for (i = 0; i < MAXF; i++) if (ftab[i]) { fclose(ftab[i]); ftab[i] = 0; }
    free(av_mem); av_mem = 0; av_memsize = 0;
}

u32 av_host_strdup(const char *s)
{
    u32 n = (u32)strlen(s) + 1, p = av_halloc(n, 0);
    memcpy(av_ptr(p, n), s, n);
    return p;
}
