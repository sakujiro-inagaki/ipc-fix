/*
 * ipc-fix C shim.
 *
 * Thin wrappers over BSD Unix-domain sockets so the Fix side stays in
 * portable FFI territory (fixed-size buffers, no sockaddr structs, no
 * macro expansions). Mirrors c_src/tcp_shim.c in tcp-fix.
 *
 * The one piece of real logic here is `fix_ipc_make_sockaddr_un`, which
 * builds a `struct sockaddr_un` from a caller-supplied byte form:
 *   - A leading NUL byte selects the Linux abstract namespace; the
 *     address length covers exactly the supplied bytes (no terminator).
 *   - Any other first byte is a filesystem path; a trailing NUL is
 *     included in the address length, matching the usual convention.
 * The explicit `path_len` lets the abstract leading NUL survive (it is
 * NOT a C-string boundary here).
 *
 * Error-reporting contract:
 *   - Functions that can fail return -1 (or NULL) and leave `errno` set
 *     exactly as libc did. Fix-side callers read errno via
 *     `fix_ipc_last_errno()`.
 *   - `fix_ipc_strerror` formats the errno for logging; it hides the
 *     GNU vs XSI `strerror_r` signature difference.
 *
 * Constant accessors exist because Fix's FFI cannot read C macros
 * (AF_UNIX, SOCK_STREAM, etc.) — each `fix_ipc_<NAME>()` returns the
 * integer value of the corresponding macro.
 *
 * Single-threaded assumption: v0.1 does not attempt to be re-entrant.
 */

#include <sys/socket.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/time.h>
#include <poll.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>

/* ---------- errno accessor ---------- */

int fix_ipc_last_errno(void) {
    return errno;
}

/* ---------- socket ---------------------------------------------------- */

/* AF_UNIX / SOCK_STREAM socket. Returns -1 on failure with errno set. */
int fix_ipc_socket(void) {
    return socket(AF_UNIX, SOCK_STREAM, 0);
}

/* ---------- sockaddr_un construction ---------------------------------- */

/*
 * Build a `struct sockaddr_un` in the caller-provided `out_addr` buffer
 * (which must be at least `sizeof(struct sockaddr_un)` bytes) from the
 * encoded byte form in `path` / `path_len`, and write the address length
 * the socket calls expect into `*out_addr_len`.
 *
 * Encoding (produced by the Fix side):
 *   - abstract namespace: a leading 0x00 byte followed by the name bytes.
 *     The kernel reads `sun_path` up to the address length, so the
 *     length covers exactly `path_len` bytes (no terminator).
 *   - filesystem path: the raw path bytes (no leading NUL). We copy them
 *     and include the implicit trailing NUL in the address length.
 *
 * Returns 0 on success. On a path that does not fit in `sun_path`,
 * returns -1 with errno = ENAMETOOLONG.
 */
int fix_ipc_make_sockaddr_un(const uint8_t *path, int path_len,
                             uint8_t *out_addr, int *out_addr_len) {
    struct sockaddr_un *sa = (struct sockaddr_un *)out_addr;
    const size_t cap = sizeof(sa->sun_path);
    const int is_abstract = (path_len > 0 && path[0] == '\0');

    /* Filesystem paths need room for a trailing NUL; abstract names do
     * not (the kernel uses the explicit address length). */
    size_t needed = (size_t)path_len + (is_abstract ? 0u : 1u);
    if (path_len < 0 || needed > cap) {
        errno = ENAMETOOLONG;
        return -1;
    }

    memset(sa, 0, sizeof(*sa));
    sa->sun_family = AF_UNIX;
    memcpy(sa->sun_path, path, (size_t)path_len);
    /* memset already zero-filled the rest, so filesystem paths are
     * NUL-terminated for free. */

    *out_addr_len = (int)(offsetof(struct sockaddr_un, sun_path) + needed);
    return 0;
}

/* ---------- bind / listen / accept / connect / shutdown --------------- */

int fix_ipc_bind(int fd, const uint8_t *addr, int addr_len) {
    return bind(fd, (const struct sockaddr *)addr, (socklen_t)addr_len);
}

int fix_ipc_listen(int fd, int backlog) {
    return listen(fd, backlog);
}

/* Accept a connection. Returns the new fd, or -1 with errno set. We do
 * not report the peer address: Unix-domain peers are anonymous unless
 * they bound a name, so a UdsStream from accept carries no peer path. */
int fix_ipc_accept(int fd) {
    return accept(fd, NULL, NULL);
}

int fix_ipc_connect(int fd, const uint8_t *addr, int addr_len) {
    return connect(fd, (const struct sockaddr *)addr, (socklen_t)addr_len);
}

/*
 * Wait up to `timeout_ms` for `fd` to become readable (for a listening
 * socket, "readable" means a connection is pending and `accept` will not
 * block). Returns >0 if ready, 0 on timeout, -1 on error (errno set).
 * `timeout_ms == 0` polls without blocking; this is the portable basis
 * for `accept_timeout` — unlike SO_RCVTIMEO, `poll` bounds `accept` on
 * both Linux and the BSD/macOS family.
 */
int fix_ipc_poll_in(int fd, int timeout_ms) {
    struct pollfd p;
    p.fd = fd;
    p.events = POLLIN;
    p.revents = 0;
    return poll(&p, 1, timeout_ms);
}

int fix_ipc_shutdown(int fd, int how) {
    return shutdown(fd, how);
}

/* ---------- setsockopt (int value) ------------------------------------ */

/*
 * Generic `setsockopt(level, optname, int value)`. Not used by the public
 * API in v0.1; exposed for tests that need to raise SO_SNDBUF / SO_RCVBUF
 * so a large message can be written single-threaded without deadlocking
 * on a small kernel socket buffer.
 */
int fix_ipc_setsockopt_int(int fd, int level, int optname, int value) {
    return setsockopt(fd, level, optname, &value, sizeof(value));
}

/* ---------- setsockopt (timeval from millis) -------------------------- */

/*
 * Set SO_RCVTIMEO / SO_SNDTIMEO (selected by `optname`) on the socket
 * from a millisecond value. The level is always SOL_SOCKET. A value of 0
 * means "no timeout" (block forever), per the usual socket semantics.
 */
int fix_ipc_setsockopt_timeval_ms(int fd, int optname, long long millis) {
    struct timeval tv;
    if (millis < 0) millis = 0;
    tv.tv_sec = (time_t)(millis / 1000);
    tv.tv_usec = (suseconds_t)((millis % 1000) * 1000);
    return setsockopt(fd, SOL_SOCKET, optname, &tv, sizeof(tv));
}

/* ---------- chmod / unlink (filesystem socket hygiene) ---------------- */

int fix_ipc_chmod(const char *path, int mode) {
    return chmod(path, (mode_t)mode);
}

int fix_ipc_unlink(const char *path) {
    return unlink(path);
}

/* ---------- fdopen wrapper -------------------------------------------- */

FILE *fix_ipc_fdopen(int fd, const char *mode) {
    return fdopen(fd, mode);
}

/* ---------- close without ownership transfer (error-cleanup path) ----- */

/*
 * Used only on the failure path before the fd has been handed to
 * `fdopen`. NEVER call this on an fd that `IOHandle` owns — that would
 * double-close when `fclose` runs.
 */
void fix_ipc_close_unowned(int fd) {
    if (fd >= 0) {
        close(fd);
    }
}

/* ---------- strerror_r: hide GNU vs XSI signature difference ---------- */

/*
 * Write a human-readable description of `errnum` into `buf`. On any
 * internal failure, falls back to "errno N". Copied verbatim from
 * tcp-fix so the two libraries format errors identically.
 */
void fix_ipc_strerror(int errnum, char *buf, size_t buflen) {
    if (buflen == 0) return;
    buf[0] = '\0';
#if defined(__APPLE__) || (defined(__GLIBC__) && !defined(_GNU_SOURCE)) || \
    (defined(_POSIX_C_SOURCE) && _POSIX_C_SOURCE >= 200112L && !defined(_GNU_SOURCE))
    /* XSI: int strerror_r(int, char*, size_t) */
    int rc = strerror_r(errnum, buf, buflen);
    if (rc != 0) {
        snprintf(buf, buflen, "errno %d", errnum);
    }
#elif defined(_GNU_SOURCE)
    /* GNU: char *strerror_r(int, char*, size_t) */
    char *msg = strerror_r(errnum, buf, buflen);
    if (msg != buf) {
        size_t n = strlen(msg);
        if (n >= buflen) n = buflen - 1;
        memcpy(buf, msg, n);
        buf[n] = '\0';
    }
#else
    /* Unknown libc flavor: fall back to strerror (not thread-safe, but
     * v0.1 is single-threaded per the README). */
    const char *msg = strerror(errnum);
    snprintf(buf, buflen, "%s", msg ? msg : "unknown error");
#endif
}

/* ---------- constant accessors --------------------------------------- */

int fix_ipc_AF_UNIX(void)      { return AF_UNIX; }
int fix_ipc_SOCK_STREAM(void)  { return SOCK_STREAM; }
int fix_ipc_SOL_SOCKET(void)   { return SOL_SOCKET; }
int fix_ipc_SO_RCVTIMEO(void)  { return SO_RCVTIMEO; }
int fix_ipc_SO_SNDTIMEO(void)  { return SO_SNDTIMEO; }
int fix_ipc_SO_SNDBUF(void)    { return SO_SNDBUF; }
int fix_ipc_SO_RCVBUF(void)    { return SO_RCVBUF; }
int fix_ipc_SHUT_RD(void)      { return SHUT_RD; }
int fix_ipc_SHUT_WR(void)      { return SHUT_WR; }
int fix_ipc_SHUT_RDWR(void)    { return SHUT_RDWR; }
int fix_ipc_EAGAIN(void)       { return EAGAIN; }
int fix_ipc_EWOULDBLOCK(void)  { return EWOULDBLOCK; }
