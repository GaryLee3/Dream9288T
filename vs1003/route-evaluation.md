# VS1003 x86 Emulation Route Evaluation

Date: 2026-06-12
Scope: read-only review of the existing 9288T project, with all new work kept in this `vs1003` directory.

## Current 9288T Emulator Context

The current project is a C++20 C33/S1C33000 emulator. The CPU core is mature, and most board-visible peripheral work is centralized in `src/c33/bus.hpp` and `src/c33/bus.cpp`.

Relevant existing integration points:

- `Bus::read8/read16/read32` and `Bus::write8/write16/write32` already route memory-mapped I/O through `is_handled_io8()`, `read_io8()`, and `write_io8()`.
- `Bus::advance_peripherals(cycles)` advances timers and input wake sources.
- `Bus::interrupt_requests()` converts peripheral flags into C33 external interrupt requests.
- Unknown bus accesses are captured, which is useful for discovering missing device behavior.
- Existing serial-interface windows at `0x000401e0`, `0x000401e5`, `0x000401f0`, and `0x000401f5` currently model only idle/TX-ready behavior.

There is no VS1003 model yet. The missing first fact is the 9288T board connection: whether the C33 talks to VS1003 through a C33 serial channel, bit-banged GPIO, shared chip-select mode, or some glue logic. The PDF defines the chip-side behavior, but not the board wiring.

## VS1003 External Behavior From The Datasheet

The chip is an MP3/WMA/MIDI audio decoder and IMA ADPCM encoder with a proprietary VS_DSP4 core, ROM firmware, 5 KiB instruction RAM, 0.5 KiB data RAM, SCI/SDI serial interfaces, GPIO, UART, ADC, DAC, and an audio FIFO.

For the 9288T emulator, the most important externally observable parts are:

- SCI control bus: SPI-style command interface. An operation is instruction byte, address byte, and one 16-bit word. READ opcode is `0x03`, WRITE opcode is `0x02`. Bytes are MSB first.
- SDI data bus: byte-synchronized stream input for MP3, WMA, WAV PCM, WAV IMA ADPCM, MIDI, and test commands.
- DREQ: flow-control pin. When high, VS1003 can accept at least 32 bytes of SDI data or one SCI command. SCI writes pull DREQ low for a register-dependent execution time.
- Reset timing: hardware/software reset keeps DREQ low for at least 16600 XTALI cycles, about 1.35 ms at 12.288 MHz.
- Default SCI state: `SCI_MODE` starts as `0x0800` with `SM_SDINEW` set. `SCI_STATUS` reset value is documented as `0x003C`, then firmware quickly changes it toward `0x0038` and later `0x0030`.
- SCI register set: `MODE`, `STATUS`, `BASS`, `CLOCKF`, `DECODE_TIME`, `AUDATA`, `WRAM`, `WRAMADDR`, `HDAT0`, `HDAT1`, `AIADDR`, `VOL`, and `AICTRL0..3`.
- Decode observability: `SCI_AUDATA` reports sample rate/channel state; `SCI_HDAT0/1` expose stream header/status; `SCI_DECODE_TIME` counts decoded seconds.
- User RAM/plugin path: `SCI_WRAMADDR` + `SCI_WRAM` can access X/Y/instruction RAM and I/O space; `SCI_AIADDR` starts user application code.
- Supported content: MP3 MPEG 1/2/2.5 Layer III, WMA 4/7/8/9 except Pro/Lossless, RIFF WAV PCM and IMA ADPCM, General MIDI/SP-MIDI format 0.
- Tests: SDI can trigger sine, pin, memory, and SCI tests when `SM_TESTS` is enabled.

## Meaning Of "Full Emulation"

There are two realistic definitions:

1. Chip-internal full emulation: emulate VS_DSP4 instruction execution, ROM firmware, decode algorithms, RAM plugins, interrupt vectors, timers, DAC pipeline, ADC, UART, and exact DREQ timing.
2. 9288T-visible full emulation: emulate all behavior that 9288T firmware can observe through pins/registers: reset, SCI, SDI, DREQ, SO reads, stream status, plugin upload side effects, optional PCM output, and board-level interrupts or GPIO.

Strict chip-internal emulation is not practical from this PDF alone. The DSP core is proprietary, the ROM firmware is not provided, audio algorithms would not be bit-exact, and WMA has licensing constraints. The recommended route is 9288T-visible full emulation, with host-side audio decoding where real audio output is useful.

## Recommended Architecture

Build a standalone VS1003 model first, then connect it to the C33 bus through a small board adapter.

Core class shape:

```cpp
class Vs1003 {
public:
  void reset_hardware();
  void reset_software();
  void advance_cycles(uint64_t c33_cycles);

  bool dreq() const;
  uint16_t sci_read(uint8_t address);
  void sci_write(uint8_t address, uint16_t value);
  void sdi_write(std::span<const uint8_t> bytes);

  // Optional lower-level SPI pin/byte interface once board wiring is known.
  uint8_t spi_transfer_sci(uint8_t mosi);
  void spi_transfer_sdi(uint8_t mosi);
};
```

Internal state:

- 16 SCI registers plus `SCI_CHANGE`.
- DREQ busy-until timestamp, driven by reset time, SCI write worst-case times, and SDI FIFO space.
- SDI input FIFO with at least the documented 32-byte safety semantics.
- Audio FIFO model sized as 2048 stereo samples for pacing.
- WRAM/WRAMADDR memory windows for X, Y, instruction RAM, and I/O.
- Decode metadata state for `AUDATA`, `HDAT0/1`, `DECODE_TIME`, stream end, and mute/idle.
- Test-command parser for sine/memory/SCI tests.

Board adapter:

- Discover actual 9288T wiring by trace/logging. Candidate paths are C33 serial channels around `0x000401e0..0x000401f7`, port registers around `0x000402d*`, and extended I/O around `0x003000xx`.
- Implement a `Vs1003BusBridge` that translates the board's GPIO/SPI/serial accesses into `Vs1003` SCI/SDI operations.
- Keep this bridge separate from the device core so the VS1003 model can be unit-tested without booting the 9288T firmware.

Audio backend:

- Phase 1: no real decode. Accept streams, keep DREQ correct, detect common headers, update `HDAT`, `AUDATA`, and `DECODE_TIME`, and optionally drop/mute output.
- Phase 2: decode host-side PCM for useful audio inspection. Good candidates are small single-file decoders for MP3/WAV/IMA ADPCM, a MIDI synthesizer library for GM/SP-MIDI, and a guarded/optional WMA backend only if licensing and dependency choices are acceptable.
- Phase 3: model firmware-specific plugins. If the 9288T uploads known patches through `WRAM/AIADDR`, identify their signatures and emulate their visible effects. Only build a VS_DSP interpreter if uploaded code behavior becomes essential and cannot be modeled.

## Implementation Phases

### Phase A: Spec Harness

- Extract a register table and constants from the PDF into code-friendly form.
- Write standalone tests for reset defaults, `SCI_MODE`, `SCI_CLOCKF`, `SCI_VOL`, `SCI_WRAM/WRAMADDR`, DREQ busy windows, SDI test commands, and stream-end zero feeding.
- Define an audio sink abstraction: null sink, WAV file sink, and later live playback if needed.

### Phase B: Minimal 9288T Bring-Up Model

- DREQ starts low after reset and rises after the reset delay.
- SCI read/write works for all documented registers.
- `SM_RESET`, `SM_OUTOFWAV`, `SM_TESTS`, `SM_SDINEW`, `SM_SDISHARE`, and `SM_ADPCM` have visible effects.
- SDI accepts data and drains with a plausible decoder rate.
- `HDAT0/1`, `AUDATA`, and `DECODE_TIME` are good enough for firmware polling loops.
- No real audio output is required yet.

### Phase C: Host Audio Decode

- Add MP3 and WAV PCM/IMA ADPCM decode first.
- Add MIDI only if 9288T firmware uses MIDI resources.
- Treat WMA as optional/high-risk due to codec/IP/dependency issues.
- Generate PCM/WAV output for validation and UI/audio tooling.

### Phase D: Board Integration

- Add the bridge into the existing `Bus` only after the board connection is known.
- Use `--trace-tail`, memory watches, unknown access logs, and optional port-watch debug output to identify SPI transactions.
- Add focused C++ tests for the bridge and an integration smoke that boots firmware through the audio init path.

### Phase E: Advanced Compatibility

- Support `SCI_WRAM` plugin uploads by memory storage and known-plugin effect emulation.
- Add ADPCM recording path if firmware reads `HDAT1/HDAT0` in recording mode.
- Add tighter DREQ pacing only if firmware depends on timing beyond the documented command/FIFO behavior.

## Key Risks

- The PDF does not include VS_DSP4 ROM firmware or enough information for exact internal-chip emulation.
- Bit-exact MP3/WMA/MIDI output is unrealistic without the original firmware and licensed algorithm behavior.
- WMA decode is the highest legal/dependency risk.
- The current emulator has no known VS1003 board map yet, so the first integration task is signal discovery.
- If 9288T uploads VS1003 plugins and depends on their execution, a pure register/FIFO model may fail unless the plugin is recognized and modeled.
- DREQ timing is more important than analog/audio precision for firmware compatibility.

## Recommendation

Do not start with a VS_DSP4 CPU core. Start with an externally accurate VS1003 peripheral model and make it deterministic, testable, and independent of the C33 bus. Then integrate through a board bridge once the 9288T wiring is identified.

This gives the best path to making the existing C33 emulator call VS1003 successfully on x86:

1. Correct SCI/SDI/DREQ/reset behavior for firmware compatibility.
2. Header/status/decode-time behavior for polling loops.
3. Optional host PCM output for inspection.
4. Plugin and ADPCM behavior only when real firmware proves it needs them.

Estimated complexity:

- Minimal firmware-compatible model: moderate, roughly a few thousand lines plus tests.
- Useful audio output for MP3/WAV: moderate if using existing decoders.
- MIDI and WMA parity: high.
- Internal VS_DSP4/ROM-level emulation: very high and currently not justified by available information.
