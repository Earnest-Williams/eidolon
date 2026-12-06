#!/bin/sh
set -eu

if [ "$#" -lt 1 ] || [ "$#" -gt 2 ]; then
    echo 'usage: build_elf_admit.sh OUTPUT [EIDOLON_ABI_ROOT]' >&2
    exit 2
fi

tools_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
abi_root=${2:-"$tools_dir/.."}
mkdir -p -- "$(dirname -- "$1")"
"${HOST_CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror \
    -D_POSIX_C_SOURCE=200809L -DEIDOLON_GUEST_NATIVE=1 \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -I"$abi_root/guest" "$tools_dir/elf_admit.c" "$abi_root/guest/runtime.c" \
    -o "$1"
