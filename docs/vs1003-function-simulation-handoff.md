# VS1003 功能模拟与真实发音接力说明

更新日期：2026-07-10

## 当前结论

Dream9288T 已采用“固件可见行为模拟”路线，不依赖 VS1003 片内 ROM，也不承诺 DSP 或编解码器的 bit-exact 仿真。

VS1003 已集成到主线 C33 总线，朗文词典的标准场景“输入 S → 查询 → 发音”可以从真实 NAND 资源读出语音，并通过固件的 SCI/SDI/DREQ 链路输出可播放 WAV。当前已验证的结果为：

- 词条页：`S,s / the 19th letter...`。
- 资源：`词典语音索引.bin` 和 `词典音库.bin` 均成功打开。
- 输出：8 kHz、单声道、16 位 PCM WAV，约 0.509 秒。
- VS1003：累计 SDI 写入/接受 8203 字节，丢包 0；SCI 写 7 次；DREQ 被固件读取。
- 预览：C3AU → preview server → browser audio WebSocket 无跳块。
- 占位音保护：旧的满幅短周期方波会被抑制，真实发音不会因其采样值分布而被误杀。
- 可重复性：两次独立冷启动回归均输出 8192 字节，SHA-256 均为
  `91e00354c45cc10206d6a8ffe2d6c3fe4f7d15133fa35868bb31e12893df7108`。
- FAT16 MP3：运行时 NAND 中的 `MP3/SAMPLE.MP3` 已由固件总列表发现并播放，
  累计 SDI 写入/接受均为 16319 字节，丢包 0。

## 主线实现位置

- 设备模型：`src/c33/vs1003.hpp`、`src/c33/vs1003.cpp`
- 板级桥接：`src/c33/bus.hpp`、`src/c33/bus.cpp`
- C3AU 和运行指标：`src/cli/main.cpp`
- 浏览器播放：`tools/nand/screen_preview.html`
- 预览服务、占位音识别及 Windows 播放缓冲：`tools/nand/vram_preview_server.py`
- 单元测试：`tests/test_main.cpp`
- 端到端回归：`tools/nand/pronunciation_regression.py`

## 板级行为

当前桥接按 9288T 固件实际访问实现：

- SCI 命令和 SDI 字节经 SPI 端口及片选状态送入设备模型。
- DREQ 驱动 P51 bit 0；复位和 SCI busy 期间为低，FIFO 有足够空间时为高。
- DREQ 的 FIFO 门限与 drain 行为会阻止固件无条件灌流。
- 预览状态里的 `vs1003SdiAccepted` / `vs1003SdiDropped` 是生命周期累计值，流结束复位不会抹掉历史丢包证据。
- 设备模型保留每一代流的 FIFO/格式状态，同时把固件送入的原始音频字节交给 C3AU。

目前支持的固件可见能力包括：

- 16 个 SCI 寄存器及 `SCI_MODE` reset / `SM_OUTOFWAV`。
- `SCI_STATUS` busy/ready、`SCI_CLOCKF`、`SCI_VOL`、`SCI_AUDATA`、`SCI_HDAT0/1`、`SCI_DECODE_TIME`。
- `SCI_WRAMADDR` / `SCI_WRAM`。
- SDI FIFO、DREQ 流控和累计接受/丢弃计数。
- MP3、WAV、WMA、MIDI 的流头识别；8 kHz WAV 格式状态已覆盖。
- MP3 的 `SCI_DECODE_TIME` 按完整 MPEG 帧的采样数累计，不再在文件结束后随外设墙钟继续增长。
- 9288T 固件在 `0x0214471A` 初始化的 MP3 总时长哨兵会由已解析帧的实际毫秒数动态回填，避免把
  `0x7FFFFFFF ms` 显示成 `35791:23`。
- memory/sine/SCI/exit test command 的控制行为，测试命令不会被误当作可播放音频。

## 词典语音资源链路

固件会先请求“词典美语音索引.bin”，而当前 NAND 中存在的是“词典语音索引.bin”。主线在文件打开入口做等价路径别名，之后仍由固件自己的 FAT/文件读取逻辑取得资源；没有把本地提取文件硬编码进模拟器。

标准场景会依次使用：

1. `朗文双解.bin` 读取词条正文；
2. `词典语音索引.bin` 定位发音；
3. `词典音库.bin` 读取压缩语音数据；
4. 固件生成 RIFF/WAV 并经 SDI 送入 VS1003。

NAND 镜像、资源提取、抓包和生成 WAV 都应留在 `tools/nand/stage/`，不得提交源码仓库。

## 验证方法

### 单元测试和指令 oracle

```powershell
.\build-zig\c33emu_tests.exe
powershell -ExecutionPolicy Bypass -File .\tools\oracle\run_cases.ps1 `
  -Emulator .\build-zig\c33emu.exe `
  -OutDir .\tools\oracle\out-zig
```

### 真实发音端到端回归

先启动交互预览，并打开浏览器音频输出：

```powershell
$env:DREAM9288T_BROWSER_VS1003_AUDIO = "1"
$env:DREAM9288T_EMULATOR = (Resolve-Path .\build-zig\c33emu.exe)
python .\tools\nand\vram_preview_server.py --mode interactive --port 8766
```

另开终端执行：

```powershell
python .\tools\nand\pronunciation_regression.py `
  --base-url http://127.0.0.1:8766
```

回归会从冷启动执行 Longman → S → Enter → Speech，并断言：

- 查询跟踪值为 S，LCD 画面已进入词条流程；
- browser audio WebSocket 收到非空 WAV 且没有跳块；
- WAV 为 8 kHz、单声道、16 位 PCM，长度和波形有效；
- 不是旧的满幅短周期占位音，也不是静音；
- SDI 累计接受字节不少于输出流，丢包为 0；
- SCI 和 DREQ 路径确实被固件使用。

默认报告和试听文件分别生成在：

- `tools/nand/stage/pronunciation_regression_report.json`
- `tools/nand/stage/pronunciation_regression_S.wav`

二者均为本地产物，不提交。

## 浏览器和 Windows 播放

浏览器地址为：

```text
http://127.0.0.1:8766/screen_preview.html?browserAudio=1
```

浏览器需要一次用户点击或按键以解除自动播放限制。页面会合并同一 generation 的 C3AU 分块，修正固件中为 0 的 RIFF/data 长度后交给 Web Audio 解码。

Windows 可直接播放回归生成的 WAV：

```powershell
$p = New-Object System.Media.SoundPlayer `
  (Resolve-Path .\tools\nand\stage\pronunciation_regression_S.wav)
$p.PlaySync()
```

## 提交边界

允许提交：设备模型、总线桥接、预览代码、自动化脚本、测试和本文档。

不要提交：

- `build/`、`build-*`、编译器缓存和对象文件；
- `tools/nand/stage/` 中的 NAND、资源提取、抓包、WAV 和报告；
- `tools/oracle/out*`；
- 商业词典资料、大体积 RAR/PDF、来源不明 ROM 或固件；
- 本机下载的 Zig/Python 工具链（放在 `.tools/`）。

## 后续可做

- MP3 已覆盖 32/128/320 kbps、ID3v2 synchsafe 长度、采样率和声道元数据。
- 网页端提供统一音量与播放进度；标准 MIDI 走 Web Audio 合成，WMA 交给 Windows/浏览器系统解码器。
- 用真实主板逻辑分析结果进一步校准 DREQ drain 速率和 FIFO 容量。
- 若固件上传 VS1003 plugin，只模拟其可观察副作用，不执行来源不明的 DSP 代码。

## 非目标

- 不寻找或提交非公开 VS1003 ROM dump。
- 不把 VS_DSP4 完整核心作为主路线。
- 不承诺 MP3/WMA/MIDI 的 bit-exact 解码输出。
- 不为追求内部 DSP 精度破坏 9288T 固件可见的 SCI/SDI/DREQ 兼容性。
