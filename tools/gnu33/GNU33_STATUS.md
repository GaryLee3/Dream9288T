# GNU33 local status

Preferred local GNU33 package:

```text
C:\EPSON\GNU33
```

Older unsafe package kept for reference only:

```text
D:\Projects\9288T\epson\gnu33
```

Confirmed preferred-package tools:

```text
as.exe       GNU assembler 2.10.1, target c33-epson-elf
ld.exe
objdump.exe GNU objdump 2.10.1, rev 2.18 <2010/08/09>
gdb.exe     GNU gdb 5.1.1, Ver 4.1 <2010/08/24>
xgcc.exe
cygwin1.dll
```

Current x86 handoff shell result:

- `as.exe`, `ld.exe`, and `objdump.exe` from `C:\EPSON\GNU33` are usable for
  assembly encoding checks.
- `tools\gnu33\run_assembly_oracle.ps1 -Gnu33 C:\EPSON\GNU33` passed all 17
  generated oracle cases before the x86 handoff, all 19 generated oracle cases
  after adding `mac.w`, `mac.hw`, `divu.w`, and `div.w`, all 20 generated
  oracle cases after adding C33 ADV DP-relative load/store forms, and all 21
  generated oracle cases after adding C33 PE coprocessor forms. It then passed
  22 generated oracle cases after adding `repeat %rc`, `repeat imm4`, and
  `loop %rc,%ra`, and 23 generated oracle cases after adding GNU33-stable C33
  ADV class-1 EXT prefixes.
- After adding the CLI NAND boot loader and minimal C33L05 NAND/SDRAM bus
  model, and after extending the board bus with HSDMA, internal VRAM, LCDC,
  bus arbiter, and common C33L05 register mirrors, the then-current 23 GNU33
  assembly oracle cases still passed against `C:\EPSON\GNU33`.
- After correcting the NAND ECC line-parity byte counter to match the Samsung
  1-bit spare/OOB data in the real dump, the then-current 23 GNU33 assembly
  oracle cases still passed against `C:\EPSON\GNU33`.
- After correcting `sat.w`/`sat.uw` to use the PDF-defined PSR flag semantics,
  adding ADV EXT post-shift coverage for GNU33-stable class-4 shift forms,
  implementing `jpr %rb`, and adding latch/read/write support for advanced
  special registers (`LCO`, `LSA`, `LEA`, `SOR`, `IDIR`, `DBBR`, `USP`, `SSP`),
  the generated GNU33 assembly oracle now passes all 25 cases against
  `C:\EPSON\GNU33`.
- After adding the GNU33-stable immediate block loop forms (`loop %rc,imm4`
  and `loop imm4,imm4`, corresponding to the PDF two-operand block
  repeat/loop descriptions), the generated GNU33 assembly oracle now passes
  all 26 cases against `C:\EPSON\GNU33`.
- After confirming `jpr.d %rb` assembles to class-0 table index `0b01111`
  (`0x03c1` for `%r1`) and implementing its delayed `pc + rb` transfer, the
  generated GNU33 assembly oracle now passes all 27 cases against
  `C:\EPSON\GNU33`.
- After adding ADV EXT register-index and post-shift consumption for
  register-indirect memory load/store forms, the generated GNU33 assembly
  oracle now passes all 28 cases against `C:\EPSON\GNU33`.
- After adding GNU33-assembled coverage for class-4 shift/rotate/swap/mirror
  helper forms, the generated GNU33 assembly oracle now passes all 29 cases
  against `C:\EPSON\GNU33`.
- After adding GNU33 macro-expansion coverage for `xld` and `xb*` forms, the
  generated GNU33 assembly oracle now passes all 30 cases against
  `C:\EPSON\GNU33`.
- After adding GNU33 `xjp` sign32 macro-expansion coverage for two-EXT long
  jumps, the generated GNU33 assembly oracle now passes all 31 cases against
  `C:\EPSON\GNU33`.
- After adding dedicated GNU33 macro-expansion oracle cases for `xsub`, `xcmp`,
  `xand`, `xoor`, `xxor`, `xnot`, `xcall`, `xcall.d`, and linker-symbol
  `ald.*` advanced macros, the generated GNU33 assembly oracle now passes all
  35 cases against `C:\EPSON\GNU33`.
- After adding real-NAND-derived operand-form oracle cases for firmware-style
  `xadd`, `xsub`, `xand`, `xoor`, `xcmp`, negative `xcall`, negative
  `xcall.d`, and positive one-EXT `xcall.d` immediates, the generated GNU33
  assembly oracle now passes all 39 cases against `C:\EPSON\GNU33`.
- After adding real-NAND-derived large-offset `xld.*` register-relative
  load/store and `xbtst`/`xbclr`/`xbset`/`xbnot` register-relative bit-operation
  oracle cases, the generated GNU33 assembly oracle now passes all 41 cases
  against `C:\EPSON\GNU33`.
- After implementing class-1 16+ `rr`/`rl` rotate forms and accepting
  GNU33-objdump bit-operation aliases whose encoded bit index high bit is set,
  the generated GNU33 assembly oracle still passes all 41 cases against
  `C:\EPSON\GNU33`.
- After accepting the GNU33/PDF-compatible unused low-nibble aliases for
  `div0s`, `div0u`, `div1`, `div2s`, `div3s`, and `mac %rs`, the generated
  GNU33 assembly oracle still passes all 41 cases against `C:\EPSON\GNU33`;
  the opcode scanner no longer reports `div*` or `mac %r*` alias faults.
- After accepting stable GNU33 aliases for no-operand `macclr`, `ld.cf`, and
  `retm`, high-half `psrset`/`psrclr` encodings, and the remaining stable
  `0x3b**`/`0x3f**` ADV EXT alias encodings, the GNU33 stable-right-column
  opcode scanner reports `stable_faults=0`.
- `tools\gnu33\report_isa_coverage.ps1 -Gnu33 C:\EPSON\GNU33` now reports
  101/101 effective CPU mnemonics implemented and mnemonic-smoke-covered
  (100.0%), stable GNU33 opcode no-fault coverage with `stable_faults=0`, and
  7/7 GNU33 macro families covered. It also reports 6/6 firmware-derived macro
  operand-form samples covered.
- `tools\gnu33\run_c_elf_smoke.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe`
  now builds a freestanding C program with `xgcc.exe`, links an `elf32-c33`,
  runs it with `c33emu --load-elf --coverage`, and checks the program's RAM
  result words. The current smoke passes with 594 executed instructions, 18
  unique mnemonics, and 68 unique opcodes.
- `tools\gnu33\report_isa_coverage.ps1` includes that C ELF dynamic result
  when `tools\gnu33\stage\c_elf_smoke\smoke.state.json` exists; the current
  runtime mnemonic coverage is 18/101 (17.8%).
- `tools\gnu33\run_c_elf_workloads.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe`
  builds a larger CPU-only C ELF workload suite and validates deterministic
  outputs for fixed-point pi, CRC32, XTEA, and JPEG-style
  dezigzag/dequant/block-transform logic. The current workload passes 5 result
  checks with 41,503 executed instructions, 30/101 effective mnemonics (29.7%),
  and 372 unique opcodes.
- `tools\gnu33\run_elf_oracle.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe`
  now assembles and links the 41 generated GNU33 oracle cases as ELF files,
  loads each with `c33emu --load-elf --coverage`, and validates the expected
  CPU/RAM state. The current ELF oracle passes 41/41 cases with 441 executed
  instructions, 56/101 effective mnemonics (55.4%), and 246 unique opcodes.
- `tools\gnu33\run_elf_runtime_probe.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe`
  now links the rare-instruction runtime probes as GNU33 ELF files. Combined
  with the C ELF smoke, C ELF workload, and 41 GNU33 oracle ELFs, aggregate ELF
  dynamic coverage is now 101/101 effective mnemonics (100.0%), with 663 unique
  opcodes and 42,609 executed instructions across 45 ELF runs.
- `tools\gnu33\run_isa_runtime_probe.ps1` writes focused raw-ROM probes for
  rare dynamic instruction coverage, including trap round-trips for
  `brk`/`int`/`reti`. `tools\gnu33\run_runtime_coverage.ps1` aggregates those
  probes with the 41 oracle ROMs, the C ELF smoke, and the C ELF workload. The
  current aggregate runtime coverage is 101/101 effective mnemonics (100.0%),
  with 663 unique opcodes and 42,609 executed instructions from 45 sources.
- `gdb.exe --version` works, but this package starts the Tk GUI debugger rather
  than a useful stdout-oriented simulator. `tools\gnu33\run_gdb_gui_probe.ps1`
  now drives that GUI with a startup `c33 log` command file, parses the
  register/memory log, and compares stable cases against
  `<case>.expected_state.json`. The exploratory GUI GDB sweep has attempted all
  41 generated cases and exactly matches 17/41 (41.5%). The CTest smoke keeps
  the three fast/stable GUI cases: `alu_flags`, `memory_word_roundtrip`, and
  `call_ret_stack`. The script serializes runs with a named mutex and
  terminates the Cygwin/Tk child process after a complete log is captured.
  Several assembler-supported ADV forms, including `retm_interrupt_stack`,
  stop in GNU33 GUI sim with `Illegal instruction`; see `ISA_COVERAGE.md` for
  the exact/non-matching list.
- The older desktop GNU33 package can hang and fork repeatedly in this shell.
  Do not use it except in an isolated compatible environment.

Tool quirks captured in scripts:

- Use `as.exe`, not `as_org.exe`.
- Pass `-mc33-as-filter-ignore -mc33adv -mc33401` for generated cases.
- Do not put `.org 0xc00000` in generated assembly; link `.text` at
  `0x00c00000` instead.
- Link in a unique shallow subdirectory under `tools\gnu33\stage` so stale
  Cygwin file handles do not block later runs.
- Extract `.text` bytes from `objdump -s`; `objcopy -O binary` was unreliable.
- GNU33 relative branch/call immediates are halfword fields, so +6 bytes is
  written as `0x3`.

Local Epson PDF references:

```text
D:\Projects\9288T\epson\S1C33_gnu_application-E.pdf
D:\Projects\9288T\epson\S5U1C33001C_gnu33-E.pdf
D:\Projects\9288T\epson\C33L05_r10.pdf
D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin
C:\EPSON\GNU33\doc\S5U1C33001Cv410_E.pdf
```

C33L05 NAND boot notes from `C33L05_r10.pdf`:

- The hardware/bootstrap routine reads NAND boot data as 15 groups of 16 data
  bytes plus one checksum byte. Only 240 bytes are valid code. Loading the raw
  first 256 bytes directly into RAM incorrectly treats checksum bytes as C33
  instructions. The CLI keeps `--load-nand-raw-boot` as a diagnostic exact copy
  path for reproducing that failure mode; the verified boot path uses
  `--load-nand-boot-page`.
- The dump `K9F2G08U0B-PCB0_20230524_215003.bin` matches a 2048-byte data plus
  64-byte spare page layout, and page 0 checksum groups validate.
- The C33L05 HSDMA model now follows the PDF-described software trigger path:
  trigger setup registers at `0x40298..0x40299`, software trigger at
  `0x4029A`, channel registers at `0x48220..0x4825F`, and automatic
  `HSx_EN` clear when the transfer counter reaches zero.
- The NAND model now handles large-page raw 2048+64-byte addressing, command
  `0x50` spare/OOB reads, command `0x35` copyback-read confirm, basic
  program/erase status completion, and C33L05 ECC registers `0x300101..109`.
  The hardware CP bytes matched earlier, and the LP bytes now match the real
  Samsung 1-bit OOB layout when line parity uses the current byte count before
  incrementing it.
- `tools\nand\verify_samsung_1bit_ecc.ps1` now independently verifies the
  real dump's Samsung 1-bit ECC bytes in spare/OOB order. The full
  `K9F2G08U0B-PCB0_20230524_215003.bin` dump checks cleanly: 131,072 pages,
  1,048,576 ECC areas, `MismatchCount=0`.
- `tools\nand\run_boot0_boot1_smoke.ps1` verifies that boot0 loads boot1 into
  SRAM at `0x00000200`, executes `call %r4` at `0x000000e8`, reaches
  `PC=0x00000200`, saves the exact-entry SRAM dump, and runs boot1 until it
  leaves internal SRAM. The current exit is `PC=0x02608b60` after boot1
  executes `call %r4` at `0x000002f8`; unknown bus accesses remain zero. The
  currently observed boot1 prefix is `c0 c0 04 6c 41 a0 00 c0`.
- `tools\nand\run_real_nand_smoke.ps1` now runs the real dump through the NAND
  boot bypass path and verifies the current boot milestone:
  `PC=0x00000058`, `cycles=19097610`, `halted=true`, `faulted=false`, no
  unknown accesses, copied `KNL ` header at `0x01ffffc0`, and SDRAM
  self-refresh `SELEN/SELDO` asserted. With `-LcdcBmp` or the compatibility
  `-VramBmp` parameter, it writes a BMP using the current LCDC bpp, panel
  size, screen-start, LUT, and blank settings. With `-LiveLcdcBmp`, it
  periodically overwrites a BMP for `tools\nand\screen_preview.html`; with
  `-LiveStatusJs`, it also writes PC/cycle/LCDC status for the preview sidebar.
  The script passes `--trace-tail 64`, so `tools\nand\stage\real_nand_smoke.json`
  records the final executed instruction tail.
- The current real NAND 100,000,000-step smoke reaches SDRAM-loaded `KNL` code,
  passes the USB CPU FIFO self-test that previously branched to the firmware
  halt handler, emits serial output through standard Serial I/F Ch.0, enters the
  low-RAM power/idle helper, confirms SDRAM self-refresh status, and then
  executes the helper's HALT at `PC=0x00000058`. The run finishes after
  19,097,610 cycles with `faulted=false`, `halted=true`, and an empty
  unknown-access list. The copied pre-base buffer at `0x01ffffc0` begins with
  the `KNL` header, and the ECC model remains Samsung-compatible 1-bit. LCDC
  snapshots show a nonblank 240x160 4-level grayscale frame during the
  SDRAM-loaded loader path around 8M steps; the current endpoint leaves the
  panel white. A 256-entry trace tail shows SDRAM code returning from a copy
  loop, then calling low RAM at `0x00000004`. The low-RAM helper writes `0x96`
  to power-control protect register `0x4019E`, sets `HLT2OP` at
  `0x40190.D3`, and executes `halt` at `0x00000056`; PC becomes
  `0x00000058`, the following `ret`. This is an intentional HALT2 wait for a
  reset/NMI/interrupt wakeup source, not a CPU fault.
- Current boot0-to-boot1 smoke command:

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\nand\run_boot0_boot1_smoke.ps1 `
  -Emulator .\build-scoop\c33emu.exe `
  -Dump D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin `
  -OutJson .\tools\nand\stage\real_nand_boot0_boot1.json
```

This verifies SRAM `0x00000200` boot1 loading, writes
`tools\nand\stage\real_nand_boot1_entry_sram.bin` at the exact `PC=0x200`
entry point, and proves boot1 completion by stopping at the first PC outside
SRAM (`0x02608b60`).
- Current short smoke command:

```powershell
.\build-scoop\c33emu.exe --steps 5000000 --state-json --dump-mem 0x2600000:16 `
  --entry 0 `
  --load-nand-boot-page 0 D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin 0 `
  --nand-dump D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin
```

This reaches the second-stage NAND-to-SDRAM copy loop near `PC=0x950`, with
data being written under `0x02600000` and no CPU fault.

Current longer smoke command:

```powershell
.\build-scoop\c33emu.exe --steps 100000000 --max-unknown-accesses 40 --state-json `
  --trace-tail 64 `
  --dump-mem 0x02000000:0x80 --dump-mem 0x01ffffc0:0x40 --dump-mem 0x003a0200:0x12 `
  --dump-mem 0x01000080:0x20 --dump-mem 0x000401e0:0x20 `
  --dump-lcdc-bmp tools\nand\stage\real_nand_lcdc_240x160.bmp 0 0 `
  --live-lcdc-bmp tools\nand\stage\live_lcdc.bmp 0 0 250000 `
  --live-status-js tools\nand\stage\live_status.js 250000 `
  --entry 0 `
  --load-nand-boot-page 0 D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin 0 `
  --nand-dump D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin
```

Recommended x86/x64 handoff commands:

```powershell
powershell -ExecutionPolicy Bypass -File .\generate_oracle_inputs.ps1
powershell -ExecutionPolicy Bypass -File .\run_assembly_oracle.ps1 -Gnu33 C:\EPSON\GNU33
powershell -ExecutionPolicy Bypass -File .\run_c_elf_smoke.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator ..\..\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\run_c_elf_workloads.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator ..\..\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\run_elf_oracle.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator ..\..\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\run_elf_runtime_probe.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator ..\..\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\run_isa_runtime_probe.ps1 -Emulator ..\..\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\run_runtime_coverage.ps1 -Emulator ..\..\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\run_gdb_gui_probe.ps1 -Gnu33 C:\EPSON\GNU33 -CaseName alu_flags,memory_word_roundtrip,call_ret_stack
```

To expand the GNU33 simulator oracle, run `run_gdb_gui_probe.ps1 -All` only
after first validating the next small case group manually. The GUI debugger is
old and fork-prone, so keep it serialized.

If a GNU33 tool hangs and leaves processes behind, run:

```powershell
powershell -ExecutionPolicy Bypass -File .\cleanup_leftovers.ps1
```
