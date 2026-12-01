/* ft_support.h - the target support the freestanding Silver Lantern runtime supplies itself.
 *
 * The runtime is linked -nostdlib: no crt0, no libc, no libm, no semihosting.  These are
 * the only functions the image does not define in the product, the emulated target or the
 * entry; they are a freestanding C subset (mem/str, bounded formatting, pow) and a
 * verification console that is never reachable from the product closure.  The build gate
 * enumerates and checks the complete closure; see docs/FREESTANDING_RUNTIME.md.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_FT_SUPPORT_H
#define SL_FT_SUPPORT_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

/* --- freestanding C subset (ft_libc.c, ft_math.c) ------------------------------------- */
void  *memcpy(void *dst, const void *src, size_t n);
void  *memmove(void *dst, const void *src, size_t n);
void  *memset(void *dst, int c, size_t n);
int    memcmp(const void *a, const void *b, size_t n);
char  *strchr(const char *s, int c);
int    strcmp(const char *a, const char *b);
int    strncmp(const char *a, const char *b, size_t n);
size_t strlen(const char *s);
char  *strncpy(char *dst, const char *src, size_t n);
char  *strpbrk(const char *s, const char *accept);
int    abs(int v);

int    vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap);
int    snprintf(char *buf, size_t cap, const char *fmt, ...);
/* The image's own formatted console writer.  Named apart from printf so a host reference
 * run cannot pick up a buffered stdio printf from the host C library. */
int    sl_ft_printf(const char *fmt, ...);
/* The emulated platform's verbose log only.  Not a stdio stream. */
int    printf(const char *fmt, ...);

double pow(double x, double y);

/* The runtime entry the image's _start calls (ft_entry.c). */
int    ft_main(void);

/* --- verification console (ft_console.c; harness only, not in the product closure) ----- */
void sl_ft_console_write(const char *data, size_t len);
void sl_ft_console_str(const char *s);
void sl_ft_exit(int code) __attribute__((noreturn));

/* --- image facts from the linker script (ARM image) ---------------------------------- */
#if defined(__arm__) && !defined(SL_FT_HOST)
extern uint8_t __stack_guard_start[], __stack_guard_end[];
extern uint8_t __stack_bottom[], __stack_top[];
#endif

#define SL_FT_STACK_BYTES 8192u  /* must match link.ld */

#endif
