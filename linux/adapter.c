/* SPDX-License-Identifier: MIT
 * adapter.c: AcuVoice 3.02 for the shared Speech Dispatcher module (sd_engine.c).
 * This licence covers the files in linux/ only, not the engine. */
#include "avlib.h"
#include "sd_engine.h"

enum { O_PAUSE1, O_PAUSE2, O_PAUSE3, O_PAUSE4, O_RAW };
SdmOption sdm_options[] = {              /* the names and values of acuvoice.ini */
    SDM_NUMBER("Pause1", "the pause at the end of a sentence, in milliseconds", 1, 2000, 650),
    SDM_NUMBER("Pause2", "the pause at a colon, in milliseconds", 1, 2000, 500),
    SDM_NUMBER("Pause3", "the pause at a comma or a semicolon, in milliseconds", 1, 2000, 300),
    SDM_NUMBER("Pause4", "the engine's shortest pause, in milliseconds", 1, 2000, 7),
    SDM_YES_NO("EmbeddedTags", "whether SAPI tags in a text, such as \\pau=500\\, are obeyed", 0),
    SDM_END };
#define OPT(o) (sdm_options[o].value)
static int start_engine(av_config *c)
{
    int i;
    for (i = 0; i < 4; i++) c->pause[i] = OPT(O_PAUSE1 + i);
    return av_init(c);
}
static int start_text(const char *text) { return av_stream_begin(text, OPT(O_RAW) ? AV_TAGS : 0); }
/* the wrapper of the NVDA add-on starts the engine without these */
#define av_init(c) start_engine(c)
#define av_stream_begin(text, flags) start_text(text)
#include "../nvda/dll/acuvoicedll.c"

const char *const sdm_name = "acuvoice";
const int sdm_charset = SDM_ASCII;
const int sdm_max_chunk = 400;           /* the engine can stall on long text */
const int sdm_gap_ms = 0;
const int sdm_cut_at_marks = 0;
const char *const sdm_names = "()[]{}\"*_~^|\\`";
const int sdm_has_pitch = 0;
const int sdm_has_range = 0;

const SdmVoice *sdm_voices(int *n)
{
    static const SdmVoice v[] = { { "AcuVoice", "en-US", "none", 'm' } };
    *n = 1;
    return v;
}
int sdm_rate(void) { return AVD_SAMPLE_RATE; }
static wchar_t *wide(const char *a, const char *b)
{
    size_t n = strlen(a), m = strlen(b), i;
    wchar_t *w = (wchar_t *)malloc((n + m + 1) * sizeof *w);
    if (!w) return NULL;
    for (i = 0; i < n; i++) w[i] = (unsigned char)a[i];
    for (i = 0; i <= m; i++) w[n + i] = (unsigned char)b[i];
    return w;
}
static const char *folder;
static int started;
int sdm_open(const char *dir, char *err, int size)
{
    const char *tmp = getenv("XDG_RUNTIME_DIR");
    wchar_t *s = wide(dir, "/Ulaw08Sb"), *d = wide(dir, "/Dictfls"), *t = wide(tmp && *tmp ? tmp : "/tmp", "");
    int rc = s && d && t ? avd_open(s, d, t) : -1;
    folder = dir;
    started = 1;
    free(s); free(d); free(t);
    if (rc) snprintf(err, (size_t)size, "AcuVoice did not start: %s", avd_last_error());
    return rc;
}
void sdm_configure(void)                 /* the pauses are read as the engine starts */
{
    static int now[4] = { 650, 500, 300, 7 };
    char err[256];
    int i, same = 1;
    for (i = 0; i < 4; i++) { if (now[i] != OPT(O_PAUSE1 + i)) same = 0; now[i] = OPT(O_PAUSE1 + i); }
    if (started && !same && sdm_open(folder, err, sizeof err)) fprintf(stderr, "sd_acuvoice: %s\n", err);
}
int sdm_speak(const char *text, const SdmParams *p, const int *offs, const int *ids, int n)
{
    return avd_speak(text, p->rate, p->volume, sdm_out, NULL, offs, ids, n);
}
void sdm_abort(void) { avd_abort(); }
