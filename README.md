# Dream9288T

步步高 9288T 电子词典模拟器 · BBK 9288T electronic dictionary emulator · [English](#for-my-parents-with-love-in-every-line-of-code)

## 万行代码让童年重生，致敬父母沉默的爱

上初中那年，父母去北京看病。那时家里并不宽裕，一台电子辞典要花掉他们一个多月的工资。他们还是把它买回来送给我，只希望我能好好学习。

但后来，我更多的是用它听 MP3、打《伏魔记》。

多年后才明白，这是他们尽力托起的一份期待。

为了让它重新运行，我写下了 4 万多行代码。我模拟了 S1C33L05 处理器及其指令系统，实现了 x64 JIT，加入了对 NAND 存储和 FAT16 文件系统的支持，还模拟了屏幕、键盘、触控、时钟、电源，以及固件与 VS1003 音频解码芯片之间的交互。

当熟悉的黑白屏幕再次亮起，按下按键又听到它发音时，我仿佛也重新看见了那个年代、那段青春，再次感受到我们这些 80 后、90 后的父母那份沉默而厚重的爱。

> 谨以 Dream9288T 项目，感谢我的父母，也送给当年那个还不懂事的自己。

![模拟器运行截图，依次为开机画面、词典菜单、朗文双解、译星、万年历和娱乐菜单。Dream9288T emulator screenshots showing startup, dictionaries, Longman, translation, calendar and entertainment.](docs/images/dream9288t-screenshots.png)

## For my parents, with love in every line of code

The year I started middle school, my parents went to Beijing for medical treatment. Money was tight, and an electronic dictionary cost more than a month’s pay. They still brought one home for me, hoping I’d study hard.

I ended up spending more time listening to MP3s and playing *Fu Mo Ji* (伏魔记).

Only years later did I understand how much hope my parents had placed in me, and how much they’d given to help me live up to it.

To bring that little machine back to life, I wrote over 40,000 lines of code. I emulated the S1C33L05 processor and its instruction set, built an x64 JIT compiler, and added support for NAND storage and the FAT16 file system. I also modeled the screen, keyboard, touch input, clock, power management and the way the firmware communicates with the VS1003 audio decoder.

When that familiar black-and-white screen lit up again, I pressed a key and heard the dictionary speak. For a moment, I was back in those days, young again. I could feel once more the quiet, profound love so many of us born in the ’80s and ’90s grew up with.

> With Dream9288T, I want to thank my parents. I also dedicate it to the kid I was, who didn’t yet understand.

[中文文档](README.zh-CN.md) · [Emulator bring-up notes](docs/9288t-emulator-bringup.en.md) · [下载 / Releases](https://github.com/GaryLee3/Dream9288T/releases)

[键盘矩阵 / Keyboard matrix](docs/keyboard_matrix_9288T.md) · [FAT16 用户文件系统 / FAT16 user filesystem](docs/fat16-user-filesystem.zh-CN.md)

---

## x86 handoff status

Last updated from the x86 Windows handoff environment on 2026-06-11.

Current verified state:

- The Scoop GCC/Ninja build in `build-scoop` passes the unit tests and the
  registered `c33emu_oracle_cases` CTest target.
- `retm` is implemented and covered by both a focused unit test and the
  `retm_interrupt_stack` oracle case.
- `mac.w`, `mac.hw`, `divu.w`, and `div.w` are implemented and covered by
  focused unit tests plus GNU33-assembled oracle cases.
- `tools/oracle/cases.json` currently contains 41 end-to-end CPU cases. The
  local emulator matches their expected PC/register/PSR/ALR/AHR/memory states.
- `C:\EPSON\GNU33` is the preferred local GNU33 package. Its `as.exe`,
  `ld.exe`, and `objdump.exe` work well enough here for encoding checks.
- `tools\gnu33\run_assembly_oracle.ps1` assembled, linked, dumped, and byte
  compared all 41 generated cases successfully against GNU33.
- `tools\gnu33\report_isa_coverage.ps1 -Gnu33 C:\EPSON\GNU33` reports
  101/101 effective CPU mnemonics implemented and smoke-covered, 0 stable
  GNU33 opcode faults, 7/7 GNU33 macro families covered, and 6/6
  firmware-derived macro operand-form samples covered. It also reports the
  current C ELF dynamic smoke/workload coverage when those ELFs have been run. The saved
  snapshot is `tools\gnu33\ISA_COVERAGE.md`.
- `c33emu` now accepts GNU33-produced ELF32 C33 images through `--load-elf`
  and can emit runtime instruction coverage through `--coverage`.
- `tools\gnu33\run_c_elf_smoke.ps1` builds a freestanding C program with
  `C:\EPSON\GNU33\xgcc.exe`, links it as `elf32-c33`, runs it through
  `c33emu --load-elf --coverage`, and compares the program's RAM results
  against host-side expected values. The current smoke passes with 594 executed
  instructions, 18 unique mnemonics, and 68 unique opcodes.
- `tools\gnu33\run_c_elf_workloads.ps1` builds a larger CPU-only C ELF workload
  covering fixed-point pi, CRC32, XTEA, and a JPEG-style dezigzag/dequant/block
  transform. It validates 5 deterministic result checks and currently passes
  with 41,503 executed instructions, 30 unique mnemonics, and 372 unique
  opcodes.
- `tools\gnu33\run_elf_oracle.ps1` assembles and links the 41 generated GNU33
  oracle cases as ELF files, loads each one through `c33emu --load-elf`, and
  validates the expected CPU/RAM state. The current ELF oracle passes 41/41
  cases with 56/101 effective mnemonics, 246 opcodes, and 441 executed
  instructions.
- `tools\gnu33\run_elf_runtime_probe.ps1` links the rare-instruction runtime
  probes as GNU33 ELF files instead of raw ROMs. Together with the C ELF smoke,
  C ELF workload, and 41 oracle ELFs, aggregate ELF dynamic coverage now
  reaches 101/101 effective mnemonics (100.0%) with 663 unique opcodes and
  42,609 executed instructions across 45 ELF runs.
- `tools\gnu33\run_isa_runtime_probe.ps1` and
  `tools\gnu33\run_runtime_coverage.ps1` add dynamic opcode probes for rare
  instructions and aggregate runtime coverage across oracle ROMs, the C ELF
  smoke, the C ELF workload, and the probes. The current aggregate runtime
  coverage reaches 101/101 effective mnemonics (100.0%) with 663 unique opcodes
  and 42,609 executed instructions.
- The opcode scanner cross-check against GNU33 `objdump`'s stable right-column
  forms now reports `stable_faults=0`; remaining raw scanner faults are in
  encodings GNU33 marks with `***` or otherwise does not expose as stable source
  forms.
- Recent CPU coverage additions include PDF-correct `sat.w`/`sat.uw` word
  saturation flag semantics, ADV EXT post-shift coverage for class-4 shift
  helpers, ADV EXT register-index/post-shift memory load/store forms,
  `jpr %rb`/`jpr.d %rb`, GNU33-stable immediate block `loop` forms,
  class-1 16+ `rr`/`rl` rotate forms, class-4 shift/rotate/swap/mirror oracle
  coverage, GNU33 `xld`/`xb*` and `xjp` macro expansion coverage, bit-operation
  alias handling, division/MAC/no-operand low-nibble alias handling for
  GNU33/PDF source-only operands, ADV EXT stable-alias handling, and
  latch/read/write support for advanced special registers such as `LCO`, `LSA`,
  `LEA`, `SOR`, `USP`, and `SSP`.
- C33L05 NAND boot bypass is now wired into the CLI. `--load-nand-boot-page`
  follows the C33L05 manual's 15 groups of `16 data bytes + 1 checksum byte`
  and loads the 240 valid instruction bytes into RAM. `--nand-dump` attaches
  the raw 2048+64-byte/page NAND image to a minimal NAND data port model.
  `--load-nand-raw-boot` is also available as a diagnostic exact 256-byte copy;
  on the current dump it intentionally reproduces the failure caused by treating
  checksum bytes as instructions.
- A minimal board-facing bus model now covers the NAND read-ID/read-page/spare
  command flow, Samsung-compatible 1-bit NAND ECC ready/parity registers,
  SDRAM initialization status, HSDMA software-triggered transfers, internal
  VRAM at `0x003c0000`, LCDC registers/LUT, USB DMA and CPU FIFO registers,
  standard serial-interface idle/TX-ready status, SDRAM self-refresh status,
  bus arbiter setup registers, common C33L05 port/interrupt register mirrors, a
  low external scratch window below `0x02000000`, and an optional external
  SDRAM window at `0x02000000`.
- The CLI can render internal VRAM directly with `--dump-vram-bmp` or
  `--dump-vram-ppm` for 1/2/4/8-bit grayscale and 16-bit RGB565 frame buffers.
  It can also render the active LCDC frame with `--dump-lcdc-bmp`, which reads
  the LCDC bpp, panel size, screen-start, LUT, and blank settings, and
  `--live-lcdc-bmp`, which periodically overwrites a BMP for live preview.
- `tools\nand\verify_samsung_1bit_ecc.ps1` independently verifies the real
  Samsung 1-bit ECC bytes in the NAND spare/OOB area. It currently checks the
  full dump: 131,072 pages, 1,048,576 ECC areas, `MismatchCount=0`.
- `tools\nand\run_boot0_boot1_smoke.ps1` verifies the current dump's first
  stage loads boot1 at SRAM `0x00000200`, then transfers control to
  `PC=0x00000200`, writes the exact-entry SRAM dump, and runs boot1 until the
  first PC outside internal SRAM (`0x02608b60` in the current dump) without
  unknown bus accesses.
- `tools\nand\run_real_nand_smoke.ps1` runs the real dump through the NAND boot
  bypass path and verifies the current milestone: `PC=0x00000058`,
  `halted=true`, `faulted=false`, no unknown accesses, copied `KNL ` header,
  SDRAM self-refresh `SELEN/SELDO` asserted, and optional LCDC BMP output. The
  current real dump configures a 240x160 panel. It enables `c33emu
  --trace-tail 64` so the saved JSON records the final executed instructions.
- `tools\nand\run_key_wake_smoke.ps1` continues from that boot-idle milestone
  by injecting a K1/key-matrix wake while peripherals are advancing. It verifies
  the emulator leaves the initial `PC=0x00000058` HALT2 idle, runs the low-RAM
  sleep wake path, exercises the framed NAND byte-copy skip at `0x0000094a`,
  and remains `faulted=false` with no unknown accesses. On the current dump, a
  20,000,000-step smoke reaches `PC=0x0213994c`, `cycles=82265851`, and is
  still running in SDRAM delay code.
- `tools\nand\screen_preview.html` is a static LCDC preview window. Pair it
  with `tools\nand\run_lcdc_preview.ps1` or `--live-lcdc-bmp
  tools\nand\stage\live_lcdc.bmp 0 0 INTERVAL_STEPS` to watch the BMP while
  the emulator is running. The preview also reads `tools\nand\stage\live_status.js`
  when generated by `--live-status-js`, so it can show PC, cycles, halt/fault
  state, unknown-access count, and LCDC mode.
- With the real `K9F2G08U0B-PCB0_20230524_215003.bin` dump, the first-stage
  boot code loads correctly, reads follow-on NAND data, initializes SDRAM,
  validates NAND ECC against the spare/OOB area, copies the `KNL` image through
  the HSDMA path, enters SDRAM-loaded code, passes the USB CPU FIFO self-test,
  emits serial output through Ch.0, and reaches the KNL low-RAM power/idle
  routine. A 100,000,000-step smoke now halts cleanly at `PC=0x00000058` after
  19,097,610 cycles with `faulted=false`, an empty `unknown_accesses` list, and
  SDRAM self-refresh register `0x3A0206` reading `0x028f`. The final trace shows
  SDRAM code calling the low-RAM helper at `0x00000004`; that helper writes
  `0x96` to `0x4019E` to unlock power/clock control, sets `0x40190.D3`
  (`HLT2OP`), then executes `halt` at `0x00000056`. The current stop is
  therefore an intentional HALT2 wait for reset/NMI/interrupt wakeup, not a CPU
  fault.
- GNU33 `gdb.exe` is a Tk GUI debugger here. Pure batch/stdout modes are still
  not useful, but `tools\gnu33\run_gdb_gui_probe.ps1` now drives the GUI with
  a `c33 log` command file, parses register output, and compares the
  generated expectations. The exploratory GUI GDB sweep has now attempted
  41/41 generated cases and exactly matches 17/41 (41.5%). The CTest smoke keeps
  the three fast/stable GUI cases: `alu_flags`, `memory_word_roundtrip`, and
  `call_ret_stack`.

Important GNU33 quirks already handled in the scripts:

- Use the `as.exe` wrapper, not `as_org.exe`.
- Generated assembly uses `.global BOOT`, `.global CASE_END`, and no
  `.org 0xc00000`; the linker script places `.text` at `0x00c00000`.
- `run_assembly_oracle.ps1` passes `-mc33-as-filter-ignore -mc33adv -mc33401`
  to GNU33 `as.exe`.
- Linking is done in `tools\gnu33\stage` because these old tools can fail when
  writing ELF outputs in deep case directories.
- `objcopy -O binary` was not reliable for these ELFs, so the oracle extracts
  `.text` bytes from `objdump -s`.
- GNU33 relative branch/call assembly immediates are encoded halfword fields:
  for a +6-byte target, write `call 0x3` or `jreq.d 0x3`, not `0x6`.

Suggested first steps on an x86/x64 handoff machine:

```powershell
cmake --build build-scoop
ctest --test-dir build-scoop --output-on-failure
powershell -ExecutionPolicy Bypass -File .\tools\oracle\run_cases.ps1 -Emulator .\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\generate_oracle_inputs.ps1
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_assembly_oracle.ps1 -Gnu33 C:\EPSON\GNU33
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\report_isa_coverage.ps1 -Gnu33 C:\EPSON\GNU33
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_c_elf_smoke.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_c_elf_workloads.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_elf_oracle.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_elf_runtime_probe.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_gdb_gui_probe.ps1 -Gnu33 C:\EPSON\GNU33 -CaseName alu_flags,memory_word_roundtrip,call_ret_stack
powershell -ExecutionPolicy Bypass -File .\tools\nand\run_real_nand_smoke.ps1 -Emulator .\build-scoop\c33emu.exe -TraceTail 64
```

The GUI GDB oracle is intentionally serialized because the old Cygwin/Tk
debugger can fork child windows. The full exploratory sweep has attempted all
41 generated cases and recorded exact/non-matching status in
`tools\gnu33\ISA_COVERAGE.md`. Several assembler-supported ADV forms stop in
GNU33 GUI sim with `Illegal instruction`, so keep the CTest gate to a small
stable subset and expand deliberately.

## Current CPU coverage

Quantified status from `tools\gnu33\report_isa_coverage.ps1`:

- Effective GNU33 CPU mnemonics: 101/101 implemented, 100.0%.
- Mnemonic-level semantic smoke coverage: 101/101, 100.0%.
- GNU33 stable opcode no-fault coverage: `stable_faults=0`, 100.0% for
  GNU33-exposed stable right-column forms.
- GNU33 macro family coverage: 7/7, 100.0%.
- Firmware-derived macro operand-form samples: 6/6, 100.0%.
- Current active C ELF dynamic runtime smoke: 18/101 effective mnemonics,
  17.8%, with 68 unique opcodes from 594 executed instructions.
- Current active C ELF workload result coverage: 30/101 effective mnemonics,
  29.7%, with 372 unique opcodes from 41,503 executed instructions and 5
  deterministic result checks.
- Generated GNU33 ELF oracle runtime coverage: 56/101 effective mnemonics,
  55.4%, with 246 unique opcodes from 441 executed instructions across 41 ELFs.
- Aggregate ELF dynamic runtime coverage across the C ELF smoke, C ELF workload,
  41 GNU33 oracle ELFs, and 2 ELF runtime probes: 101/101 effective mnemonics,
  100.0%, with 663 unique opcodes from 42,609 executed instructions across 45
  ELFs.
- Aggregate dynamic runtime coverage across oracle ROMs, C ELF smoke, C ELF
  workload, and ISA probes: 101/101 effective mnemonics, 100.0%, with 663
  unique opcodes from 42,609 executed instructions.
- GNU33 GUI GDB state oracle coverage: 17/41 generated cases exact, 41.5%;
  attempted 41/41, 100.0%. The quick CTest GUI smoke covers 3 stable cases.

Implemented skeleton pieces:

- C33 architectural state: `R0-R15`, `PC`, `PSR`, `SP`, `ALR`, `AHR`, `TTBR`,
  `DP`, advanced special-register latches (`LCO`, `LSA`, `LEA`, `SOR`,
  `IDIR`, `DBBR`, `USP`, `SSP`), pending `EXT`, halt/fault flags, and a
  coarse cycle counter.
- Little-endian RAM/ROM bus with separate `fetch16` and data read/write calls.
- Reset vector read from `0x00c00000`.
- 16-bit fetch/decode dispatch by top-three instruction class bits.
- `EXT imm13`, including a second pending 13-bit chunk.
- C33 ADV EXT prefixes for `ext %rs`, `ext sll/srl/sra,imm2`,
  `ext %rs,sll/srl/sra,imm2`, and `ext cond`, including ALU and class-4
  shift/helper post-shift consumption plus register-index/post-shift memory
  load/store consumption for the GNU33-stable forms and stable alias encodings
  such as `3f*` register EXT aliases, `3b*` `sll,3`/`ne` aliases, and
  `0x3b00` as `xor %r15,%r15`.
- `nop`, `slp`, `halt`.
- Immediate and register ALU basics: `ld.w`, `add`, `sub`, `cmp`,
  `and`, `or`, `xor`, `not`.
- DP-relative address formation with `add %rd,%dp` and its immediate `EXT`
  form.
- C33 ADV DP-relative load/store forms for byte, halfword, and word data.
- C33 PE coprocessor register/flag command forms: `ld.c`, `do.c`, and `ld.cf`.
- Register memory load/store forms through `[rb]` and `[rb]+`.
- SP-relative load/store forms through `[sp+imm6]`.
- Register conversion loads: `ld.b`, `ld.ub`, `ld.h`, `ld.uh`.
- Basic shifts/rotates: `srl`, `sll`, `sra`, `sla`, `rr`, `rl`.
- Scan and byte/bit reorder helpers: `scan0`, `scan1`, `swap`, `swaph`,
  `mirror`.
- Saturation to byte/halfword bounds plus PDF-defined flag-based word
  saturation: `sat.b`, `sat.ub`, `sat.h`, `sat.uh`, `sat.w`, `sat.uw`.
- Class 5 basics: special register moves for `PSR`, `SP`, `ALR`, `AHR`, `LCO`,
  `LSA`, `LEA`, `SOR`, `IDIR`, `DBBR`, `TTBR`, `DP`, `USP`, `SSP`, and `PC`;
  byte bit operations; `psrset`, `psrclr`; `adc`, `sbc`; and `mlt.h`,
  `mltu.h`, `mlt.hw`, `mlt.w`, `mltu.w`.
- Single-step signed MAC forms: `mac1.h`, `mac1.hw`, and `mac1.w`, accumulating
  into `AHR:ALR` and setting `MO` on signed 64-bit overflow.
- `mac`, using `%rs` as the loop count and the next two registers as signed
  halfword stream pointers, accumulating into `AHR:ALR`, setting `MO` on signed
  64-bit overflow, and ignoring the unused low nibble accepted by GNU33.
- `mac.hw` and `mac.w`, using `%rs` as the loop count and the next two
  registers as signed word/halfword stream pointers, accumulating into
  `AHR:ALR` and setting `MO` on signed 64-bit overflow.
- Division step helpers for normal non-zero divisors: `div0s`, `div0u`,
  `div1`, `div2s`, `div3s`, including GNU33/PDF-compatible unused low-nibble
  aliases.
- Full word division helpers `divu.w` and `div.w`, using `ALR / %rs` and
  writing quotient to `ALR` and remainder to `AHR`.
- Control flow basics: conditional relative `jr**`, `jpr`, `jpr.d`, `jp`, `call`, `ret`,
  `push`, `pop`, `pushs`, `pops`, `pushn`, `popn`, and `macclr`.
- Single-instruction `repeat %rc` / `repeat imm4`, register-address
  `loop %rc,%ra`, and GNU33-stable immediate block `loop %rc,imm4` /
  `loop imm4,imm4` repetition.
- Delayed control transfers for implemented forms: relative `jr**.d`,
  `call.d`, `jp.d`, plus register `call.d`, `ret.d`, and `jp.d`.
- Minimal trap handling through `TTBR`: software exceptions via `int imm2`,
  `brk`, `reti`, `retm`, and division-by-zero vectoring to trap table entry 4.
- Debug return via `retd`, restoring `R0` and `PC` from the fixed debug stack
  slots at `0x0000000c` and `0x00000008`.
- Minimal maskable external interrupt entry via `Cpu::request_external_interrupt`,
  including multiple pending factors, `IE`/`IL` priority checks, same-level
  vector-order arbitration, trap table vectors 16+n, and `reti` restoration.

Not implemented yet:

- The current CPU gate is complete at the mnemonic level: 101/101 implemented,
  101/101 semantic-smoke-covered, and 101/101 dynamically covered by generated
  ELF runs. Remaining CPU risk is in unenumerated operand combinations or
  GNU33-unstable `***` encodings, not in known missing documented mnemonics.
- `IDIR`/`DBBR` and loop-control special registers are currently implemented as
  readable/writable latches for instruction compatibility; MMU/debug side
  effects and exact repeat/loop hardware flags are still future work.
- Full C33L05 interrupt-controller/peripheral registers and the alternate debug
  stack mapping at `0x00060008`.
- Cycle accuracy.

## Build and test

Installed local toolchain paths:

```text
C:\Users\rhlgy\scoop\shims
C:\Users\rhlgy\scoop\apps\gcc\current\bin
C:\Users\rhlgy\scoop\apps\cmake\current\bin
C:\Users\rhlgy\scoop\apps\ninja\current
C:\Users\rhlgy\scoop\apps\poppler\current\bin
```

The user PATH has been updated by Scoop for CMake, Ninja, GCC, 7-Zip, and
Poppler. New terminals should be able to find `cmake`, `ninja`, `g++`, `7z`,
and `pdftoppm`.

GCC/MinGW build:

```powershell
cmake -S . -B build-gcc -G Ninja -DCMAKE_CXX_COMPILER=g++
cmake --build build-gcc
ctest --test-dir build-gcc --output-on-failure
```

Current x86 handoff build:

```powershell
cmake -S . -B build-scoop -G Ninja -DCMAKE_CXX_COMPILER=g++
cmake --build build-scoop
ctest --test-dir build-scoop --output-on-failure
```

If a shell launches CMake without Scoop shims, put `C:\Users\rhlgy\scoop\shims`
and `C:\Users\rhlgy\scoop\apps\gcc\current\bin` on `PATH` before building.

MSVC build:

```bat
cmake-msvc -S . -B build-msvc -G Ninja -DCMAKE_CXX_COMPILER=cl
cmake-msvc --build build-msvc
ctest --test-dir build-msvc --output-on-failure
```

Run a ROM image with a small execution budget and instruction trace:

```powershell
.\build-gcc\c33emu.exe --steps 32 --trace .\path\to\rom.bin
```

Run a GNU33-produced ELF image and include runtime instruction coverage:

```powershell
.\build-scoop\c33emu.exe --load-elf .\tools\gnu33\stage\c_elf_smoke\smoke.elf --steps 20000 --state-json --coverage
```

Build and run the current freestanding C ELF smoke:

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_c_elf_smoke.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_c_elf_workloads.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_elf_oracle.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_elf_runtime_probe.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe
```

Run the focused ISA runtime probes and aggregate dynamic coverage:

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_isa_runtime_probe.ps1 -Emulator .\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_runtime_coverage.ps1 -Emulator .\build-scoop\c33emu.exe
```

Verify the Samsung 1-bit ECC bytes stored in the real NAND spare/OOB area:

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\nand\verify_samsung_1bit_ecc.ps1 `
  -Dump D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin `
  -OutJson .\tools\nand\stage\samsung_1bit_ecc.json
```

Current result: 131,072 pages checked, 1,048,576 ECC areas checked,
`MismatchCount=0`.

Run the real NAND boot milestone smoke:

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\nand\run_real_nand_smoke.ps1 `
  -Emulator .\build-scoop\c33emu.exe `
  -Dump D:\workspace\retro\bbk_9288T\K9F2G08U0B-PCB0_20230524_215003.bin `
  -OutJson .\tools\nand\stage\real_nand_smoke.json `
  -LcdcBmp .\tools\nand\stage\real_nand_lcdc_240x160.bmp `
  -LiveLcdcBmp .\tools\nand\stage\live_lcdc.bmp `
  -LiveStatusJs .\tools\nand\stage\live_status.js
```

Current result: `PC=0x00000058`, `cycles=19097610`, `halted=true`,
`faulted=false`, no unknown accesses, `0x01ffffc0` begins with `KNL `, and
SDRAM self-refresh `0x3A0206` reads `0x028f`. LCDC snapshots show a nonblank
240x160 4-level grayscale frame during the SDRAM-loaded loader path around 8M
steps; the current 100M-step endpoint leaves the panel white.

Run the post-idle key wake smoke:

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\nand\run_key_wake_smoke.ps1 `
  -Emulator .\build-scoop\c33emu.exe `
  -Dump D:\workspace\retro\bbk_9288T\K9F2G08U0B-PCB0_20230524_215003.bin
```

Current result: `PC=0x0213994c`, `cycles=82265851`, `halted=false`,
`faulted=false`, no unknown accesses. The smoke also verifies that the low-RAM
sleep wake skip and framed NAND byte-copy skip were exercised.

Open the static LCDC preview window:

```powershell
start .\tools\nand\screen_preview.html
powershell -ExecutionPolicy Bypass -File .\tools\nand\run_lcdc_preview.ps1 `
  -Emulator .\build-scoop\c33emu.exe `
  -Dump D:\workspace\retro\bbk_9288T\K9F2G08U0B-PCB0_20230524_215003.bin `
  -OpenPreview
```

Run the boot0-to-boot1 SRAM smoke:

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\nand\run_boot0_boot1_smoke.ps1 `
  -Emulator .\build-scoop\c33emu.exe `
  -Dump D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin `
  -OutJson .\tools\nand\stage\real_nand_boot0_boot1.json
```

Current result: boot0 fills boot1 at `0x00000200`; trace shows the transfer
from `0x000000e8` (`call %r4`) to `PC=0x00000200`. The script saves the
exact-entry SRAM dump to `tools\nand\stage\real_nand_boot1_entry_sram.bin`,
then runs boot1 until `0x000002f8` executes `call %r4` and the next PC is
`0x02608b60`, outside the SRAM range. Unknown bus accesses remain zero.

Run the real NAND boot bypass smoke. The first page is decoded according to
the C33L05 NAND boot data structure, and the same dump is attached as the NAND
device. When `--nand-dump` is used, the CLI enables a 32MB SDRAM window by
default; pass `--sdram-size N` to override it.

```powershell
.\build-scoop\c33emu.exe --steps 5000000 --state-json --dump-mem 0x2600000:16 `
  --entry 0 `
  --load-nand-boot-page 0 D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin 0 `
  --nand-dump D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin
```

Current longer smoke:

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

This currently halts at `PC=0x00000058` before exhausting the step budget, with
`faulted=false`, `halted=true`, an empty `unknown_accesses` list, and SDRAM
self-refresh status asserted. The `0x01ffffc0` dump begins with the copied
`KNL` header.

For GNU33/GDB simulator comparison scripts, use stable JSON state output:

```powershell
.\build-gcc\c33emu.exe --steps 32 --state-json .\path\to\rom.bin
```

End-to-end oracle-style cases live in `tools/oracle/cases.json`. They build
small hand-encoded ROMs, run the emulator, and compare PC/register/PSR/ALR/AHR
and requested memory dumps:

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\oracle\run_cases.ps1 -Emulator .\build-gcc\c33emu.exe
```

These cases are also registered with CTest on Windows as `c33emu_oracle_cases`.
The manifest keeps assembly mnemonics beside current machine words so the same
cases can also be assembled and checked with GNU33 `as`/`ld`/`objdump`.

Generate GNU33-side assembly/linker/GDB inputs from that manifest without
running the old GNU33 binaries:

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\generate_oracle_inputs.ps1
```

Compare the generated machine code against the local GNU33 assembler:

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_assembly_oracle.ps1 -Gnu33 C:\EPSON\GNU33
```

## GNU33 oracle

Local GNU33 was found at:

```text
C:\EPSON\GNU33
```

See `tools/gnu33/GNU33_STATUS.md` for the current status. In this x86 handoff
shell, `as.exe`/`ld.exe`/`objdump.exe` from `C:\EPSON\GNU33` are usable for
encoding checks, but the old Cygwin-based `gdb.exe` is not reliable enough for
automatic state comparison. The older `D:\Projects\9288T\epson\gnu33` package
remains unsafe in this shell and can leave child processes behind; recover with
`tools/gnu33/cleanup_leftovers.ps1` if needed.
