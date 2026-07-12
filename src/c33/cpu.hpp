#pragma once

#include "c33/bus.hpp"
#include "c33/jit.hpp"
#include "c33/psr.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace c33 {

enum class ExtMode : std::uint8_t {
  None,
  Immediate,
  Register,
  PostShift,
  RegisterPostShift,
  Condition,
};

enum class ExtShift : std::uint8_t {
  None,
  Sra,
  Srl,
  Sll,
};

struct ExtState {
  bool pending = false;
  ExtMode mode = ExtMode::None;
  std::uint8_t chunks = 0;
  std::uint32_t value = 0;
  std::uint8_t reg = 0;
  ExtShift shift = ExtShift::None;
  std::uint8_t shift_count = 0;
  std::uint8_t condition = 0;

  void clear() {
    pending = false;
    mode = ExtMode::None;
    chunks = 0;
    value = 0;
    reg = 0;
    shift = ExtShift::None;
    shift_count = 0;
    condition = 0;
  }
};

struct DelayState {
  bool pending = false;
  std::uint32_t target = 0;

  void clear() {
    pending = false;
    target = 0;
  }
};

struct RepeatState {
  bool active = false;
  std::uint32_t start = 0;
  std::uint32_t end = 0;
  std::uint64_t remaining = 0;

  void clear() {
    active = false;
    start = 0;
    end = 0;
    remaining = 0;
  }
};

struct ExternalInterruptState {
  static constexpr std::size_t kCount = 216;

  void clear() {
    pending.fill(false);
    level.fill(0);
  }

  std::array<bool, kCount> pending{};
  std::array<std::uint8_t, kCount> level{};
};

enum class HaltMode : std::uint8_t {
  None,
  Halt,
  Sleep,
};

struct CpuState {
  std::array<std::uint32_t, 16> r{};
  std::uint32_t pc = 0;
  Psr psr{};
  std::uint32_t sp = 0;
  std::uint32_t alr = 0;
  std::uint32_t ahr = 0;
  std::uint32_t ttbr = Bus::kRomBase;
  std::uint32_t dp = 0;
  std::uint32_t lco = 0;
  std::uint32_t lsa = 0;
  std::uint32_t lea = 0;
  std::uint32_t sor = 0;
  std::uint32_t idir = 0;
  std::uint32_t dbbr = 0;
  std::uint32_t usp = 0;
  std::uint32_t ssp = 0;
  std::array<std::uint8_t, 16> coprocessor{};
  std::uint8_t coprocessor_flags = 0;
  std::uint8_t last_coprocessor_command = 0;
  ExtState ext{};
  DelayState delay{};
  RepeatState repeat{};
  ExternalInterruptState external_interrupt{};
  HaltMode halt_mode = HaltMode::None;
  bool halted = false;
  bool faulted = false;
  std::uint64_t cycles = 0;

  void clear();
};

struct StepResult {
  bool ok = true;
  std::uint32_t pc = 0;
  std::uint16_t opcode = 0;
  std::string diagnostic;
};

class Cpu {
public:
  explicit Cpu(Bus &bus);

  void reset();
  StepResult step();
  bool request_external_interrupt(std::uint8_t index, std::uint8_t level);
  bool accept_pending_external_interrupt();
  void set_jit_enabled(bool enabled) { jit_.set_enabled(enabled); }
  void clear_jit_cache() { jit_.clear(); }
  [[nodiscard]] bool jit_enabled() const { return jit_.enabled(); }
  [[nodiscard]] bool jit_supported() const { return jit_.supported(); }
  [[nodiscard]] const JitStats &jit_stats() const { return jit_.stats(); }
  [[nodiscard]] bool jit_may_have_compiled_block(std::uint32_t pc) const {
    return jit_.may_have_compiled_block(pc);
  }
  std::uint32_t run_jit_block(std::uint32_t max_instructions, void *stop_context = nullptr,
                              bool (*stop_before)(void *, std::uint32_t) = nullptr);

  [[nodiscard]] CpuState &state() { return state_; }
  [[nodiscard]] const CpuState &state() const { return state_; }

private:
  static std::int32_t sign_extend(std::uint32_t value, unsigned bits);

  [[nodiscard]] std::uint32_t extended_simm6(std::uint16_t op) const;
  [[nodiscard]] std::uint32_t extended_uimm6(std::uint16_t op) const;
  [[nodiscard]] std::uint32_t sp_relative_address(std::uint16_t op, unsigned scale) const;
  [[nodiscard]] std::uint32_t dp_relative_address(std::uint16_t op, unsigned scale) const;
  void consume_ext();
  void schedule_delay(std::uint32_t target);
  void schedule_repeat(std::uint32_t start, std::uint32_t end, std::uint64_t iterations);
  void advance_repeat(std::uint32_t executed_pc);
  void enter_trap(std::uint8_t vector);
  void enter_maskable_interrupt(std::uint8_t vector, std::uint8_t level);
  void restore_stack_mode_after_psr_change(const Psr &old_psr);
  void repair_interrupt_return_frame();
  StepResult address_error(std::uint32_t pc, std::uint16_t op);
  StepResult undefined(std::uint32_t pc, std::uint16_t op, const char *reason);
  bool execute_softfloat_helper();

  StepResult execute_class0(std::uint32_t pc, std::uint16_t op);
  StepResult execute_class1(std::uint32_t pc, std::uint16_t op);
  StepResult execute_class2(std::uint32_t pc, std::uint16_t op);
  StepResult execute_class3(std::uint32_t pc, std::uint16_t op);
  StepResult execute_class4(std::uint32_t pc, std::uint16_t op);
  StepResult execute_class5(std::uint32_t pc, std::uint16_t op);
  StepResult execute_class6(std::uint32_t pc, std::uint16_t op);
  StepResult execute_class7(std::uint32_t pc, std::uint16_t op);

  void push32(std::uint32_t value);
  [[nodiscard]] std::uint32_t pop32();
  void set_load_nz(std::uint32_t value);
  [[nodiscard]] std::uint32_t read_special(std::uint8_t reg) const;
  void write_special(std::uint8_t reg, std::uint32_t value);

  Bus &bus_;
  CpuState state_{};
  BaselineJit jit_{};
};

} // namespace c33
