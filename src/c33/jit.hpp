#pragma once

#include <array>
#include <cstdint>
#include <memory>

namespace c33 {

struct CpuState;
class Bus;

struct JitStats {
  std::uint64_t lookups = 0;
  std::uint64_t hits = 0;
  std::uint64_t compile_count = 0;
  std::uint64_t fallback_count = 0;
  std::uint64_t code_bytes = 0;
  std::uint64_t block_runs = 0;
  std::uint64_t block_instructions = 0;
  std::uint64_t block_compile_count = 0;
};

// A conservative baseline JIT for hot straight-line basic blocks. It emits
// W^X native x64 code only for instructions whose architectural effects are
// known, uses guarded Bus helpers for loads, and exits before unsupported or
// stateful instructions so the interpreter retains precise traps, firmware
// hooks, interrupt boundaries, and peripheral scheduling.
class BaselineJit {
public:
  BaselineJit();
  ~BaselineJit();
  BaselineJit(const BaselineJit &) = delete;
  BaselineJit &operator=(const BaselineJit &) = delete;
  BaselineJit(BaselineJit &&) noexcept;
  BaselineJit &operator=(BaselineJit &&) noexcept;

  void set_enabled(bool enabled);
  [[nodiscard]] bool enabled() const;
  [[nodiscard]] bool supported() const;
  [[nodiscard]] static constexpr bool may_compile(std::uint16_t opcode) {
    const auto instruction_class = static_cast<std::uint8_t>((opcode >> 13u) & 0x07u);
    if (instruction_class == 0u) {
      const auto low_kind = static_cast<std::uint8_t>((opcode >> 4u) & 0x03u);
      const auto table_index = static_cast<std::uint8_t>((opcode >> 6u) & 0x1fu);
      if (((opcode >> 9u) & 0x0fu) <= 3u && table_index == 0u &&
          (low_kind == 0u || low_kind == 2u)) {
        return true;
      }
      const auto jump_index = static_cast<std::uint8_t>((opcode >> 9u) & 0x1fu);
      return (opcode & 0x0100u) == 0u && jump_index >= 0b00100u && jump_index <= 0b01111u &&
             jump_index != 0b01110u;
    }
    if (instruction_class == 1u) {
      const auto subop = static_cast<std::uint8_t>((opcode >> 8u) & 0x1fu);
      const bool load = subop == 0b00000u || subop == 0b00001u || subop == 0b00100u ||
                        subop == 0b00101u || subop == 0b01000u || subop == 0b01001u ||
                        subop == 0b01100u || subop == 0b01101u || subop == 0b10000u ||
                        subop == 0b10001u;
      return load || subop == 0b00010u || subop == 0b00110u || subop == 0b01010u ||
             subop == 0b01110u;
    }
    if (instruction_class == 2u) {
      return ((opcode >> 10u) & 0x0fu) <= 4u;
    }
    if (instruction_class == 3u) {
      return ((opcode >> 10u) & 0x0fu) >= 0b1000u;
    }
    return instruction_class == 4u && ((opcode >> 11u) & 0x03u) == 0u;
  }
  [[nodiscard]] bool may_have_compiled_block(std::uint32_t pc) const {
    const auto bit = static_cast<std::uint32_t>((pc >> 1u) & 0xffffu);
    return (block_ready_bloom_[bit >> 6u] & (std::uint64_t{1} << (bit & 63u))) != 0;
  }
  bool try_execute(std::uint32_t pc, std::uint16_t opcode, CpuState &state);
  std::uint32_t try_execute_block(Bus &bus, CpuState &state, std::uint32_t max_instructions,
                                  void *stop_context,
                                  bool (*stop_before)(void *, std::uint32_t));
  void clear();
  [[nodiscard]] const JitStats &stats() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  std::array<std::uint64_t, 1024> block_ready_bloom_{};
};

} // namespace c33
