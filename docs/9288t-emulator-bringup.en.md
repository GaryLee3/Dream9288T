# 9288T / Epson S1C33 emulator bring-up notes

This document summarizes the Dream9288T emulator bring-up from a clean CPU emulator to a practical 9288T firmware workbench that can load the original kernel/NAND image, render VRAM through a browser, exercise GDI drawing, and debug keyboard input.

## Inputs and goal

The target is the BBK 9288T, built around an Epson S1C33-family CPU. The goal was not a small bare-metal demo; the emulator had to run the original firmware far enough to initialize resources, draw the GUI, and accept keyboard input.

Local inputs used during the bring-up:

```text
C:\Workspace\retro_edict\9288T_kernel.bin
C:\Workspace\retro_edict\K9F2G08U0B-PCB0_20230524_215003.bin
C:\EPSON\GNU33
D:\Users\fanoble\Documents\bbk\epson\dt2
```

`9288T_kernel.bin` is used for fast direct-kernel runs. The Samsung NAND dump is used for boot-chain, FTL, FAT, and resource validation. The `dt2` source tree is a related BBK/Epson code base and is useful as a reference for FTL, FAT, GDI, and GUI flow.

## 1. CPU core first

The first milestone was a trustworthy S1C33 interpreter. Epson `GNU33` was used to build assembly cases, C ELF workloads, and oracle-style probes.

Important CPU areas:

- instruction decode, register banks, PSR flags;
- delayed branches and delayed calls;
- `EXT` prefixed immediates;
- compare/branch flag behavior;
- stack operations and bit-search instructions.

Recent fixes that mattered for the 9288T GUI path:

- `extended_simm6()` now treats an active `EXT` prefix as an unsigned immediate assembly path.
- The affected `push/pop` opcodes are single-register operations in this decoder path.
- `ld.w rd,rs` no longer changes PSR flags, which preserves compare flags across register moves in delay slots.
- Bit-search carry behavior now matches the observed firmware control flow.

Regression tests were added in `tests/test_main.cpp` for extended compare, `jrle`, delay-slot flag preservation, and keyboard P0 high-column interrupt behavior.

## 2. Memory map and low-power waits

The 9288T kernel touches SRAM, SDRAM, internal VRAM, LCDC, ITC, GPIO, timers, the NAND controller, and low-power registers. The emulator was extended incrementally:

- SRAM / SDRAM / VRAM decoding;
- LCDC framebuffer export;
- basic interrupt flag/enable behavior;
- low-RAM helper and HALT/HALT2 handling;
- GPIO/K5/P0 input sampling for keyboard matrix and pen/touch experiments.

The firmware naturally enters `PowerIdle` and HALT/HALT2 paths. During bring-up, the CLI gained options to compress wait loops, provide wake sources, and record the PC/cycle/window-message state around key GUI transitions. A HALT state is therefore not automatically a CPU fault; it is often the firmware waiting for a real wakeup source.

## 3. NAND, OOB, ECC, and FTL

The full dump follows a Samsung NAND-style page plus OOB layout. The FTL code in `dt2\fsystem\ftl\ftl.c` was used as the behavioral reference.

Key conclusions:

- ECC must be modeled, not bypassed. Samsung 1-bit ECC verification passed for the dump.
- `NandEccReady` must reflect the ECC engine state. Returning ready just because a dump is mounted can hide real firmware timing assumptions.
- Resource loading is not a raw file offset problem. The firmware goes through FTL logical-to-physical mapping, then FAT directory/file logic, then a packed resource index.

## 4. Resource lookup and FAT

Resource `0x13d` led to a deeper investigation of the resource path. Two functions were reconstructed into C-like notes:

```text
tools\nand\analysis\resource_lookup_02152da4.c
tools\nand\analysis\fat_dir_scan_0215409a.c
```

`0x02152da4` is a packed 12-bit resource-index lookup with 512-byte pages and an 8-slot cache.

The later failure point around `0x0215409a` is FAT directory traversal/open logic. It handles 32-byte directory entries, `0x00` empty/end entries, `0xe5` deleted entries, `0x05` escaped first characters, and `0x0f` VFAT long-name entries.

The practical lesson is that a missing resource symptom must be debugged through all three layers: FTL mapping, FAT lookup, and resource index decoding.

## 5. VRAM browser preview

The 9288T framebuffer is observed around `0x003c0000`. GDI tests also showed that the active page can be at `0x003c2800`, so the preview must support changing the observed VRAM offset.

The browser preview now supports:

- 240 x 160 display;
- 2bpp / four grayscale levels;
- periodically refreshed BMP output;
- live status JS for PC, cycles, steps, halt/fault state, and unknown access count;
- reset button;
- `/key` and `/tap` HTTP endpoints for browser-side input.

Current URL:

```text
http://127.0.0.1:8765/vram_preview.html
```

Server script:

```text
tools\nand\vram_preview_server.py
```

The server prefers `build-codex\Release\c33emu.exe`, then falls back to local build outputs. It mounts the full NAND dump, while the default mode direct-loads the kernel for faster GUI iteration. `FULL_NAND_BOOT` can be enabled in the script when a full boot0-to-kernel path is needed.

## 6. GUI and GDI path

The black-screen and white-screen phases were split into low-level and high-level checks.

Low-level checks confirmed VRAM format, inverted colors, page offset, and LCD size. Related models were used as references:

- 9288T: 240 x 160, 2bpp;
- 9288M: 320 x 240, 2bpp;
- 9288S: 160 x 240, 2bpp, possibly mirrored or color-inverted;
- all observed VRAM bases are around `0x003c0000`.

High-level checks used firmware-side code injection to call GUI/GDI primitives directly. Blocks rendered first, then system font drawing succeeded, including Chinese text. This proved that the font resources and GDI pipeline were viable even when the natural main UI path was still blocked.

Later GUI message probing moved from forcing a compare result to calling the window procedure directly with the observed `hwnd` and `msg=0x00b1`, which keeps the intervention closer to the firmware's own GUI flow.

## 7. Keyboard matrix

The 9288T is a full-keyboard device. An early web keyboard layout reused an older key table, but the user identified it as likely belonging to the 9288M. The 9288T mapping is now based on the kernel's own table:

```text
runtime address: 0x021a86f9
shape: 8 x 8 active-low KeyMap
```

Important entries:

```text
8       -> R0:C6 -> 0x09
9       -> R1:C6 -> 0x0a
0       -> R2:C6 -> 0x0b
Catalog -> R0:C4 -> 0x3f
Power   -> R4:C7 -> 0x79
Right   -> R7:C7 -> 0x6a
```

The complete matrix is documented in:

```text
docs\keyboard_matrix_9288T.md
```

Keyboard diagnostics are intentionally low-volume. If `C33_KEY_DIAG_LOG` is set, the bus logs scan writes and firmware reads of the KeyMap range, capped at 512 lines per process.

## 8. SSD-safe logging

Full instruction TRACE is expensive and can produce excessive writes during long 48 MHz-equivalent runs. The current approach is:

- no high-frequency trace by default;
- gated logs at important addresses/events only;
- bounded keyboard diagnostics;
- BMP/status-file preview refreshed at a controlled interval;
- `--trace-tail` for the last few events instead of full trace dumps.

## Recommended run path

Build:

```powershell
cmake --build build-codex --config Release --target c33emu
```

Start the preview server:

```powershell
C:\Users\fanoble\.cache\codex-runtimes\codex-primary-runtime\dependencies\python\python.exe tools\nand\vram_preview_server.py
```

Open:

```text
http://127.0.0.1:8765/vram_preview.html
```

The default server path direct-loads the kernel and mounts the full NAND image. To boot from NAND page 0 instead, set:

```python
FULL_NAND_BOOT = True
```

inside `tools\nand\vram_preview_server.py`.

## Lessons learned

- Validate the CPU core before chasing firmware resources.
- A progress bar does not mean the GUI is fully ready; resources, FAT, window messages, GDI page selection, and input wakeups still matter.
- Successful GDI Chinese text drawing proves the font and primitive path, not necessarily the natural app event loop.
- Resource IDs must be traced through FTL, FAT, and the packed resource index.
- 9288T keyboard input must use the 9288T kernel table. 9288M/9288S layouts are references, not drop-in maps.
- Keep trace logging narrow and bounded.

## Suggested follow-up

- Model keyboard wakeup more faithfully through P0/K5 interrupt sources.
- Add an FTL logical-to-physical visualization tool.
- Expose `FULL_NAND_BOOT` as a command-line/server option.
- Make GUI/GDI probes runtime switches and keep them off for normal runs.
