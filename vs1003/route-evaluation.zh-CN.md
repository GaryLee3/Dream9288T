# VS1003 x86 仿真技术路线评估

日期：2026-06-12

工作边界：本次只读取现有 9288T 项目；新增资料只放在 `vs1003` 子目录，不修改原有项目文件。

## 结论

不建议一开始做 VS_DSP4 内核级、ROM 级的 VS1003 完整仿真。仅凭这份 PDF，无法精确复现 VS1003 内部专有 DSP、ROM 固件、MP3/WMA/MIDI 算法、插件执行和模拟音频链路。

建议目标定义为：对 9288T 固件可观察行为完整仿真。也就是把 VS1003 当成一个外部音频芯片，准确模拟它通过引脚和寄存器暴露给 C33 的行为：复位、SCI、SDI、DREQ、状态寄存器、流控、音频流状态、插件上传的可见副作用，以及可选的 PCM 输出。

这条路线可落地，且符合当前 9288T 模拟器的结构。

## 当前 9288T 项目状态

项目是 C++20 的 C33/S1C33000 模拟器。CPU 核心已经比较成熟，板级外设主要集中在：

- `src/c33/bus.hpp`
- `src/c33/bus.cpp`
- `src/cli/main.cpp`

现有总线结构对接 VS1003 是合适的：

- `Bus::read8/read16/read32` 和 `Bus::write8/write16/write32` 已经统一处理内存和 I/O。
- `is_handled_io8()`、`read_io8()`、`write_io8()` 是外设接入点。
- `advance_peripherals(cycles)` 可以推进外设时间。
- `interrupt_requests()` 可以把外设请求转成 C33 外部中断。
- 未建模访问会进入 unknown access 记录，适合后续发现音频芯片相关地址。
- 当前已有串口窗口 `0x000401e0`、`0x000401e5`、`0x000401f0`、`0x000401f5`，但只是最小 idle/TX-ready 行为。

当前缺失的关键事实是：9288T 主板上 C33L05 到 VS1003 的实际连线方式。可能是 C33 标准串行口，也可能是 GPIO bit-bang SPI，也可能是共享片选或额外逻辑。PDF 只说明芯片侧行为，不说明 9288T 板级连接。

## PDF 中与仿真最相关的 VS1003 行为

VS1003 对主控暴露两个主要串行接口：

- SCI：控制接口，SPI 风格，命令格式为 1 字节 opcode、1 字节寄存器地址、1 个 16 位数据字。读 opcode 为 `0x03`，写 opcode 为 `0x02`，SCI 字节固定 MSB first。
- SDI：数据接口，用于输入 MP3、WMA、WAV PCM、WAV IMA ADPCM、MIDI 和测试命令。

关键引脚/状态：

- `DREQ` 是流控核心。高电平表示至少可接收 32 字节 SDI 数据或一个 SCI 命令。
- 每次 SCI 操作后，VS1003 会把 `DREQ` 拉低一段时间；不同寄存器写入的 worst-case 时间不同。
- 硬件或软件 reset 后，`DREQ` 至少低 16600 个 XTALI 周期；12.288 MHz 下约 1.35 ms。
- 默认 `SCI_MODE = 0x0800`，即 `SM_SDINEW` 置位。
- `SCI_STATUS` reset 值文档为 `0x003C`，固件会很快改到 `0x0038`，再在 100 ms 内到 `0x0030`。

SCI 寄存器需要建模：

- `SCI_MODE`
- `SCI_STATUS`
- `SCI_BASS`
- `SCI_CLOCKF`
- `SCI_DECODE_TIME`
- `SCI_AUDATA`
- `SCI_WRAM`
- `SCI_WRAMADDR`
- `SCI_HDAT0`
- `SCI_HDAT1`
- `SCI_AIADDR`
- `SCI_VOL`
- `SCI_AICTRL0..3`

播放/解码相关可观察状态：

- `SCI_AUDATA` 报告当前采样率和单双声道。
- `SCI_HDAT0/1` 报告 MP3/WAV/WMA/MIDI 的头部或流状态。
- `SCI_DECODE_TIME` 以秒为单位递增。
- 没有可解码输入时，HDAT 清零，模拟输出静音，芯片进入 idle。
- 流之间至少发送 4 个零字节；软件 reset 前建议发送 2048 个零字节。

高级行为：

- `SCI_WRAMADDR` + `SCI_WRAM` 可以上传用户程序或数据到 X/Y/指令 RAM，也可以访问 I/O 空间。
- `SCI_AIADDR` 非零时会启动用户应用代码。
- `SM_TESTS` 打开后，SDI 可以触发 sine、pin、memory、SCI 测试。
- `SM_ADPCM` + reset 可以进入 IMA ADPCM 录音模式，录音数据通过 `HDAT1/HDAT0` 读出。

## 推荐架构

先写独立 VS1003 模型，再写 9288T 板级桥接层。

建议核心类：

```cpp
class Vs1003 {
public:
  void reset_hardware();
  void reset_software();
  void advance_cycles(uint64_t cycles);

  bool dreq() const;
  uint16_t sci_read(uint8_t address);
  void sci_write(uint8_t address, uint16_t value);
  void sdi_write(std::span<const uint8_t> bytes);

  uint8_t spi_transfer_sci(uint8_t mosi);
  void spi_transfer_sdi(uint8_t mosi);
};
```

核心模型状态：

- 16 个 SCI 寄存器，加 `SCI_CHANGE`。
- reset、SCI 写入和 FIFO 空间驱动的 `DREQ` 状态。
- SDI 输入 FIFO，至少满足 32 字节安全区语义。
- 音频 FIFO，按 PDF 的 2048 stereo samples 建模。
- `WRAM/WRAMADDR` 对应的 X/Y/指令 RAM 和 I/O 访问窗口。
- `HDAT0/1`、`AUDATA`、`DECODE_TIME`、流结束、静音/idle 等解码状态。
- SDI 测试命令解析器。

板级桥接层：

- 单独做 `Vs1003BusBridge`，负责把 C33 的串口/GPIO/SPI 访问翻译成 VS1003 的 SCI/SDI 操作。
- 不要把 VS1003 芯片逻辑直接揉进 `Bus`，否则后续测试会很痛。
- 桥接层要等实际连线确定后再接入。

## 实施阶段

### A. 规格和测试骨架

- 从 PDF 固化寄存器号、bit 位、reset 值、DREQ busy 时间。
- 写独立单元测试：reset 默认值、SCI 读写、soft reset、`CLOCKF`、`VOL`、`WRAM/WRAMADDR`、DREQ 时序、SDI 测试命令。
- 定义音频输出抽象：null sink、WAV 文件 sink，后续可加实时播放。

### B. 最小固件兼容模型

- reset 后 DREQ 先低再高。
- SCI 全寄存器可读写，关键 bit 有副作用。
- SDI 接收数据并以合理速率消耗。
- `HDAT0/1`、`AUDATA`、`DECODE_TIME` 足够支撑固件 polling。
- 不先做真实音频输出，只保证固件不被卡死。

这是最值得先做的里程碑。

### C. 主机侧音频解码

- 先支持 MP3、WAV PCM、WAV IMA ADPCM。
- MIDI 只有在 9288T 固件实际使用时再加。
- WMA 放到可选项；它是最高风险点，涉及 codec、依赖和授权问题。
- 输出 PCM/WAV 便于验证和调试。

### D. 接入 9288T 总线

- 用 trace、memory watch、unknown access 和端口写入日志确认 9288T 怎么连 VS1003。
- 重点观察 C33 串口窗口、`0x000402d*` 端口、`0x003000xx` 扩展 I/O。
- 确认后再把 `Vs1003BusBridge` 接入 `Bus`。
- 增加桥接层测试和一个能跑过音频初始化路径的 boot smoke。

### E. 高级兼容

- 如果固件上传 VS1003 patch，通过 `WRAM` 记录内容，识别已知 patch，建模其可见效果。
- 如果固件启用 ADPCM 录音，再实现 `HDAT1/HDAT0` 数据读出模型。
- 只有当真实固件严格依赖 DREQ 边界时，再细化到更紧的周期级流控。

## 风险

- PDF 不提供 VS_DSP4 指令集完整语义、ROM 内容和固件源码。
- 无法靠 PDF 做 bit-exact 的 MP3/WMA/MIDI/后处理输出。
- WMA 是授权和依赖风险最高的格式。
- 当前项目还没有 VS1003 板级连接信息。
- 如果 9288T 上传并执行 VS1003 用户程序，单纯寄存器/FIFO 模型可能不够，需要识别 patch 或实现部分 VS_DSP。
- 对固件兼容来说，DREQ 和状态寄存器通常比模拟音频精度更关键。

## 最终建议

路线应为：

1. 先做外部可见的 VS1003 芯片模型。
2. 独立测试 SCI、SDI、DREQ、reset、寄存器副作用。
3. 找出 9288T 板级连接方式。
4. 加桥接层接入 C33 `Bus`。
5. 再按真实固件需求逐步加音频解码、MIDI、ADPCM、patch 行为。

不建议现在投入 VS_DSP4 内核级仿真。那条路成本极高，且资料不足；即使做出来，也未必比外部行为模型更快让 9288T 固件跑通。

粗略工作量判断：

- 最小固件兼容模型：中等，数千行级别，加单元测试。
- MP3/WAV 主机解码输出：中等，依赖选型合适就可控。
- MIDI/WMA 高兼容：高。
- VS_DSP4 + ROM 级完整仿真：非常高，目前不建议。
