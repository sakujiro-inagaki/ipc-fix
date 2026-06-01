# ipc-fix

Unix Domain Socket (UDS) `SOCK_STREAM` IPC for the Fix programming language. `UdsStream` wraps a `Std::IO::IOHandle`, so the full `Std::IO` byte-oriented API (`read_line`, `read_bytes`, `read_n_bytes`, `write_bytes`, `flush`, `close_file`, `is_eof`) works against a UDS connection without any custom buffered-socket type. An optional length-prefixed framing layer lets structured payloads (JSON-RPC and friends) ride the same connection without each caller reinventing message boundaries.

This is Yaynu's parent↔Worker transport: a process-local, ordered byte stream with filesystem-permission ACLs and no network-namespace exposure. It mirrors the sibling [`../tcp-fix`](../tcp-fix) in shape (thin C shim, `fdopen`-wrapped fds, the `Yaynu.Io.ByteStream` trait).

## Scope

**In scope:**

- UDS client (`UdsStream::connect`) and server (`UdsListener::bind`, `bind_with_mode`, `accept`, `accept_timeout`).
- One address type, `UdsPath`, covering both **filesystem** sockets (Linux + macOS) and the Linux **abstract namespace**, with `@`-prefix text round-trip (`parse` / `to_string`).
- `Yaynu.Io.ByteStream` trait impl so byte-oriented protocol code targets both `IOHandle` and `UdsStream`.
- Optional 4-byte big-endian length-prefixed framing (`write_message` / `read_message` / `read_message_timeout`) with a `max_size` DoS guard.
- Half-close (`shutdown_read` / `shutdown_write`), read/write timeouts (`set_read_timeout` / `set_write_timeout`), timed accept, socket-file permissions (`chmod`), and pre-bind stale-socket unlink.
- `as_raw_fd` accessors on both `UdsStream` and `UdsListener` for `ioctl`/`setsockopt`/`getsockopt`.

**Not in scope (v0.1):**

- Datagram UDS (`SOCK_DGRAM`).
- Credential passing (`SO_PEERCRED` / `SCM_CREDENTIALS`) and fd passing (`SCM_RIGHTS`) — deferred to v0.2+; the shim and module layout leave room.
- Windows (`AF_UNIX` exists there but the API differs) — v0.2+.
- Non-blocking / async I/O beyond the timeout-based helpers.

## Prerequisites

- `libc` only. No `pkg-config`, no external libraries.
- Linux or macOS. Other POSIX platforms may work but are not tested.
- A C compiler (`cc` / `gcc` / `clang`); the build runs `scripts/build_shim.sh` automatically via `fixproj.toml`'s `preliminary_commands` (approve once, or pass `--allow-preliminary-commands`).

## Dependencies

- `Std`.
- [`io-fix`](https://github.com/sakujiro-inagaki/io-fix) — for the `Yaynu.Io.ByteStream` trait and the `read_exact` helper used by framing.

No Minilib dependency (base-library policy).

## Usage

### Server

```fix
module Main;

import Yaynu.Ipc;
import Yaynu.Ipc.Path;
import Yaynu.Ipc.Listener;
import Yaynu.Ipc.Stream;
import Yaynu.Ipc.Framing;

main : IO ();
main = do {
    // Bind a 0600 socket so only the owning user can connect.
    let listener = *UdsListener::bind_with_mode(
        UdsPath::parse("/run/yaynu/broker.sock"), 0o600
    );
    let stream = *listener.accept;

    // Echo one framed message back (16 MiB cap against hostile lengths).
    let (msg, _) = *Framing::read_message(16 * 1024 * 1024, stream);
    Framing::write_message(msg, stream);;

    UdsStream::close(stream).lift;;
    listener.close.lift // closes the fd and unlinks the socket file
}.to_result.bind(|r| match r {
    ok(_)    => pure(),
    err(msg) => eprintln("server error: " + msg)
});
```

### Client

```fix
module Main;

import Yaynu.Ipc;
import Yaynu.Ipc.Path;
import Yaynu.Ipc.Stream;
import Yaynu.Ipc.Framing;

main : IO ();
main = do {
    let stream = *UdsStream::connect(UdsPath::parse("/run/yaynu/broker.sock"));

    // `.get_bytes.pop_back` strips the implicit NUL `get_bytes` appends.
    let stream = *Framing::write_message("ping".get_bytes.pop_back, stream);
    let (reply, _) = *Framing::read_message(16 * 1024 * 1024, stream);
    println("reply: " + reply.@size.to_string + " bytes").lift;;

    UdsStream::close(stream).lift
}.to_result.bind(|r| match r {
    ok(_)    => pure(),
    err(msg) => eprintln("client error: " + msg)
});
```

Because `UdsStream` holds the `IOHandle` directly (via `get_handle`), you can also use every `Std::IO` API — `read_n_bytes`, `read_line`, `write_bytes`, `flush`, `close_file`, `is_eof` — and skip framing entirely if your protocol delimits messages another way.

Runnable copies live in [`examples/echo_server.fix`](examples/echo_server.fix) and [`examples/echo_client.fix`](examples/echo_client.fix):

```sh
fix run --allow-preliminary-commands -f examples/echo_server.fix /tmp/demo.sock &
fix run --allow-preliminary-commands -f examples/echo_client.fix /tmp/demo.sock "hello, uds"
```

## Yaynu broker/worker pattern

Yaynu's parent process is the broker; each Worker is a client. The broker binds a private `0600` socket, accepts a connection per Worker, and exchanges length-prefixed requests/responses:

```fix
// --- broker (parent) ---
let broker = *UdsListener::bind_with_mode(
    UdsPath::parse("/run/yaynu/broker.sock"), 0o600
);
// Accept Workers with a bounded wait so the broker stays responsive.
loop_m((), |_|
    let maybe = *broker.accept_timeout(1000); // None every 1s if idle
    match maybe {
        none()    => continue_m $ (),          // tick: check shutdown flags, retry
        some(w)   => (
            let (req, _) = *Framing::read_message(16 * 1024 * 1024, w);
            let resp = *handle_request(req);    // your dispatch
            Framing::write_message(resp, w);;
            UdsStream::close(w).lift;;
            continue_m $ ()
        )
    }
);

// --- worker (child) ---
let conn = *UdsStream::connect(UdsPath::parse("/run/yaynu/broker.sock"));
let conn = *Framing::write_message(encode_request(job), conn);
let (resp, _) = *Framing::read_message(16 * 1024 * 1024, conn);
```

`bind_with_mode(path, 0o600)` gives the broker a socket only its own UID can reach, and `close` unlinks the file, so restarts never trip over a stale socket (and `bind` also unlinks a leftover socket file pre-emptively).

## Addressing: filesystem vs abstract

`UdsPath::parse` classifies by the first character:

| Input | Variant | Notes |
| --- | --- | --- |
| `/run/yaynu/broker.sock` | `filesystem` | a socket file is created; subject to filesystem permissions; `close` unlinks it |
| `@yaynu-broker` | `abstract` | Linux abstract namespace; the `@` is the sigil; **no filesystem entry, nothing to clean up** |

`to_string` is the exact inverse (`parse(s).to_string == s`).

**Abstract namespace is Linux-only.** `parse` / `to_string` handle `@`-paths on every platform so portable code compiles everywhere, but a `bind`/`connect` to an abstract path on macOS fails at the syscall. The test suite and examples self-skip the abstract case off Linux. Abstract sockets ignore the `bind_with_mode` mode argument (they have no filesystem permissions) and need no cleanup (they vanish when the last reference closes).

## Filesystem permissions

`bind_with_mode(path, mode)` binds and then `chmod`s the socket file to `mode` (e.g. `0o600` owner-only, `0o660` owner+group). The mode is applied after the bind, so there is a brief window at the default umask before the `chmod` — fine for a fixed-location broker socket; if you need an atomic guarantee, bind inside a directory that is itself mode `0700`.

## Timeouts and half-close

- `UdsStream::set_read_timeout(ms)` / `set_write_timeout(ms)` set `SO_RCVTIMEO` / `SO_SNDTIMEO`; a blocked read/write past the window fails instead of hanging forever.
- `UdsListener::accept_timeout(ms)` returns `Some(stream)` on a connection, `None` on timeout (`0` polls without blocking). It uses `poll(2)` on the listening fd — `SO_RCVTIMEO` does **not** bound `accept` on the BSD/macOS family, so `poll` is the portable mechanism.
- `Framing::read_message_timeout(ms, max_size, stream)` returns `None` if a complete message does not arrive in time, `Some(payload)` otherwise.
- `shutdown_write` lets a peer signal "no more data" (its next read sees EOF) while the other direction stays open; `shutdown_read` is the mirror.

## Error reporting

Failing operations throw an `IOFail` whose message follows the convention `ipc: <op> (errno=<n>, <strerror>)`, e.g. `ipc: connect /run/x.sock (errno=2, No such file or directory)`. The `errno` is the raw libc value (single-threaded contract, as in tcp-fix).

A note on `sockaddr_un`: filesystem paths are capped at ~104–108 bytes (`sizeof sun_path`). An over-long path fails at construction with `ENAMETOOLONG` rather than being silently truncated.

## Testing

```sh
fix test --allow-preliminary-commands
```

Unit tests (path classification, framing codec) and local integration tests (loopback round-trip, disconnect-EOF, both timeouts, a 1 MB transfer, permission modes) run unconditionally. Two cases self-skip when unsupported: the abstract namespace (off Linux) and the `0000`-denied check (as root).

## Standalone-extraction plan

The library currently ships its modules under the shared `Yaynu` namespace (`Yaynu.Ipc.Path`, `Yaynu.Ipc.Stream`, `Yaynu.Ipc.Listener`, `Yaynu.Ipc.Framing`, `Yaynu.Ipc.Ffi`) to sit alongside its siblings `Yaynu.Tcp` (tcp-fix) and `Yaynu.Io` (io-fix). The only coupling to "Yaynu" is that namespace prefix; the public type and function names (`UdsPath`, `UdsStream`, `UdsListener`, the framing functions) carry no prefix. A future standalone release is therefore a mechanical rename of `Yaynu.Ipc` → `Ipc` (the `module` headers, the `import` lines, and the `fixproj.toml` file list) with no structural change.
