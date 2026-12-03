/* sl_fio.h -- Platform Contract v0.2 file calls over the evidenced normal-operation
 * Canon filesystem interface (EOS 30D, firmware 1.0.6).
 *
 * What is evidenced (docs/CF_READONLY_ACCESS.md S2.1, `[RE]`, checked by
 * tools/cf_readonly_check.py):
 *
 *   FIO_OpenFile(path, flags)   path "A:/NAME.EXT", flags 0 = O_RDONLY; fd or -1
 *   FIO_ReadFile(fd, buf, n)    bytes read or -1; short reads possible
 *   FIO_SeekFile(fd, off, wh)   SEEK_SET -> ioctl(FIOSEEK), CUR/END via FIOWHERE/FIONREAD
 *   FIO_CloseFile(fd)           0 or -1
 *   FIO_GetFileSize(path, &sz)  0 or -1
 *   FIO_CreateFile / FIO_WriteFile / FIO_RemoveFile  (creat / write / remove)
 *   the wrappers take no lock, so two users of one fd must serialise themselves
 *
 * This adapter is the SL-side shape of that interface. Each contract call maps onto the
 * matching wrapper, one Canon fd per SL handle, so no fd is ever shared and the "no lock"
 * caveat cannot bite. The wrappers return only fd/bytes/-1; the contract (v0.2 S6.4) needs
 * deterministic statuses, so the service also returns an sl_status_t. A camera-side service
 * body must derive that status (errno, DrvMgr state or its own bookkeeping); that derivation
 * is NOT evidenced and is not claimed here.
 *
 * Ownership and scope:
 *
 *   - SL names are flat and platform-scoped (v0.2 S6.4). The adapter maps an SL name to
 *     <root><name>, where <root> is supplied by the service and must be an absolute,
 *     slash-terminated path below the card root (the emulated card uses "A:/SL/"). A plain
 *     "A:/" root is refused, so an SL name can never address Canon's own card files.
 *   - Accepted names are 1..SL_FIO_NAME_MAX-1 bytes of [A-Za-z0-9._-], not starting with
 *     '.'. '/', '\\', ':' and control/space bytes are refused, so no traversal and no drive
 *     or directory syntax reaches the service.
 *   - Every handle belongs to the caller that opened it: close releases it, and a failed
 *     close *retains* it unless the service reports the handle already gone (SL_ERR_NOT_FOUND
 *     or SL_ERR_INVALID_ARG). The service's error mapping is untraced (R-30), so an uncertain
 *     failure keeps SL's ownership and allows one retry: a leak is bounded and visible, while
 *     a double close of a reused Canon fd could close another caller's handle (SL-031).
 *     Shutdown refuses while a handle is live so a leak is surfaced instead of hidden.
 *   - SL_FILE_CREATE_EXCL is create-if-absent and uses the optional `create_excl` service.
 *     When the service has none the mode is refused (SL_ERR_UNSUPPORTED); this adapter never
 *     emulates it with exists+create, which would truncate a file another writer just made.
 *   - Reads and writes are bounded to SL_FIO_MAX_IO bytes per service call; short reads and
 *     short writes are legal (v0.2 S6.4) and callers loop. out_read is 0 on any failed read;
 *     out_written reports the bytes that landed even when a write then fails (FIO_WriteFile
 *     returns a count), so a caller can tell a full card from an untouched one.
 *   - read_at is seek + read + seek back. The sequential position is preserved.
 *
 * Not supported, because the evidence does not contain them: append and read/write modes,
 * sync (no FIO sync wrapper exists), rename, and offsets beyond the 32-bit lseek range.
 *
 * Status: [SRC]. Host tests are [HOST]; nothing here is camera evidence.
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_FIO_H
#define SL_FIO_H

#include <stddef.h>
#include <stdint.h>

#include "sl_contract.h"

/* SL-owned name budget, including NUL. This is also what the adapter advertises as
 * max_path_bytes; the service's root prefix is added underneath it. */
#define SL_FIO_NAME_MAX   32
#define SL_FIO_ROOT_MAX   24            /* service root, e.g. "A:/SL/" */
#define SL_FIO_PATH_MAX   (SL_FIO_ROOT_MAX + SL_FIO_NAME_MAX)
#define SL_FIO_MAX_FILES  4             /* handles this adapter may own at once */
#define SL_FIO_MAX_IO     4096u         /* bytes handed to one service read/write */
#define SL_FIO_MAX_OFFSET 0x7FFFFFFFu   /* 32-bit signed lseek, the evidenced off_t width */

/* Canon/VxWorks seek origins, as FIO_SeekFile passes them. */
typedef enum { SL_FIO_SEEK_SET = 0, SL_FIO_SEEK_CUR = 1, SL_FIO_SEEK_END = 2 } SlFioWhence;

/* The eight evidenced wrappers, plus the root the SL namespace maps into. A service the
 * context lacks is passed as NULL and adapter init fails: a partial filesystem is not one.
 * `create_excl` is the one optional wrapper: create-if-absent, atomic in the service. A
 * platform without it simply does not advertise SL_CAP_FILE_CREATE_EXCL. */
typedef struct {
    void *ctx;
    const char *root;          /* "A:/SL/": absolute, slash-terminated, below the card root */

    sl_status_t (*open)(void *ctx, const char *path, int32_t *out_fd);   /* FIO_OpenFile, read */
    sl_status_t (*create)(void *ctx, const char *path, int32_t *out_fd); /* FIO_CreateFile */
    sl_status_t (*create_excl)(void *ctx, const char *path, int32_t *out_fd); /* optional */
    sl_status_t (*read)(void *ctx, int32_t fd, void *buf, size_t len, size_t *out_read);
    sl_status_t (*write)(void *ctx, int32_t fd, const void *buf, size_t len, size_t *out_written);
    sl_status_t (*seek)(void *ctx, int32_t fd, int32_t offset, int whence, uint32_t *out_pos);
    sl_status_t (*close)(void *ctx, int32_t fd);                        /* FIO_CloseFile */
    sl_status_t (*size)(void *ctx, const char *path, uint32_t *out_size); /* FIO_GetFileSize */
    sl_status_t (*remove)(void *ctx, const char *path);                 /* FIO_RemoveFile */
} sl_fio_services_t;

typedef struct {
    int live, wronly;
    int32_t sfd;               /* the service's Canon fd */
} sl_fio_slot_t;

/* Public so tests can read counters, as sl_simpf_t and sl_30d_t are. Fields belong to
 * sl_fio.c; nothing outside it writes them. */
typedef struct {
    sl_fio_services_t svc;
    int running;
    char root[SL_FIO_ROOT_MAX];
    sl_fio_slot_t slots[SL_FIO_MAX_FILES];
    int files_live;

    /* service calls made, by wrapper */
    unsigned long opens, creates, closes, reads, writes, seeks, sizes, removes;
    unsigned long excl_creates;          /* creates issued as create-if-absent */
    unsigned long close_retained;        /* failed closes that kept the handle (retry allowed) */
    /* calls refused before any service call (bad name, bad handle, unsupported mode) */
    unsigned long rejects, unsupported;
    unsigned long io_errors;
    size_t bytes_read, bytes_written, max_chunk;
} sl_fio_t;

/* Prepare the adapter. Returns SL_ERR_INVALID_ARG for NULL arguments, a missing wrapper or
 * a root that is not an absolute slash-terminated path below the card root; SL_ERR_BUSY if
 * already running. No service call is made. */
sl_status_t sl_fio_init(sl_fio_t *f, const sl_fio_services_t *svc);

/* Stop the adapter: drops the service table and makes every call return
 * SL_ERR_UNSUPPORTED. Returns SL_ERR_BUSY, changing nothing, while a handle is live (close
 * it first); SL_OK otherwise, including on a second call and for a NULL adapter after
 * SL_ERR_INVALID_ARG. */
sl_status_t sl_fio_shutdown(sl_fio_t *f);

/* Open handles that this adapter still owns. */
int sl_fio_files_live(const sl_fio_t *f);

/* The contract's file operations. Before init and after shutdown they return
 * SL_ERR_UNSUPPORTED (open returns it as a status; sl_file_t is int32_t). */
sl_file_t   sl_fio_file_open(sl_fio_t *f, const char *name, SlFileMode mode);
sl_status_t sl_fio_file_close(sl_fio_t *f, sl_file_t fd);
sl_status_t sl_fio_file_read(sl_fio_t *f, sl_file_t fd, void *buf, size_t len, size_t *out_read);
sl_status_t sl_fio_file_write(sl_fio_t *f, sl_file_t fd, const void *buf, size_t len, size_t *out_written);
sl_status_t sl_fio_file_read_at(sl_fio_t *f, sl_file_t fd, uint64_t offset, void *buf, size_t len,
                                size_t *out_read);
sl_status_t sl_fio_file_sync(sl_fio_t *f, sl_file_t fd);
sl_status_t sl_fio_file_exists(sl_fio_t *f, const char *name);
sl_status_t sl_fio_file_remove(sl_fio_t *f, const char *name);

#endif /* SL_FIO_H */
