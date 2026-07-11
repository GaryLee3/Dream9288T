# Dream9288T

步步高 9288T / Epson S1C33L05 研究用模拟器工作台。

这个项目的核心目标是先把 C33 CPU 解释器做全，再逐步把 9288T 的
boot0、boot1、loader、kernel 启动链路跑起来。当前 CPU 指令集已经完成
动态覆盖；真实 NAND dump 的 boot0/boot1/loader 路径也已经能跑到 LCDC
显示启动画面。

## 当前状态

最后更新环境：Windows x86/x64，2026-06-11。

- C33 / S1C33000 CPU 解释器：GNU33 有效指令助记符 101/101 实现，覆盖率 100%。
- ELF 动态覆盖：45 个 GNU33/C ELF 用例累计覆盖 101/101 有效助记符，663 个唯一 opcode，42,609 条动态执行指令。
- GNU33 工具链：推荐使用 `C:\EPSON\GNU33`。
- NAND ECC：Samsung 1-bit ECC 校验脚本已验证真实 dump，131,072 页、1,048,576 个 ECC 区域，`MismatchCount=0`。
- boot0：按 C33L05 手册的 NAND boot 结构解码首页 15 组 `16 data + 1 checksum`，加载 240 字节有效 boot0 指令。
- boot1：boot0 已验证会把 boot1 加载到 SRAM `0x00000200` 并跳转执行；boot1 在 `0x000002f8` 执行 `call %r4` 后离开 SRAM，当前目标 PC 为 `0x02608b60`。
- loader / LCDC：真实 NAND 路径在约 8M step 时显示 240x160、4 级灰度启动画面，内容包含 `步步高`、`纳语霸 9288T`、`www.eebbk.com` 和加载进度条。
- kernel / idle milestone：100,000,000 step smoke 会在 19,097,610 cycles 后停在 `PC=0x00000058`，`halted=true`，`faulted=false`，未知总线访问为 0，并能看到 `KNL ` 头与 SDRAM self-refresh 状态。
- 正式屏幕预览：`tools\nand\screen_preview.html` 会显示 LCDC 画面，同时显示 PC、cycles、执行步数、halt/fault、未知访问计数和 LCDC 模式。

## 详细文档

- [C33 核解释器开发与 GNU33 验证方法](docs/c33-core-gnu33-validation.md)
- [9288T / Epson S1C33 emulator bring-up 记录](docs/9288t-emulator-bringup.zh-CN.md)
- [9288T keyboard matrix](docs/keyboard_matrix_9288T.md)

## 目录结构

```text
src/                 C33 CPU、总线、反汇编器、CLI
tests/               单元测试和 CPU 行为测试
docs/                开发过程和验证方法文档
tools/gnu33/         GNU33 组装、ELF、覆盖率、GUI GDB 对比脚本
tools/oracle/        生成式 CPU oracle 用例
tools/nand/          真实 NAND boot/ECC/LCDC 验证脚本和预览窗口
README.md            英文状态记录
README.zh-CN.md      中文说明
```

`build-*`、`tools/*/stage`、`tools/*/out` 等生成目录不会提交。真实 NAND dump、
PDF 原文和本地工具链也不随仓库发布，需要在本机按路径提供。

## 构建

推荐使用 Scoop 安装 CMake、Ninja 和 GCC：

```powershell
scoop install cmake ninja gcc
cmake -S . -B build-scoop -G Ninja
cmake --build build-scoop
```

运行核心测试：

```powershell
ctest --test-dir build-scoop --output-on-failure
```

如果 GNU33 GUI GDB 在当前桌面会弹窗或卡住，可以先跑无 GUI 回归：

```powershell
ctest --test-dir build-scoop --output-on-failure -E gnu33_gdb_gui_probe
```

## CPU 指令集验证

生成并运行 GNU33 oracle：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\generate_oracle_inputs.ps1
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_assembly_oracle.ps1 -Gnu33 C:\EPSON\GNU33
```

运行 C ELF smoke、较大的 C 工作负载，以及 ELF oracle：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_c_elf_smoke.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_c_elf_workloads.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_elf_oracle.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\run_elf_runtime_probe.ps1 -Gnu33 C:\EPSON\GNU33 -Emulator .\build-scoop\c33emu.exe
```

汇总覆盖率：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\gnu33\report_isa_coverage.ps1 -Gnu33 C:\EPSON\GNU33
```

当前关键数字：

- 有效 GNU33 CPU 助记符：101/101，100%。
- 语义 smoke 覆盖：101/101，100%。
- 聚合 ELF 动态覆盖：101/101，100%。
- GNU33 stable opcode scanner：`stable_faults=0`。

## NAND / boot 链路验证

真实 NAND dump 默认路径：

```text
D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin
```

验证 Samsung 1-bit ECC：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\nand\verify_samsung_1bit_ecc.ps1 `
  -Dump D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin
```

验证 boot0 加载 boot1，并在 `PC=0x00000200` 保存 SRAM 快照：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\nand\run_boot0_boot1_smoke.ps1 `
  -Emulator .\build-scoop\c33emu.exe `
  -Dump D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin
```

验证真实 NAND 长路径 milestone：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\nand\run_real_nand_smoke.ps1 `
  -Emulator .\build-scoop\c33emu.exe `
  -Dump D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin `
  -OutJson .\tools\nand\stage\real_nand_smoke.json `
  -LcdcBmp .\tools\nand\stage\real_nand_lcdc_240x160.bmp `
  -LiveLcdcBmp .\tools\nand\stage\live_lcdc.bmp
```

## LCDC 实时预览

打开预览窗口：

```powershell
start .\tools\nand\screen_preview.html
```

运行预览脚本，模拟器会持续覆盖 `tools\nand\stage\live_lcdc.bmp`，HTML 页面会自动刷新：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\nand\run_lcdc_preview.ps1 `
  -Emulator .\build-scoop\c33emu.exe `
  -Dump D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin `
  -IntervalSteps 250000
```

预览脚本还会生成 `tools\nand\stage\live_status.js`，用于在页面侧栏显示 CPU/LCDC 状态。直接运行完整路径并打开预览：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\nand\run_lcdc_preview.ps1 `
  -Emulator .\build-scoop\c33emu.exe `
  -Dump D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin `
  -Steps 100000000 `
  -IntervalSteps 250000 `
  -OpenPreview
```

LCDC 导出支持自动读取寄存器宽高：

```powershell
.\build-scoop\c33emu.exe --steps 8000000 --max-unknown-accesses 80 `
  --dump-lcdc-bmp tools\nand\stage\loader_8m.bmp 0 0 `
  --entry 0 `
  --load-nand-boot-page 0 D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin 0 `
  --nand-dump D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin
```

当前真实 dump 的 LCDC 配置为 240x160，2bpp，LUT 灰阶显示。

## 当前运行终点

100,000,000 step 长跑不会耗尽步数；它在 18,889,445 条解释执行后进入 HALT：

```text
PC=0x00000058
cycles=19097610
halted=true
faulted=false
unknownAccesses=0
```

最后的 trace tail 显示，SDRAM 中的代码从 `0x020f49e6` 调用低 RAM 例程 `0x00000004`。该例程最后执行：

```text
0x00000050  ld.b [%r5],%r4   ; r4=0x96, 写 0x4019E，解锁电源/时钟保护
0x00000054  bset [%r5],3     ; r5=0x40190，设置 HLT2OP
0x00000056  halt
0x00000058  ret              ; HALT 被中断唤醒后才会继续到这里
```

结合 C33L05 手册，`0x40190.D3 = HLT2OP`，写 1 后执行 `halt` 会进入 HALT2；HALT/HALT2 需要 reset、NMI 或允许的中断源唤醒。当前模拟器还没有完整的 ITC/定时器/按键等唤醒源，所以“卡点”是主动进入 HALT2 低功耗等待，而不是 CPU 指令错误或未知总线访问。

同时 SDRAM self-refresh 状态已成立：`0x3A0206` 读到 `0x028f`，其中 `SELEN` 和 `SELDO` 均为 1。

## 重要说明

- 先完成 CPU 指令集，再推进 NAND、LCDC 和外设；这是本项目的验证顺序。
- NAND 相关逻辑已经包含 Samsung 1-bit ECC，不建议绕开 ECC 直接试错。
- `--load-nand-boot-page` 是 C33L05 boot0 的正确入口；`--load-nand-raw-boot` 只用于诊断，会把 checksum 字节当成指令，因此当前 dump 会复现失败。
- GNU33 的 `gdb.exe` 是 Tk 图形调试器，脚本会尽量驱动它，但它不适合并行跑大量 GUI case。
- 本仓库不包含商业固件 dump、原始 PDF 或 Epson/BBK 专有工具；这些文件需要用户在本地自行准备。

## 下一步

- 继续补齐更真实的外设行为，减少对 milestone smoke 的特化。
- 继续补 ITC、定时器、按键/端口或其它唤醒源，让 HALT2 后能够通过中断返回 `0x00000058` 后面的 `ret`，继续观察 kernel/应用层调度。
- 为 LCDC 预览补更多模式：调色板检查、逐帧快照、VRAM 差分和导出 GIF/视频。
