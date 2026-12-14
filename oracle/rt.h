/* Minimal freestanding runtime for i386 Linux (no libc available). */
#ifndef RT_H
#define RT_H
typedef unsigned int u32;
typedef int s32;
typedef unsigned short u16;
typedef unsigned char u8;
typedef unsigned int size_t;

long sys3(long n, long a, long b, long c);
long sys6(long n, long a, long b, long c, long d, long e, long f);

int r_open(const char *p, int fl, int mode);
int r_close(int fd);
int r_read(int fd, void *b, int n);
int r_write(int fd, const void *b, int n);
long long r_lseek(int fd, long long off, int wh);
void *r_mmap(void *a, u32 len, int prot, int flags, int fd, u32 pgoff);
int r_munmap(void *a, u32 len);
void r_exit(int c) __attribute__((noreturn));
int r_getdents64(int fd, void *buf, int n);

void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
char *strcpy(char *d, const char *s);
int strcmp(const char *a, const char *b);
int strcasecmp_(const char *a, const char *b);
int r_vsnprintf(char *buf, int n, const char *fmt, u32 *args);
int r_snprintf(char *buf, int n, const char *fmt, ...);
void r_puts(int fd, const char *s);
void r_printf(int fd, const char *fmt, ...);
long r_atol(const char *s);
char *r_getenv(const char *name);

void *r_alloc(u32 n);   /* simple allocator for runtime use */
void r_die(const char *msg) __attribute__((noreturn));

extern char **r_envp;
#endif
