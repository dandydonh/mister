#!/usr/bin/env bash
# Build the host-side Z-machine test runner: host/zhost STORY [KEYS] [BLORB]
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p host/obj
for f in zmachine output screen unicode; do gcc -DHOST '-DAREG(n)=host_areg[(n)/4]' -std=gnu11 -O1 -g -Wno-unused -Wno-int-to-pointer-cast -Ifirmware -c firmware/$f.c -o host/obj/$f.o; done
gcc -DHOST -std=gnu11 -O1 -g -Wno-unused -c host/host_platform.c -o host/obj/host_platform.o
gcc -o host/zhost host/obj/*.o
echo built host/zhost
