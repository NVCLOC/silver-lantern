/* msvc_compat.h - MSVC-only compatibility shim for compiling the unmodified
 * Silver Lantern engine sources on Windows.
 *
 * raw_dev.c marks compatibility aliases with GCC's __attribute__((weak)). On
 * MSVC the aliases are not required, so the attribute expands to nothing.
 * This header is force-included by the desktop bridge build on MSVC only; no
 * engine source is edited. GPLv2. Part of Silver Lantern.
 */
#ifndef SL_DESKTOP_MSVC_COMPAT_H
#define SL_DESKTOP_MSVC_COMPAT_H

#if defined(_MSC_VER)
#ifndef __attribute__
#define __attribute__(x)
#endif
#endif

#endif /* SL_DESKTOP_MSVC_COMPAT_H */
