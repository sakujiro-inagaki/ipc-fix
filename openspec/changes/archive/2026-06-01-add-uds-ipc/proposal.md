## Why

Yaynu's broker needs a reliable, ordered, local-only channel between the parent
process and its Worker processes. TCP works but pays for loopback overhead, leaks
into the network namespace, and offers no filesystem-permission story. Unix Domain
Sockets (`SOCK_STREAM`) give byte-stream semantics with process-local addressing,
filesystem ACLs, and a path to credential / fd passing later. No Fix library
provides this today, so Yaynu (and any other Fix program needing local IPC) has to
drop to raw FFI.

This is the v0.1 foundation: stream UDS plus optional length-prefixed framing so
structured payloads (JSON-RPC and friends) ride the same connection without each
caller reinventing message boundaries.

## What Changes

- New library `ipc-fix` exposing a `Yaynu.Ipc` module tree. It is built to stand
  alone later but, for now, lives under the shared `Yaynu` namespace alongside the
  sibling `Yaynu.Tcp` and `Yaynu.Io` libraries.
- `Yaynu.Ipc.Path` — `UdsPath` union (`filesystem` / `abstract`) with text
  round-trip. `@`-prefixed strings parse as Linux abstract-namespace sockets.
- `Yaynu.Ipc.Listener` — `UdsListener` with `bind` / `bind_with_mode` /
  `accept` / `accept_timeout` / `close` (unlinks the socket file) / `as_raw_fd`.
- `Yaynu.Ipc.Stream` — `UdsStream` wrapping an `IOHandle` (via `fdopen`), with
  `connect`, half-close (`shutdown_read` / `shutdown_write`), read/write timeouts,
  `as_raw_fd`, and an implementation of the io-fix `Yaynu.Io.ByteStream` trait so
  any byte-oriented protocol code targets UDS unchanged.
- `Yaynu.Ipc.Framing` — optional 4-byte big-endian length-prefixed message
  read/write, with a `max_size` guard against hostile length fields and a
  timeout-capable read.
- C shim `c_src/ipc_shim.c` plus `scripts/build_shim.sh` to absorb `sockaddr_un`
  construction (filesystem vs abstract), `chmod`, and `unlink`.
- Abstract-namespace sockets (Linux only); filesystem sockets on Linux + macOS.
- Project scaffolding: `fixproj.toml`, `tests/IpcTest.fix`, and
  `examples/echo_server.fix` + `examples/echo_client.fix`, plus `README.md`.

This is a brand-new library; there are no breaking changes.

## Capabilities

### New Capabilities
- `uds-path`: Address representation for UDS endpoints — the `UdsPath` union,
  `@`-vs-filesystem auto-detection on parse, and text round-trip.
- `uds-listener`: Server-side socket lifecycle — bind (with optional permission
  mode and pre-bind unlink), listen, blocking and timed accept, fd accessor, and
  close-with-unlink.
- `uds-stream`: Connected byte stream — connect, the `ByteStream` trait impl over
  an `IOHandle`, half-close, read/write timeouts, and raw-fd extraction.
- `uds-framing`: Optional length-prefixed message framing layered on a stream —
  encode/decode of the 4-byte big-endian header, `max_size` enforcement, and a
  timeout-aware read.

### Modified Capabilities
<!-- None — this is a new library with no existing specs. -->

## Impact

- New repository `ipc-fix` (this directory). New source tree `src/Yaynu/Ipc/`,
  C shim `c_src/ipc_shim.c`, tests, examples, README.
- Dependencies: `Std` and `io-fix`
  (`https://github.com/sakujiro-inagaki/io-fix`, for `Yaynu.Io.ByteStream` and
  `IOHandle` integration). **No Minilib dependency** — base-library policy.
- Consumers: Yaynu's broker/worker transport; any Fix program needing local IPC.
- Platforms: Linux and macOS (POSIX). Windows deferred to v0.2+. Credential
  passing (`SO_PEERCRED` / `SCM_CREDENTIALS`), fd passing (`SCM_RIGHTS`), and
  datagram UDS (`SOCK_DGRAM`) are explicitly out of scope for v0.1.
