#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
p="${RISCV_PREFIX:-$HOME/.local/opt/zork-tools/usr/bin/riscv64-unknown-elf-}"
export PATH="$(dirname "$p"):$PATH"
mkdir -p build
# PERF: the interpreter core (zmachine.c, output.c, screen.c) is built -Os (override with HOT_OPT/HOT_OPT2; -O2 overflows the 64K RAM, -O1 made the play path slower);
# fastcopy.c (hash + bulk copies) is built -O1 because gcc -Os turns the shift-add hash back into a soft mul;
# everything else (unicode tables, storage, ps2, platform) stays -Os to fit the firmware RAM.
HOT_OPT="${HOT_OPT:--Os}"
COMMON="${EXTRA_CFLAGS:-} -march=rv32im -mabi=ilp32 -ffreestanding -fno-builtin -ffunction-sections -fdata-sections -Wall -Wextra -Wno-misleading-indentation -nostdlib"
objs=""
for f in start.S fastcopy.c zmachine.c output.c unicode.c ps2.c screen.c storage.c platform.c gfx.c; do
  case $f in fastcopy.c) opt=-O1;; zmachine.c) opt=$HOT_OPT;; output.c|screen.c) opt=${HOT_OPT2:-$HOT_OPT};; *) opt=-Os;; esac
  o=build/${f%.*}.o
  "${p}gcc" $COMMON $opt -c firmware/$f -o $o
  objs="$objs $o"
done
"${p}gcc" $COMMON -Wl,--gc-sections,-Map=build/zork.map -T firmware/link.ld $objs -lgcc -o build/zork.elf
"${p}objcopy" -O binary build/zork.elf build/zork.bin
"${p}size" build/zork.elf
python3 - <<'PY'
from pathlib import Path
b=Path('build/zork.bin').read_bytes()
assert len(b)<=131072
b=b.ljust(131072,b'\0')
for l in range(4):
    Path(f'rtl/fw{l}.hex').write_text(''.join(f'{b[i+l]:02x}\n' for i in range(0,len(b),4)))
PY
