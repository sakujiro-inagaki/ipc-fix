#!/bin/sh
# Compile the C shim for ipc-fix.
#
# Invoked via fixproj.toml's `preliminary_commands`. Like tcp-fix, this
# library depends only on libc, so there is no pkg-config step and
# nothing is echoed through the `fix.ld_flags=` channel — libc is linked
# by default.
#
# The output object path (build/ipc_shim.o) must match `[build] objects`
# in fixproj.toml.
set -eu

CC="${CC:-cc}"

# Hook for platform-specific flags. Linux and macOS currently need
# nothing beyond libc.
#
# case "$(uname -s)" in
#     Linux)  EXTRA_FLAGS="" ;;
#     Darwin) EXTRA_FLAGS="" ;;
#     *)      EXTRA_FLAGS="" ;;
# esac

mkdir -p build

# shellcheck disable=SC2086
$CC -Wall -Wextra -Werror -O2 -fPIC \
    -c -o build/ipc_shim.o c_src/ipc_shim.c
