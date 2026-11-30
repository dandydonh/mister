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

1. Copy the pre-compiled `Zork.rbf` from this repo (also attached to the Releases page) to your MiSTer SD card, for example in `_Other`. You can also build it yourself as above.
2. Put story files (`.z3`, `.z5`, `.dat`) in `games/zork` on the SD card.
3. Start the core and choose **Load Story** in the OSD.

The core expects a MiSTer with an SDRAM module; the story is held in SDRAM (256 KB maximum).

## Stories

Two freely distributable stories are included in `stories/` so you can try the core right away. Copy them to `games/zork` on the SD card:

- `madman.z3` - **Madman** (V3). Original VIC-20 BASIC game by Ove Friman; Inform 6 port by Fredrik Ramsberg.
- `mars2049ad.z5` - **Mars, 2049 AD** (V5), by Fredrik Ramsberg.

They are included unchanged and are **not** covered by this project's license. Each keeps its own copyright and distribution terms. Mars, 2049 AD states that it can be distributed freely in unaltered form as long as no profit is involved. Keep the credits embedded in the story files (see `ABOUT` in Madman and `HELP` in Mars) when redistributing.

SHA-256:

```
91a2fd7014af18f722dae224b7f53309dd5a71db608b052f7b82a56b5bf42cb1  madman.z3
43b525723ce8721bc58d5c2f160d60d6e277833770fa354a652f7faef9e1658d  mars2049ad.z5
```

Other Z-machine stories (`.z3`, `.z5`, `.dat`) work too; add your own.

## Simulation

`sim/` holds the Verilog testbenches and models used to check the SoC, video and save logic with Icarus Verilog.
