# uds-path Specification

## Purpose

Provide a `UdsPath` type that represents a Unix Domain Socket endpoint in either
the filesystem or Linux abstract namespace, with total parsing, stable string
rendering, and wire encoding suitable for building a `sockaddr_un`.

## Requirements

### Requirement: UdsPath address representation

The library SHALL provide a `UdsPath` type representing a Unix Domain Socket
endpoint as one of two variants: `filesystem` (a path at which a socket file is
created) or `abstract` (a Linux abstract-namespace name, which does not touch the
filesystem). The type SHALL be a boxed union so it can be embedded in `UdsStream`
and `UdsListener` without copy concerns.

#### Scenario: Filesystem variant carries a path

- **WHEN** a `UdsPath` is constructed as `filesystem("/run/yaynu/broker.sock")`
- **THEN** `to_string` returns `/run/yaynu/broker.sock`

#### Scenario: Abstract variant carries a name

- **WHEN** a `UdsPath` is constructed as `abstract("yaynu-broker")`
- **THEN** `to_string` returns `@yaynu-broker` (the `@` sigil marks the abstract
  namespace)

### Requirement: UdsPath parsing auto-detects the namespace

`UdsPath::parse` SHALL classify a string by its first character: a leading `@`
selects the abstract namespace (with the `@` stripped from the stored name); any
other string is treated as a filesystem path. `parse` SHALL be a total pure
function (no I/O, no failure).

#### Scenario: At-prefixed string parses as abstract

- **WHEN** `UdsPath::parse("@yaynu-broker")` is evaluated
- **THEN** the result is the `abstract` variant holding `"yaynu-broker"`

#### Scenario: Plain path parses as filesystem

- **WHEN** `UdsPath::parse("/run/yaynu/broker.sock")` is evaluated
- **THEN** the result is the `filesystem` variant holding `"/run/yaynu/broker.sock"`

#### Scenario: parse and to_string round-trip

- **WHEN** any string `s` is passed through `UdsPath::parse` and then `to_string`
- **THEN** the output equals the original `s` for both `@`-prefixed and plain
  inputs

### Requirement: Wire encoding distinguishes the two namespaces

The library SHALL encode a `UdsPath` into the byte form the C shim uses to build a
`sockaddr_un`. An abstract name MUST be encoded with a single leading NUL byte
before the name bytes (the kernel convention for abstract sockets), and a
filesystem path MUST be encoded as its plain path bytes. The byte length MUST be
passed explicitly so a leading NUL is preserved rather than truncating the address.

#### Scenario: Abstract name encoded with a leading NUL

- **WHEN** the `abstract("yaynu-broker")` variant is encoded for binding
- **THEN** the resulting `sun_path` begins with a NUL byte followed by the name
  bytes, and the address length covers exactly that span (not NUL-terminated)

#### Scenario: Filesystem path encoded as a C string

- **WHEN** the `filesystem("/run/yaynu/broker.sock")` variant is encoded for
  binding
- **THEN** the resulting `sun_path` holds the path bytes with no leading NUL
