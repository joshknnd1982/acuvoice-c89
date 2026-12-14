/* avlib.c - public API over the AcuVoice core. */
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <stdio.h>
#include "avlib.h"
#include "avhost.h"

/* entry points of the core (addresses in the original image) */
#define EP_DLLMAIN            0x10046a60u
#define EP_TXTSTR_TO_SNDFIL   0x1000cdc0u
#define EP_TXTFIL_TO_SNDFIL   0x1000d0f0u
#define EP_TXTSTR_TO_SNDBUF   0x1000d430u
#define EP_FREE_SNDBUF        0x1000da00u
#define EP_GET_AV_VERSION     0x1000b810u
#define EP_INITIALIZE_SSB     0x1000b0c0u
#define EP_CLOSE_SSB          0x1000b640u
#define EP_SET_TAG_FLAG       0x1000b750u
#define EP_GET_BOOKMARK       0x1000b780u
#define EP_ISSEG_AVAILABLE    0x1000b7f0u
#define EP_SYNTH_TO_BUFFER    0x1000b8f0u
#define EP_CRT_MALLOC         0x100459a0u
#define EP_CRT_FREE           0x10045390u
#define SSB_SIZE              0x500u
#define SEG_BUF               500000u

extern jmp_buf *av_trap_jmp;
extern char av_trap_msg[];
extern int av_trap_kind;

static av_config saved_cfg;
static int need_reinit;
static unsigned long work_chars;   /* input size used for the work budget */

/* Work budget in translated basic blocks. Terminating inputs in the test
   corpora need at most ~2.3M blocks plus ~30K per input character
   (plus a fixed start-up cost); the budget leaves a wide margin. */
#define WORK_BASE      50000000UL
#define WORK_PER_CHAR  300000UL

static void set_budget(void)
{
    unsigned long lim;
    if (saved_cfg.no_work_limit) { av_step_limit = 0xffffffffu; return; }
    lim = work_chars > (0xffffffffUL - WORK_BASE) / WORK_PER_CHAR ? 0xffffffffUL : WORK_BASE + WORK_PER_CHAR * work_chars;
    av_step_limit = (u32)lim;
}

static int inited;
static char s_snd[1024], s_dict[1024], s_tmp[1024], s_custom[256], s_err[64];
static char verbuf[64];

static int reinit_if_needed(void)
{
    av_config c;
    if (!need_reinit) return 0;
    c = saved_cfg;
    need_reinit = 0;
    return av_init(&c);
}

#define ENTER() do { if (!inited) return AV_ERR_NOTINIT; if (reinit_if_needed()) return AV_ERR_NOTINIT; } while (0)

/* run a call into the core, converting traps into an error return */
static int guarded(u32 ep, int n, const u32 *args, u32 *ret)
{
    jmp_buf jb;
    jmp_buf *prev = av_trap_jmp;
    u32 sp = ESP;
    if (setjmp(jb)) {
        av_trap_jmp = prev;
        ESP = sp;
        av_step_limit = 0xffffffffu;
        need_reinit = 1;           /* engine state is unknown after a trap */
        return av_trap_kind == 1 ? AV_ERR_WORKLIMIT : AV_ERR_INTERNAL;
    }
    av_trap_jmp = &jb;
    av_steps = 0;
    av_trap_kind = 0;
    set_budget();
    *ret = av_call(ep, n, args);
    av_step_limit = 0xffffffffu;
#ifdef AVLIB_DEBUG_STEPS
    fprintf(stderr, "steps=%lu\n", (unsigned long)av_steps);
#endif
    av_trap_jmp = prev;
    return 0;
}

static void copyz(char *d, const char *s, size_t n)
{
    if (!s) s = "";
    strncpy(d, s, n - 1);
    d[n - 1] = 0;
}

int av_init(const av_config *cfg)
{
    u32 args[3], r;
    static const int defp[4] = { 650, 500, 300, 7 };
    int i;
    if (inited) av_shutdown();
    av_trap_msg[0] = 0;
    saved_cfg = *cfg;
    work_chars = 0;
    memset(&av_cfg, 0, sizeof av_cfg);
    copyz(s_snd, cfg->sndbank_dir, sizeof s_snd);
    copyz(s_dict, cfg->dict_dir, sizeof s_dict);
    copyz(s_tmp, cfg->temp_dir, sizeof s_tmp);
    copyz(s_custom, cfg->custom ? cfg->custom : "0", sizeof s_custom);
    copyz(s_err, cfg->errorfile ? cfg->errorfile : "0", sizeof s_err);
    av_cfg.sndbank_dir = s_snd;
    av_cfg.dict_dir = s_dict;
    av_cfg.temp_dir = s_tmp;
    av_cfg.custom = s_custom;
    av_cfg.errorfile = s_err;
    for (i = 0; i < 4; i++) av_cfg.pause[i] = cfg->pause[i] ? cfg->pause[i] : defp[i];
    av_cfg.verbose = cfg->verbose;
    av_cfg.open_file = cfg->open_file;
    av_cfg.open_ctx = cfg->open_ctx;
    if (av_host_setup()) return -1;
    args[0] = AV_IMGBASE; args[1] = 1; args[2] = 0;   /* DLL_PROCESS_ATTACH */
    if (guarded(EP_DLLMAIN, 3, args, &r) || r == 0) {
        av_host_teardown();
        return -1;
    }
    inited = 1;
    return 0;
}

#ifdef AV_COVERAGE
void av_cov_dump(void);
#endif

void av_stream_end(void);

void av_shutdown(void)
{
    u32 args[3], r;
    if (!inited) return;
    av_stream_end();
#ifdef AV_COVERAGE
    av_cov_dump();
#endif
    args[0] = AV_IMGBASE; args[1] = 0; args[2] = 0;   /* DLL_PROCESS_DETACH */
    guarded(EP_DLLMAIN, 3, args, &r);
    av_host_teardown();
    inited = 0;
}

int av_txtstr_to_sndfil(const char *text, const char *outpath, int flags)
{
    u32 args[3], r, t, o;
    int e;
    ENTER();
    t = av_host_strdup(text);
    o = av_host_strdup(outpath);
    args[0] = t; args[1] = o; args[2] = (u32)flags;
    work_chars = (unsigned long)strlen(text);
    if ((e = guarded(EP_TXTSTR_TO_SNDFIL, 3, args, &r)) != 0) return e;
    av_hfree(t); av_hfree(o);
    return (int)r;
}

int av_txtfil_to_sndfil(const char *inpath, const char *outpath, int flags)
{
    u32 args[3], r, t, o;
    int e;
    FILE *f;
    ENTER();
    t = av_host_strdup(inpath);
    o = av_host_strdup(outpath);
    args[0] = t; args[1] = o; args[2] = (u32)flags;
    work_chars = 0;
    if ((f = fopen(inpath, "rb")) != 0) {
        if (fseek(f, 0, SEEK_END) == 0 && ftell(f) > 0) work_chars = (unsigned long)ftell(f);
        fclose(f);
    }
    if ((e = guarded(EP_TXTFIL_TO_SNDFIL, 3, args, &r)) != 0) return e;
    av_hfree(t); av_hfree(o);
    return (int)r;
}

int av_txtstr_to_sndbuf(const char *text, unsigned char **buf, unsigned long *len, int flags)
{
    u32 args[4], r, t, pb, pl, b, l;
    int e;
    *buf = 0; *len = 0;
    ENTER();
    t = av_host_strdup(text);
    pb = av_halloc(8, 1); pl = pb + 4;
    args[0] = t; args[1] = pb; args[2] = pl; args[3] = (u32)flags;
    work_chars = (unsigned long)strlen(text);
    if ((e = guarded(EP_TXTSTR_TO_SNDBUF, 4, args, &r)) != 0) return e;
    b = av_rd32(pb); l = av_rd32(pl);
    if (r == 0 && b) {
        *buf = (unsigned char *)malloc(l ? l : 1);
        if (*buf) { memcpy(*buf, av_ptr(b, l), l); *len = l; }
        args[0] = pb;
        guarded(EP_FREE_SNDBUF, 1, args, &l);
    }
    av_hfree(t); av_hfree(pb);
    return (int)r;
}

const char *av_version(void)
{
    u32 args[1], r, b;
    if (!inited || reinit_if_needed()) return "";
    b = av_halloc(64, 1);
    args[0] = b;
    if (guarded(EP_GET_AV_VERSION, 1, args, &r) == 0) {
        unsigned i;
        for (i = 0; i < sizeof verbuf - 1 && av_rd8(b + i); i++) verbuf[i] = (char)av_rd8(b + i);
        verbuf[i] = 0;
    }
    av_hfree(b);
    return verbuf;
}

/* ---------------- streaming ---------------- */
static int st_open;
static unsigned long *st_words;
static int st_nwords, st_capwords;

/* Observation hooks inserted by the generator (src/probes.txt). They read
 * the emulated state only. */
void av_probe(u32 addr)
{
    if (addr == 0x100211c4u) {
        /* sound stage, before handling the next phonetic token: "C<digit>"
           starts a spoken word; its sound begins at EBX + EBP */
        u32 tok = ESP + 0x18u, c0 = av_rd8(tok), c1 = av_rd8(tok + 1);
        extern u32 av_probe_segbuf;
        if (st_open && c0 == 'C' && c1 >= '0' && c1 <= '9' && av_probe_segbuf) {
            u32 pos = EBX + EBP - av_probe_segbuf;
            if (pos <= SEG_BUF) {
                if (st_nwords == st_capwords) {
                    int nc = st_capwords ? st_capwords * 2 : 64;
                    unsigned long *nw = (unsigned long *)realloc(st_words, (size_t)nc * sizeof *nw);
                    if (!nw) return;
                    st_words = nw; st_capwords = nc;
                }
                st_words[st_nwords++] = (unsigned long)pos;
            }
        }
    }
}
u32 av_probe_segbuf;

int av_stream_words(const unsigned long **pos)
{
    *pos = st_words;
    return st_open ? st_nwords : 0;
}
static u32 st_ssb, st_text, st_tmp, st_out, st_len;
static unsigned char *st_host;
static unsigned long st_hostcap;

void av_stream_end(void)
{
    u32 a[1], r;
    if (!st_open) return;
    st_open = 0;
    if (need_reinit) return;          /* engine state was discarded by a trap */
    a[0] = st_tmp; guarded(EP_CRT_FREE, 1, a, &r);
    a[0] = st_out; guarded(EP_CRT_FREE, 1, a, &r);
    a[0] = st_ssb; guarded(EP_CLOSE_SSB, 1, a, &r);
    av_hfree(st_ssb); av_hfree(st_text); av_hfree(st_len);
}

int av_stream_begin(const char *text, int flags)
{
    u32 a[3], r;
    int e;
    ENTER();
    av_stream_end();
    st_ssb = av_halloc(SSB_SIZE, 0);
    st_text = av_host_strdup(text);
    st_len = av_halloc(4, 1);
    work_chars = (unsigned long)strlen(text);
    a[0] = st_ssb; a[1] = st_text; a[2] = 0;
    if ((e = guarded(EP_INITIALIZE_SSB, 3, a, &r)) != 0) return e;
    if (r) { av_hfree(st_ssb); av_hfree(st_text); av_hfree(st_len); return -(int)r; }
    a[0] = st_ssb; a[1] = (flags & AV_TAGS) ? 1u : 0u;
    if ((e = guarded(EP_SET_TAG_FLAG, 2, a, &r)) != 0) return e;
    /* the same two 500000-byte blocks txtstr_to_sndbuf allocates */
    a[0] = SEG_BUF;
    if ((e = guarded(EP_CRT_MALLOC, 1, a, &st_tmp)) != 0) return e;
    if ((e = guarded(EP_CRT_MALLOC, 1, a, &st_out)) != 0) return e;
    st_open = 1;
    if (!st_tmp) { av_stream_end(); return -2900; }
    return 0;
}

int av_stream_next(const unsigned char **buf, unsigned long *len)
{
    u32 a[3], r, n;
    int e;
    *buf = 0; *len = 0;
    if (!st_open) return AV_ERR_NOTINIT;
    a[0] = st_ssb;
    if ((e = guarded(EP_ISSEG_AVAILABLE, 1, a, &r)) != 0) { st_open = 0; return e; }
    if (!r) return 0;
    a[0] = st_ssb; a[1] = st_tmp; a[2] = st_len;
    st_nwords = 0;
    av_probe_segbuf = st_tmp;
    e = guarded(EP_SYNTH_TO_BUFFER, 3, a, &r);
    av_probe_segbuf = 0;
    if (e != 0) { st_open = 0; return e; }
    if (r) return -(int)r;
    n = av_rd32(st_len);
    if (n > st_hostcap) {
        unsigned char *nb = (unsigned char *)realloc(st_host, n);
        if (!nb) return AV_ERR_INTERNAL;
        st_host = nb; st_hostcap = n;
    }
    if (n) memcpy(st_host, av_ptr(st_tmp, n), n);
    *buf = st_host; *len = n;
    return 1;
}

int av_stream_bookmark(long *value)
{
    u32 a[2], r, v;
    if (!st_open || need_reinit) return 0;
    v = av_halloc(4, 0);
    av_wr32(v, 0xffffffffu);
    a[0] = st_ssb; a[1] = v;
    if (guarded(EP_GET_BOOKMARK, 2, a, &r) || r) { av_hfree(v); return 0; }
    r = av_rd32(v);
    av_hfree(v);
    if (r == 0xffffffffu) return 0;
    *value = (r & 0x80000000u) ? -(long)(0u - r) : (long)r;
    return 1;
}

int av_stream_word(long *value)
{
    u32 a[2], r, v;
    if (!st_open || need_reinit) return 0;
    v = av_halloc(4, 0);
    a[0] = st_ssb; a[1] = v;
    if (guarded(0x1000e0a0u, 2, a, &r) || r) { av_hfree(v); return 0; }
    r = av_rd32(v);
    av_hfree(v);
    *value = (long)r;
    return 1;
}

const char *av_last_error(void) { return av_trap_msg; }
