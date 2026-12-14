/* avsay - command-line front end for avlib.
 *
 *   avsay -s SNDBANK_DIR -d DICT_DIR [-t TEMP_DIR] [-r] [-g] [-v] (-f TEXTFILE | -i) OUTFILE
 *
 *   -f FILE  read text from FILE (passed to the engine as one string)
 *   -i       read text from stdin
 *   -r       raw mu-law output (AV_RAW); default is a WAV file
 *   -g       enable inline control tags (AV_TAGS)
 *   -b       synthesize to memory (av_txtstr_to_sndbuf) and write the buffer to OUTFILE
 *   -F       let the engine read the text file itself (av_txtfil_to_sndfil)
 *   -V       print the engine version and exit
 *   -e VALUE ERRORFILE setting ("ON" makes the engine log errors to TEMP_DIR/ErrFile.tmp)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "avlib.h"

static char *slurp(FILE *f)
{
    size_t cap = 4096, n = 0, k;
    char *b = (char *)malloc(cap + 1);
    if (!b) return 0;
    while ((k = fread(b + n, 1, cap - n, f)) > 0) {
        n += k;
        if (n == cap) {
            char *nb = (char *)realloc(b, cap * 2 + 1);
            if (!nb) { free(b); return 0; }
            b = nb; cap *= 2;
        }
    }
    b[n] = 0;
    return b;
}

int main(int argc, char **argv)
{
    av_config cfg;
    const char *textfile = 0, *out = 0;
    int flags = 0, use_stdin = 0, i, rc, mode = 0;
    char *text;
    FILE *f;
    memset(&cfg, 0, sizeof cfg);
    cfg.temp_dir = "./";
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-s") && i + 1 < argc) cfg.sndbank_dir = argv[++i];
        else if (!strcmp(argv[i], "-d") && i + 1 < argc) cfg.dict_dir = argv[++i];
        else if (!strcmp(argv[i], "-t") && i + 1 < argc) cfg.temp_dir = argv[++i];
        else if (!strcmp(argv[i], "-f") && i + 1 < argc) textfile = argv[++i];
        else if (!strcmp(argv[i], "-i")) use_stdin = 1;
        else if (!strcmp(argv[i], "-r")) flags |= AV_RAW;
        else if (!strcmp(argv[i], "-g")) flags |= AV_TAGS;
        else if (!strcmp(argv[i], "-v")) cfg.verbose = 1;
        else if (!strcmp(argv[i], "-b")) mode = 1;
        else if (!strcmp(argv[i], "-V")) mode = 3;
        else if (!strcmp(argv[i], "-e") && i + 1 < argc) cfg.errorfile = argv[++i];
        else if (!strcmp(argv[i], "-F")) mode = 2;
        else out = argv[i];
    }
    if (mode == 3 && cfg.sndbank_dir && cfg.dict_dir) {
        if (av_init(&cfg)) return 1;
        printf("AcuVoice engine %s\n", av_version());
        av_shutdown();
        return 0;
    }
    if (!cfg.sndbank_dir || !cfg.dict_dir || !out || (!textfile && !use_stdin)) {
        fprintf(stderr, "usage: avsay -s SNDBANK_DIR/ -d DICT_DIR/ [-t TEMP_DIR/] [-r] [-g] [-v] (-f TEXTFILE | -i) OUTFILE\n");
        return 2;
    }
    if (use_stdin) text = slurp(stdin);
    else if (mode == 2) {          /* the engine reads the file itself */
        text = (char *)malloc(1);
        if (text) text[0] = 0;
    } else {
        f = fopen(textfile, "rb");
        if (!f) { perror(textfile); return 1; }
        text = slurp(f);
        fclose(f);
    }
    if (!text) return 1;
    if (av_init(&cfg)) {
        fprintf(stderr, "avsay: engine initialisation failed %s\n", av_last_error());
        return 1;
    }
    if (mode == 1) {
        unsigned char *buf; unsigned long len;
        rc = av_txtstr_to_sndbuf(text, &buf, &len, flags);
        if (rc == 0) {
            f = fopen(out, "wb");
            if (!f || fwrite(buf, 1, len, f) != len) { perror(out); rc = -1; }
            if (f) fclose(f);
            free(buf);
        }
    } else if (mode == 2) {
        rc = av_txtfil_to_sndfil(textfile, out, flags);
    } else
        rc = av_txtstr_to_sndfil(text, out, flags);
    if (rc == AV_ERR_WORKLIMIT)
        fprintf(stderr, "avsay: the engine stalls on this input (the original never returns); output is partial\n");
    else if (rc) fprintf(stderr, "avsay: engine returned %d %s\n", rc, av_last_error());
    if (getenv("AVSAY_PRINT_RC")) printf("rc=%d\n", rc);
    av_shutdown();
    free(text);
    return rc ? 1 : 0;
}
