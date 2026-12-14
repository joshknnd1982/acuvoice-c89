/* port_api.c - hand-ported from avcore.dll 3.02:
 *
 *   - the public text-to-sound entry points (txtstr_to_sndfil, txtfil_to_sndfil,
 *     txtstr_to_sndbuf, free_sndbuf, get_av_version)
 *   - the engine's file layer (fs_open/close/check/seek/size/read/write) and
 *     the thin string wrappers around lstrcpy/lstrcat/lstrlen
 *   - CreateHeader (WAV header writer) and print_in_error_file
 *
 * These keep the original calling conventions and stack layout (see
 * avport.h); every other engine routine is called through av_callv with the
 * return address the original call instruction would have pushed.
 */
#include <stdarg.h>
#include "avport.h"

/* ---- engine entry points used here (original image addresses) ---- */
#define A_initialize_SSB      0x1000b0c0u   /* stdcall (ssb, input, is_file) */
#define A_close_SSB           0x1000b640u   /* stdcall (ssb) */
#define A_set_tag_flag        0x1000b750u   /* stdcall (ssb, on) */
#define A_isSeg_Available     0x1000b7f0u   /* stdcall (ssb) */
#define A_synth_to_buffer     0x1000b8f0u   /* stdcall (ssb, buf, &len) */
#define A_fs_open             0x1000ff30u
#define A_fs_close            0x10010000u
#define A_fs_check            0x10010020u
#define A_fs_seek             0x10010090u
#define A_fs_write            0x100100f0u
#define A_str_copy            0x1000fc60u
#define A_str_cat             0x1000fc80u
#define A_str_len             0x1000fca0u
#define A_print_error         0x10018200u
#define A_CreateHeader        0x100412b0u
#define A_crt_malloc          0x100459a0u
#define A_crt_free            0x10045390u
#define A_crt_realloc         0x10045aa0u
#define A_crt_access          0x10046740u

/* ---- data in the original image ---- */
#define S_empty               0x1005c240u   /* "" */
#define S_version             0x10053790u   /* "3.02" */
#define S_createfile_failed   0x10053c18u   /* "CreateFile failed for %s in %s.\r\n" */
#define S_txtstr_to_sndfil    0x1005384cu   /* "txtstr_to_sndfil()" */
#define S_txtfil_to_sndfil    0x100538c4u   /* "txtfil_to_sndfil()" */
#define S_createheader        0x10056af4u   /* "CreateHeader()" */
#define S_print_in_error_file 0x10054070u
#define S_no_error_flag       0x100540c0u   /* "No Error flag entry found" (26 bytes) */
#define S_acuvoice_ini        0x100540b0u
#define S_ERRORFILE           0x100540a4u
#define S_AcuVoiceErrFlag     0x10054094u
#define S_ON                  0x10054090u
#define S_ErrFile_tmp         0x10054084u
#define S_RIFF                0x100530a4u
#define S_WAVE                0x1005309cu
#define S_fmt                 0x10053094u
#define S_data                0x1005308cu
#define M_init_ssb_failed     0x100538a0u
#define M_tag_on_failed       0x10053880u
#define M_tag_off_failed      0x10053860u
#define M_alloc_failed        0x10053824u
#define M_alloc_temp_failed   0x10053908u
#define M_synth_failed        0x10053804u
#define M_close_ssb_failed    0x100537d4u
#define M_realloc_failed      0x100538d8u
#define M_create_soundfile    0x10056ad4u
#define G_wave_format         0x10056ac8u   /* WORD, set by the voice bank (7 = mu-law) */
#define G_bits_per_sample     0x10056accu   /* WORD */
#define G_tempdir             0x1005cb80u   /* TEMPDIR from acuvoice.ini */

/* engine status codes */
#define E_BADARG   0xa8cu   /* 2700 */
#define E_OPENOUT  0x961u   /* 2401 */
#define E_NOMEM    0xb54u   /* 2900 */
#define E_REALLOC  0xb5eu   /* 2910 */
#define SYNTH_BUF  500000u  /* bytes per synth_to_buffer call */

/* ------------------------------------------------------------------ */
u32 av_callv(u32 target, u32 retaddr, int nargs, ...)
{
    u32 args[8], sp = ESP;
    int i;
    va_list ap;
    va_start(ap, nargs);
    for (i = 0; i < nargs; i++) args[i] = va_arg(ap, u32);
    va_end(ap);
    for (i = nargs - 1; i >= 0; i--) av_push(args[i]);
    av_push(retaddr);
    av_icall(target);
    ESP = sp;
    return EAX;
}

u32 av_impv(av_fn imp, int nargs, ...)
{
    u32 args[8], sp = ESP;
    int i;
    va_list ap;
    va_start(ap, nargs);
    for (i = 0; i < nargs; i++) args[i] = va_arg(ap, u32);
    va_end(ap);
    for (i = nargs - 1; i >= 0; i--) av_push(args[i]);
    av_push(0);
    imp();
    ESP = sp;
    return EAX;
}

static void print_error(u32 msg, u32 ra) { av_callv(A_print_error, ra, 1, msg); }

/* ================= file layer =================
 * A file is referred to through a pointer to a HANDLE variable ("hp");
 * fs_open/fs_close take a pointer to such a pointer ("hpp"). */

/* int fs_open(HANDLE **hpp, const char *path, int mode, const char *who, char *errbuf)
 *   mode 1,2: read existing; 3,5,7: create/truncate for writing; 4,6,8: open-or-create for writing */
void F_1000ff30_fs_open(void)
{
    u32 hpp, path, mode, hp, h = 0xffffffffu, acc = 0, disp = 0;
    PORT_ENTER(0);
    hpp = ARG(1); path = ARG(2); mode = ARG(3);
    hp = RD32(hpp);
    WR32(hp, 0xffffffffu);
    switch (mode) {
    case 1: case 2: acc = GENERIC_READ_; disp = 3; break;                 /* OPEN_EXISTING */
    case 3: case 5: case 7: acc = GENERIC_WRITE_; disp = 2; break;        /* CREATE_ALWAYS */
    case 4: case 6: case 8: acc = GENERIC_WRITE_; disp = 4; break;        /* OPEN_ALWAYS */
    }
    if (disp) {
        h = av_impv(IMP_CreateFileA, 7, path, acc, 1u, 0u, disp, 0x80u, 0u);
        WR32(RD32(hpp), h);
    }
    if (RD32(RD32(hpp)) == 0xffffffffu) {
        av_impv(IMP_wsprintfA, 4, ARG(5), S_createfile_failed, path, ARG(4));
        PORT_RETURN_CDECL(0xffffffffu);
    }
    PORT_RETURN_CDECL(0);
}

/* int fs_close(HANDLE **hpp) */
void F_10010000_fs_close(void)
{
    u32 hpp;
    PORT_ENTER(0);
    hpp = ARG(1);
    av_impv(IMP_CloseHandle, 1, RD32(RD32(hpp)));
    WR32(RD32(hpp), 0);
    PORT_RETURN_CDECL(0);
}

/* int fs_check(const char *path, int mode)
 *   mode 8: "can the file be created?" -- creates/truncates it, 0 on success, -1 otherwise
 *   other : _access(path, mode) */
void F_10010020_fs_check(void)
{
    u32 path, r;
    PORT_ENTER(0x54);
    path = ARG(1);
    if (ARG(2) != 8) {
        r = av_callv(A_crt_access, 0x1001007bu, 2, path, ARG(2));
        PORT_RETURN_CDECL(r);
    }
    /* the original reuses its argument slots: slot 2 holds a pointer to slot 1 */
    WR32(ARGP(2), ARGP(1));
    if (av_callv(A_fs_open, 0x10010053u, 5, ARGP(2), path, 3u, S_empty, LOC(0x50)) != 0)
        PORT_RETURN_CDECL(0xffffffffu);
    av_callv(A_fs_close, 0x10010064u, 1, ARGP(2));
    PORT_RETURN_CDECL(0);
}

/* int fs_seek(HANDLE *hp, long off, int mode)   mode 1=begin 2=end 3=current (returns position) */
void F_10010090_fs_seek(void)
{
    u32 hp, off, mode;
    PORT_ENTER(0);
    hp = ARG(1); off = ARG(2); mode = ARG(3);
    if (mode == 3) {
        u32 r = av_impv(IMP_SetFilePointer, 4, RD32(hp), off, 0u, 1u);
        PORT_RETURN_CDECL(r);
    }
    if (mode == 1 || mode == 2)
        av_impv(IMP_SetFilePointer, 4, RD32(hp), off, 0u, mode == 1 ? 0u : 2u);
    PORT_RETURN_CDECL(0);
}

/* long fs_size(HANDLE *hp) */
void F_100100e0(void)
{
    u32 r;
    PORT_ENTER(0);
    r = av_impv(IMP_GetFileSize, 2, RD32(ARG(1)), 0u);
    PORT_RETURN_CDECL(r);
}

/* int fs_write(HANDLE *hp, const void *buf, unsigned n, unsigned *written)
 *   the byte count written lands in the n argument slot first, as in the original */
void F_100100f0_fs_write(void)
{
    PORT_ENTER(0);
    av_impv(IMP_WriteFile, 5, RD32(ARG(1)), ARG(2), ARG(3), ARGP(3), 0u);
    WR32(ARG(4), ARG(3));
    PORT_RETURN_CDECL(0);
}

/* int fs_read(HANDLE *hp, void *buf, unsigned n, unsigned *got) */
void F_10010120_fs_read(void)
{
    PORT_ENTER(0);
    av_impv(IMP_ReadFile, 5, RD32(ARG(1)), ARG(2), ARG(3), ARGP(3), 0u);
    WR32(ARG(4), ARG(3));
    PORT_RETURN_CDECL(0);
}

/* int fs_fread(HANDLE *hp, void *buf, unsigned size, unsigned count, unsigned *got)
 *   *got receives the number of bytes (not items) read */
void F_10010150(void)
{
    PORT_ENTER(0);
    av_impv(IMP_ReadFile, 5, RD32(ARG(1)), ARG(2), ARG(3) * ARG(4), ARGP(4), 0u);
    WR32(ARG(5), ARG(4));
    PORT_RETURN_CDECL(0);
}

void F_1000fc60_str_copy(void) { u32 r; PORT_ENTER(0); r = av_impv(IMP_lstrcpyA, 2, ARG(1), ARG(2)); PORT_RETURN_CDECL(r); }
void F_1000fc80_str_cat(void)  { u32 r; PORT_ENTER(0); r = av_impv(IMP_lstrcatA, 2, ARG(1), ARG(2)); PORT_RETURN_CDECL(r); }
void F_1000fca0_str_len(void)  { u32 r; PORT_ENTER(0); r = av_impv(IMP_lstrlenA, 1, ARG(1)); PORT_RETURN_CDECL(r); }

/* ================= error log =================
 * void print_in_error_file(const char *msg)
 * Appends msg (with its terminating NUL) to TEMPDIR\ErrFile.tmp when
 * [AcuVoiceErrFlag] ERRORFILE=ON. */
void F_10018200_print_in_error_file(void)
{
    u32 msg, i;
    PORT_ENTER(0x284);
    /* value buffer: first byte from the empty string, the rest zeroed (0x103 bytes) */
    WR8(LOC(0x254), RD8(S_empty));
    for (i = 1; i < 0x104; i++) WR8(LOC(0x254) + i, 0);
    for (i = 0; i < 26; i++) WR8(LOC(0x270) + i, RD8(S_no_error_flag + i));
    WR32(LOC(0x27c), LOC(0x278));
    av_impv(IMP_GetPrivateProfileStringA, 6, S_AcuVoiceErrFlag, S_ERRORFILE, LOC(0x270), LOC(0x254), 0x104u, S_acuvoice_ini);
    if (av_impv(IMP_lstrcmpA, 2, LOC(0x254), LOC(0x270)) == 0) PORT_RETURN_CDECL(EAX);
    if (av_impv(IMP_lstrcmpA, 2, LOC(0x254), S_ON) != 0) PORT_RETURN_CDECL(EAX);
    av_callv(A_str_copy, 0x1001829fu, 2, LOC(0x100), G_tempdir);
    av_callv(A_str_cat, 0x100182b4u, 2, LOC(0x100), S_ErrFile_tmp);
    if (av_callv(A_fs_open, 0x100182d8u, 5, LOC(0x27c), LOC(0x100), 8u, S_print_in_error_file, LOC(0x150)) != 0)
        PORT_RETURN_CDECL(EAX);
    av_callv(A_fs_seek, 0x100182ecu, 3, RD32(LOC(0x27c)), 0u, 2u);
    msg = ARG(1);
    av_callv(A_fs_write, 0x10018311u, 4, RD32(LOC(0x27c)), msg, av_callv(A_str_len, 0x10018301u, 1, msg) + 1u, LOC(0x274));
    av_callv(A_fs_close, 0x1001831eu, 1, LOC(0x27c));
    PORT_RETURN_CDECL(EAX);
}

/* ================= WAV header =================
 * int CreateHeader(const char *path, unsigned datalen, int create)
 * Writes a 46-byte RIFF/WAVE header (WAVEFORMATEX with cbSize) at the start of
 * the file. create != 0 truncates the file first. Returns 1 on success. */
void F_100412b0_CreateHeader(void)
{
    u32 bits, align, i, hdr, len;
    PORT_ENTER(0xc4);
    hdr = LOC(0x80);
    len = ARG(2);
    WR32(LOC(0xbc), LOC(0x84));                         /* handle pointer variable */
    bits = RD16(G_bits_per_sample);
    WR16(LOC(0x92), bits);
    av_callv(A_str_copy, 0x100412dbu, 2, LOC(0xb4), S_RIFF);
    av_callv(A_str_copy, 0x100412edu, 2, LOC(0xac), S_WAVE);
    av_callv(A_str_copy, 0x100412ffu, 2, LOC(0xa8), S_fmt);
    av_callv(A_str_copy, 0x10041311u, 2, LOC(0x8e), S_data);
    WR16(LOC(0xa0), RD16(G_wave_format));                 /* wFormatTag */
    align = (bits & 0xffffu) >> 3;
    WR16(LOC(0x94), align);                               /* nBlockAlign */
    WR32(LOC(0xb0), len + 0x28u);                         /* RIFF size */
    WR32(LOC(0xa4), 0x12u);                               /* fmt chunk size */
    WR16(LOC(0x9e), 1u);                                  /* nChannels */
    WR32(LOC(0x9c), 8000u);                               /* nSamplesPerSec */
    WR16(LOC(0x90), 0u);                                  /* cbSize */
    WR32(LOC(0x98), (RD32(LOC(0x94)) & 0xffffu) * 8000u); /* nAvgBytesPerSec */
    WR32(LOC(0x88), len);
    for (i = 0; i < 42; i++) WR8(hdr + i, RD8(LOC(0xb4) + i));
    WR32(hdr + 42, len);                                  /* data chunk size */
    if (av_callv(A_fs_open, ARG(3) ? 0x100413b6u : 0x100413f3u, 5, LOC(0xbc), ARG(1), ARG(3) ? 5u : 6u,
                 S_createheader, LOC(0x50)) != 0) {
        print_error(LOC(0x50), ARG(3) ? 0x100413c7u : 0x10041404u);
        PORT_RETURN_CDECL(0);
    }
    av_callv(A_fs_seek, 0x10041420u, 3, RD32(LOC(0xbc)), 0u, 1u);
    av_callv(A_fs_write, 0x10041439u, 4, RD32(LOC(0xbc)), hdr, 0x2eu, LOC(0xb8));
    if (RD32(LOC(0xb8)) != 0x2eu) {
        print_error(M_create_soundfile, 0x10041451u);
        PORT_RETURN_CDECL(0);
    }
    av_callv(A_fs_close, 0x10041469u, 1, LOC(0xbc));
    PORT_RETURN_CDECL(1);
}

/* ================= public entry points ================= */

/* Return addresses of the original call sites, per entry point */
struct sites {
    u32 init, init_err, tag_on, tag_on_err, tag_off, tag_off_err, tag_close;
    u32 open_raw, open_raw_err, open_raw_close, hdr0, open_wav, open_wav_err, open_wav_close;
    u32 seek, malloc_, malloc_err, malloc_fclose, malloc_close;
    u32 seg0, synth, write, write_err, seg1, free_, fclose_, close_, close_err, hdr1;
    u32 synth_err, synth_fclose, synth_free, synth_close;
};
static const struct sites txtstr_sites = {
    0x1000ce42u, 0x1000ce52u, 0x1000ce81u, 0x1000ce91u, 0x1000cea2u, 0x1000ceb2u, 0x1000cebfu,
    0x1000ceefu, 0x1000cf00u, 0x1000cf0du, 0x1000cf34u, 0x1000cf4eu, 0x1000cf5fu, 0x1000cf6cu,
    0x1000cf8cu, 0x1000cf99u, 0x1000cfacu, 0x1000cfb9u, 0x1000cfc6u,
    0x1000cfe2u, 0x1000cff6u, 0x1000d015u, 0x1000d026u, 0x1000d041u, 0x1000d04bu, 0x1000d058u, 0x1000d065u, 0x1000d075u, 0x1000d099u,
    0x1000d0b5u, 0x1000d0c2u, 0x1000d0cbu, 0x1000d0d8u
};
static const struct sites txtfil_sites = {
    0x1000d181u, 0x1000d191u, 0x1000d1c0u, 0x1000d1d0u, 0x1000d1e1u, 0x1000d1f1u, 0x1000d1feu,
    0x1000d22eu, 0x1000d23fu, 0x1000d24cu, 0x1000d273u, 0x1000d28du, 0x1000d29eu, 0x1000d2abu,
    0x1000d2cbu, 0x1000d2d8u, 0x1000d2ebu, 0x1000d2f8u, 0x1000d305u,
    0x1000d321u, 0x1000d335u, 0x1000d354u, 0x1000d365u, 0x1000d380u, 0x1000d38au, 0x1000d397u, 0x1000d3a4u, 0x1000d3b4u, 0x1000d3d8u,
    0x1000d3f4u, 0x1000d401u, 0x1000d40au, 0x1000d417u
};

/* Shared body of txtstr_to_sndfil / txtfil_to_sndfil after argument checks.
 * Frame (entry ESP - off): 0x55c handle pointer, 0x558 total bytes, 0x554 chunk
 * length, 0x550 handle, 0x54c bytes written, 0x548 error text, 0x4f8 SSB. */
static u32 synth_to_file(u32 fr_, const struct sites *S, u32 input, u32 is_file, u32 out, u32 flags, u32 raw_who)
{
    u32 ssb = LOC(0x4f8), hpp = LOC(0x55c), err = LOC(0x548), rc, buf, raw;
    rc = av_callv(A_initialize_SSB, S->init, 3, ssb, input, is_file);
    if (rc) { print_error(M_init_ssb_failed, S->init_err); return rc; }
    if ((flags & 2u) == 2u) {
        rc = av_callv(A_set_tag_flag, S->tag_on, 2, ssb, 1u);
        if (rc) { print_error(M_tag_on_failed, S->tag_on_err); av_callv(A_close_SSB, S->synth_close, 1, ssb); return rc; }
    } else {
        rc = av_callv(A_set_tag_flag, S->tag_off, 2, ssb, 0u);
        if (rc) { print_error(M_tag_off_failed, S->tag_off_err); av_callv(A_close_SSB, S->tag_close, 1, ssb); return rc; }
    }
    raw = (flags & 1u) == 1u;
    if (raw) {
        if (av_callv(A_fs_open, S->open_raw, 5, hpp, out, 7u, raw_who, err)) {
            print_error(err, S->open_raw_err);
            av_callv(A_close_SSB, S->open_raw_close, 1, ssb);
            return E_OPENOUT;
        }
        av_callv(A_fs_seek, S->seek, 3, RD32(hpp), 0u, 1u);
    } else {
        av_callv(A_CreateHeader, S->hdr0, 3, out, 0u, 1u);
        if (av_callv(A_fs_open, S->open_wav, 5, hpp, out, 8u, S_txtstr_to_sndfil, err)) {
            print_error(err, S->open_wav_err);
            av_callv(A_close_SSB, S->open_wav_close, 1, ssb);
            return E_OPENOUT;
        }
        av_callv(A_fs_seek, S->seek, 3, RD32(hpp), 0u, 2u);
    }
    buf = av_callv(A_crt_malloc, S->malloc_, 1, SYNTH_BUF);
    if (!buf) {
        print_error(M_alloc_failed, S->malloc_err);
        av_callv(A_fs_close, S->malloc_fclose, 1, hpp);
        av_callv(A_close_SSB, S->malloc_close, 1, ssb);
        return E_NOMEM;
    }
    if (av_callv(A_isSeg_Available, S->seg0, 1, ssb)) {
        do {
            rc = av_callv(A_synth_to_buffer, S->synth, 3, ssb, buf, LOC(0x554));
            if (rc) {
                print_error(M_synth_failed, S->synth_err);
                av_callv(A_fs_close, S->synth_fclose, 1, hpp);
                av_callv(A_crt_free, S->synth_free, 1, buf);
                av_callv(A_close_SSB, S->synth_close, 1, ssb);
                return rc;
            }
            if (av_callv(A_fs_write, S->write, 4, RD32(hpp), buf, RD32(LOC(0x554)), LOC(0x54c)))
                print_error(M_synth_failed, S->write_err);
            WR32(LOC(0x558), RD32(LOC(0x558)) + RD32(LOC(0x554)));
        } while (av_callv(A_isSeg_Available, S->seg1, 1, ssb));
    }
    av_callv(A_crt_free, S->free_, 1, buf);
    av_callv(A_fs_close, S->fclose_, 1, hpp);
    rc = av_callv(A_close_SSB, S->close_, 1, ssb);
    if (rc) { print_error(M_close_ssb_failed, S->close_err); return rc; }
    if (!raw) av_callv(A_CreateHeader, S->hdr1, 3, out, RD32(LOC(0x558)), 0u);
    return 0;
}

/* int __stdcall txtstr_to_sndfil(const char *text, const char *outfile, int flags) */
void F_1000cdc0_txtstr_to_sndfil(void)
{
    u32 text, out, rc;
    PORT_ENTER(0x56c);
    text = ARG(1);
    WR32(LOC(0x558), 0);
    WR32(LOC(0x55c), LOC(0x550));
    if (!text) PORT_RETURN_STD(3, E_BADARG);
    out = ARG(2);
    if (!out) PORT_RETURN_STD(3, E_BADARG);
    if (av_callv(A_fs_check, 0x1000ce1cu, 2, out, 8u)) PORT_RETURN_STD(3, E_BADARG);
    rc = synth_to_file(fr_, &txtstr_sites, text, 0u, out, ARG(3), S_txtstr_to_sndfil);
    PORT_RETURN_STD(3, rc);
}

/* int __stdcall txtfil_to_sndfil(const char *textfile, const char *outfile, int flags)
 * Quirk kept from the original: when the input is not accessible the output
 * path is not validated (initialize_SSB then reports the error). */
void F_1000d0f0_txtfil_to_sndfil(void)
{
    u32 in, out, rc;
    PORT_ENTER(0x56c);
    in = ARG(1);
    WR32(LOC(0x558), 0);
    WR32(LOC(0x55c), LOC(0x550));
    if (!in) PORT_RETURN_STD(3, E_BADARG);
    if (av_callv(A_fs_check, 0x1000d12fu, 2, in, 4u) == 0) {
        out = ARG(2);
        if (!out) PORT_RETURN_STD(3, E_BADARG);
        if (av_callv(A_fs_check, 0x1000d15bu, 2, out, 8u)) PORT_RETURN_STD(3, E_BADARG);
    }
    rc = synth_to_file(fr_, &txtfil_sites, in, 1u, ARG(2), ARG(3), S_txtfil_to_sndfil);
    PORT_RETURN_STD(3, rc);
}

/* int __stdcall txtstr_to_sndbuf(const char *text, void **buf, unsigned *len, int flags)
 * Always raw samples (no WAV header). The output grows in 100,000-byte steps
 * and is trimmed with realloc at the end; with no output at all MSVC's
 * realloc(p, 0) frees the block, so the call returns 2910. */
void F_1000d430_txtstr_to_sndbuf(void)
{
    u32 text, pbuf, plen, rc, tmp, total = 0, cap = SYNTH_BUF, n, i, ssb;
    PORT_ENTER(0x514);
    ssb = LOC(0x4f8);
    text = ARG(1);
    WR32(LOC(0x4fc), 0);
    if (!text) PORT_RETURN_STD(4, E_BADARG);
    pbuf = ARG(2);
    if (!pbuf) PORT_RETURN_STD(4, E_BADARG);
    plen = ARG(3);
    if (!plen) PORT_RETURN_STD(4, E_BADARG);
    WR32(plen, 0);
    rc = av_callv(A_initialize_SSB, 0x1000d4afu, 3, ssb, text, 0u);
    if (rc) { print_error(M_init_ssb_failed, 0x1000d4bfu); PORT_RETURN_STD(4, rc); }
    if ((ARG(4) & 2u) == 2u) {
        rc = av_callv(A_set_tag_flag, 0x1000d4ecu, 2, ssb, 1u);
        if (rc) { print_error(M_tag_on_failed, 0x1000d4fcu); av_callv(A_close_SSB, 0x1000d509u, 1, ssb); PORT_RETURN_STD(4, rc); }
    } else {
        rc = av_callv(A_set_tag_flag, 0x1000d524u, 2, ssb, 0u);
        if (rc) { print_error(M_tag_off_failed, 0x1000d534u); av_callv(A_close_SSB, 0x1000d541u, 1, ssb); PORT_RETURN_STD(4, rc); }
    }
    tmp = av_callv(A_crt_malloc, 0x1000d55au, 1, SYNTH_BUF);
    WR32(LOC(0x504), tmp);
    if (!tmp) {
        print_error(M_alloc_temp_failed, 0x1000d571u);
        av_callv(A_close_SSB, 0x1000d57eu, 1, ssb);
        PORT_RETURN_STD(4, E_NOMEM);
    }
    WR32(pbuf, av_callv(A_crt_malloc, 0x1000d59au, 1, SYNTH_BUF));
    if (av_callv(A_isSeg_Available, 0x1000d5a9u, 1, ssb)) {
        do {
            rc = av_callv(A_synth_to_buffer, 0x1000d5c1u, 3, ssb, tmp, LOC(0x500));
            if (rc) {
                print_error(M_synth_failed, 0x1000d6d0u);
                av_callv(A_crt_free, 0x1000d6ddu, 1, RD32(LOC(0x504)));
                av_callv(A_close_SSB, 0x1000d6eau, 1, ssb);
                PORT_RETURN_STD(4, rc);
            }
            n = RD32(LOC(0x500));
            while (total + n > cap) {
                cap += 100000u;
                WR32(pbuf, av_callv(A_crt_realloc, 0x1000d5e5u, 2, RD32(pbuf), cap));
                if (!RD32(pbuf)) {
                    print_error(M_realloc_failed, 0x1000d703u);
                    av_callv(A_crt_free, 0x1000d710u, 1, RD32(LOC(0x504)));
                    av_callv(A_crt_free, 0x1000d71bu, 1, RD32(pbuf));
                    av_callv(A_close_SSB, 0x1000d728u, 1, ssb);
                    PORT_RETURN_STD(4, E_REALLOC);
                }
                n = RD32(LOC(0x500));
            }
            for (i = 0; i < n; i++) {
                WR8(RD32(pbuf) + total + i, RD8(tmp + total + i - total));
                n = RD32(LOC(0x500));
            }
            total += n;
            WR32(LOC(0x4fc), total);
            tmp = RD32(LOC(0x504));
        } while (av_callv(A_isSeg_Available, 0x1000d631u, 1, ssb));
    }
    av_callv(A_crt_free, 0x1000d643u, 1, tmp);
    rc = av_callv(A_close_SSB, 0x1000d650u, 1, ssb);
    if (rc) { print_error(M_close_ssb_failed, 0x1000d660u); PORT_RETURN_STD(4, rc); }
    WR32(pbuf, av_callv(A_crt_realloc, 0x1000d67bu, 2, RD32(pbuf), total));
    if (!RD32(pbuf)) {
        print_error(M_realloc_failed, 0x1000d68eu);
        av_callv(A_crt_free, 0x1000d699u, 1, RD32(pbuf));
        PORT_RETURN_STD(4, E_REALLOC);
    }
    WR32(ARG(3), total);
    PORT_RETURN_STD(4, 0);
}

/* int __stdcall free_sndbuf(void **buf) */
void F_1000da00_free_sndbuf(void)
{
    PORT_ENTER(0);
    av_callv(A_crt_free, 0x1000da0cu, 1, RD32(ARG(1)));
    PORT_RETURN_STD(1, 0);
}

/* int __stdcall get_av_version(char *buf) -> "3.02" */
void F_1000b810_get_av_version(void)
{
    PORT_ENTER(0);
    av_callv(A_str_copy, 0x1000b81fu, 2, ARG(1), S_version);
    PORT_RETURN_STD(1, 0);
}
