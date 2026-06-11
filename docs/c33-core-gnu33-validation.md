# C33 核解释器开发与 GNU33 验证方法

本文档记录 Dream9288T 项目中 C33 / S1C33000 CPU 核解释器的开发路线，以及如何利用本机 GNU33 工具链主动生成 ELF 和 oracle 用例来验证完整指令集。

当前原则很明确：CPU 指令集和 ELF 动态覆盖先闭环，NAND、LCDC、外设和真实固件启动链路只作为后续系统验证，不作为 CPU 语义试错来源。

## 当前结论

截至 2026-06-11 的本地状态：

| 项目 | 结果 |
| --- | ---: |
| GNU33 有效 CPU 助记符 | 101 |
| 已实现助记符 | 101 / 101 (100.0%) |
| 语义 smoke 覆盖 | 101 / 101 (100.0%) |
| GNU33 stable opcode no-fault | 100.0%，`stable_faults=0` |
| GNU33 宏指令族覆盖 | 7 / 7 (100.0%) |
| 固件派生宏操作数覆盖 | 6 / 6 (100.0%) |
| 聚合 ELF 动态覆盖 | 101 / 101 (100.0%) |
| ELF 动态执行规模 | 45 个 ELF，663 个唯一 opcode，42,609 条动态执行指令 |

覆盖率快照由 [tools/gnu33/ISA_COVERAGE.md](../tools/gnu33/ISA_COVERAGE.md) 生成。该文件是当前指令集完成度的正式账本。

## 参考资料

开发和复核时优先使用以下资料：

| 资料 | 用途 |
| --- | --- |
| `D:\Projects\9288T\epson` | 本机 Epson / 9288T PDF、NAND dump、旧 GNU33 等资料目录 |
| `C:\Users\rhlgy\Downloads\id000786.pdf` | 用户补充下载的 Epson 官方 PDF 资料 |
| `C:\EPSON\GNU33` | 当前推荐 GNU33 工具链目录 |
| `D:\Projects\9288T\epson\gnu33` | 旧 GNU33 目录，仅作参考，不建议在当前 PowerShell 环境直接跑 |

## 代码位置

CPU 核和验证脚本主要分布如下：

| 路径 | 用途 |
| --- | --- |
| [src/c33/cpu.cpp](../src/c33/cpu.cpp) | C33 指令 fetch、decode、execute、寄存器和 PSR 语义 |
| [src/c33/bus.cpp](../src/c33/bus.cpp) | 内存映射、读写总线、NAND/LCDC 等后续系统接口 |
| [src/c33/disasm.cpp](../src/c33/disasm.cpp) | 反汇编和覆盖率显示所需的助记符解析 |
| [src/cli/main.cpp](../src/cli/main.cpp) | `c33emu` 命令行、ELF 加载、状态 JSON、coverage 输出 |
| [tests/](../tests/) | CPU 单元测试、行为测试和 CTest 集成 |
| [tools/oracle/cases.json](../tools/oracle/cases.json) | 生成式 CPU oracle 用例清单 |
| [tools/gnu33/](../tools/gnu33/) | GNU33 组装、ELF、GUI GDB、覆盖率统计脚本 |
| [tools/gnu33/README.md](../tools/gnu33/README.md) | GNU33 使用细节和脚本说明 |

## 开发路线

### 1. 先建立最小可观测 CPU 核

解释器从 `CpuState` 和总线抽象开始：

- 通用寄存器、`pc`、`psr`、`sp`、`alr`、`ahr`、调试/中断/高级特殊寄存器都保存在 CPU 状态中。
- 总线提供统一的 `fetch16`、读写字节/半字/字接口，避免指令实现直接关心底层 RAM、ROM、VRAM、SDRAM 或 NAND。
- CLI 提供 `--state-json`、`--trace-tail`、`--coverage` 等观测口，保证每个测试用例都能留下 PC、寄存器、PSR、内存片段和动态执行助记符。

这个阶段的重点不是跑真实固件，而是让小 ROM、小 ELF 和单条指令测试都能稳定复现。

### 2. 按编码族实现 decode 和执行

C33 指令是 16 位 opcode 为主，部分指令通过 `ext` 或 ADV EXT 前缀扩展立即数、位移和寻址模式。实现顺序采用“编码族优先”的方式：

1. 基础控制流：`nop`、`slp`、`halt`、`brk`、`int`、`reti`、`retd`、`call`、`ret`、`jp`、条件跳转及 delayed branch。
2. 基础 load/store：`ld.b`、`ld.ub`、`ld.h`、`ld.uh`、`ld.w`，以及寄存器、立即数、内存间的常见组合。
3. ALU 和标志位：`add`、`adc`、`sub`、`sbc`、`cmp`、`and`、`or`、`xor`、`not`，重点校准 `C`、`V`、`Z`、`N`、`IE` 等 PSR 位。
4. 位操作和移位旋转：`btst`、`bclr`、`bset`、`bnot`、`srl`、`sll`、`sra`、`sla`、`rr`、`rl`、`scan0`、`scan1`、`swap`、`mirror`。
5. 乘除和 MAC：`mlt.h`、`mltu.h`、`mlt.w`、`mltu.w`、`mlt.hw`、`mac`、`mac.w`、`mac.hw`、`mac1.*`、`macclr`、`div0*`、`div1`、`div2s`、`div3s`、`div.w`、`divu.w`。
6. ADV 指令：`pushs`、`pops`、`retm`、`repeat`、`loop`、`do.c`、`ld.c`、`ld.cf`、`psrset`、`psrclr`、`sat.*`、高级特殊寄存器读写。
7. GNU33 宏/别名族：`xld`、`xbtst`、`xbclr`、`xbset`、`xbnot`、`xjp`、`xcall`、`xcall.d`、`xadd`、`xsub`、`xcmp`、`xand`、`xoor`、`xxor`、`xnot`、`ald.*`。

实现过程中每完成一族，就补一个可由 GNU33 汇编的 oracle 用例，防止只靠手写 opcode 造成偏差。

### 3. 处理容易出错的 C33 细节

开发中最容易造成真实固件偏移的点如下：

- `ext` 不是普通指令结果，而是下一条指令的立即数/位移扩展前缀；执行后必须正确消费或清除 pending EXT。
- 条件跳转、`call.d`、`jp.d`、`ret.d` 有 delayed slot，PC 更新和覆盖率记录需要和实际执行顺序一致。
- GNU33 中若干源码拼写是宏或别名，不一定对应独立 opcode。例如 `x*` 和 `ald.*` 是 assembler convenience，需要追踪展开后的核心 opcode。
- `divs.w` 不被本机 `C:\EPSON\GNU33\as.exe` 接受，项目中把它折入有符号 `div.w` 语义。
- branch/call 的立即数字段按 halfword 位移理解，不能按裸 byte offset 直接套用。
- 一些高级指令在 GNU33 GUI sim 中会报 `Illegal instruction`，但 GNU33 assembler/objdump 仍能稳定编码；这些用 ELF oracle 和本地语义测试验证。

### 4. 外设后置

只有在 CPU/ELF 覆盖率达到 100% 后，才继续把真实 NAND、Samsung 1-bit ECC、boot0/boot1、LCDC 预览和 kernel idle milestone 纳入系统验证。

这样做可以避免把总线时序、NAND 页布局、LCDC pitch/调色板问题误判成 CPU 指令 bug。真实固件运行出现异常时，优先查看 trace、状态 JSON、动态 opcode 覆盖和最后访问地址，再判断是 CPU、总线还是外设建模问题。

## GNU33 工具链约定

当前推荐工具链路径：

```text
C:\EPSON\GNU33
```

旧工具链也存在：

```text
D:\Projects\9288T\epson\gnu33
```

但旧路径不适合在当前 Codex PowerShell 环境中直接运行，容易卡住或反复 fork。脚本默认应传入 `-Gnu33 C:\EPSON\GNU33`，不要硬编码个人路径。

常用 GNU33 程序：

| 程序 | 用途 |
| --- | --- |
| `as.exe` | 汇编 GNU33 源码 |
| `ld.exe` | 链接 `elf32-c33` |
| `objdump.exe` | 反汇编和提取 `.text` |
| `xgcc.exe` | 编译 freestanding C ELF |
| `gdb.exe` | Epson Tk GUI GDB/simulator，仅用于 GUI probe |

旧 GNU33 工具有几个操作限制：

- 链接输出放在过深目录时可能失败，所以脚本会使用 `tools/gnu33/stage` 下的浅层临时目录。
- 不依赖 `objcopy`；提取机器码时通过 `objdump -s` 读取 `.text`。
- 汇编 oracle 尽量避免 `.org` 这类旧工具链兼容性差的写法。
- GUI GDB 不是可靠的 stdout batch 工具，自动化时必须通过 `run_gdb_gui_probe.ps1` 生成 command file、解析 log 并清理子进程。

## 测试流水线

### 1. 构建模拟器

```powershell
cmake -S . -B build-scoop -G Ninja
cmake --build build-scoop
```

运行核心 CTest。GUI GDB 会弹窗或较慢时，先排除它：

```powershell
ctest --test-dir build-scoop --output-on-failure -E gnu33_gdb_gui_probe
```

### 2. 生成 oracle 输入

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\generate_oracle_inputs.ps1
```

该脚本读取 [tools/oracle/cases.json](../tools/oracle/cases.json)，为每个 case 生成：

```text
<case>.s
<case>.lds
<case>.par
<case>.gdb
<case>.expected_words.txt
<case>.expected_state.json
```

这些文件把“我们期望执行什么源码、GNU33 应该编码出哪些机器字、模拟器最后应该是什么状态”拆开保存。

### 3. 用 GNU33 校验汇编编码

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_assembly_oracle.ps1 -Gnu33 C:\EPSON\GNU33
```

这个步骤使用 GNU33 的 `as.exe`、`ld.exe`、`objdump.exe` 汇编和反汇编所有生成 case，并把 `.text` 字节与 `<case>.expected_words.txt` 对比。

它解决的问题是：本项目的手写 opcode 或反汇编理解不能脱离官方工具链。

### 4. 运行本地语义 oracle

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\oracle\run_cases.ps1 -Emulator .\build-scoop\c33emu.exe
```

本地 oracle 会运行每个 case，比较 PC、通用寄存器、PSR、ALR/AHR 和关键内存窗口。它是 CPU 语义回归的主力。

### 5. 编译并运行 C ELF smoke

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_c_elf_smoke.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe
```

该脚本用 `xgcc.exe` 编译 freestanding C 程序，生成 `elf32-c33`，再通过：

```text
c33emu --load-elf <elf> --coverage <coverage.json>
```

直接加载运行。脚本会比较程序写入 RAM 的结果字，确保不是“只跑过但结果错了”。

### 6. 编译并运行主动生成的 C 工作负载

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_c_elf_workloads.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe
```

当前工作负载包括：

- 定点 pi 计算。
- `CRC32("123456789")`。
- XTEA 32 轮加/解密相关计算。
- JPEG 风格的 dezigzag、dequant 和 block transform。
- 组合 checksum。

这些程序的输出是确定值，用来验证解释器对真实编译器输出的连续执行能力。

### 7. 把 GNU33 oracle case 作为 ELF 运行

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_elf_oracle.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe
```

脚本会把 41 个生成式 oracle 全部汇编、链接成 ELF，再由 `c33emu --load-elf --coverage` 直接运行，并比较预期 CPU/RAM 状态。

这个步骤把“源码能被 GNU33 编码”和“ELF loader 能加载执行且语义正确”合并验证。

### 8. 补齐生僻指令动态覆盖

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_elf_runtime_probe.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_isa_runtime_probe.ps1 -Emulator .\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_runtime_coverage.ps1 -Emulator .\build-scoop\c33emu.exe
```

这些 probe 专门覆盖普通 C 程序不容易触发的指令，例如 `brk`、`int`、`reti`、`slp`、`pushs`、`pops`、条件跳转全族、`scan0/scan1`、部分 MAC 和除法步骤指令。

### 9. 汇总覆盖率报告

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\report_isa_coverage.ps1 -Gnu33 C:\EPSON\GNU33
```

该脚本生成或刷新 [tools/gnu33/ISA_COVERAGE.md](../tools/gnu33/ISA_COVERAGE.md)。评估时优先看：

- `Implemented mnemonics`：源码层面实现了多少有效助记符。
- `Mnemonic semantic smoke coverage`：语义测试是否覆盖全部助记符。
- `Aggregate ELF runtime mnemonic coverage`：主动生成 ELF 是否动态执行到全部助记符。
- `stable_faults`：GNU33 stable opcode scanner 是否还能找到本解释器无法执行的稳定 opcode。

### 10. 可选：GUI GDB 状态 oracle

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_gdb_gui_probe.ps1 -Gnu33 C:\EPSON\GNU33 -CaseName alu_flags,memory_word_roundtrip,call_ret_stack
```

GUI GDB probe 的价值是把本项目状态和 Epson 原始 simulator 做寄存器级对比。它较慢，而且部分 ADV 指令在 GUI simulator 中会报 illegal instruction，所以它是辅助证据，不作为当前指令集完成度的唯一门槛。

## 推荐的一键回归顺序

日常改 CPU 语义时，建议按下面顺序跑：

```powershell
cmake --build build-scoop
ctest --test-dir build-scoop --output-on-failure -E gnu33_gdb_gui_probe
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\generate_oracle_inputs.ps1
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_assembly_oracle.ps1 -Gnu33 C:\EPSON\GNU33
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_c_elf_smoke.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_c_elf_workloads.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_elf_oracle.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_elf_runtime_probe.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\report_isa_coverage.ps1 -Gnu33 C:\EPSON\GNU33
```

如果只改 README、脚本注释或文档，不需要完整跑 ELF 回归；至少运行 `git diff --check` 确认 Markdown 没有明显空白问题。

## 新增指令或修复语义时的维护步骤

1. 在 `src/c33/cpu.cpp` 中实现或修复语义，必要时同步 `src/c33/disasm.cpp` 的助记符显示。
2. 增加聚焦单元测试，覆盖标志位、PC、寄存器和内存副作用。
3. 在 `tools/oracle/cases.json` 增加 GNU33 可汇编的 case。
4. 运行 `generate_oracle_inputs.ps1` 和 `run_assembly_oracle.ps1`，确认 GNU33 编码与预期一致。
5. 运行本地 oracle 和 ELF oracle，确认状态正确。
6. 如果该指令不容易被 C 编译器生成，补 `run_elf_runtime_probe.ps1` 或 `run_isa_runtime_probe.ps1` 的主动探针。
7. 运行 `report_isa_coverage.ps1`，确认 `ISA_COVERAGE.md` 中没有新的缺口。

## CPU 完整性和真实固件验证的关系

真实 NAND 启动链路很重要，但它不是补 CPU 指令语义的第一工具。正确顺序应当是：

```mermaid
flowchart LR
    A["GNU33 汇编/反汇编 oracle"] --> B["本地 CPU 语义 oracle"]
    B --> C["GNU33 ELF oracle"]
    C --> D["主动 C ELF 工作负载"]
    D --> E["生僻指令 runtime probe"]
    E --> F["101/101 动态覆盖"]
    F --> G["NAND / boot0 / boot1 / LCDC / kernel"]
```

当 CPU 阶段未闭环时，真实固件问题可能来自任意指令语义、延迟槽、EXT、栈、PSR 或特殊寄存器。等 101/101 动态覆盖稳定后，再看 NAND ECC、页布局、启动地址、LCDC pitch、调色板和外设状态，定位效率会高得多。

当前项目已经完成这个 CPU 覆盖门槛，因此后续系统调试应继续保持两条线：

- CPU 线：任何指令语义变更都必须回到 GNU33/ELF 覆盖流水线。
- 系统线：NAND、ECC、boot、LCDC、SDRAM、kernel idle 等问题用真实 dump、状态 JSON、trace tail 和屏幕预览分析。
