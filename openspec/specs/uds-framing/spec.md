# uds-framing Specification

## Purpose

Provide an optional length-prefixed message framing layer over a `UdsStream`,
including write, size-guarded read, and timed read operations.

## Requirements

### Requirement: Length-prefixed message format

`Yaynu.Ipc.Framing` SHALL define a message wire format consisting of a 4-byte
big-endian unsigned length prefix followed by exactly that many payload bytes. The
length SHALL range from `0` to `2^31 - 1`. A zero-length payload (a 4-byte zero
prefix with no body) SHALL be a valid, well-formed message. The payload SHALL be
treated as opaque bytes (text or binary). Framing is an OPTIONAL wrapper; callers
MAY write to the stream directly instead.

#### Scenario: Encode prepends a 4-byte big-endian length

- **WHEN** a 5-byte payload `"hello"` is framed
- **THEN** the bytes on the wire are `00 00 00 05` followed by `hello`

#### Scenario: Empty payload is a valid frame

- **WHEN** a zero-length payload is framed
- **THEN** the bytes on the wire are exactly `00 00 00 00` with no body, and the
  receiver decodes it back to an empty array

### Requirement: Write a framed message

`Framing::write_message` SHALL write the length prefix and payload to a
`UdsStream` and return the stream for chaining. The header and body MAY be written
with a flush so the message is delivered promptly.

#### Scenario: write_message then read_message round-trips

- **WHEN** one side `write_message(payload)` and the peer `read_message(max)`
- **THEN** the peer receives a byte array equal to `payload`

### Requirement: Read a framed message with a size guard

`Framing::read_message` SHALL read the 4-byte length prefix, reject any length
greater than the supplied `max_size` with an `IOFail` (DoS guard against a hostile
or corrupt length field), then read exactly that many payload bytes and return
them together with the stream. A short read (peer closed mid-message) SHALL surface
as an `IOFail`.

#### Scenario: Oversized length is rejected before reading the body

- **WHEN** the incoming length prefix exceeds `max_size`
- **THEN** `read_message` fails with an error and does NOT attempt to read the
  declared body

#### Scenario: Large message within the limit round-trips

- **WHEN** a 1 MB payload is sent and `read_message` is called with `max_size`
  ≥ 1 MB
- **THEN** the full 1 MB is received without loss

#### Scenario: Truncated stream surfaces an error

- **WHEN** the peer closes the connection after sending a partial body
- **THEN** `read_message` returns `IOFail` rather than a short payload

### Requirement: Read a framed message with a timeout

`Framing::read_message_timeout` SHALL apply a millisecond read timeout and return
`None` when the timeout elapses before a complete message arrives, `Some(payload)`
on success, and `IOFail` on a genuine error or oversized length. It SHALL accept
the same `max_size` guard as `read_message`.

#### Scenario: Timeout with no data yields None

- **WHEN** `read_message_timeout(50, max, stream)` is called and the peer sends
  nothing
- **THEN** the result is `None`

#### Scenario: Message arriving in time yields Some

- **WHEN** `read_message_timeout(1000, max, stream)` is called and a complete
  message arrives within the window
- **THEN** the result is `Some(payload)`
