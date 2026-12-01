/* ft_libc.c - the freestanding C subset the runtime needs. GPLv2. Part of Silver Lantern.
 *
 * This is target support, not product code.  It exists because the image is linked
 * -nostdlib: the product closure references memory and string helpers and snprintf, and the
 * platform adapters reference the same helpers.  No file streams, no allocator, no locale,
 * no errno.
 *
 * The formatter covers the conversions the product and the emulated platform actually
 * use: %s %c %d %i %u %o %x %X %p %% with flags -+ 0#, width, precision and the length
 * modifiers h hh l ll z j t.  An unknown conversion is emitted literally rather than
 * consuming a wrongly typed argument.
 */
#include "ft_support.h"

void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) *d++ = *s++;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d == s || n == 0) return dst;
    if (d < s || d >= s + n) {
        while (n--) *d++ = *s++;
    } else {
        d += n;
        s += n;
        while (n--) *--d = *--s;
    }
    return dst;
}

void *memset(void *dst, int c, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    while (n--) *d++ = (uint8_t)c;
    return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *p = (const uint8_t *)a, *q = (const uint8_t *)b;
    while (n--) {
        if (*p != *q) return (int)*p - (int)*q;
        p++;
        q++;
    }
    return 0;
}

char *strchr(const char *s, int c) {
    for (;; s++) {
        if (*s == (char)c) return (char *)s;
        if (!*s) return NULL;
    }
}

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

int strncmp(const char *a, const char *b, size_t n) {
    while (n && *a && *a == *b) { a++; b++; n--; }
    if (!n) return 0;
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

size_t strlen(const char *s) {
    const char *p = s;
    while (*p) p++;
    return (size_t)(p - s);
}

char *strncpy(char *dst, const char *src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i]; i++) dst[i] = src[i];
    for (; i < n; i++) dst[i] = '\0';
    return dst;
}

char *strpbrk(const char *s, const char *accept) {
    for (; *s; s++)
        for (const char *a = accept; *a; a++)
            if (*s == *a) return (char *)s;
    return NULL;
}

int abs(int v) { return v < 0 ? -v : v; }

/* --- bounded formatter ---------------------------------------------------------------- */

typedef struct {
    char *buf;
    size_t cap;
    size_t n;      /* would-be length, excluding NUL */
} out_t;

static void out_ch(out_t *o, char c) {
    if (o->cap && o->n + 1 < o->cap) o->buf[o->n] = c;
    o->n++;
}

static void out_pad(out_t *o, char c, int count) {
    while (count-- > 0) out_ch(o, c);
}

static int parse_int(const char **fmt) {
    const char *p = *fmt;
    int v = 0;
    while (*p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0');
    *fmt = p;
    return v;
}

/* One numeric field: optional sign, optional 0x prefix, digits, width and alignment.
 * `tmp` holds the digits least-significant first; it is consumed inside. */
static void out_number(out_t *o, char *tmp, int ndigits, char sign, int prefix_hex,
                       int width, int zero, int left) {
    int total = ndigits + (sign ? 1 : 0) + (prefix_hex ? 2 : 0);
    int pad = width > total ? width - total : 0;
    if (!left && !zero) out_pad(o, ' ', pad);
    if (sign) out_ch(o, sign);
    if (prefix_hex) { out_ch(o, '0'); out_ch(o, 'x'); }
    if (!left && zero) out_pad(o, '0', pad);
    while (ndigits) out_ch(o, tmp[--ndigits]);
    if (left) out_pad(o, ' ', pad);
}

static void out_unsigned(out_t *o, unsigned long long v, unsigned base, int upper,
                         int width, int zero, int left, int prefix) {
    char tmp[32];
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    int n = 0;
    do {
        tmp[n++] = digits[v % base];
        v /= base;
    } while (v);
    out_number(o, tmp, n, 0, prefix, width, zero, left);
}

static void out_signed(out_t *o, long long v, int width, int zero, int left, int plus) {
    char tmp[32];
    int n = 0;
    unsigned long long u;
    int neg = v < 0;
    u = neg ? (unsigned long long)(-(v + 1)) + 1ull : (unsigned long long)v;
    do {
        tmp[n++] = (char)('0' + (int)(u % 10u));
        u /= 10u;
    } while (u);
    out_number(o, tmp, n, neg ? '-' : (plus ? '+' : 0), 0, width, zero, left);
}

int vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap) {
    out_t o;
    o.buf = buf;
    o.cap = cap;
    o.n = 0;
    if (!fmt) return 0;

    while (*fmt) {
        int left = 0, zero = 0, plus = 0, alt = 0, width = 0, prec = -1;
        int len_h = 0, len_l = 0;
        char conv;

        if (*fmt != '%') {
            out_ch(&o, *fmt++);
            continue;
        }
        fmt++;
        for (;; fmt++) {
            if (*fmt == '-') left = 1;
            else if (*fmt == '0') zero = 1;
            else if (*fmt == '+') plus = 1;
            else if (*fmt == '#') alt = 1;
            else if (*fmt == ' ') { /* space flag: ignored, no sign padding used */ }
            else break;
        }
        width = parse_int(&fmt);
        if (*fmt == '.') {
            fmt++;
            prec = parse_int(&fmt);
        }
        for (;; fmt++) {
            if (*fmt == 'h') len_h++;
            else if (*fmt == 'l') len_l++;
            else if (*fmt == 'z' || *fmt == 'j' || *fmt == 't') len_l++;
            else break;
        }
        conv = *fmt;
        if (!conv) break;
        fmt++;

        switch (conv) {
        case '%':
            out_ch(&o, '%');
            break;
        case 'c': {
            char c = (char)va_arg(ap, int);
            if (!left) out_pad(&o, ' ', width - 1);
            out_ch(&o, c);
            if (left) out_pad(&o, ' ', width - 1);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            int n;
            if (!s) s = "(null)";
            n = (int)strlen(s);
            if (prec >= 0 && n > prec) n = prec;
            if (!left) out_pad(&o, ' ', width - n);
            for (int i = 0; i < n; i++) out_ch(&o, s[i]);
            if (left) out_pad(&o, ' ', width - n);
            break;
        }
        case 'd':
        case 'i': {
            long long v;
            if (len_l >= 2) v = va_arg(ap, long long);
            else if (len_l) v = va_arg(ap, long);
            else v = va_arg(ap, int);
            out_signed(&o, v, width, zero && prec < 0, left, plus);
            break;
        }
        case 'u':
        case 'o':
        case 'x':
        case 'X': {
            unsigned long long v;
            unsigned base = conv == 'o' ? 8u : (conv == 'u' ? 10u : 16u);
            if (len_l >= 2) v = va_arg(ap, unsigned long long);
            else if (len_l) v = va_arg(ap, unsigned long);
            else v = va_arg(ap, unsigned int);
            out_unsigned(&o, v, base, conv == 'X', width, zero && prec < 0, left,
                         alt && base == 16u && v != 0);
            break;
        }
        case 'p': {
            uintptr_t v = (uintptr_t)va_arg(ap, void *);
            out_unsigned(&o, (unsigned long long)v, 16u, 0, width, zero, left, 1);
            break;
        }
        default:
            out_ch(&o, '%');
            out_ch(&o, conv);
            break;
        }
    }
    if (o.cap) o.buf[o.n < o.cap ? o.n : o.cap - 1] = '\0';
    return (int)o.n;
}

int snprintf(char *buf, size_t cap, const char *fmt, ...) {
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    return n;
}

/* The image's formatted console writer.  It is deliberately not printf: on the host
 * reference build a libc printf could interpose and buffer the transcript. */
int sl_ft_printf(const char *fmt, ...) {
    char buf[384];
    va_list ap;
    int n, used;
    va_start(ap, fmt);
    n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    used = n < (int)sizeof(buf) - 1 ? n : (int)sizeof(buf) - 1;
    sl_ft_console_write(buf, (size_t)used);
    return n;
}

/* The emulated platform's verbose log.  There is no stream, no FILE and no buffering. */
int printf(const char *fmt, ...) {
    char buf[384];
    va_list ap;
    int n, used;
    va_start(ap, fmt);
    n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    used = n < (int)sizeof(buf) - 1 ? n : (int)sizeof(buf) - 1;
    sl_ft_console_write(buf, (size_t)used);
    return n;
}
