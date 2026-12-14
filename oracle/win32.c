/* Win32 API stubs sufficient to host avcore.dll (MSVC6 static CRT) on i386 Linux. */
#include "rt.h"

#define WINAPI __attribute__((stdcall))
typedef u32 HANDLE;

int g_trace;
u8 g_fill = 0xCD;          /* fill byte for fresh/free'd heap memory */
const char *g_ini_path;    /* our acuvoice.ini */
static u32 last_error;

#define TR(...) do { if (g_trace) r_printf(2, __VA_ARGS__); } while (0)

/* ---------------- heap ---------------- */
/* Block header: 16 bytes: [size][class][magic][pad]. Classes are powers of two
   from 16 to 1MB; larger blocks are mmapped individually. Freed memory is
   refilled with g_fill so that reads of uninitialised memory are reproducible. */
#define NCLASS 17
static u8 *freelist[NCLASS];
static u32 heap_bytes;

static int sclass(u32 n)
{
    int c = 0; u32 s = 16;
    while (s < n) { s <<= 1; c++; }
    return c;
}

void *h_alloc(u32 n, int zero)
{
    u32 *h; int c = sclass(n + 16);
    if (c >= NCLASS) {
        u32 sz = (n + 16 + 4095) & ~4095u;
        h = r_mmap(0, sz, 3, 0x22, -1, 0);
        if ((u32)h > 0xfffff000u) return 0;
        h[1] = 0xffff;
    } else if (freelist[c]) {
        h = (u32 *)freelist[c];
        freelist[c] = *(u8 **)(h + 4);
        h[1] = c;
    } else {
        h = r_alloc(16u << c);
        h[1] = c;
    }
    h[0] = n; h[2] = 0x48454150;
    heap_bytes += n;
    memset(h + 4, zero ? 0 : g_fill, n);
    return h + 4;
}

void h_free(void *p)
{
    u32 *h;
    if (!p) return;
    h = (u32 *)p - 4;
    if (h[2] != 0x48454150) { r_printf(2, "h_free: bad block %x\n", (u32)p); r_die("heap corruption"); }
    h[2] = 0;
    heap_bytes -= h[0];
    if (h[1] == 0xffff) { r_munmap(h, (h[0] + 16 + 4095) & ~4095u); return; }
    memset(p, g_fill, (16u << h[1]) - 16);
    *(u8 **)(h + 4) = freelist[h[1]];
    freelist[h[1]] = (u8 *)h;
}

u32 h_size(void *p) { return ((u32 *)p)[-4]; }

void *h_realloc(void *p, u32 n, int zero)
{
    void *q; u32 old;
    if (!p) return h_alloc(n, zero);
    old = h_size(p);
    q = h_alloc(n, zero);
    if (!q) return 0;
    memcpy(q, p, old < n ? old : n);
    h_free(p);
    return q;
}

static WINAPI HANDLE HeapCreate(u32 o, u32 i, u32 m) { return 0x50000; }
static WINAPI int HeapDestroy(HANDLE h) { return 1; }
static WINAPI void *HeapAlloc(HANDLE h, u32 fl, u32 n) { return h_alloc(n, fl & 8); }
static WINAPI int HeapFree(HANDLE h, u32 fl, void *p) { h_free(p); return 1; }
static WINAPI void *HeapReAlloc(HANDLE h, u32 fl, void *p, u32 n)
{
    if (fl & 0x10) { /* HEAP_REALLOC_IN_PLACE_ONLY */
        if (n <= h_size(p)) { ((u32 *)p)[-4] = n; return p; }
        return 0;
    }
    return h_realloc(p, n, fl & 8);
}

/* Local* : handle == pointer */
static WINAPI HANDLE LocalAlloc(u32 fl, u32 n) { return (HANDLE)h_alloc(n ? n : 1, fl & 0x40); }
static WINAPI void *LocalLock(HANDLE h) { return (void *)h; }
static WINAPI int LocalUnlock(HANDLE h) { return 0; }
static WINAPI HANDLE LocalHandle(void *p) { return (HANDLE)p; }
static WINAPI HANDLE LocalFree(HANDLE h) { h_free((void *)h); return 0; }

/* VirtualAlloc: reservations are mapped zeroed on reserve; commit is a no-op
   inside a reservation. Decommit re-maps zero pages. */
#define MAXREG 256
static struct { u32 a, sz; } regs[MAXREG];
static WINAPI void *VirtualAlloc(void *addr, u32 sz, u32 type, u32 prot)
{
    int i;
    if (addr) {
        TR("VirtualAlloc commit %x %x\n", (u32)addr, sz);
        return (void *)((u32)addr & ~4095u);
    }
    sz = (sz + 0xffff) & ~0xffffu;
    addr = r_mmap(0, sz, 3, 0x22, -1, 0);
    if ((u32)addr > 0xfffff000u) return 0;
    for (i = 0; i < MAXREG; i++) if (!regs[i].a) { regs[i].a = (u32)addr; regs[i].sz = sz; break; }
    TR("VirtualAlloc %x %x -> %x\n", sz, type, (u32)addr);
    return addr;
}
static WINAPI int VirtualFree(void *addr, u32 sz, u32 type)
{
    int i;
    if (type & 0x8000) { /* MEM_RELEASE */
        for (i = 0; i < MAXREG; i++) if (regs[i].a == (u32)addr) {
            r_munmap(addr, regs[i].sz); regs[i].a = 0; return 1;
        }
        return 0;
    }
    /* decommit */
    r_mmap(addr, (sz + 4095) & ~4095u, 3, 0x32, -1, 0);
    return 1;
}

/* ---------------- files ---------------- */
/* Resolve a Windows path to a Linux path: backslashes -> '/', drive letter
   stripped, components matched case-insensitively against existing entries. */
static void resolve(const char *in, char *out)
{
    char tmp[1024], cur[1024];
    char *p, *comp; int n;
    strcpy(tmp, in);
    for (p = tmp; *p; p++) if (*p == '\\') *p = '/';
    p = tmp;
    if (p[0] && p[1] == ':') p += 2;
    if (*p == '/') { strcpy(cur, "/"); p++; } else strcpy(cur, ".");
    while (*p) {
        char *slash; int fd; char best[256];
        comp = p;
        slash = comp; while (*slash && *slash != '/') slash++;
        n = slash - comp;
        memcpy(best, comp, n); best[n] = 0;
        fd = r_open(cur, 0x10000 /*O_DIRECTORY*/, 0);
        if (fd >= 0) {
            static u8 dbuf[16384]; int got, found = 0;
            while (!found && (got = r_getdents64(fd, dbuf, sizeof dbuf)) > 0) {
                int off = 0;
                while (off < got) {
                    u16 reclen = *(u16 *)(dbuf + off + 16);
                    char *nm = (char *)dbuf + off + 19;
                    if ((int)strlen(nm) == n) {
                        char a[256]; memcpy(a, comp, n); a[n] = 0;
                        if (!strcmp(nm, a)) { strcpy(best, nm); found = 1; break; }
                        if (!strcasecmp_(nm, a)) { strcpy(best, nm); found = 1; }
                    }
                    off += reclen;
                }
            }
            r_close(fd);
        }
        if (!strcmp(cur, "/")) { strcpy(cur + 1, best); }
        else if (!strcmp(cur, ".") ) { strcpy(cur, best); }
        else { n = strlen(cur); cur[n] = '/'; strcpy(cur + n + 1, best); }
        p = *slash ? slash + 1 : slash;
    }
    strcpy(out, cur);
}

/* handles: fd + 0x1000 */
#define H2FD(h) ((int)(h) - 0x1000)
static WINAPI HANDLE CreateFileA(const char *name, u32 acc, u32 share, void *sa, u32 disp, u32 attr, HANDLE tmpl)
{
    char path[1024]; int fl = 0, fd;
    resolve(name, path);
    if ((acc & 0xC0000000u) == 0xC0000000u) fl = 2;
    else if (acc & 0x40000000u) fl = 1;
    else fl = 0;
    switch (disp) {
    case 1: fl |= 0x40 | 0x80; break;          /* CREATE_NEW */
    case 2: fl |= 0x40 | 0x200; break;         /* CREATE_ALWAYS */
    case 3: break;                             /* OPEN_EXISTING */
    case 4: fl |= 0x40; break;                 /* OPEN_ALWAYS */
    case 5: fl |= 0x200; break;                /* TRUNCATE_EXISTING */
    }
    fd = r_open(path, fl, 0644);
    TR("CreateFileA(%s -> %s, acc=%x disp=%d) = %d\n", name, path, acc, disp, fd);
    if (fd < 0) { last_error = 2; return 0xffffffffu; }
    return fd + 0x1000;
}
static WINAPI int CloseHandle(HANDLE h) { if (h >= 0x1000) r_close(H2FD(h)); return 1; }
static WINAPI int ReadFile(HANDLE h, void *buf, u32 n, u32 *got, void *ov)
{
    u32 tot = 0; int r;
    while (tot < n) {
        r = r_read(H2FD(h), (u8 *)buf + tot, n - tot);
        if (r <= 0) break;
        tot += r;
    }
    if (got) *got = tot;
    return 1;
}
static WINAPI int WriteFile(HANDLE h, const void *buf, u32 n, u32 *put, void *ov)
{
    int fd = (h == 0x11 || h == 0x12) ? (int)h - 0x10 : H2FD(h);
    u32 tot = 0; int r;
    while (tot < n) {
        r = r_write(fd, (const u8 *)buf + tot, n - tot);
        if (r <= 0) break;
        tot += r;
    }
    if (put) *put = tot;
    return 1;
}
static WINAPI u32 SetFilePointer(HANDLE h, s32 lo, s32 *hi, u32 how)
{
    long long off = lo, r;
    if (hi) off = ((long long)*hi << 32) | (u32)lo;
    r = r_lseek(H2FD(h), off, how);
    if (r < 0) { last_error = 131; return 0xffffffffu; }
    if (hi) *hi = (s32)(r >> 32);
    return (u32)r;
}
static WINAPI u32 GetFileSize(HANDLE h, u32 *hi)
{
    long long cur = r_lseek(H2FD(h), 0, 1), end = r_lseek(H2FD(h), 0, 2);
    r_lseek(H2FD(h), cur, 0);
    if (hi) *hi = (u32)(end >> 32);
    return (u32)end;
}
static WINAPI u32 GetFileAttributesA(const char *name)
{
    char path[1024]; int fd;
    resolve(name, path);
    fd = r_open(path, 0, 0);
    TR("GetFileAttributesA(%s) fd=%d\n", path, fd);
    if (fd < 0) return 0xffffffffu;
    r_close(fd);
    return 0x80;
}
static WINAPI int FlushFileBuffers(HANDLE h) { return 1; }
static WINAPI HANDLE GetStdHandle(u32 n) { return n == (u32)-11 ? 0x11 : n == (u32)-12 ? 0x12 : 0x10; }
static WINAPI u32 GetFileType(HANDLE h) { return 2; }
static WINAPI u32 SetHandleCount(u32 n) { return n; }
static WINAPI int SetStdHandle(u32 a, HANDLE h) { return 1; }

/* ---------------- ini ---------------- */
static char *ini_text;
static void load_ini(void)
{
    int fd, n, tot = 0;
    if (ini_text) return;
    ini_text = r_alloc(65536);
    fd = r_open(g_ini_path, 0, 0);
    if (fd < 0) { ini_text[0] = 0; return; }
    while ((n = r_read(fd, ini_text + tot, 65535 - tot)) > 0) tot += n;
    ini_text[tot] = 0;
    r_close(fd);
}
static int ini_get(const char *sec, const char *key, char *out, int max)
{
    char *p, line[512]; int insec = 0;
    load_ini();
    for (p = ini_text; *p;) {
        int n = 0; char *s, *e;
        while (*p && *p != '\n') { if (*p != '\r' && n < 511) line[n++] = *p; p++; }
        if (*p) p++;
        line[n] = 0;
        s = line; while (*s == ' ' || *s == '\t') s++;
        if (*s == '[') {
            e = s + 1; while (*e && *e != ']') e++;
            *e = 0; insec = !strcasecmp_(s + 1, sec);
            continue;
        }
        if (!insec) continue;
        e = s; while (*e && *e != '=') e++;
        if (!*e) continue;
        *e = 0;
        { char *k = e - 1; while (k >= s && (*k == ' ' || *k == '\t')) *k-- = 0; }
        if (!strcasecmp_(s, key)) {
            char *v = e + 1; int l;
            while (*v == ' ' || *v == '\t') v++;
            l = strlen(v);
            if (l > max - 1) l = max - 1;
            memcpy(out, v, l); out[l] = 0;
            return l;
        }
    }
    return -1;
}
static WINAPI u32 GetPrivateProfileStringA(const char *sec, const char *key, const char *def, char *out, u32 size, const char *file)
{
    int l = ini_get(sec, key, out, size);
    if (l < 0) {
        l = def ? strlen(def) : 0;
        if (l > (int)size - 1) l = size - 1;
        memcpy(out, def ? def : "", l); out[l] = 0;
    }
    TR("GetPrivateProfileStringA([%s] %s, file=%s) = '%s'\n", sec, key, file, out);
    return l;
}
static WINAPI int WritePrivateProfileStringA(const char *sec, const char *key, const char *v, const char *file)
{
    TR("WritePrivateProfileStringA([%s] %s = %s)\n", sec, key, v ? v : "(null)");
    return 1;
}

/* ---------------- strings ---------------- */
static WINAPI char *lstrcpyA(char *d, const char *s) { return strcpy(d, s); }
static WINAPI char *lstrcatA(char *d, const char *s) { strcpy(d + strlen(d), s); return d; }
static WINAPI int lstrlenA(const char *s) { return s ? strlen(s) : 0; }
static WINAPI int lstrcmpA(const char *a, const char *b) { int r = strcmp(a, b); return r < 0 ? -1 : r > 0; }
static int __attribute__((cdecl)) wsprintfA(char *buf, const char *fmt, ...)
{
    return r_vsnprintf(buf, 1024, fmt, (u32 *)(&fmt + 1));
}
static WINAPI int MessageBoxA(HANDLE w, const char *text, const char *cap, u32 t)
{
    r_printf(2, "[MessageBox] %s: %s\n", cap ? cap : "", text ? text : "");
    return 1;
}
static WINAPI int MultiByteToWideChar(u32 cp, u32 fl, const u8 *s, int n, u16 *d, int dn)
{
    int i;
    if (n < 0) n = strlen((const char *)s) + 1;
    if (!dn) return n;
    for (i = 0; i < n && i < dn; i++) d[i] = s[i];
    return i;
}
static WINAPI int WideCharToMultiByte(u32 cp, u32 fl, const u16 *s, int n, u8 *d, int dn, const char *def, int *used)
{
    int i;
    if (n < 0) { n = 0; while (s[n]) n++; n++; }
    if (!dn) return n;
    for (i = 0; i < n && i < dn; i++) d[i] = s[i] < 256 ? (u8)s[i] : '?';
    if (used) *used = 0;
    return i;
}
static u16 ctype1(u32 c)
{
    u16 t = 0;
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
static WINAPI int GetStringTypeA(u32 lcid, u32 type, const u8 *s, int n, u16 *out)
{
    int i;
    if (n < 0) n = strlen((const char *)s) + 1;
    for (i = 0; i < n; i++) out[i] = ctype1(s[i]);
    return 1;
}
static WINAPI int GetStringTypeW(u32 type, const u16 *s, int n, u16 *out)
{
    int i;
    if (n < 0) { n = 0; while (s[n]) n++; n++; }
    for (i = 0; i < n; i++) out[i] = ctype1(s[i]);
    return 1;
}
static u32 mapc(u32 c, u32 fl)
{
    if ((fl & 0x100) && c >= 'A' && c <= 'Z') return c + 32;
    if ((fl & 0x200) && c >= 'a' && c <= 'z') return c - 32;
    return c;
}
static WINAPI int LCMapStringA(u32 lcid, u32 fl, const u8 *s, int n, u8 *d, int dn)
{
    int i;
    if (n < 0) n = strlen((const char *)s) + 1;
    if (!dn) return n;
    for (i = 0; i < n && i < dn; i++) d[i] = (u8)mapc(s[i], fl);
    return i;
}
static WINAPI int LCMapStringW(u32 lcid, u32 fl, const u16 *s, int n, u16 *d, int dn)
{
    int i;
    if (n < 0) { n = 0; while (s[n]) n++; n++; }
    if (!dn) return n;
    for (i = 0; i < n && i < dn; i++) d[i] = (u16)mapc(s[i], fl);
    return i;
}
static WINAPI int GetLocaleInfoA(u32 l, u32 t, char *d, int n) { return 0; }
static WINAPI int GetLocaleInfoW(u32 l, u32 t, u16 *d, int n) { return 0; }
static WINAPI u32 GetACP(void) { return 1252; }
static WINAPI u32 GetOEMCP(void) { return 437; }
static WINAPI int GetCPInfo(u32 cp, u8 *info)
{
    memset(info, 0, 20);
    *(u32 *)info = 1; info[4] = '?';
    return 1;
}

/* ---------------- process/thread ---------------- */
static WINAPI void CritNop(void *cs) { }
static WINAPI s32 InterlockedIncrement(s32 *p) { return ++*p; }
static WINAPI s32 InterlockedDecrement(s32 *p) { return --*p; }
static u32 tls[64]; static int tls_used;
static WINAPI u32 TlsAlloc(void) { return tls_used < 64 ? (u32)tls_used++ : 0xffffffffu; }
static WINAPI int TlsFree(u32 i) { return 1; }
static WINAPI u32 TlsGetValue(u32 i) { last_error = 0; return tls[i]; }
static WINAPI int TlsSetValue(u32 i, u32 v) { tls[i] = v; return 1; }
static WINAPI u32 GetLastError(void) { return last_error; }
static WINAPI void SetLastError(u32 e) { last_error = e; }
static WINAPI u32 GetCurrentThreadId(void) { return 1; }
static WINAPI HANDLE GetCurrentProcess(void) { return 0xffffffffu; }
static WINAPI u32 GetVersion(void) { return 0x0A280105; /* Win2000-ish NT */ }
static char cmdline[] = "avoracle";
static WINAPI char *GetCommandLineA(void) { return cmdline; }
static char envA[] = "AVORACLE=1\0";
static WINAPI char *GetEnvironmentStrings(void) { return envA; }
static WINAPI u16 *GetEnvironmentStringsW(void) { return 0; }
static WINAPI int FreeEnvironmentStrings(void *p) { return 1; }
static WINAPI void GetStartupInfoA(u8 *si) { memset(si, 0, 68); *(u32 *)si = 68; }
static WINAPI u32 GetModuleFileNameA(HANDLE h, char *buf, u32 n)
{
    static const char nm[] = "C:\\AcuVoice\\avcore.dll";
    u32 l = sizeof nm - 1; if (l > n - 1) l = n - 1;
    memcpy(buf, nm, l); buf[l] = 0; return l;
}
static WINAPI HANDLE GetModuleHandleA(const char *n) { return 0; }
static WINAPI HANDLE LoadLibraryA(const char *n) { TR("LoadLibraryA(%s)\n", n); return 0; }
static WINAPI void *GetProcAddress(HANDLE h, const char *n) { return 0; }
static WINAPI void ExitProcess(u32 c) { r_printf(2, "ExitProcess(%d)\n", c); r_exit(c); }
static WINAPI int TerminateProcess(HANDLE h, u32 c) { r_printf(2, "TerminateProcess(%d)\n", c); r_exit(c); }
static WINAPI void RaiseException(u32 code, u32 fl, u32 n, u32 *a) { r_printf(2, "RaiseException(%x)\n", code); r_exit(98); }

struct imp { const char *name; void *fn; };
static const struct imp imps[] = {
#define E(x) { #x, (void *)x }
    E(HeapCreate), E(HeapDestroy), E(HeapAlloc), E(HeapFree), E(HeapReAlloc),
    E(LocalAlloc), E(LocalLock), E(LocalUnlock), E(LocalHandle), E(LocalFree),
    E(VirtualAlloc), E(VirtualFree),
    E(CreateFileA), E(CloseHandle), E(ReadFile), E(WriteFile), E(SetFilePointer), E(GetFileSize),
    E(GetFileAttributesA), E(FlushFileBuffers), E(GetStdHandle), E(GetFileType), E(SetHandleCount), E(SetStdHandle),
    E(GetPrivateProfileStringA), E(WritePrivateProfileStringA),
    E(lstrcpyA), E(lstrcatA), E(lstrlenA), E(lstrcmpA), E(wsprintfA), E(MessageBoxA),
    E(MultiByteToWideChar), E(WideCharToMultiByte), E(GetStringTypeA), E(GetStringTypeW),
    E(LCMapStringA), E(LCMapStringW), E(GetLocaleInfoA), E(GetLocaleInfoW), E(GetACP), E(GetOEMCP), E(GetCPInfo),
    { "EnterCriticalSection", (void *)CritNop }, { "LeaveCriticalSection", (void *)CritNop },
    { "InitializeCriticalSection", (void *)CritNop }, { "DeleteCriticalSection", (void *)CritNop },
    E(InterlockedIncrement), E(InterlockedDecrement),
    E(TlsAlloc), E(TlsFree), E(TlsGetValue), E(TlsSetValue), E(GetLastError), E(SetLastError),
    E(GetCurrentThreadId), E(GetCurrentProcess), E(GetVersion), E(GetCommandLineA),
    E(GetEnvironmentStrings), E(GetEnvironmentStringsW),
    { "FreeEnvironmentStringsA", (void *)FreeEnvironmentStrings }, { "FreeEnvironmentStringsW", (void *)FreeEnvironmentStrings },
    E(GetStartupInfoA), E(GetModuleFileNameA), E(GetModuleHandleA), E(LoadLibraryA), E(GetProcAddress),
    E(ExitProcess), E(TerminateProcess), E(RaiseException),
    { 0, 0 }
#undef E
};

static void __attribute__((cdecl, used)) unknown_import(const char *name)
{
    r_printf(2, "unimplemented import called: %s\n", name);
    r_exit(97);
}

void *win32_lookup(const char *name)
{
    const struct imp *i;
    u8 *t;
    for (i = imps; i->name; i++) if (!strcmp(i->name, name)) return i->fn;
    /* thunk: push name; call unknown_import */
    t = r_mmap(0, 4096, 7, 0x22, -1, 0);
    t[0] = 0x68; *(u32 *)(t + 1) = (u32)name;
    t[5] = 0xE8; *(u32 *)(t + 6) = (u32)unknown_import - (u32)(t + 10);
    return t;
}
