#include "rt.h"
#include <stdarg.h>

char **r_envp;

long sys3(long n, long a, long b, long c)
{
    long r;
    __asm__ volatile("push %%ebx\n\tmov %2,%%ebx\n\tint $0x80\n\tpop %%ebx"
                     : "=a"(r) : "a"(n), "r"(a), "c"(b), "d"(c) : "memory");
    return r;
}

long sys6(long n, long a, long b, long c, long d, long e, long f)
{
    long r;
    long args[6];
    args[0] = a; args[1] = b; args[2] = c; args[3] = d; args[4] = e; args[5] = f;
    __asm__ volatile(
        "push %%ebx\n\tpush %%ebp\n\tpush %%esi\n\tpush %%edi\n\t"
        "mov 0(%1),%%ebx\n\tmov 4(%1),%%ecx\n\tmov 8(%1),%%edx\n\t"
        "mov 12(%1),%%esi\n\tmov 20(%1),%%ebp\n\tmov 16(%1),%%edi\n\t"
        "int $0x80\n\t"
        "pop %%edi\n\tpop %%esi\n\tpop %%ebp\n\tpop %%ebx"
        : "=a"(r) : "D"(args), "a"(n) : "ecx", "edx", "memory");
    return r;
}

int r_open(const char *p, int fl, int mode) { return sys3(5, (long)p, fl | 0x8000 /*O_LARGEFILE*/, mode); }
int r_close(int fd) { return sys3(6, fd, 0, 0); }
int r_read(int fd, void *b, int n) { return sys3(3, fd, (long)b, n); }
int r_write(int fd, const void *b, int n) { return sys3(4, fd, (long)b, n); }
long long r_lseek(int fd, long long off, int wh)
{
    long long res = 0;
    long r = sys6(140, fd, (long)(off >> 32), (long)(off & 0xffffffff), (long)&res, wh, 0);
    if (r < 0) return r;
    return res;
}
void *r_mmap(void *a, u32 len, int prot, int flags, int fd, u32 pgoff)
{
    return (void *)sys6(192, (long)a, len, prot, flags, fd, pgoff);
}
int r_munmap(void *a, u32 len) { return sys3(91, (long)a, len, 0); }
void r_exit(int c) { sys3(252, c, 0, 0); for (;;) ; }
int r_getdents64(int fd, void *buf, int n) { return sys3(220, fd, (long)buf, n); }

void *memcpy(void *d, const void *s, size_t n) { u8 *a = d; const u8 *b = s; while (n--) *a++ = *b++; return d; }
void *memmove(void *d, const void *s, size_t n)
{
    u8 *a = d; const u8 *b = s;
    if (a < b) while (n--) *a++ = *b++;
    else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}
void *memset(void *d, int c, size_t n) { u8 *a = d; while (n--) *a++ = (u8)c; return d; }
int memcmp(const void *x, const void *y, size_t n)
{
    const u8 *a = x, *b = y;
    for (; n; n--, a++, b++) if (*a != *b) return *a - *b;
    return 0;
}
size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
char *strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)) ; return r; }
int strcmp(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return (u8)*a - (u8)*b; }
static int lc(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
int strcasecmp_(const char *a, const char *b)
{
    while (*a && lc((u8)*a) == lc((u8)*b)) a++, b++;
    return lc((u8)*a) - lc((u8)*b);
}

/* tiny printf: %s %d %u %x %c %ld %lu %lx %% with width/zero-pad/left */
int r_vsnprintf(char *buf, int n, const char *fmt, u32 *ap)
{
    int o = 0;
#define PUT(ch) do { if (o < n - 1) buf[o] = (ch); o++; } while (0)
    while (*fmt) {
        char tmp[16]; const char *s; int len, width = 0, zero = 0, left = 0, neg = 0, i;
        u32 v; int base;
        if (*fmt != '%') { PUT(*fmt++); continue; }
        fmt++;
        if (*fmt == '-') { left = 1; fmt++; }
        if (*fmt == '0') { zero = 1; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        while (*fmt == 'l' || *fmt == 'h') fmt++;
        switch (*fmt++) {
        case 's': s = (const char *)*ap++; if (!s) s = "(null)"; len = strlen(s); break;
        case 'c': tmp[0] = (char)*ap++; s = tmp; len = 1; break;
        case '%': tmp[0] = '%'; s = tmp; len = 1; break;
        case 'd': case 'i': case 'u': case 'x': case 'X':
            base = (fmt[-1] == 'x' || fmt[-1] == 'X') ? 16 : 10;
            v = *ap++;
            if ((fmt[-1] == 'd' || fmt[-1] == 'i') && (s32)v < 0) { neg = 1; v = -v; }
            i = 16;
            do { tmp[--i] = "0123456789abcdef"[v % base]; v /= base; } while (v);
            if (neg) tmp[--i] = '-';
            s = tmp + i; len = 16 - i; break;
        default: s = "?"; len = 1;
        }
        if (!left) for (i = len; i < width; i++) PUT(zero ? '0' : ' ');
        for (i = 0; i < len; i++) PUT(s[i]);
        if (left) for (i = len; i < width; i++) PUT(' ');
    }
    if (n > 0) buf[o < n ? o : n - 1] = 0;
    return o;
#undef PUT
}
int r_snprintf(char *buf, int n, const char *fmt, ...)
{
    return r_vsnprintf(buf, n, fmt, (u32 *)(&fmt + 1));
}
void r_puts(int fd, const char *s) { r_write(fd, s, strlen(s)); }
void r_printf(int fd, const char *fmt, ...)
{
    char b[2048];
    int n = r_vsnprintf(b, sizeof b, fmt, (u32 *)(&fmt + 1));
    r_write(fd, b, n < (int)sizeof b ? n : (int)sizeof b - 1);
}
long r_atol(const char *s)
{
    long v = 0; int neg = 0, base = 10;
    if (*s == '-') neg = 1, s++;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) base = 16, s += 2;
    for (;; s++) {
        int d;
        if (*s >= '0' && *s <= '9') d = *s - '0';
        else if (base == 16 && lc(*s) >= 'a' && lc(*s) <= 'f') d = lc(*s) - 'a' + 10;
        else break;
        v = v * base + d;
    }
    return neg ? -v : v;
}
char *r_getenv(const char *name)
{
    char **e; size_t n = strlen(name);
    for (e = r_envp; e && *e; e++)
        if (!memcmp(*e, name, n) && (*e)[n] == '=') return *e + n + 1;
    return 0;
}

static u8 *apool; static u32 aleft;
void *r_alloc(u32 n)
{
    void *r;
    n = (n + 15) & ~15u;
    if (n > aleft) {
        u32 sz = n > (1u << 24) ? n : (1u << 24);
        apool = r_mmap(0, sz, 3, 0x22, -1, 0);
        if ((u32)apool > 0xfffff000u) r_die("mmap failed");
        aleft = sz;
    }
    r = apool; apool += n; aleft -= n;
    return r;
}
void r_die(const char *msg) { r_puts(2, "fatal: "); r_puts(2, msg); r_puts(2, "\n"); r_exit(99); }

/* entry */
int main(int argc, char **argv);
void __attribute__((used)) cstart(u32 *sp)
{
    int argc = (int)sp[0];
    char **argv = (char **)(sp + 1);
    r_envp = argv + argc + 1;
    r_exit(main(argc, argv));
}
__asm__(".globl _start\n_start:\n\txor %ebp,%ebp\n\tmov %esp,%eax\n\tand $-16,%esp\n\tsub $12,%esp\n\tpush %eax\n\tcall cstart\n\thlt\n");
