#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0

# Extend an Asterinas initramfs with the guest entry point for kernel-gate-bench.patch.
set -euo pipefail
base=$(realpath -- "${1:?expected base initramfs .cpio.gz}")
output=$(realpath -m -- "${2:?expected output initramfs .cpio.gz}")
if [[ "$base" == "$output" ]]; then
    echo "use a separate output path" >&2
    exit 1
fi

tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
mkdir "$tmp/root"
cd "$tmp/root"
gzip -dc "$base" | cpio -idm --quiet

cat > "$tmp/trigger.c" <<'C'
#define _GNU_SOURCE
#include <sys/syscall.h>
#include <unistd.h>

int main(void) {
    return syscall(SYS_fchdir, -4022) == 0 ? 0 : 1;
}
C
gcc -O2 -static "$tmp/trigger.c" -o gate_trigger

cat > gate_kernel.sh <<'GUEST'
#!/bin/sh
set -eu
control=/proc/dynamic_debug/control
for backend in atomic branch; do
    module=aster_core::syscall::chdir::gate_bench::$backend
    for action in +p -p; do
        printf 'module %s %s\n' "$module" "$action" > "$control"
        if [ "$action" = +p ]; then expected='=p'; else expected='=_'; fi
        awk -v module="$module" -v expected="$expected" '
            $3 == module { count++; if ($4 != expected) bad++ }
            END { if (count != 32 || bad) exit 1; print "GATE_SITES", module, count, expected }
        ' "$control"
    done
done
/gate_trigger
echo KERNEL_GATE_DONE
reboot -f
GUEST

chmod +x gate_kernel.sh
find . -print0 | cpio --quiet -o -0 -H newc | gzip -1 > "$output"
