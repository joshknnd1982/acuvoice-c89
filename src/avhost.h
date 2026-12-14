#ifndef AVHOST_H
#define AVHOST_H
#include <stdio.h>
#include "avrt.h"

typedef struct {
    const char *sndbank_dir;   /* voice data directory, with trailing separator */
    const char *dict_dir;      /* dictionary directory, with trailing separator */
    const char *temp_dir;      /* temp directory, with trailing separator */
    int pause[4];              /* PAUSE1..PAUSE4 */
    const char *custom;        /* CUSTOM entry */
    const char *errorfile;     /* ERRORFILE entry */
    int verbose;
    FILE *(*open_file)(void *ctx, const char *name, const char *mode);
    void *open_ctx;
} av_hostcfg;

extern av_hostcfg av_cfg;
extern u8 av_fillbyte;

int av_host_setup(void);
void av_host_teardown(void);
u32 av_halloc(u32 n, int zero);
void av_hfree(u32 p);
u32 av_hrealloc(u32 p, u32 n, int zero);
u32 av_host_strdup(const char *s);
#endif
