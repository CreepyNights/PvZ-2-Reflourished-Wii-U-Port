#!/bin/sh
# Executed PowerPC instructions per kernel, native against recompiled (counts, not time).
# The cost of one frame is the difference between a run of 3 frames and one of 1.
T=${1:-build/test-ppc}
n() { qemu-ppc -one-insn-per-tb -d exec,nochain "$T" "$@" 2>&1 >/dev/null | grep -c '^Trace'; }
one() {
    a=$(($(n $1 n 3) - $(n $1 n 1))); b=$(($(n $1 r 3) - $(n $1 r 1)))
    awk -v k=$2 -v a=$a -v b=$b 'BEGIN { printf "%-11s native %9d  recompiled %9d  %.2fx\n", k, a, b, b / a }'
}
i=0
for k in k_entities k_sprites k_unpack k_hash64 k_calls k_edges; do one $i $k & i=$((i + 1)); [ $((i % 3)) = 0 ] && wait; done
wait
