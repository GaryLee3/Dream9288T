# GNU33 oracle notes

On this machine the preferred GNU33 package is:

```text
C:\EPSON\GNU33
```

An older package also exists under `D:\Projects\9288T\epson\gnu33`, but it
is not safe to run from this Codex PowerShell environment. Set `GNU33` to the
preferred directory, or pass `-Gnu33`, instead of hard-coding a personal path in
scripts:

```bat
set GNU33=C:\EPSON\GNU33
%GNU33%\as.exe smoke.s -o smoke.o
%GNU33%\ld.exe smoke.o -T smoke.lds -o smoke.elf
%GNU33%\objdump.exe -d smoke.elf
```

`as.exe`, `ld.exe`, and `objdump.exe` from `C:\EPSON\GNU33` currently work well
enough for encoding checks. The package is still an old 32-bit x86 Cygwin
toolchain. `gdb.exe` is the Tk GUI debugger in this environment, so pure
batch/stdout modes are not useful; use `run_gdb_gui_probe.ps1` when comparing
against the GNU33 simulator. The emulator side can emit stable state JSON with:

```powershell
..\..\build-scoop\c33emu.exe --steps 32 --state-json .\out\smoke.bin
```

For long firmware or ELF runs, add `--trace-tail N` to include the final N
executed `{pc, opcode, disasm}` entries in the state JSON without producing a
huge line-by-line trace.

Generate GNU33-side inputs from the emulator oracle manifest without launching
GNU33:

```powershell
powershell -ExecutionPolicy Bypass -File .\generate_oracle_inputs.ps1
```

This writes one directory per case under `out\cases`, each with:

```text
<case>.s
<case>.lds
<case>.par
<case>.gdb
<case>.expected_words.txt
<case>.expected_state.json
```

Assemble/link/disassemble all generated cases and compare `.text` bytes against
`<case>.expected_words.txt`:

```powershell
powershell -ExecutionPolicy Bypass -File .\run_assembly_oracle.ps1 -Gnu33 C:\EPSON\GNU33
```

This uses a unique shallow subdirectory under `stage` for linking because the
old tools can fail when producing outputs in deep case directories. Unique run
directories also avoid stale Cygwin file handles blocking later oracle runs.

Build and run the current freestanding C ELF smoke through the emulator:

```powershell
powershell -ExecutionPolicy Bypass -File .\run_c_elf_smoke.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator ..\..\build-scoop\c33emu.exe
```

The smoke uses `xgcc.exe` to compile `c_elf_smoke\smoke.c`, loads the resulting
`elf32-c33` directly with `c33emu --load-elf`, compares RAM result words, and
records runtime instruction coverage in `stage\c_elf_smoke\smoke.state.json`.

Build and run the larger CPU-only C ELF workload suite:

```powershell
powershell -ExecutionPolicy Bypass -File .\run_c_elf_workloads.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator ..\..\build-scoop\c33emu.exe
```

The workload suite compiles `c_elf_workloads\workloads.c`, validates fixed-point
pi, CRC32, XTEA, and JPEG-style dezigzag/dequant/block-transform outputs, and
records coverage in `stage\c_elf_workloads`.

Build and run all generated GNU33 oracle cases as ELF files:

```powershell
powershell -ExecutionPolicy Bypass -File .\run_elf_oracle.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator ..\..\build-scoop\c33emu.exe
```

This assembles and links the 41 generated cases, loads each ELF directly with
`c33emu --load-elf --coverage`, checks the expected CPU/RAM state, and writes
per-case state JSON plus `stage\elf_oracle\coverage.json`.

Build and run the rare-instruction runtime probes as ELF files:

```powershell
powershell -ExecutionPolicy Bypass -File .\run_elf_runtime_probe.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator ..\..\build-scoop\c33emu.exe
```

Together with the C ELF smoke, C ELF workload suite, and 41 oracle ELFs, these
probes bring aggregate ELF dynamic coverage to 101/101 effective mnemonics. The
report is written to
`stage\elf_runtime_probe\coverage.json` and summarized by
`report_isa_coverage.ps1`.

Run the focused ISA probes and aggregate dynamic coverage:

```powershell
powershell -ExecutionPolicy Bypass -File .\run_isa_runtime_probe.ps1 -Emulator ..\..\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\run_runtime_coverage.ps1 -Emulator ..\..\build-scoop\c33emu.exe
```

The aggregate combines the generated oracle ROMs, the C ELF smoke, the C ELF
workload suite, and raw-ROM ISA probes. The current aggregate reaches 101/101
effective mnemonics with 663 unique opcodes dynamically executed.

Run the current GUI GDB state oracle probe:

```powershell
powershell -ExecutionPolicy Bypass -File .\run_gdb_gui_probe.ps1 -Gnu33 C:\EPSON\GNU33 -CaseName alu_flags,memory_word_roundtrip,call_ret_stack
```

This launches the GUI debugger with a `c33 log` command file, parses the
register log, compares it with `<case>.expected_state.json`, and terminates the
old Cygwin/Tk GDB child process after a complete log is captured. Current GUI
GDB state oracle coverage is 17/41 generated cases exact (41.5%) after
attempting all 41 cases. The CTest smoke intentionally runs only three
fast/stable GUI cases: `alu_flags`, `memory_word_roundtrip`, and
`call_ret_stack`. The script uses a named mutex, so do not try to parallelize
it. Several assembler-supported ADV forms, including `retm_interrupt_stack`,
stop in GNU33 GUI sim with `Illegal instruction`; see `ISA_COVERAGE.md` for the
exact/non-matching list.

Manual GDB simulator experiments can still be run from a generated case
directory with:

```bat
%GNU33%\gdb.exe --command=case.gdb
```

Do not use the older desktop GNU33 package for oracle execution here: it can
hang and fork repeatedly. `run_smoke.ps1` refuses that path unless
`-AllowUnsafeRun` is passed. Use that only in an isolated compatible shell/VM.
If a GNU33 tool leaves processes behind, run `cleanup_leftovers.ps1`; it only
stops tools whose executable path is under the configured GNU33 directory.
