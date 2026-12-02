# MiSTer Z-machine core

A MiSTer FPGA core that plays Infocom-style Z-machine stories (versions 1 to 6, including the pictures, mouse and menus of Infocom's V6 games; V1 and V2 are implemented but untested). It is a PicoRV32 soft CPU running a C Z-machine interpreter, with 80x32 text output over HDMI (green phosphor, Unicode text) and an optional 320x200 picture layer. Saves go to `saves/Zork/` on the SD card.

## Build

Requirements: Quartus Prime Lite 17.0 (Cyclone V support), Linux or Windows.

```
quartus_sh --flow compile Zork
```

The bitstream is written to `output_files/Zork.rbf` (a full compile takes about 10 minutes).

The interpreter firmware is already built into `rtl/fw0.hex` .. `rtl/fw3.hex`, so the firmware does not need to be rebuilt to compile. To change it, edit `firmware/`, run `firmware/build.sh` (needs a `riscv64-unknown-elf` GCC; set `RISCV_PREFIX` if it is not on the default path), delete the `db` and `incremental_db` directories, and compile again. Quartus does not notice changed `.hex` files otherwise.

## Install

1. Copy the pre-compiled `Zork.rbf` from this repo (also attached to the Releases page) to your MiSTer SD card, for example in `_Other`. You can also build it yourself as above.
2. Copy `boot3.rom` (also in this repo and attached to the release) to `games/Zork` on the SD card, next to your stories. It is the HDMI font file (see Unicode below); the core loads it by itself when it starts.
3. Put story files (`.z3`, `.z4`, `.z5`, `.z6`, `.dat`) in `games/zork` on the SD card.
4. Start the core and choose **Load Story** in the OSD.

The core expects a MiSTer with an SDRAM module; the story is held in SDRAM (512 KB maximum).

## Version 6 and pictures

V6 stories (for example Zork Zero) use windows, margins, scrolling regions and pictures. The core implements the V6 window model in screen units of 1280 x 800 (a text cell is 16 x 25 units, one unit is a quarter of a picture pixel), so a game's pixel offsets, margins and picture sizes work as on a pixel display. Pictures come from a Blorb picture file (PNG pictures with the Infocom "adaptive palette" list) and are decoded by the firmware into a 320 x 200 picture layer that is shown behind the text at 4x width and 3.5x height. Text keeps its green phosphor colour; text over a picture is drawn dark where the cell is reverse video.

To play a V6 story with pictures, load the picture file first and the story last (loading the story restarts the game):

- In the OSD, choose **Load Pictures** and pick the `.blb` file, then **Load Story** and pick the `.z6` file, or
- use a MiSTer launcher (`.mgl`) such as the one below, saved next to the core in `_Other` (use absolute paths; a relative path is resolved against the core's `games` folder):

```
<mistergamedescription>
  <rbf>_Other/Zork</rbf>
  <file delay="2" type="f" index="2" path="/media/fat/games/Zork/zork0.blb"/>
  <file delay="2" type="f" index="0" path="/media/fat/games/Zork/zork0.z6"/>
</mistergamedescription>
```

A V6 story without a picture file runs as a text game. Saving, restoring and undo (up to 8 levels) work as in the other versions.

Other V6 behaviour:

- **[MORE]**: when the main window has printed a screenful of lines since the last input, the core shows `[MORE]` at the window's left edge and waits for a key, as other interpreters do.
- **Font 3** (character graphics): box-drawing, block and arrow characters are drawn from the font file, and the lowercase codes are Anglian runes (Z-spec 16.1), so Journey's borders work and runes are ready for stories that print them. The rune glyphs need the current `boot3.rom`.
- **Menus**: stories that use `make_menu` (Journey) get a menu bar opened with **F10** or the right mouse button; navigate with the arrow keys, Enter and Esc, or the mouse.
- **Formatted text**: `print_form` and the width form of `output_stream 3` are implemented (Arthur needs both).

### Stories that need a Blorb

The Infocom V6 stories on the Mac or DOS disk images keep their pictures in files this core cannot read, so use the picture Blorb from the [IF Archive](https://www.ifarchive.org/if-archive/infocom/media/blorb/) (`Shogun.blb`, `Journey.blb`, `Arthur.blb`, `ZorkZero.blb`, ...) instead. The core does not check that the Blorb release matches the story, but pictures only line up when the picture numbers match; Shogun release 322, Journey release 26 and Arthur release 74 are known to work with the archive Blorbs (Arthur release 54 lays its screen out differently and is not supported).

- The story file inside a disk image is the Z-code itself: rename it `.z6` (for example `SHOGUN.ZIP` on the DOS disk is not a zip but the story file). Mac StuffIt archives (`.sit`) can be unpacked with `unar`; the story is `STORY.DATA`.
- Use a launcher like the one above, with the Blorb at index 2 and the story at index 0.
- Shogun's start menu: a letter only moves the highlight, press Enter to confirm. Arthur asks "restore a saved position?" first (press N).

## Mouse

V6 stories that use the mouse (for example the compass in Zork Zero) work with a USB mouse. The core draws an arrow pointer over the display, clamped to the screen, and passes the left button and click position to the game. Mouse input is only enabled for V6 stories. The right button opens the menu in stories that have one (otherwise it is a single click), and a second left click within half a second and a few pixels is reported as a double-click for stories that list it as a terminating character.

## Sound

The core has audio output (HDMI and analog) with a square-wave beeper and a PCM sample player that streams from SDRAM.

- Stories use the Z-machine `sound_effect` opcode. V3 bleeps and V5 repeat counts, volume and the finished-routine are handled by the interpreter.
- Sound samples come from the `Snd ` resources of a Blorb file. Load the `.blb` with **Load Pictures** before the story, or from a `.mgl` as above (the Blorb is index 2, loaded first). Mono 8-bit and 16-bit AIFF samples are supported; Ogg and MOD sounds are not. Blorb `Loop` chunks set the repeat counts for V3 and V4 stories.
- Check the Blorb release against the story: the sound numbers only match the release the Blorb was made for (for example, Lurking Horror release 221 with its `.blb`).
- Test hotkeys: **Ctrl+Shift+S** plays the next sound in the Blorb (sounds 3 to 18, once each), **Ctrl+Shift+X** stops it.

## Title bar

V3 stories have their own status line. V4 and V5 stories do not, so the core reserves row 0 for an inverse-video title bar and tells the game it has 31 rows. The title comes from a built-in table of story serial numbers (Infocom and several other known stories), then from the story's opening banner, and finally falls back to "Release N / Serial S". Stories that draw their own status line (Mars, for example) show it below the title bar. V6 stories use all rows.

## Unicode

The HDMI display shows ASCII, Latin-1 (accented letters), oe/OE, curly quotes, en/em dashes, ellipsis, bullet and the euro sign from a font built into the core. Everything else a story prints with `print_unicode` or the Z-machine Unicode table comes from the font file `boot3.rom`: about 3,000 more glyphs (Latin Extended, Greek, Cyrillic, symbols, arrows, math, box drawing, Runic and more). The firmware loads glyphs from the file into a 1024-slot glyph cache on demand and frees slots that are no longer on screen. The font file is loaded into SDRAM at start-up (it can also be loaded with **Load Font** in the OSD). Without it the core still works and the extra characters show as `?`.

Not supported: Arabic and Hebrew (shaping, right-to-left), CJK and other double-width characters, and combining marks.

The glyphs are rendered from DejaVu Sans Mono (Bitstream Vera and DejaVu license, https://dejavu-fonts.github.io/License.html) at 16x22 pixels. Copyright (c) Bitstream, Inc. and Tavmjong Bah. The font file is a derivative of that font and is distributed under the same license terms.

The Runic glyphs (U+16A0 to U+16F0, used by font 3) are rendered from GNU FreeFont FreeMono (GPL version 3 or later with the font exception, https://www.gnu.org/software/freefont/).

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

## Compatibility

The core passes the Czech conformance suite (406 tests, 0 failures) and the Praxix tests for the Z-machine 1.1 standard (standard revision 1.1 is reported to games), and Strict Z (object 0 and other invalid operands are tolerated rather than fatal). Not implemented: the draft 1.2 `@gestalt` opcode, transcript and command-file streams (streams 2 and 4 print a notice), input stream 1, colours (the display is green phosphor; `set_colour` and `set_true_colour` are accepted and ignored), and save/restore to an auxiliary table.

## Host test runner

`host/` builds the interpreter firmware as a normal PC program, so opcodes and V6 window logic can be tested in seconds without a bitstream build:

```
host/build.sh
host/zhost STORY [KEYS] [BLORB]
```

`KEYS` is the text to type (`\n` is Enter, `\xHH` a byte); when it runs out the 80x32 text layer is printed. The picture Blorb is optional and only supplies picture sizes (draw calls are logged). `ZSNAP=n` prints the screen after every n-th key prompt and `ZVERBOSE=1` logs picture and window calls. For example, `host/zhost czech.z5 '\n\n\n'` runs the Czech suite. The host build uses the same `firmware/` sources, so the result matches the hardware.

## Simulation

`sim/` holds the Verilog testbenches and models used to check the SoC, video and save logic with Icarus Verilog. `tb5.v` loads the font file and a story through the real loader and dumps the text and glyph-cache RAM. `tb7.v` also loads a picture file, can type keys, and writes a composite frame of text and pictures (`sim/frame_tb7.ppm`); `tb_gfx.v` renders a test pattern through the picture layer.
