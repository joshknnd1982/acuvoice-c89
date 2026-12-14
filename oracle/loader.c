/* avoracle: runs the original avcore.dll natively (i386) as a reference.

   usage: avoracle [-t] [-f fillbyte] -d avcore.dll -i acuvoice.ini CMD ...
     sndfil <textfile> <outfile> <flags>   txtstr_to_sndfil(text, out, flags)
     sndbuf <textfile> <outfile> <flags>   txtstr_to_sndbuf -> raw buffer dump
*/
#include "rt.h"

extern int g_trace;
extern u8 g_fill;
extern const char *g_ini_path;
void *win32_lookup(const char *name);
void *h_alloc(u32 n, int zero);

static u8 *image;
static u32 img_base;

static u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static u16 rd16(const u8 *p) { return p[0] | p[1] << 8; }

static u8 *read_file(const char *path, u32 *len)
{
    int fd = r_open(path, 0, 0), n; u32 cap = 1 << 16, tot = 0; u8 *b, *nb;
    if (fd < 0) return 0;
    b = r_alloc(cap);
    for (;;) {
        if (tot + 4096 > cap) { nb = r_alloc(cap * 2); memcpy(nb, b, tot); b = nb; cap *= 2; }
        n = r_read(fd, b + tot, cap - tot - 1);
        if (n <= 0) break;
        tot += n;
    }
    b[tot] = 0;
    r_close(fd);
    *len = tot;
    return b;
}

void *pe_export(const char *name)
{
    u8 *nt = image + rd32(image + 0x3c);
    u32 erva = rd32(nt + 24 + 96), i;
    u8 *ed = image + erva;
    u32 nn = rd32(ed + 24), af = rd32(ed + 28), an = rd32(ed + 32), ao = rd32(ed + 36);
    for (i = 0; i < nn; i++) {
        const char *s = (const char *)image + rd32(image + an + 4 * i);
        if (!strcmp(s, name)) return image + rd32(image + af + 4 * rd16(image + ao + 2 * i));
    }
    r_printf(2, "export %s not found\n", name);
    r_exit(2);
}

static void pe_load(const char *path)
{
    u32 len, i, nsec, sizeimg, hdrsz;
    u8 *f = read_file(path, &len), *nt, *sh, *idesc;
    if (!f) r_die("cannot read dll");
    nt = f + rd32(f + 0x3c);
    nsec = rd16(nt + 6);
    img_base = rd32(nt + 24 + 28);
    sizeimg = rd32(nt + 24 + 56);
    hdrsz = rd32(nt + 24 + 60);
    image = r_mmap((void *)img_base, (sizeimg + 4095) & ~4095u, 7, 0x32 /*PRIVATE|ANON|FIXED*/, -1, 0);
    if ((u32)image != img_base) r_die("cannot map at preferred base");
    memcpy(image, f, hdrsz);
    sh = nt + 24 + rd16(nt + 20);
    for (i = 0; i < nsec; i++, sh += 40) {
        u32 va = rd32(sh + 12), rsz = rd32(sh + 16), rp = rd32(sh + 20);
        memcpy(image + va, f + rp, rsz);
    }
    /* imports */
    idesc = image + rd32(nt + 24 + 104);
    for (; rd32(idesc + 12); idesc += 20) {
        u32 oft = rd32(idesc), ft = rd32(idesc + 16);
        u32 *thunk = (u32 *)(image + (oft ? oft : ft));
        u32 *iat = (u32 *)(image + ft);
        for (; *thunk; thunk++, iat++) {
            const char *nm = (*thunk & 0x80000000u) ? "ordinal" : (const char *)image + *thunk + 2;
            *iat = (u32)win32_lookup(nm);
        }
    }
}

typedef int (__attribute__((stdcall)) *dllmain_t)(u32, u32, u32);
typedef int (__attribute__((stdcall)) *f3_t)(u32, u32, u32);
typedef int (__attribute__((stdcall)) *f4_t)(u32, u32, u32, u32);
typedef int (__attribute__((stdcall)) *f1_t)(u32);

static int write_out(const char *path, const void *buf, u32 n)
{
    int fd = r_open(path, 0x41 | 0x200, 0644);
    if (fd < 0) return -1;
    r_write(fd, buf, n);
    r_close(fd);
    return 0;
}

int main(int argc, char **argv)
{
    const char *dll = 0; int a = 1, rc; u32 tl; u8 *text;
    dllmain_t dm;
    while (a < argc && argv[a][0] == '-') {
        if (!strcmp(argv[a], "-t")) g_trace = 1, a++;
        else if (!strcmp(argv[a], "-f")) g_fill = (u8)r_atol(argv[a + 1]), a += 2;
        else if (!strcmp(argv[a], "-d")) dll = argv[a + 1], a += 2;
        else if (!strcmp(argv[a], "-i")) g_ini_path = argv[a + 1], a += 2;
        else break;
    }
    if (!dll || !g_ini_path || a >= argc) {
        r_puts(2, "usage: avoracle [-t] [-f fill] -d avcore.dll -i acuvoice.ini sndfil|sndbuf text out flags\n");
        return 1;
    }
    pe_load(dll);
    {   /* Windows thread default: 53-bit precision, round-nearest, all masked */
        u16 cw = 0x027F;
        if (r_getenv("AV_FPU64")) cw = 0x037F;
        __asm__ volatile("fninit\n\tfldcw %0" :: "m"(cw));
    }
    dm = (dllmain_t)(image + rd32(image + rd32(image + 0x3c) + 24 + 16));
    rc = dm(img_base, 1, 0);
    if (g_trace) r_printf(2, "DllMain -> %d\n", rc);

    if (!strcmp(argv[a], "sndfil") && a + 3 < argc) {
        text = read_file(argv[a + 1], &tl);
        if (!text) r_die("cannot read text");
        rc = ((f3_t)pe_export("_txtstr_to_sndfil@12"))((u32)text, (u32)argv[a + 2], (u32)r_atol(argv[a + 3]));
        r_printf(1, "rc=%d\n", rc);
        return rc ? 3 : 0;
    }
    if (!strcmp(argv[a], "txtfil") && a + 3 < argc) {
        rc = ((f3_t)pe_export("_txtfil_to_sndfil@12"))((u32)argv[a + 1], (u32)argv[a + 2], (u32)r_atol(argv[a + 3]));
        r_printf(1, "rc=%d\n", rc);
        return rc ? 3 : 0;
    }
    if (!strcmp(argv[a], "sndbuf") && a + 3 < argc) {
        u32 buf = 0, size = 0;
        text = read_file(argv[a + 1], &tl);
        if (!text) r_die("cannot read text");
        rc = ((f4_t)pe_export("_txtstr_to_sndbuf@16"))((u32)text, (u32)&buf, (u32)&size, (u32)r_atol(argv[a + 3]));
        r_printf(1, "rc=%d size=%d\n", rc, size);
        if (!rc && buf) write_out(argv[a + 2], (void *)buf, size);
        return rc ? 3 : 0;
    }
    r_puts(2, "unknown command\n");
    return 1;
}
