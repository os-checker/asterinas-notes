#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
base=$(realpath "${1:?base initramfs}")
out=$(realpath -m "${2:?output initramfs}")
[[ $base != "$out" ]]
src=$(realpath "$(dirname "$0")/switch.c")
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
gzip -dc "$base" | cpio -idm --quiet
gcc -O2 -static -Wall -Wextra -Werror "$src" -o switch
gcc -O2 -static /asterinas/test/initramfs/src/regression/fs/procfs/dynamic_debug.c -o ddtest
cat > switch.sh <<'GUEST'
#!/bin/sh
set -eu
/ddtest
/switch
echo SWITCH_DONE
reboot -f
GUEST
chmod +x switch.sh
find . -print0 | cpio --quiet -o -0 -H newc | gzip -1 > "$out"
