# 9288T / Epson S1C33 emulator bring-up 记录

本文整理 Dream9288T 模拟器从 0 开始到可以加载 9288T kernel / NAND、显示开机与 GUI、并通过网页持续观察 VRAM 的调通过程。中文为主，保留 `boot0`、`kernel`、`VRAM`、`GDI`、`FTL`、`KeyMap` 等原始术语，避免硬翻译造成歧义。

## 目标与本地输入

目标机型是步步高 9288T，CPU 为 Epson S1C33 系列。调试目标不是只跑一段裸机程序，而是尽量让原始固件在模拟器中走完整初始化、资源加载、GUI 绘制与键盘输入路径。

本地关键文件：

```text
C:\Workspace\retro_edict\9288T_kernel.bin
C:\Workspace\retro_edict\K9F2G08U0B-PCB0_20230524_215003.bin
C:\EPSON\GNU33
D:\Users\fanoble\Documents\bbk\epson\dt2
```

其中 `9288T_kernel.bin` 用于 direct kernel bring-up，启动更快；`K9F2G08U0B-PCB0_20230524_215003.bin` 是完整 NAND dump，用于 boot chain、FTL、FAT 和资源路径验证。`dt2` 目录中的源码作为不同机型但同架构的参考，尤其用于 FTL、FAT、GDI 和 GUI 流程对照。

## 阶段 1：C33 CPU core 先打牢

最早的工作是让 S1C33 CPU interpreter 足够可信。这里使用 Epson `GNU33` 工具链生成汇编、ELF 和 C workload，再和模拟器执行结果对比。

关键验证项：

- 基本取指、延迟槽、分支条件、`EXT` 前缀立即数。
- `push/pop`、register move、compare flags、位扫描指令等容易影响固件控制流的语义。
- GNU33 动态覆盖与单元测试同时跑，避免只靠固件现象猜 CPU bug。

本轮 bring-up 中修过几个会直接影响 GUI 消息循环的问题：

- `extended_simm6()` 在有 `EXT` 前缀时应按 unsigned immediate 拼接，否则 `cmp r2, imm` 的大立即数会被错误符号扩展。
- `push/pop` 指令在当前 opcode 语义下是单寄存器操作，不是批量压栈/出栈。
- `ld.w rd,rs` 不应改 PSR flags，否则 delay slot 中的 register move 会破坏前一条 `cmp` 给后续条件分支使用的 flags。
- bit search 的 carry 语义修正为未找到时置位。

这些问题的测试在 `tests/test_main.cpp` 中固化，包括 extended compare、`jrle`、delay slot 保留 flags、P0 高列键盘中断等。

## 阶段 2：内存映射、外设和低功耗等待

9288T kernel 运行后会频繁访问 SRAM、SDRAM、internal VRAM、LCDC、ITC、GPIO、timer、NAND controller 等区域。模拟器逐步补齐：

- SRAM / SDRAM / VRAM address decode。
- LCDC framebuffer 导出。
- interrupt flag / enable / priority 的基础行为。
- low RAM helper 与 HALT/HALT2 wait loop。
- GPIO/K5/P0 端口输入，后续用于 keyboard matrix 和 touch/pen。

早期系统会进入 `PowerIdle` 或 HALT2。如果完全按硬件等待，模拟器容易在低功耗任务里停住。为了观察后续 GUI，CLI 中加入了 9288T bring-up 辅助逻辑：可以跳过或压缩 delay loop、模拟 wake source、并在必要点记录 PC、cycles、message 和 window handle。

经验结论：不要把 HALT 当成 CPU fault。9288T 固件主动进入低功耗等待是正常行为，需要补 wakeup source 或在 bring-up 期间选择性绕过。

## 阶段 3：NAND、OOB、ECC 和 FTL

完整 NAND dump 使用 Samsung `K9F2G08U0B` 类布局。调试过程中重点确认了三件事。

第一，OOB / ECC 逻辑不能跳过。参考 `dt2\fsystem\ftl\ftl.c` 后，确认该家族逻辑以 page + spare/OOB 分区组织，Samsung 1-bit ECC 校验通过，没有观察到资源页因 ECC mismatch 损坏。

第二，`NandEccReady` 必须真实反映 ECC engine 状态。之前为了让流程前进，曾经在存在 NAND dump 时直接返回 ready；后来改为只返回 `nand_ecc_ready_`，避免固件误判 ECC 状态。

第三，资源读取不是简单 raw offset。固件先通过 FTL logical block 到 physical block 映射，再进入 FAT / resource index。直接把资源 ID 当线性文件偏移会得到错误结论。

## 阶段 4：resource lookup 与 FAT 路径

用户提出资源 `0x13d` 后，调试焦点转向资源解析失败。最初以为是“resource parser”本身失败，后来把相关函数转成 C-like 代码后发现：

- `0x02152da4` 更像资源 index lookup：从 packed 12-bit resource index table 读取条目，512-byte page cache，8 个 cache slot。
- 另一个失败点 `0x0215409a` 实际是 FAT directory traversal/open helper：处理 32-byte dirent、`0x00` empty/end、`0xe5` deleted、`0x05` escaped first char、`0x0f` long filename entry。

对应分析文件：

```text
tools\nand\analysis\resource_lookup_02152da4.c
tools\nand\analysis\fat_dir_scan_0215409a.c
tools\nand\analysis\resource_parse_fail_0215409a.c
```

这个阶段的主要收获是：资源缺失现象要从 FTL mapping、FAT directory、resource index 三层一起看，不能只看最终 resource ID。

## 阶段 5：VRAM 和网页预览

9288T 的主要 VRAM 区域在 `0x003c0000`，GDI 绘制测试发现正常固件可能使用页偏移 `0x2800`，即观察 `0x003c2800` 更容易看到当前 GUI page。网页预览最终支持：

- 240 x 160。
- 2bpp / 4 级灰度。
- 周期性刷新 BMP。
- status JS 显示 PC、cycles、step、halt/fault、unknown accesses 等。
- reset button。
- `/key` 和 `/tap` HTTP endpoint，用于浏览器侧输入。

当前网页入口：

```text
http://127.0.0.1:8765/vram_preview.html
```

server 脚本：

```text
tools\nand\vram_preview_server.py
```

默认优先使用：

```text
build-codex\Release\c33emu.exe
```

然后回退到 `build-local`。server 会挂载完整 NAND dump，同时默认 direct-load kernel，原因是 direct kernel 能更快进入 GUI 调试；如需完整 NAND boot，可切换脚本中的 `FULL_NAND_BOOT`。

## 阶段 6：GDI 与 GUI 绘制路径

黑屏和白屏阶段不能只盯 VRAM。调试时做了两类验证：

一类是低层 VRAM 写入与图块绘制，确认像素格式、反色、页偏移和 LCD 尺寸。期间还用 9288S / 9288M 作参考：

- 9288T：240 x 160，2bpp。
- 9288M：320 x 240，2bpp。
- 9288S：160 x 240，2bpp，可能存在水平镜像和颜色差异。
- VRAM base 都在 `0x003c0000`。

另一类是高层 GUI/GDI 调用。通过代码注入到原始固件二进制运行态，主动调用 GUI primitive 和 GDI 绘制函数，先画图块，再走系统字体绘制汉字。这样确认：

- GDI pipeline 可以正常写入目标 framebuffer。
- 系统字体资源可用。
- 顶部残留文字与页选择/清屏区域有关，不是字体本身不可用。

后续把 GUI 消息从强行跳转改成 direct window procedure call，并记录 `hwnd`、`msg=0x00b1` 和 `wndproc`，避免过度篡改固件流程。

## 阶段 7：keyboard matrix

9288T 是全键盘，没有触摸作为主要输入。网页键盘最初参考了旧表，后来用户指出旧表不是该机型，可能是 9288M。最终以 9288T kernel 中的固件表为准：

```text
runtime address: 0x021a86f9
table form: 8 x 8 KeyMap, active-low matrix
```

关键映射：

```text
8  -> R0:C6 -> 0x09
9  -> R1:C6 -> 0x0a
0  -> R2:C6 -> 0x0b
目录 -> R0:C4 -> 0x3f
Power -> R4:C7 -> 0x79
Right -> R7:C7 -> 0x6a
```

完整矩阵记录在：

```text
docs\keyboard_matrix_9288T.md
```

总线侧增加了低频 keyboard diagnostic log：

```text
C33_KEY_DIAG_LOG=tools\nand\stage\key_matrix_diag.log
```

日志只记录 `write-scan` 和固件读 `0x021a86f8..0x021a8740` KeyMap 的动作，并限制单进程最多 512 行，避免 TRACE 高频写盘损伤 SSD。

## 阶段 8：SSD 保护和日志策略

调试过程中确认过 `~/.codex/logs2.sqlite` 是否可能因 TRACE 高频写入持续增长。后续策略是：

- 不默认打开高频 full trace。
- 只在关键地址、关键事件上做 gated logging。
- keyboard matrix log 设置硬上限。
- 网页 preview 走 BMP/status 文件低频覆盖，而不是每条指令写日志。
- 使用 `--trace-tail` 保留最后少量 trace，足够定位 fault 或卡点。

## 当前推荐运行方式

构建：

```powershell
cmake --build build-codex --config Release --target c33emu
```

启动网页预览 server：

```powershell
C:\Users\fanoble\.cache\codex-runtimes\codex-primary-runtime\dependencies\python\python.exe tools\nand\vram_preview_server.py
```

打开：

```text
http://127.0.0.1:8765/vram_preview.html
```

当前 server 默认 direct-load kernel，并挂载完整 NAND dump。这样兼顾启动速度和资源/文件系统访问真实性。如果需要从 NAND boot0 开始跑，在 `tools\nand\vram_preview_server.py` 中切换：

```python
FULL_NAND_BOOT = True
```

## 调通过程中的关键判断

- 先验证 CPU，再看外设。很多“资源错误”或“GUI 不画”最终可能是 CPU flags / delay slot 错。
- 看到进度条不等于 GUI ready；progress bar 之后还需要资源、FAT、窗口消息、GDI page 和 input wakeup 都正确。
- GDI 能画汉字说明字体和绘制 primitive 基本通，不代表主界面消息循环已经完全自然运行。
- 资源 ID 要经过 FTL + FAT + packed resource index 三层解析。
- 9288T 键盘必须使用本机 kernel 内的 KeyMap；9288M/9288S 的物理布局只能作为参考，不能直接套。
- TRACE 要节制，尤其在 48 MHz 等效长跑时，高频日志比 CPU emulation 更容易拖慢和磨盘。

## 后续建议

- 继续把 keyboard wakeup 做成更接近硬件的 P0/K5 interrupt source，而不是依赖临时注入。
- 把 FTL logical-to-physical block mapping 做成可视化 dump，便于追资源 ID 到实际 NAND page。
- 给 `FULL_NAND_BOOT=True` 增加网页上的切换或启动参数，避免手改脚本。
- 把 GUI/GDI 探针做成可开关选项，正常运行时默认关闭。
