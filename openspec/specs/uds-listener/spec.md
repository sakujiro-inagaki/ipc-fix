# uds-listener Specification

## Purpose

Provide a `UdsListener` that binds and listens on a `UdsPath`, accepts incoming
connections (blocking or with a timeout), manages stale and abstract sockets
correctly, and supports introspection and clean teardown.

## Requirements

### Requirement: Bind and listen on a UdsPath

`UdsListener::bind` SHALL create an `AF_UNIX` / `SOCK_STREAM` socket, bind it to
the given `UdsPath`, and begin listening. For a `filesystem` path, if a socket
file already exists at that path it SHALL be unlinked before binding (so a stale
socket from a prior crash does not cause `EADDRINUSE`). The returned `UdsListener`
SHALL retain the raw listening fd and the bound `UdsPath`.

#### Scenario: Bind to a fresh filesystem path

- **WHEN** `UdsListener::bind(filesystem("/tmp/test.sock"))` is called and no file
  exists there
- **THEN** a socket file is created at `/tmp/test.sock` and the listener accepts
  connections

#### Scenario: Stale socket file is replaced

- **WHEN** `UdsListener::bind` targets a filesystem path where a leftover socket
  file already exists
- **THEN** the stale file is unlinked first and the bind succeeds

#### Scenario: Bind to an abstract name (Linux)

- **WHEN** `UdsListener::bind(abstract("yaynu-test"))` is called on Linux
- **THEN** the listener binds in the abstract namespace and no filesystem entry is
  created

### Requirement: Bind with an explicit permission mode

`UdsListener::bind_with_mode` SHALL bind as `bind` does and, for a `filesystem`
path, additionally `chmod` the created socket file to the supplied mode. For an
`abstract` path the mode SHALL be ignored (abstract sockets have no filesystem
permissions).

#### Scenario: Socket file is chmod-ed to the requested mode

- **WHEN** `bind_with_mode(filesystem("/tmp/test.sock"), 0o600)` is called
- **THEN** the created socket file has permission bits `0600`

#### Scenario: Mode is ignored for abstract sockets

- **WHEN** `bind_with_mode(abstract("yaynu-test"), 0o600)` is called on Linux
- **THEN** the bind succeeds and the mode argument has no effect

### Requirement: Accept connections

`UdsListener::accept` SHALL block until a client connects and return a connected
`UdsStream` whose `IOHandle` owns the accepted fd. Errors from `accept(2)` SHALL
surface as an `IOFail` with a descriptive message including the libc errno.

#### Scenario: Accept yields a usable stream

- **WHEN** a client connects and the server calls `accept`
- **THEN** `accept` returns a `UdsStream` over which bytes written by the client
  can be read

### Requirement: Accept with timeout

`UdsListener::accept_timeout` SHALL wait at most the given number of milliseconds
for a connection. It SHALL return `Some(stream)` if a client connects within the
window, `None` if the window elapses with no connection, and `IOFail` on a genuine
error. A timeout of `0` SHALL poll without blocking.

#### Scenario: Connection arrives within the window

- **WHEN** `accept_timeout(1000, listener)` is called and a client connects within
  1 second
- **THEN** the result is `Some(stream)`

#### Scenario: Window elapses with no connection

- **WHEN** `accept_timeout(50, listener)` is called and no client connects
- **THEN** the result is `None` (not an error)

### Requirement: Listener introspection and close

`UdsListener` SHALL expose `local_path` (the bound `UdsPath`) and `as_raw_fd` (the
listening fd). `UdsListener::close` SHALL close the listening fd and, for a
`filesystem` path, unlink the socket file; for an `abstract` path it SHALL only
close the fd.

#### Scenario: Close unlinks the filesystem socket

- **WHEN** a listener bound to `filesystem("/tmp/test.sock")` is closed
- **THEN** the fd is closed and the socket file no longer exists on disk

#### Scenario: local_path returns the bound path

- **WHEN** `local_path` is called on a listener bound to `abstract("yaynu-test")`
- **THEN** it returns the `abstract("yaynu-test")` value
