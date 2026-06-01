## 1. Project scaffolding

- [x] 1.1 Create `fixproj.toml` (name `ipc`, version `0.1.0`, license MIT,
  description) with `[build] files` listing every `src/Yaynu/Ipc/*.fix`, `objects
  = ["build/ipc_shim.o"]`, `preliminary_commands = [["sh", "scripts/build_shim.sh"]]`,
  a `[build.test] files = ["tests/IpcTest.fix"]`, and a `[[dependencies]]` entry
  for io-fix (git `https://github.com/sakujiro-inagaki/io-fix.git`)
- [x] 1.2 Create `scripts/build_shim.sh` compiling `c_src/ipc_shim.c` to
  `build/ipc_shim.o` (`-Wall -Wextra -Werror -O2 -fPIC -c`), mirroring tcp-fix
- [x] 1.3 Confirm `.gitignore` covers build artifacts (`.fixlang`, `build/`)

## 2. C shim and FFI

- [x] 2.1 Write `c_src/ipc_shim.c`: `fix_ipc_socket`, `fix_ipc_make_sockaddr_un`
  (leading-NUL ⇒ abstract, else filesystem; explicit `path_len`; fills a
  `sockaddr_un` buffer + out length; reject paths longer than `sun_path`)
- [x] 2.2 Add socket-call wrappers: `fix_ipc_bind`, `fix_ipc_listen`,
  `fix_ipc_accept`, `fix_ipc_connect`, `fix_ipc_shutdown`, and
  `fix_ipc_poll_in` (`poll(POLLIN)`, the portable basis for `accept_timeout`)
- [x] 2.3 Add `fix_ipc_setsockopt_timeval_ms`, `fix_ipc_chmod`, `fix_ipc_unlink`,
  `fix_ipc_fdopen`, `fix_ipc_close_unowned`, plus internal-only
  `fix_ipc_setsockopt_int` + `SO_SNDBUF`/`SO_RCVBUF` accessors (test buffer-raising
  for the 1 MB single-threaded round-trip; not re-exported publicly)
- [x] 2.4 Add `fix_ipc_last_errno` + portable `fix_ipc_strerror` (GNU/XSI
  `strerror_r` dispatch, copied from tcp-fix)
- [x] 2.5 Add constant accessors: `AF_UNIX`, `SOCK_STREAM`, `SOL_SOCKET`,
  `SO_RCVTIMEO`, `SO_SNDTIMEO`, `SHUT_RD`, `SHUT_WR`, `SHUT_RDWR`, `EAGAIN`/
  `EWOULDBLOCK` (for timeout mapping)
- [x] 2.6 Write `src/Yaynu/Ipc/Ffi.fix` (module `Yaynu.Ipc.Ffi`): one thin
  `FFI_CALL_IO` wrapper per shim function (`fix_ipc_*` names verbatim) plus the
  `ipc_error_string` helper (`"ipc: <op> (errno=N, <strerror>)"`)
- [x] 2.7 Verify the shim compiles via `sh scripts/build_shim.sh`

## 3. UdsPath (pure)

- [x] 3.1 Write `src/Yaynu/Ipc/Path.fix` (module `Yaynu.Ipc.Path`): boxed union
  `UdsPath { filesystem : String, abstract : String }`
- [x] 3.2 Implement `parse` (`@`-prefix ⇒ abstract with `@` stripped; else
  filesystem) and `to_string` (re-prefix `@` for abstract), as pure functions
- [x] 3.3 Implement the internal encoder to the byte form the shim expects
  (abstract ⇒ leading `0_U8` + name bytes; filesystem ⇒ path bytes)

## 4. UdsListener: bind / listen / close

- [x] 4.1 Write `src/Yaynu/Ipc/Listener.fix` (module `Yaynu.Ipc.Listener`):
  `UdsListener { fd : I32, path : UdsPath }`
- [x] 4.2 Implement `bind`: create socket, for filesystem path `unlink` any stale
  file, build sockaddr via shim, `bind`, `listen(128)`; close partial fd on error
- [x] 4.3 Implement `bind_with_mode`: `bind` then `chmod` (filesystem only; ignore
  mode for abstract)
- [x] 4.4 Implement `local_path`, `as_raw_fd`, and `close` (close fd; unlink the
  socket file for filesystem paths only)

## 5. UdsStream: connect + ByteStream

- [x] 5.1 Write `src/Yaynu/Ipc/Stream.fix` (module `Yaynu.Ipc.Stream`):
  `UdsStream { handle : IOHandle, peer_path : Option UdsPath, fd : I32 }`
- [x] 5.2 Implement `connect`: socket, build sockaddr, `connect`, `fdopen("r+b")`
  → `IOHandle`; on pre-fdopen failure `close_unowned`; record `peer_path`
- [x] 5.3 Implement `get_handle`, `as_raw_fd`, and the standalone
  `close : UdsStream -> IO ()` (delegates to closing the `IOHandle`)
- [x] 5.4 Implement the `Yaynu.Io.ByteStream` trait instance for `UdsStream`
  (`read_up_to`, `write_bytes`, `flush`, `close` all delegating to `@handle`)

## 6. Accept and timeouts

- [x] 6.1 Implement `UdsListener::accept`: blocking `accept`, wrap accepted fd via
  `fdopen` into a `UdsStream` (peer_path `None`)
- [x] 6.2 Implement `UdsListener::accept_timeout` via `poll(POLLIN)` on the
  listening fd (`0` polls without blocking); timeout ⇒ `None`, error ⇒ `IOFail`.
  (Changed from the originally-planned `SO_RCVTIMEO`, which does not bound
  `accept` on the BSD/macOS family — see design D4.)
- [x] 6.3 Implement `UdsStream::set_read_timeout` / `set_write_timeout`
  (`SO_RCVTIMEO` / `SO_SNDTIMEO`)
- [x] 6.4 Implement `UdsStream::shutdown_read` / `shutdown_write`
  (`shutdown(2)` with `SHUT_RD` / `SHUT_WR`)

## 7. Framing

- [x] 7.1 Write `src/Yaynu/Ipc/Framing.fix` (module `Yaynu.Ipc.Framing`): pure
  4-byte big-endian length encode/decode helpers
- [x] 7.2 Implement `write_message` (write 4-byte BE length + body, flush)
- [x] 7.3 Implement `read_message`: read 4-byte prefix, reject `> max_size`, read
  exactly `len` bytes (loop until satisfied; short read ⇒ `IOFail`)
- [x] 7.4 Implement `read_message_timeout` (read timeout ⇒ `None`; same `max_size`
  guard)

## 8. Facade

- [x] 8.1 Write `src/Yaynu/Ipc.fix` (module `Yaynu.Ipc`) re-exporting / importing
  the public surface (`Path`, `Stream`, `Listener`, `Framing`)

## 9. Examples

- [x] 9.1 Write `examples/echo_server.fix`: bind a UDS, accept, echo framed
  messages back
- [x] 9.2 Write `examples/echo_client.fix`: connect, send a message, read the echo,
  print it
- [x] 9.3 Manually run the pair against a temp socket and confirm round-trip

## 10. Tests

- [x] 10.1 Write `tests/IpcTest.fix` unit tests: `UdsPath::parse` classification +
  round-trip; framing length encode/decode; framing pure round-trip
- [x] 10.2 Integration: temp-dir socket → listen → connect (child process or
  interleaved) → send/receive; disconnect detection (peer close ⇒ EOF read)
- [x] 10.3 Integration: `accept_timeout` and `read_message_timeout` (None on
  timeout); 1 MB message round-trip without loss
- [x] 10.4 Integration: permission mode effect (`0600` accessible, `0000` denied);
  abstract namespace bind/connect on Linux, skipped on macOS
- [x] 10.5 Run `fix test` and confirm green

## 11. Documentation

- [x] 11.1 Write `README.md`: scope (UDS `SOCK_STREAM` + framing), deps (`Std`,
  io-fix), server + client usage examples, abstract-namespace usage (Linux only,
  no cleanup), filesystem permission management (`chmod`), and v0.1 limits
  (no Windows, no `SCM_RIGHTS`)
- [x] 11.2 Include a Yaynu broker/worker usage example in the README
- [x] 11.3 Note the future standalone-extraction plan (rename `Yaynu.Ipc` → `Ipc`)
