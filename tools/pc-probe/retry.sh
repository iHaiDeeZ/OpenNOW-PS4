#!/usr/bin/env bash
# Retries the PC probe launch until NVIDIA stops answering "limited mode"
# (at most 6 tries, 10 minutes apart). Usage: retry.sh [index]
cd "${OPENNOW_PC_DIR:-$HOME/onow-pc}"
for i in 1 2 3 4 5 6; do
    out=$(timeout 420 ./build/pc-probe "${1:-5}" 2>&1 | grep -v '^  \[[0-9]')
    echo "=== try $i $(date +%H:%M)"
    echo "$out" | tail -25
    echo "$out" | grep -q 'limited mode' || exit 0
    sleep 600
done
