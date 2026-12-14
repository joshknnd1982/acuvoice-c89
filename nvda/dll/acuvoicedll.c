/*
 * acuvoicedll.c - flat C (cdecl) interface to avlib for the NVDA driver,
 * built as acuvoice.dll for 32-bit and 64-bit NVDA.
 *
 *  - audio is delivered as 16-bit signed mono PCM at 8000 Hz, decoded from
 *    the engine's G.711 mu-law output
 *  - volume (0..100) scales the samples here
 *  - rate (0..100) is applied here by time stretching (WSOLA), without
 *    changing pitch. Rate 50 applies no stretching at all; with volume 100
 *    the samples are then the exact decode of the original engine's output.
 *
 * The engine itself is not re-entrant: avd_speak must not run on two threads
 * at once. avd_abort may be called from any thread.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <math.h>
#include "avlib.h"

#ifdef _WIN32
#define AVD_API __declspec(dllexport)
/* hidden by -std=c89 in the MinGW headers, but always present in the CRT */
FILE *_wfopen(const wchar_t *name, const wchar_t *mode);
#else
#define AVD_API __attribute__((visibility("default")))
#endif

#define AVD_VERSION     0x0200
#define AVD_SAMPLE_RATE 8000
#define AVD_CHUNK       2048           /* samples per callback */

/* receives count > 0 samples (mark = -1), or a marker (count = 0, mark =
 * its value) exactly between the samples before and after it.
 * Return nonzero to stop speaking. */
typedef int (*AvdAudioCallback)(void *user, const short *samples, int count, int mark);

/* ------------------------------------------------------------------ */
/* data paths                                                          */

/* The engine is given the short virtual directories "S:\", "D:\" and "T:\"
 * and opens every file through open_virtual, which maps them to the real
 * (wide-character) directories. This keeps long or non-ASCII paths away from
 * the engine's fixed 260-byte buffers and the ANSI code page. */
static wchar_t *g_dirs[3];              /* sound bank, dictionaries, temp */
static const char g_vdirs[3] = { 'S', 'D', 'T' };
static volatile int g_abort;
static int g_open;
static char g_err[256];

static wchar_t *wdup_dir(const wchar_t *s)
{
    size_t n = wcslen(s);
    wchar_t *d = (wchar_t *)malloc((n + 2) * sizeof(wchar_t));
    if (!d) return NULL;
    memcpy(d, s, n * sizeof(wchar_t));
    if (n == 0 || (s[n - 1] != L'\\' && s[n - 1] != L'/')) {
#ifdef _WIN32
        d[n++] = L'\\';
#else
        d[n++] = L'/';
#endif
    }
    d[n] = 0;
    return d;
}

#ifndef _WIN32
static FILE *try_case(char *path, char *base, const char *mode)
{
    FILE *f;
    char *p;
    int v;
    if ((f = fopen(path, mode)) != NULL || mode[0] != 'r') return f;
    for (v = 0; v < 2; v++) {     /* lower case, then Capitalised */
        for (p = base; *p; p++) if (*p >= 'A' && *p <= 'Z') *p += 32;
        if (v == 1 && *base >= 'a' && *base <= 'z') *base -= 32;
        if ((f = fopen(path, mode)) != NULL) return f;
    }
    return NULL;
}
#endif

static FILE *open_virtual(void *ctx, const char *name, const char *mode)
{
    int i, d = -1;
    size_t nl, k;
    (void)ctx;
    for (i = 0; i < 3; i++)
        if ((name[0] == g_vdirs[i] || name[0] == g_vdirs[i] + 32) && name[1] == ':' &&
            (name[2] == '\\' || name[2] == '/'))
            d = i;
    if (d < 0 || !g_dirs[d]) return NULL;
    name += 3;
    nl = strlen(name);
#ifdef _WIN32
    {
        size_t dl = wcslen(g_dirs[d]);
        wchar_t *w = (wchar_t *)malloc((dl + nl + 1) * sizeof(wchar_t)), wm[8];
        FILE *f;
        if (!w) return NULL;
        memcpy(w, g_dirs[d], dl * sizeof(wchar_t));
        for (k = 0; k < nl; k++) w[dl + k] = (wchar_t)(unsigned char)name[k];
        w[dl + nl] = 0;
        for (k = 0; mode[k] && k < 7; k++) wm[k] = (wchar_t)mode[k];
        wm[k] = 0;
        f = _wfopen(w, wm);
        free(w);
        return f;
    }
#else
    {
        size_t ml = wcstombs(NULL, g_dirs[d], 0);
        char *p;
        FILE *f;
        if (ml == (size_t)-1) return NULL;
        p = (char *)malloc(ml + nl + 1);
        if (!p) return NULL;
        wcstombs(p, g_dirs[d], ml + 1);
        for (k = 0; k < nl; k++) p[ml + k] = name[k] == '\\' ? '/' : name[k];
        p[ml + nl] = 0;
        f = try_case(p, p + ml, mode);
        free(p);
        return f;
    }
#endif
}

/* ------------------------------------------------------------------ */
/* sample conversion                                                   */

static short ulaw_to_pcm(unsigned char u)
{
    int mag;
    u = (unsigned char)~u;
    mag = ((((int)u & 0x0f) << 3) + 0x84) << (((int)u >> 4) & 7);
    mag -= 0x84;
    return (short)((u & 0x80) ? -mag : mag);
}

/* rounded volume scaling without relying on signed division rounding */
static short scale(int s, int vol)
{
    long v = (long)s * vol;
    if (vol == 100) return (short)s;
    return (short)(v >= 0 ? (v + 50) / 100 : -((-v + 50) / 100));
}

static short clip(double v)
{
    if (v >= 32767.0) return 32767;
    if (v <= -32768.0) return -32768;
    return (short)(v >= 0 ? v + 0.5 : v - 0.5);
}

/* NVDA rate 0..100 -> playback speed factor: 0 -> 0.5x, 50 -> 1x, 100 -> 4x */
static double rate_to_speed(int rate)
{
    if (rate < 0) rate = 0;
    if (rate > 100) rate = 100;
    if (rate == 50) return 1.0;
    if (rate > 50) return pow(2.0, (rate - 50) / 25.0);
    return pow(2.0, (rate - 50) / 50.0);
}

/* ------------------------------------------------------------------ */
/* output buffering                                                    */

typedef struct {
    AvdAudioCallback cb;
    void *user;
    short buf[AVD_CHUNK];
    int n;
    int stopped;
    long emitted;               /* output samples so far */
    double speed;
    /* markers: value, and the spoken word they precede (index into words) */
    const int *mvals;
    int *mword;
    int nmarks, next;
    unsigned long *words;       /* input sample where each word starts */
    int nwords, capwords;
    int words_final;            /* all words of the utterance are known */
} Out;

static void out_flush(Out *o)
{
    if (o->n && !o->stopped) {
        if (g_abort || o->cb(o->user, o->buf, o->n, -1)) o->stopped = 1;
    }
    o->n = 0;
}

/* pass on every marker whose position has been reached */
static void out_marks(Out *o)
{
    while (o->next < o->nmarks && !o->stopped) {
        int w = o->mword[o->next];
        long at;
        if (w < o->nwords)
            at = o->speed == 1.0 ? (long)o->words[w] : (long)(o->words[w] / o->speed + 0.5);
        else if (o->words_final)
            at = -1;                /* after the last word: at the end */
        else
            return;                 /* word not synthesized yet */
        if (at > o->emitted) return;
        if (at >= 0 || o->words_final) {
            out_flush(o);
            if (!o->stopped && (g_abort || o->cb(o->user, NULL, 0, o->mvals[o->next]))) o->stopped = 1;
            o->next++;
        }
    }
}

static void out_put(Out *o, short s)
{
    if (o->next < o->nmarks) out_marks(o);
    o->buf[o->n++] = s;
    o->emitted++;
    if (o->n == AVD_CHUNK) out_flush(o);
}

/* ------------------------------------------------------------------ */
/* WSOLA time stretching                                               */

#define WN 256      /* frame length (32 ms) */
#define WH 128      /* synthesis hop: frames overlap by half */
#define WD 80       /* similarity search range, +- 10 ms */

typedef struct {
    double speed;
    float *in;      /* input samples in[0..len) are absolute inbase..inbase+len */
    long len, cap, inbase;
    double apos;    /* nominal analysis position of the next frame */
    long prev;      /* start of the previous frame, -1 before the first */
    long consumed;  /* total input samples received */
    double owed;    /* output samples still owed, for exact total length */
    long emitted;
    float ola[WN];
    float win[WN];
} Stretch;

static int st_init(Stretch *s, double speed)
{
    int i;
    memset(s, 0, sizeof *s);
    s->speed = speed;
    s->prev = -1;
    s->cap = 16384;
    s->in = (float *)malloc((size_t)s->cap * sizeof(float));
    if (!s->in) return -1;
    for (i = 0; i < WN; i++)   /* periodic Hann: overlapping windows sum to 1 */
        s->win[i] = (float)(0.5 - 0.5 * cos(2.0 * 3.14159265358979323846 * i / WN));
    return 0;
}

static float st_at(const Stretch *s, long a)
{
    a -= s->inbase;
    return (a >= 0 && a < s->len) ? s->in[a] : 0.0f;
}

static int st_push(Stretch *s, float v)
{
    if (s->len == s->cap) {
        float *n = (float *)realloc(s->in, (size_t)s->cap * 2 * sizeof(float));
        if (!n) return -1;
        s->in = n; s->cap *= 2;
    }
    s->in[s->len++] = v;
    s->consumed++;
    return 0;
}

/* best start for the next frame: the candidate around the nominal position
 * that most resembles the natural continuation of the previous frame */
static long st_search(const Stretch *s, long nominal)
{
    long lo = nominal - WD, hi = nominal + WD, c, best = nominal, nat = s->prev + WH;
    double bestv = -1e300;
    int i;
    if (lo < 0) lo = 0;
    for (c = lo; c <= hi; c++) {
        double xy = 0, yy = 0, v;
        for (i = 0; i < WN; i += 2) {
            double x = st_at(s, nat + i), y = st_at(s, c + i);
            xy += x * y; yy += y * y;
        }
        v = yy > 0 ? xy / sqrt(yy) : 0;
        if (v > bestv) { bestv = v; best = c; }
    }
    return best;
}

/* emit frames while enough input is buffered (or all of it when final) */
static void st_run(Stretch *s, Out *o, int final)
{
    for (;;) {
        long nominal = (long)floor(s->apos), start, keep;
        int i;
        if (final) {
            if (s->apos >= (double)s->consumed) break;
        } else if (nominal + WD + WN > s->consumed || (s->prev >= 0 && s->prev + WH + WN > s->consumed)) {
            break;
        }
        start = s->prev < 0 ? 0 : st_search(s, nominal);
        for (i = 0; i < WN; i++) {
            /* the first frame starts at full level instead of fading in */
            float w = (s->prev < 0 && i < WN / 2) ? 1.0f : s->win[i];
            s->ola[i] += w * st_at(s, start + i);
        }
        for (i = 0; i < WH && !o->stopped; i++) {
            if (s->owed < 1.0) break;
            out_put(o, clip(s->ola[i]));
            s->owed -= 1.0; s->emitted++;
        }
        memmove(s->ola, s->ola + WH, (WN - WH) * sizeof(float));
        memset(s->ola + WN - WH, 0, WH * sizeof(float));
        s->prev = start;
        s->apos += WH * s->speed;
        /* drop input no later frame can reach */
        keep = (long)floor(s->apos) - WD;
        if (s->prev < keep) keep = s->prev;
        keep -= s->inbase;
        if (keep > 4096) {
            memmove(s->in, s->in + keep, (size_t)(s->len - keep) * sizeof(float));
            s->len -= keep; s->inbase += keep;
        }
        if (o->stopped) break;
    }
    if (final) {   /* the tail of the last frame */
        int i;
        for (i = 0; i < WN - WH && s->owed >= 1.0 && !o->stopped; i++) {
            out_put(o, clip(s->ola[i]));
            s->owed -= 1.0;
        }
    }
}

/* ------------------------------------------------------------------ */
/* API                                                                 */

AVD_API int avd_version(void) { return AVD_VERSION; }
AVD_API int avd_sample_rate(void) { return AVD_SAMPLE_RATE; }
AVD_API const char *avd_last_error(void) { return g_err; }
AVD_API double avd_rate_to_speed(int rate) { return rate_to_speed(rate); }

AVD_API void avd_close(void)
{
    int i;
    if (g_open) av_shutdown();
    g_open = 0;
    for (i = 0; i < 3; i++) { free(g_dirs[i]); g_dirs[i] = NULL; }
}

/* sound bank directory (hashsnds.ply, hashfon1..4.cmp), dictionary directory
 * (dict.fle, hash.tab, ...) and a writable directory for the engine's log */
AVD_API int avd_open(const wchar_t *sndbank, const wchar_t *dict, const wchar_t *temp)
{
    av_config c;
    avd_close();
    g_err[0] = 0;
    g_dirs[0] = wdup_dir(sndbank);
    g_dirs[1] = wdup_dir(dict);
    g_dirs[2] = wdup_dir(temp);
    if (!g_dirs[0] || !g_dirs[1] || !g_dirs[2]) { avd_close(); return -1; }
    memset(&c, 0, sizeof c);
    c.sndbank_dir = "S:\\";
    c.dict_dir = "D:\\";
    c.temp_dir = "T:\\";
    c.open_file = open_virtual;
    if (av_init(&c) != 0) {
        strncpy(g_err, av_last_error()[0] ? av_last_error() : "engine initialisation failed", sizeof g_err - 1);
        avd_close();
        return -1;
    }
    g_open = 1;
    return 0;
}

AVD_API void avd_abort(void) { g_abort = 1; }

/* number of spoken words the engine makes of text (0 on error) */
static int count_words(const char *text)
{
    const unsigned char *seg;
    const unsigned long *w;
    unsigned long n;
    int c = 0;
    if (av_stream_begin(text, 0) != 0) return 0;
    while (av_stream_next(&seg, &n) == 1) c += av_stream_words(&w);
    av_stream_end();
    return c;
}

/* Speak one utterance (at most ~149 spoken words: the engine records the
 * start of no more than that per call; later markers come at the end).
 * text is Latin-1. nmarks markers are reported through
 * the callback (count = 0, mark = values[i]) where the sound of the word that
 * follows byte offsets[i] of the text begins; offsets must be ascending and
 * should fall between words. Markers at or after the last word are reported
 * after the last sample.
 * Returns 0 when done, 1 when stopped (callback or avd_abort), or a negative
 * error: -N for engine status N (e.g. -2870 for text with nothing to say),
 * -1001 when the original engine would never have returned on this text. */
AVD_API int avd_speak(const char *text, int rate, int volume, AvdAudioCallback cb, void *user,
                      const int *offsets, const int *values, int nmarks)
{
    Out o;
    Stretch st;
    const unsigned char *seg;
    const unsigned long *w;
    unsigned long n, i, segstart = 0;
    int r = 0, stretch, k, nw;
    double speed = rate_to_speed(rate);
    char *prefix = NULL;
    size_t len = strlen(text);
    if (!g_open) return -1;
    if (volume < 0) volume = 0;
    if (volume > 100) volume = 100;
    if (nmarks < 0 || !offsets || !values) nmarks = 0;
    g_abort = 0;
    memset(&o, 0, sizeof o);
    o.cb = cb; o.user = user; o.speed = speed;
    o.mvals = values; o.nmarks = nmarks;
    if (nmarks) {
        o.mword = (int *)malloc((size_t)nmarks * sizeof(int));
        prefix = (char *)malloc(len + 1);
        if (!o.mword || !prefix) { free(o.mword); free(prefix); return -1; }
        /* The k-th marker precedes the word whose number is the count of
           words the engine speaks for the text before it. Markers fall
           between tokens, so that count is the sum of the counts of the
           pieces between markers, each spoken alone (linear cost). */
        {
            size_t prev = 0;
            int total = 0;
            for (k = 0; k < nmarks && !g_abort; k++) {
                size_t off = offsets[k] < 0 ? 0 : (size_t)offsets[k] > len ? len : (size_t)offsets[k];
                if (off > prev) {
                    memcpy(prefix, text + prev, off - prev);
                    prefix[off - prev] = 0;
                    total += count_words(prefix);
                    prev = off;
                }
                o.mword[k] = total;
            }
        }
        free(prefix);
        if (g_abort) { free(o.mword); return 1; }
    }
    stretch = speed != 1.0;
    if (stretch && st_init(&st, speed)) { free(o.mword); return -1; }
    r = av_stream_begin(text, 0);
    if (r == 0) {
        while (!o.stopped && !g_abort && (r = av_stream_next(&seg, &n)) == 1) {
            /* word starts of this segment, as input sample positions */
            nw = av_stream_words(&w);
            if (o.nwords + nw > o.capwords) {
                int cap = (o.nwords + nw) * 2 + 16;
                unsigned long *nwp = (unsigned long *)realloc(o.words, (size_t)cap * sizeof(unsigned long));
                if (!nwp) { r = -1; break; }
                o.words = nwp; o.capwords = cap;
            }
            for (k = 0; k < nw; k++) o.words[o.nwords++] = segstart + w[k];
            for (i = 0; i < n && !o.stopped; i++) {
                short pcm = scale(ulaw_to_pcm(seg[i]), volume);
                if (stretch) {
                    if (st_push(&st, pcm)) { r = -1; break; }
                    st.owed += 1.0 / speed;
                    if ((st.consumed & 511) == 0) st_run(&st, &o, 0);
                } else
                    out_put(&o, pcm);
            }
            segstart += n;
            if (r < 0) break;
            r = 0;
        }
        av_stream_end();
    }
    if (r == 0 && stretch && !o.stopped && !g_abort) st_run(&st, &o, 1);
    o.words_final = 1;
    if (r == 0 || r == AV_ERR_WORKLIMIT) {
        out_flush(&o);
        out_marks(&o);          /* markers at the end (and after a stall) */
    }
    if (stretch) free(st.in);
    free(o.mword);
    free(o.words);
    if (r < 0) {
        strncpy(g_err, av_last_error(), sizeof g_err - 1);
        return r;
    }
    return (o.stopped || g_abort) ? 1 : 0;
}
