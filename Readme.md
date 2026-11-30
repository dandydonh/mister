# MiSTer Z-machine core

A MiSTer FPGA core that plays Infocom-style Z-machine stories (versions 3 and 5). It is a PicoRV32 soft CPU running a C Z-machine interpreter, with 80x32 text output over HDMI. Saves go to `saves/Zork/` on the SD card.

## Build

Requirements: Quartus Prime Lite 17.0 (Cyclone V support), Linux or Windows.

```
quartus_sh --flow compile Zork
```

The bitstream is written to `output_files/Zork.rbf` (a full compile takes about 10 minutes).

The interpreter firmware is already built into `rtl/fw0.hex` .. `rtl/fw3.hex`, so the firmware does not need to be rebuilt to compile. To change it, edit `firmware/`, run `firmware/build.sh` (needs a `riscv64-unknown-elf` GCC; set `RISCV_PREFIX` if it is not on the default path), delete the `db` and `incremental_db` directories, and compile again. Quartus does not notice changed `.hex` files otherwise.

## Install

1. Copy `Zork.rbf` to your MiSTer SD card (for example in `_Other`).
2. Put story files (`.z3`, `.z5`, `.dat`) in `games/zork` on the SD card.
3. Start the core and choose **Load Story** in the OSD.

The core expects a MiSTer with an SDRAM module; the story is held in SDRAM (256 KB maximum).

## Stories

No stories are included. Two freely distributable ones to try:

- **Madman** (V3): https://github.com/fredrikr/madman
- **Mars, 2049 AD** (V5): https://fredrikr.itch.io/mars2049ad

Each keeps its own license and distribution terms; check them at the links above.

## Simulation

`sim/` holds the Verilog testbenches and models used to check the SoC, video and save logic with Icarus Verilog.
