/* avlib - portable C89 reimplementation of the AcuVoice text-to-speech core
 * (avcore.dll 3.02). Output is byte-identical to the original engine.
 *
 * The library is not re-entrant: one engine instance per process.
 */
#ifndef AVLIB_H
#define AVLIB_H

#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* output flags (same values as the original API) */
#define AV_RAW   1   /* raw 8 kHz mu-law samples instead of a WAV file */
#define AV_TAGS  2   /* interpret inline control tags in the text */

typedef struct av_config {
    const char *sndbank_dir;   /* directory holding hashsnds.ply, hashfon1..4.cmp (trailing '/' required) */
    const char *dict_dir;      /* directory holding dict.fle, hash.tab, ... (trailing '/' required) */
    const char *temp_dir;      /* writable directory for the engine's temp/error files (trailing '/') */
    int pause[4];              /* PAUSE1..PAUSE4; 0 = use defaults 650, 500, 300, 7 */
    const char *custom;        /* CUSTOM dictionary entry; NULL = "0" */
    const char *errorfile;     /* ERRORFILE entry; NULL = "0" */
    int verbose;               /* print engine message boxes to stderr */
    int no_work_limit;         /* 1 = disable the livelock guard (see av_txtstr_to_sndfil) */
    /* optional file opener (default: fopen with case-insensitive base-name fallback) */
    FILE *(*open_file)(void *ctx, const char *name, const char *mode);
    void *open_ctx;
} av_config;

/* Initialise the engine (loads dictionaries and voice indexes). 0 on success. */
int av_init(const av_config *cfg);
void av_shutdown(void);

/* Errors produced by this library itself (the engine's own codes are positive) */
#define AV_ERR_NOTINIT   (-1)     /* av_init not called or failed */
#define AV_ERR_INTERNAL  (-1000)  /* trap inside the engine; see av_last_error() */
#define AV_ERR_WORKLIMIT (-1001)  /* input on which the original engine never terminates */

/* Text -> sound file. Returns the original engine's status code (0 = OK).
 *
 * The original engine livelocks on some inputs (roughly 1% of long prose
 * paragraphs, typically past ~900 characters). By default the library stops
 * such a call after a work budget far above anything a terminating input
 * needs, returns AV_ERR_WORKLIMIT and re-initialises the engine. Whatever had
 * been written to the output file up to that point is identical to what the
 * original had written when it stalled. Set no_work_limit to wait forever,
 * exactly like the original. */
int av_txtstr_to_sndfil(const char *text, const char *outpath, int flags);
int av_txtfil_to_sndfil(const char *inpath, const char *outpath, int flags);

/* Text -> memory. On success *buf is malloc()ed (free with free()). */
int av_txtstr_to_sndbuf(const char *text, unsigned char **buf, unsigned long *len, int flags);

/* Streaming synthesis: the same engine calls as av_txtstr_to_sndbuf, one
 * segment at a time, so audio can be played (or synthesis abandoned) before
 * the whole text is done. The concatenated segments are identical to the
 * av_txtstr_to_sndbuf output. Only one stream can be open.
 *   av_stream_begin  start; flags as above (AV_TAGS is honoured)
 *   av_stream_next   1 = a segment is in *buf and *len (valid until the next call),
 *                    0 = finished, < 0 = error (engine code negated, or AV_ERR_*)
 *   av_stream_bookmark  pops the next \mrk=N\ bookmark the engine has queued
 *                    so far; returns 1 and sets *value, or 0 if none
 *   av_stream_end    release (also ends an unfinished stream) */
int av_stream_begin(const char *text, int flags);
int av_stream_next(const unsigned char **buf, unsigned long *len);
int av_stream_bookmark(long *value);
/* Sample offsets (within the segment last returned by av_stream_next) at
 * which the engine starts the sound of each spoken word, in order. Returns
 * the count; *pos stays valid until the next av_stream_* call. Numbers,
 * abbreviations etc. count as the words they are spoken as. */
int av_stream_words(const unsigned long **pos);
void av_stream_end(void);

/* Version string reported by the engine (e.g. "3.02"). */
const char *av_version(void);

/* Last internal error message (traps inside the engine), or "" */
const char *av_last_error(void);

#ifdef __cplusplus
}
#endif
#endif
