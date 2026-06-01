## Context

`ipc-fix` is a new base library for Unix Domain Socket (UDS) `SOCK_STREAM` IPC in
Fix. Its primary consumer is Yaynu's parent↔Worker transport; secondarily, any
Fix program needing local IPC. It depends only on `Std` and `io-fix` — no Minilib,
per the base-library policy.

The sibling library `tcp-fix` already solves the structurally identical problem
for TCP: a thin C shim over BSD sockets, fds wrapped into `Std::IO::IOHandle` via
`fdopen`, and a `Yaynu.Io.ByteStream` trait impl. We deliberately mirror its
shape — module split (`Ffi` / `Stream` / `Listener` + domain types), error-string
convention (`"<lib>: <op> (errno=N, <strerror>)"`), the `fdopen`-ownership rule,
and the `build_shim.sh` / `fixproj.toml` wiring. The relevant reference files are
[../tcp-fix/src/Yaynu/Tcp/Stream.fix](../tcp-fix/src/Yaynu/Tcp/Stream.fix),
[../tcp-fix/src/Yaynu/Tcp/Listener.fix](../tcp-fix/src/Yaynu/Tcp/Listener.fix),
[../tcp-fix/src/Yaynu/Tcp/Ffi.fix](../tcp-fix/src/Yaynu/Tcp/Ffi.fix), and
[../tcp-fix/c_src/tcp_shim.c](../tcp-fix/c_src/tcp_shim.c). The trait lives in
[../io-fix/src/Yaynu/Io/ByteStream.fix](../io-fix/src/Yaynu/Io/ByteStream.fix).

## Goals / Non-Goals

**Goals:**

- Stream UDS client + server (`UdsStream`, `UdsListener`) on Linux and macOS.
- Filesystem and Linux abstract-namespace addressing via one `UdsPath` type.
- `ByteStream` trait conformance so existing byte-oriented protocol code (and
  Yaynu's framing) targets UDS unchanged.
- Optional 4-byte big-endian length-prefixed framing with a `max_size` DoS guard.
- Half-close, read/write timeouts, timed accept, socket-file permissions, and
  pre-bind unlink.
- Faithful reuse of the tcp-fix shim/ownership/error patterns so the two libraries
  read alike.

**Non-Goals (v0.1):**

- Datagram UDS (`SOCK_DGRAM`).
- Credential passing (`SO_PEERCRED`, `SCM_CREDENTIALS`) and fd passing
  (`SCM_RIGHTS`) — deferred to v0.2+; the shim and module layout leave room for
  them but they are not implemented now.
- Windows (AF_UNIX exists there but the API differs) — v0.2+.
- Non-blocking / async I/O beyond the timeout-based helpers.

## Decisions

### D1: Live under the `Yaynu.Ipc` namespace now, stand alone later

The library is designed to be extractable as a standalone project eventually, but
for this phase it ships its modules under the shared `Yaynu` namespace
(`Yaynu.Ipc.Path`, `Yaynu.Ipc.Stream`, `Yaynu.Ipc.Listener`, `Yaynu.Ipc.Framing`,
`Yaynu.Ipc.Ffi`), with sources under `src/Yaynu/Ipc/`. This matches the existing
siblings `Yaynu.Tcp` (tcp-fix) and `Yaynu.Io` (io-fix) and avoids a top-level
`Ipc` name colliding inside Yaynu's build.

- **Why over a bare `Ipc` namespace:** the original API sketch used `Ipc.*`, but
  every sibling base library is already nested under `Yaynu.*`, and the immediate
  consumer is Yaynu. A flat `Ipc` would be inconsistent and risk name clashes.
- **Standalone path:** because the only coupling to "Yaynu" is the namespace
  prefix, a future extraction is a mechanical rename of `Yaynu.Ipc` → `Ipc` (or a
  new owner's prefix) plus the `fixproj.toml` file list — no structural change.
- **Public API names** (`UdsPath`, `UdsStream`, `UdsListener`, framing functions)
  stay exactly as specified; only their containing module path is `Yaynu`-prefixed.

### D2: A C shim only for `sockaddr_un` construction + path utilities

`bind`/`listen`/`accept`/`connect`/`shutdown` could be called from Fix directly,
but assembling a `struct sockaddr_un` (with its abstract-vs-filesystem NUL rule and
explicit address length) is awkward across the FFI boundary. So the shim
(`c_src/ipc_shim.c`) absorbs exactly that, plus `chmod`/`unlink`, while still
exposing thin wrappers for the socket calls so all FFI lives in one module.

Shim surface (mirrors the prompt, expanded to what the socket calls actually need):

- `fix_ipc_socket(void) -> fd` — `AF_UNIX` / `SOCK_STREAM`.
- `fix_ipc_make_sockaddr_un(path, path_len, out_addr, out_addr_len)` — fills a
  caller-provided buffer sized to `sizeof(struct sockaddr_un)`; leading `\0` in
  `path` ⇒ abstract (address length covers only the used bytes, no NUL
  terminator); otherwise filesystem. Passing `path_len` explicitly preserves
  embedded NULs.
- `fix_ipc_bind(fd, addr, addr_len)`, `fix_ipc_listen(fd, backlog)`,
  `fix_ipc_accept(fd) -> nfd`, `fix_ipc_connect(fd, addr, addr_len)`,
  `fix_ipc_shutdown(fd, how)` — thin libc wrappers.
- `fix_ipc_poll_in(fd, timeout_ms) -> >0/0/-1` — `poll(POLLIN)` on one fd; the
  portable basis for `accept_timeout` (see D4).
- `fix_ipc_setsockopt_timeval_ms(fd, optname, millis)` — `SO_RCVTIMEO`/`SO_SNDTIMEO`.
- `fix_ipc_chmod(path, mode)`, `fix_ipc_unlink(path)`.
- `fix_ipc_fdopen(fd, mode)`, `fix_ipc_close_unowned(fd)` — same ownership story
  as tcp-fix.
- `fix_ipc_last_errno()`, `fix_ipc_strerror(errnum, buf, len)` — errno + portable
  `strerror_r`.
- Constant accessors: `fix_ipc_AF_UNIX`, `fix_ipc_SOCK_STREAM`, `fix_ipc_SOL_SOCKET`,
  `fix_ipc_SO_RCVTIMEO`, `fix_ipc_SO_SNDTIMEO`, `fix_ipc_SHUT_RD/WR/RDWR`,
  `fix_ipc_EAGAIN`/`fix_ipc_EWOULDBLOCK`.
- Internal-only (not re-exported through the public facade; used by the test
  suite to raise socket buffers so a 1 MB message writes single-threaded without
  deadlocking on the default ~8 KB buffer): `fix_ipc_setsockopt_int(fd, level,
  optname, value)` plus `fix_ipc_SO_SNDBUF`/`fix_ipc_SO_RCVBUF` accessors.

The Fix side encodes a `UdsPath` to the byte sequence the shim expects: abstract
→ a leading `0_U8` followed by the name bytes; filesystem → the path bytes. The
explicit length lets the abstract leading-NUL survive.

### D3: fd → IOHandle via `fdopen`, with a non-owning raw-fd copy

Exactly as tcp-fix: a connected fd (from `connect` or `accept`) is handed to
`fdopen("r+b")` to produce an `IOHandle`, which thereafter owns the fd (its
`fclose` closes it). `UdsStream` also stores the raw fd as a non-owning copy for
`as_raw_fd`, `shutdown_*`, and `setsockopt`. The error-cleanup rule is preserved:
if `fdopen` fails the fd was not transferred, so we `fix_ipc_close_unowned` it;
once `IOHandle` owns it we never close the raw copy (double-close hazard).

`UdsListener`, by contrast, keeps a bare fd (no `fdopen`) because we `accept`
against it rather than read/write it — same as `TcpListener`.

### D4: `accept_timeout` via `poll(2)`; framing timeouts via the socket

Timed `accept` is implemented with a single `poll(POLLIN)` on the listening fd
(`fix_ipc_poll_in`): `poll` reports readability within the window, and a readable
listening socket means `accept` will not block. A `0` timeout polls without
blocking; a timeout returns `None`; a genuine `poll`/`accept` error is `IOFail`.
Framing read timeouts reuse `UdsStream::set_read_timeout` (`SO_RCVTIMEO` on the
connected socket); a timeout during the prefix read maps to `None`.

- **Originally proposed (and rejected during implementation):** set `SO_RCVTIMEO`
  on the listening socket around `accept` and map `EAGAIN`/`EWOULDBLOCK` → `None`,
  avoiding any `select`/`poll` FFI. This works on Linux but **not** on the
  BSD/macOS family, where a receive timeout does not bound `accept(2)` — the call
  blocks forever. A one-function `poll` shim is the portable fix and, as a bonus,
  gives correct non-blocking `0`-timeout semantics (no `1ms`-clamp hack). The
  shim stays small; a future multiplexing need can extend the same `poll` surface.
- **Read-side note:** `SO_RCVTIMEO` *does* bound `recv`/`read` on a connected
  socket on both platforms, so the framing read timeout keeps using it. After a
  read timeout the underlying buffered `FILE*` may retain its error indicator;
  callers that time out are expected to abandon or close the stream (v0.1 limit).

### D5: Framing is pure-codec + thin I/O

The 4-byte big-endian header encode/decode is a pure function (independently
testable), layered over `ByteStream`/`IOHandle` reads and writes. `write_message`
writes header+body and flushes. `read_message` reads exactly 4 bytes, decodes the
length, rejects `> max_size` before allocating/reading the body, then reads exactly
`len` bytes (looping until satisfied or EOF → error on short read). Big-endian
keeps it wire-standard for JSON-RPC-style consumers.

### D6: Bind hygiene for filesystem sockets

`bind` unlinks a pre-existing socket file before binding (stale-socket recovery);
`close` unlinks the file it created. `bind_with_mode` `chmod`s after a successful
bind. Abstract sockets skip all three (no filesystem object). This gives Yaynu a
clean `0600` broker socket with no leftover files across restarts.

## Risks / Trade-offs

- **Timed accept relies on `poll(2)`** → `poll` bounds `accept` portably on both
  Linux and macOS (unlike `SO_RCVTIMEO`, which does not bound `accept` on the
  BSD/macOS family — the reason the original socket-timeout plan was dropped, D4).
  A future multiplexing need can extend the same one-fd `poll` surface.
- **Abstract namespace is Linux-only** → On macOS the abstract tests/examples are
  skipped; `parse`/`to_string` still handle `@` paths so code is portable, but a
  `bind`/`connect` to an abstract path on macOS will fail at the syscall. Documented
  in README and guarded in tests.
- **Single-threaded errno assumption (inherited from tcp-fix)** → `fix_ipc_last_errno`
  reads the global `errno`; v0.1 is single-threaded per the same contract tcp-fix
  uses. Revisit with thread support.
- **`sockaddr_un` path length cap (~104–108 bytes)** → Very long filesystem paths
  will fail at bind/connect with `ENAMETOOLONG` (surfaced as `IOFail`, not
  silently truncated, since the shim checks `path_len` against the buffer).
- **Double-close hazard around `fdopen`** → Mitigated by the strict ownership rule
  (D3) copied verbatim from tcp-fix; the non-owning raw fd is never closed
  directly.

## Migration Plan

New library; nothing to migrate. Implementation order follows the prompt: C shim +
FFI → `UdsPath` → listener bind/listen/close → stream connect + `ByteStream` →
accept → timeouts → examples → framing → shutdown + abstract namespace → README.
Validation per the change's completion criteria: `fix test` green, echo
server/client pair works, `ByteStream` conformance, 1 MB round-trip, both abstract
and filesystem bind/connect, permission mode honored.

## Open Questions

- Should `UdsStream::close` (the explicit method in the API sketch) and the
  `ByteStream::close` impl be the same function? **Tentative:** yes — both delegate
  to closing the embedded `IOHandle`; the standalone `close : UdsStream -> IO ()`
  is the named entry point and the trait method delegates to it.
- Backlog value for `listen` — adopt tcp-fix's fixed `128`? **Tentative:** yes,
  unless Yaynu signals a need to tune it.
