# uds-stream Specification

## Purpose

Provide a `UdsStream` that connects to a listening `UdsPath`, wraps the connected
fd in an `IOHandle`, implements the `ByteStream` trait, and supports half-close,
read/write timeouts, and raw fd extraction.

## Requirements

### Requirement: Connect to a listening UdsPath

`UdsStream::connect` SHALL create an `AF_UNIX` / `SOCK_STREAM` socket, connect it
to the given `UdsPath`, wrap the connected fd in an `IOHandle` via `fdopen`, and
return a `UdsStream`. On any failure before the fd is handed to `fdopen`, the
partial fd SHALL be closed to avoid leaks. The peer path SHALL be recorded for
informational use.

#### Scenario: Connect to a live filesystem listener

- **WHEN** a server is listening on `filesystem("/tmp/test.sock")` and a client
  calls `UdsStream::connect(filesystem("/tmp/test.sock"))`
- **THEN** a connected `UdsStream` is returned

#### Scenario: Connect to a missing path fails cleanly

- **WHEN** `UdsStream::connect` targets a path with no listener
- **THEN** the call returns `IOFail` with an errno-bearing message and leaks no
  file descriptor

### Requirement: UdsStream wraps an IOHandle

`UdsStream` SHALL embed an `IOHandle` (created by `fdopen` on the connected
socket) and expose it via `get_handle`, so the full `Std::IO` byte API
(`read_line`, `read_bytes`, `read_n_bytes`, `write_bytes`, `flush`, `is_eof`,
`close_file`) works against the connection. The `IOHandle`'s destructor (`fclose`)
SHALL own the fd; any separately retained raw fd is a non-owning copy used only
for `as_raw_fd`, `shutdown`, and `setsockopt`.

#### Scenario: Std::IO works through get_handle

- **WHEN** a caller obtains `get_handle(stream)` and uses `Std::IO::write_bytes`
- **THEN** the bytes are sent over the UDS connection

### Requirement: UdsStream implements the ByteStream trait

`UdsStream` SHALL be an instance of the io-fix `Yaynu.Io.ByteStream` trait,
delegating `read_up_to`, `write_bytes`, `flush`, and `close` to its embedded
`IOHandle`. This lets protocol code written against `ByteStream` target a UDS
connection unchanged.

#### Scenario: Generic ByteStream code drives a UdsStream

- **WHEN** code calls `ByteStream::write_bytes(payload, stream)` followed by
  `ByteStream::read_up_to(n, peer_stream)`
- **THEN** the payload bytes are delivered, matching the behavior of the same calls
  against a bare `IOHandle`

#### Scenario: ByteStream close releases the handle

- **WHEN** `ByteStream::close(stream)` is called
- **THEN** the underlying `IOHandle` is closed (its fd released via `fclose`)

### Requirement: Half-close (one-directional shutdown)

`UdsStream::shutdown_read` and `UdsStream::shutdown_write` SHALL invoke
`shutdown(2)` with `SHUT_RD` / `SHUT_WR` respectively on the connection, so a peer
can be told that no further reads or writes will occur while the other direction
stays open. Each SHALL return the same stream on success for fluent chaining.

#### Scenario: shutdown_write signals EOF to the peer

- **WHEN** one side calls `shutdown_write` after sending its last bytes
- **THEN** the peer's next read observes EOF (an empty read) once buffered data is
  drained

### Requirement: Read and write timeouts

`UdsStream::set_read_timeout` and `UdsStream::set_write_timeout` SHALL set
`SO_RCVTIMEO` / `SO_SNDTIMEO` on the socket from a millisecond value, returning the
same stream on success. A subsequent blocking read that exceeds the timeout SHALL
fail rather than block forever.

#### Scenario: Read timeout bounds a blocking read

- **WHEN** `set_read_timeout(100, stream)` is set and the peer sends nothing
- **THEN** a blocking read on `stream` fails (timeout) instead of blocking
  indefinitely

### Requirement: Raw fd extraction

`UdsStream::as_raw_fd` SHALL return the underlying socket file descriptor as an
`I32` so other libraries can perform `ioctl`/`setsockopt`/`getsockopt` on it. The
returned fd SHALL remain owned by the stream's `IOHandle`; callers MUST NOT close
it.

#### Scenario: as_raw_fd exposes the connection fd

- **WHEN** `as_raw_fd(stream)` is called on a connected stream
- **THEN** it returns a non-negative file descriptor referring to the live
  connection
