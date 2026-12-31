/* SPDX-License-Identifier: MIT
 * adapter.c: AcuVoice 3.02 for the shared Speech Dispatcher module (sd_engine.c).
 * This licence covers the files in linux/ only, not the engine. */
#include "../nvda/dll/acuvoicedll.c"
#include "sd_engine.h"

const char *const sdm_name = "acuvoice";
const int sdm_charset = SDM_ASCII;
const int sdm_max_chunk = 400;           /* the engine can stall on long text */
const int sdm_gap_ms = 0;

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
int sdm_open(const char *dir, char *err, int size)
{
    const char *tmp = getenv("XDG_RUNTIME_DIR");
    wchar_t *s = wide(dir, "/Ulaw08Sb"), *d = wide(dir, "/Dictfls"), *t = wide(tmp && *tmp ? tmp : "/tmp", "");
    int rc = s && d && t ? avd_open(s, d, t) : -1;
    free(s); free(d); free(t);
    if (rc) snprintf(err, (size_t)size, "AcuVoice did not start: %s", avd_last_error());
    return rc;
}
int sdm_speak(const char *text, const SdmParams *p, const int *offs, const int *ids, int n)
{
    return avd_speak(text, p->rate, p->volume, sdm_out, NULL, offs, ids, n);
}
void sdm_abort(void) { avd_abort(); }
