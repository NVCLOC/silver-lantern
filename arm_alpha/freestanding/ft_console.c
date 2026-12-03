/* ft_console.c - the verification image's byte sink and exit.
 *
 * HARNESS ONLY.  Nothing in the product closure may reach these symbols; the build gate
 * checks that.  On the ARM image they are two Linux syscalls (write, exit) that qemu-arm
 * user mode provides for observation; a camera build satisfies the entry's console with the
 * platform's own channel or compiles the transcript out.  No stdio, no FILE, no buffering,
 * no semihosting.
 *
 * GPLv2. Part of Silver Lantern.
 */
#include "ft_support.h"

#if defined(__arm__) && !defined(SL_FT_HOST)

static long ft_syscall3(long n, long a, long b, long c) {
    register long r7 __asm__("r7") = n;
    register long r0 __asm__("r0") = a;
    register long r1 __asm__("r1") = b;
    register long r2 __asm__("r2") = c;
    __asm__ volatile("svc 0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2) : "memory");
    return r0;
}

void sl_ft_console_write(const char *data, size_t len) {
    const char *p = data;
    while (len) {
        long n = ft_syscall3(4 /* write */, 1 /* stdout */, (long)p, (long)len);
        if (n <= 0) break;
        p += n;
        len -= (size_t)n;
    }
}

void sl_ft_exit(int code) {
    for (;;) ft_syscall3(1 /* exit */, (long)code, 0, 0);
}

#else

#include <unistd.h>

void sl_ft_console_write(const char *data, size_t len) {
    const char *p = data;
    while (len) {
        ssize_t n = write(1, p, len);
        if (n <= 0) break;
        p += n;
        len -= (size_t)n;
    }
}

void sl_ft_exit(int code) {
    _exit(code);
    for (;;) { }
}

#endif

void sl_ft_console_str(const char *s) {
    sl_ft_console_write(s, strlen(s));
}
