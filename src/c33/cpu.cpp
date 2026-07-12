#include "c33/cpu.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <sstream>

namespace c33 {
namespace {

constexpr std::uint8_t bits(std::uint16_t op, unsigned start, unsigned count) {
  return static_cast<std::uint8_t>((op >> start) & ((1u << count) - 1u));
}

constexpr std::uint32_t bit_field(std::uint16_t op, unsigned start, unsigned count) {
  return (static_cast<std::uint32_t>(op) >> start) & ((1u << count) - 1u);
}

std::string format_undefined(std::uint32_t pc, std::uint16_t op, const char *reason) {
  std::ostringstream out;
  out << "undefined C33 opcode at PC=0x" << std::hex << std::setw(8) << std::setfill('0') << pc
      << " op=0x" << std::setw(4) << op << ": " << reason;
  return out.str();
}

std::uint32_t align_pc(std::uint32_t pc) {
  return pc & 0x0ffffffeu;
}

bool data_address_aligned(std::uint32_t address, unsigned size) {
  return size <= 1 || (address & (size - 1u)) == 0;
}

std::uint32_t rotl32(std::uint32_t value, unsigned count) {
  count &= 31u;
  return count ? ((value << count) | (value >> (32u - count))) : value;
}

std::uint32_t rotr32(std::uint32_t value, unsigned count) {
  count &= 31u;
  return count ? ((value >> count) | (value << (32u - count))) : value;
}

std::uint32_t mirror_bytes(std::uint32_t value) {
  value = ((value >> 1) & 0x55555555u) | ((value & 0x55555555u) << 1);
  value = ((value >> 2) & 0x33333333u) | ((value & 0x33333333u) << 2);
  value = ((value >> 4) & 0x0f0f0f0fu) | ((value & 0x0f0f0f0fu) << 4);
  return value;
}

std::uint32_t mask_ttbr(std::uint32_t value) {
  return value & 0x0ffffc00u;
}

std::uint32_t saturate_signed(std::uint32_t value, std::int32_t min, std::int32_t max) {
  const auto signed_value = std::bit_cast<std::int32_t>(value);
  if (signed_value < min) {
    return static_cast<std::uint32_t>(min);
  }
  if (signed_value > max) {
    return static_cast<std::uint32_t>(max);
  }
  return value;
}

std::uint32_t saturate_unsigned(std::uint32_t value, std::uint32_t max) {
  const auto signed_value = std::bit_cast<std::int32_t>(value);
  if (signed_value < 0) {
    return 0;
  }
  if (value > max) {
    return max;
  }
  return value;
}

float float_from_bits(std::uint32_t bits) {
  return std::bit_cast<float>(bits);
}

std::uint32_t float_to_bits(float value) {
  return std::bit_cast<std::uint32_t>(value);
}

double double_from_words(std::uint32_t low, std::uint32_t high) {
  return std::bit_cast<double>((static_cast<std::uint64_t>(high) << 32u) | low);
}

void double_to_words(double value, std::uint32_t &low, std::uint32_t &high) {
  const auto bits = std::bit_cast<std::uint64_t>(value);
  low = static_cast<std::uint32_t>(bits);
  high = static_cast<std::uint32_t>(bits >> 32u);
}

bool signed_add64_overflow(std::uint64_t a, std::uint64_t b, std::uint64_t result) {
  const bool a_negative = (a & 0x8000000000000000ull) != 0;
  const bool b_negative = (b & 0x8000000000000000ull) != 0;
  const bool result_negative = (result & 0x8000000000000000ull) != 0;
  return a_negative == b_negative && result_negative != a_negative;
}

bool condition_holds(const Psr &psr, std::uint8_t condition) {
  switch (condition & 0x0fu) {
  case 0b0100:
    return !psr.z() && (psr.n() == psr.v());
  case 0b0101:
    return psr.n() == psr.v();
  case 0b0110:
    return psr.n() != psr.v();
  case 0b0111:
    return psr.z() || (psr.n() != psr.v());
  case 0b1000:
    return !psr.c() && !psr.z();
  case 0b1001:
    return !psr.c();
  case 0b1010:
    return psr.c();
  case 0b1011:
    return psr.c() || psr.z();
  case 0b1100:
    return psr.z();
  case 0b1101:
    return !psr.z();
  case 0b1110:
  case 0b1111:
    return !psr.z();
  default:
    return false;
  }
}

std::uint32_t apply_ext_shift(std::uint32_t value, ExtShift shift, std::uint8_t count) {
  switch (shift) {
  case ExtShift::Sra:
    return static_cast<std::uint32_t>(static_cast<std::int32_t>(value) >> (count & 0x03u));
  case ExtShift::Srl:
    return value >> (count & 0x03u);
  case ExtShift::Sll:
    return value << (count & 0x03u);
  case ExtShift::None:
  default:
    return value;
  }
}

} // namespace

void CpuState::clear() {
  r.fill(0);
  pc = 0;
  psr.set_value(0);
  sp = 0;
  alr = 0;
  ahr = 0;
  ttbr = Bus::kRomBase;
  dp = 0;
  lco = 0;
  lsa = 0;
  lea = 0;
  sor = 0;
  idir = 0;
  dbbr = 0;
  usp = 0;
  ssp = 0;
  coprocessor.fill(0);
  coprocessor_flags = 0;
  last_coprocessor_command = 0;
  ext.clear();
  delay.clear();
  repeat.clear();
  external_interrupt.clear();
  halt_mode = HaltMode::None;
  halted = false;
  faulted = false;
  cycles = 0;
}

Cpu::Cpu(Bus &bus) : bus_(bus) {}

std::uint32_t Cpu::run_jit_block(std::uint32_t max_instructions, void *stop_context,
                                 bool (*stop_before)(void *, std::uint32_t)) {
  if (!jit_.enabled() || state_.faulted || state_.halted || state_.ext.pending ||
      state_.delay.pending || state_.repeat.active) {
    return 0;
  }
  if (accept_pending_external_interrupt()) {
    return 1;
  }
  if (execute_softfloat_helper()) {
    return 1;
  }
  return jit_.try_execute_block(bus_, state_, max_instructions, stop_context, stop_before);
}

void Cpu::reset() {
  state_.clear();
  state_.pc = align_pc(bus_.read32(Bus::kRomBase));
}

StepResult Cpu::step() {
  if (state_.faulted) {
    return {false, state_.pc, 0, "CPU is faulted"};
  }

  if (accept_pending_external_interrupt()) {
    return {true, state_.pc, 0, {}};
  }

  if (state_.halted) {
    return {false, state_.pc, 0, "CPU is halted"};
  }

  if (execute_softfloat_helper()) {
    return {true, state_.pc, 0, {}};
  }

  const bool completing_delay = state_.delay.pending;
  const std::uint32_t delayed_target = state_.delay.target;
  state_.delay.clear();

  const std::uint32_t pc = state_.pc;
  const std::uint16_t op = bus_.fetch16(pc);
  state_.pc += 2;

  StepResult result;
  bool skip_for_condition = false;
  if (state_.ext.pending && state_.ext.mode == ExtMode::Condition) {
    skip_for_condition = !condition_holds(state_.psr, state_.ext.condition);
    consume_ext();
  }

  if (skip_for_condition) {
    state_.cycles += 1;
    result = {true, pc, op, {}};
  } else {
    switch (bits(op, 13, 3)) {
    case 0:
      result = execute_class0(pc, op);
      break;
    case 1:
      result = execute_class1(pc, op);
      break;
    case 2:
      result = execute_class2(pc, op);
      break;
    case 3:
      result = execute_class3(pc, op);
      break;
    case 4:
      result = execute_class4(pc, op);
      break;
    case 5:
      result = execute_class5(pc, op);
      break;
    case 6:
      result = execute_class6(pc, op);
      break;
    case 7:
      result = execute_class7(pc, op);
      break;
    default:
      result = undefined(pc, op, "instruction class is not implemented yet");
      break;
    }
  }

  if (result.ok && completing_delay && !state_.halted && !state_.faulted && state_.pc == pc + 2u) {
    state_.delay.clear();
    state_.pc = align_pc(delayed_target);
  }
  if (result.ok && !state_.halted && !state_.faulted) {
    advance_repeat(pc);
  }
  if (result.ok && !state_.halted && !state_.faulted) {
    accept_pending_external_interrupt();
  }
  return result;
}

bool Cpu::request_external_interrupt(std::uint8_t index, std::uint8_t level) {
  if (index >= ExternalInterruptState::kCount || state_.faulted) {
    return false;
  }

  state_.external_interrupt.pending[index] = true;
  state_.external_interrupt.level[index] = level & 0x0fu;
  return true;
}

std::int32_t Cpu::sign_extend(std::uint32_t value, unsigned bits) {
  const std::uint32_t sign = 1u << (bits - 1);
  const std::uint32_t mask = (bits == 32) ? 0xffffffffu : ((1u << bits) - 1u);
  value &= mask;
  return static_cast<std::int32_t>((value ^ sign) - sign);
}

std::uint32_t Cpu::extended_simm6(std::uint16_t op) const {
  const unsigned ext_bits = state_.ext.pending ? state_.ext.chunks * 13u : 0u;
  const std::uint32_t raw = (state_.ext.value << 6) | bits(op, 4, 6);
  return static_cast<std::uint32_t>(sign_extend(raw, ext_bits + 6u));
}

std::uint32_t Cpu::extended_uimm6(std::uint16_t op) const {
  return (state_.ext.value << 6) | bits(op, 4, 6);
}

std::uint32_t Cpu::sp_relative_address(std::uint16_t op, unsigned scale) const {
  std::uint32_t displacement = (state_.ext.value << 6) | bits(op, 4, 6);
  if (!state_.ext.pending) {
    displacement *= scale;
  }
  if (scale > 1) {
    displacement &= ~(scale - 1u);
  }
  return state_.sp + displacement;
}

std::uint32_t Cpu::dp_relative_address(std::uint16_t op, unsigned scale) const {
  std::uint32_t displacement = (state_.ext.value << 6) | bits(op, 4, 6);
  if (!state_.ext.pending) {
    displacement *= scale;
  }
  if (scale > 1) {
    displacement &= ~(scale - 1u);
  }
  return state_.dp + displacement;
}

void Cpu::consume_ext() {
  state_.ext.clear();
}

void Cpu::schedule_delay(std::uint32_t target) {
  state_.delay.pending = true;
  state_.delay.target = align_pc(target);
}

void Cpu::schedule_repeat(std::uint32_t start, std::uint32_t end, std::uint64_t iterations) {
  const std::uint32_t aligned_start = align_pc(start);
  const std::uint32_t aligned_end = align_pc(end);
  if (iterations == 0 || aligned_end < aligned_start) {
    state_.repeat.clear();
    return;
  }

  state_.repeat.active = true;
  state_.repeat.start = aligned_start;
  state_.repeat.end = aligned_end;
  state_.repeat.remaining = iterations;
}

void Cpu::advance_repeat(std::uint32_t executed_pc) {
  if (!state_.repeat.active || align_pc(executed_pc) != state_.repeat.end) {
    return;
  }

  if (state_.repeat.remaining > 0) {
    --state_.repeat.remaining;
  }
  if (state_.repeat.remaining == 0) {
    state_.repeat.clear();
    return;
  }

  state_.pc = state_.repeat.start;
}

void Cpu::enter_trap(std::uint8_t vector) {
  const auto saved_psr = state_.psr.value();
  if (!state_.psr.mo() && state_.ssp != 0) {
    state_.usp = state_.sp;
    state_.sp = state_.ssp;
    state_.psr.set_mo(true);
  }
  push32(state_.pc);
  push32(saved_psr);
  state_.psr.set_ie(false);
  state_.halt_mode = HaltMode::None;
  state_.halted = false;
  state_.ttbr = bus_.ttbr();
  state_.pc = align_pc(bus_.read32(state_.ttbr + static_cast<std::uint32_t>(vector) * 4u));
}

void Cpu::enter_maskable_interrupt(std::uint8_t vector, std::uint8_t level) {
  enter_trap(vector);
  state_.psr.set_il(level);
}

void Cpu::restore_stack_mode_after_psr_change(const Psr &old_psr) {
  if (old_psr.mo() == state_.psr.mo()) {
    return;
  }
  if (state_.psr.mo()) {
    state_.usp = state_.sp;
    if (state_.ssp != 0) {
      state_.sp = state_.ssp;
    }
  } else {
    state_.ssp = state_.sp;
    if (state_.usp != 0) {
      state_.sp = state_.usp;
    }
  }
}

void Cpu::repair_interrupt_return_frame() {
  const auto is_plausible_psr = [](std::uint32_t value) {
    return (value & ~Psr::kVisibleMask) == 0;
  };
  const auto is_plausible_pc = [](std::uint32_t value) {
    const auto pc = align_pc(value);
    if (pc == 0 || pc >= 0x0ffff000u) {
      return false;
    }
    return (pc >= Bus::kExternalSdramBase && pc < 0x03000000u) || pc < 0x00040000u;
  };

  for (std::uint32_t offset = 0; offset <= 32u; offset += 4u) {
    const auto psr = bus_.read32(state_.sp + offset);
    const auto pc = bus_.read32(state_.sp + offset + 4u);
    if (!is_plausible_psr(psr) || !is_plausible_pc(pc)) {
      continue;
    }
    state_.sp += offset;
    return;
  }
}

bool Cpu::accept_pending_external_interrupt() {
  if (state_.ext.pending || state_.delay.pending || state_.repeat.active || !state_.psr.ie()) {
    return false;
  }

  std::uint8_t selected_index = 0;
  std::uint8_t selected_level = 0;
  bool selected = false;
  for (std::size_t index = 0; index < ExternalInterruptState::kCount; ++index) {
    if (!state_.external_interrupt.pending[index]) {
      continue;
    }
    const auto level = static_cast<std::uint8_t>(state_.external_interrupt.level[index] & 0x0fu);
    if (level <= state_.psr.il()) {
      continue;
    }
    if (!selected || level > selected_level) {
      selected = true;
      selected_index = static_cast<std::uint8_t>(index);
      selected_level = level;
    }
  }

  if (!selected) {
    return false;
  }

  const std::uint8_t vector = static_cast<std::uint8_t>(16u + selected_index);
  state_.external_interrupt.pending[selected_index] = false;
  state_.external_interrupt.level[selected_index] = 0;
  enter_maskable_interrupt(vector, selected_level);
  state_.cycles += 4;
  return true;
}

bool Cpu::execute_softfloat_helper() {
  static constexpr std::uint32_t kSubsf3 = 0x02084c38u;
  static constexpr std::uint32_t kD300RelinkedSubsf3 = 0x02084de8u;
  static constexpr std::uint32_t kAdddf3 = 0x02084a30u;
  static constexpr std::uint32_t kD300RelinkedAdddf3 = 0x02084be0u;
  static constexpr std::uint32_t kSubdf3 = 0x02084a2au;
  static constexpr std::uint32_t kD300RelinkedSubdf3 = 0x02084bdau;
  static constexpr std::uint32_t kAddsf3 = 0x02084c3eu;
  static constexpr std::uint32_t kD300RelinkedAddsf3 = 0x02084deeu;
  static constexpr std::uint32_t kDivsf3 = 0x02084fc0u;
  static constexpr std::uint32_t kD300RelinkedDivsf3 = 0x02085170u;
  static constexpr std::uint32_t kDivdf3 = 0x02084da2u;
  static constexpr std::uint32_t kD300RelinkedDivdf3 = 0x02084f52u;
  static constexpr std::uint32_t kExtendsfdf2 = 0x0208512eu;
  static constexpr std::uint32_t kD300RelinkedExtendsfdf2 = 0x020852deu;
  static constexpr std::uint32_t kEqdf2 = 0x02085208u;
  static constexpr std::uint32_t kD300RelinkedEqdf2 = 0x020853b8u;
  static constexpr std::uint32_t kNedf2 = 0x02085214u;
  static constexpr std::uint32_t kD300RelinkedNedf2 = 0x020853c4u;
  static constexpr std::uint32_t kGtdf2 = 0x02085220u;
  static constexpr std::uint32_t kD300RelinkedGtdf2 = 0x020853d0u;
  static constexpr std::uint32_t kGedf2 = 0x0208522cu;
  static constexpr std::uint32_t kD300RelinkedGedf2 = 0x020853dcu;
  static constexpr std::uint32_t kLtdf2 = 0x02085238u;
  static constexpr std::uint32_t kD300RelinkedLtdf2 = 0x020853e8u;
  static constexpr std::uint32_t kLedf2 = 0x02085244u;
  static constexpr std::uint32_t kD300RelinkedLedf2 = 0x020853f4u;
  static constexpr std::uint32_t kLtsf2 = 0x020852c6u;
  static constexpr std::uint32_t kD300RelinkedLtsf2 = 0x02085476u;
  static constexpr std::uint32_t kFixunsdfsi = 0x02085330u;
  static constexpr std::uint32_t kD300RelinkedFixunsdfsi = 0x020854e0u;
  static constexpr std::uint32_t kFixsfsi = 0x020853acu;
  static constexpr std::uint32_t kD300RelinkedFixsfsi = 0x0208555cu;
  static constexpr std::uint32_t kFloatsidf = 0x0208540cu;
  static constexpr std::uint32_t kD300RelinkedFloatsidf = 0x020855bcu;
  static constexpr std::uint32_t kFloatsisf = 0x02085488u;
  static constexpr std::uint32_t kD300RelinkedFloatsisf = 0x02085638u;
  static constexpr std::uint32_t kMuldf3 = 0x020854fau;
  static constexpr std::uint32_t kD300RelinkedMuldf3 = 0x020856aau;
  static constexpr std::uint32_t kMulsf3 = 0x020856fau;
  static constexpr std::uint32_t kD300RelinkedMulsf3 = 0x020858aau;
  static constexpr std::uint32_t kNegdf2 = 0x02085842u;
  static constexpr std::uint32_t kD300RelinkedNegdf2 = 0x020859f2u;
  static constexpr std::uint32_t kTruncdfsf2 = 0x0208587cu;
  static constexpr std::uint32_t kD300RelinkedTruncdfsf2 = 0x02085a2cu;

  const auto return_from_helper = [&]() {
    state_.pc = align_pc(pop32());
    state_.cycles += 8;
    state_.ext.clear();
    state_.delay.clear();
  };
  const auto binary_float = [&](auto op) {
    state_.r[4] = float_to_bits(op(float_from_bits(state_.r[6]), float_from_bits(state_.r[7])));
    return_from_helper();
    return true;
  };

  switch (state_.pc) {
  case kSubsf3:
  case kD300RelinkedSubsf3:
    return binary_float([](float lhs, float rhs) { return lhs - rhs; });
  case kAdddf3:
  case kD300RelinkedAdddf3:
    double_to_words(double_from_words(state_.r[6], state_.r[7]) + double_from_words(state_.r[8], state_.r[9]),
                    state_.r[4], state_.r[5]);
    return_from_helper();
    return true;
  case kSubdf3:
  case kD300RelinkedSubdf3:
    double_to_words(double_from_words(state_.r[6], state_.r[7]) - double_from_words(state_.r[8], state_.r[9]),
                    state_.r[4], state_.r[5]);
    return_from_helper();
    return true;
  case kAddsf3:
  case kD300RelinkedAddsf3:
    return binary_float([](float lhs, float rhs) { return lhs + rhs; });
  case kDivsf3:
  case kD300RelinkedDivsf3:
    return binary_float([](float lhs, float rhs) { return lhs / rhs; });
  case kDivdf3:
  case kD300RelinkedDivdf3:
    double_to_words(double_from_words(state_.r[6], state_.r[7]) / double_from_words(state_.r[8], state_.r[9]),
                    state_.r[4], state_.r[5]);
    return_from_helper();
    return true;
  case kMulsf3:
  case kD300RelinkedMulsf3:
    return binary_float([](float lhs, float rhs) { return lhs * rhs; });
  case kExtendsfdf2:
  case kD300RelinkedExtendsfdf2:
    double_to_words(static_cast<double>(float_from_bits(state_.r[6])), state_.r[4], state_.r[5]);
    return_from_helper();
    return true;
  case kMuldf3:
  case kD300RelinkedMuldf3:
    double_to_words(double_from_words(state_.r[6], state_.r[7]) * double_from_words(state_.r[8], state_.r[9]),
                    state_.r[4], state_.r[5]);
    return_from_helper();
    return true;
  case kTruncdfsf2:
  case kD300RelinkedTruncdfsf2:
    state_.r[4] = float_to_bits(static_cast<float>(double_from_words(state_.r[6], state_.r[7])));
    return_from_helper();
    return true;
  case kNegdf2:
  case kD300RelinkedNegdf2:
    double_to_words(-double_from_words(state_.r[6], state_.r[7]), state_.r[4], state_.r[5]);
    return_from_helper();
    return true;
  case kEqdf2:
  case kD300RelinkedEqdf2:
    state_.r[4] = double_from_words(state_.r[6], state_.r[7]) == double_from_words(state_.r[8], state_.r[9]) ? 0u : 1u;
    return_from_helper();
    return true;
  case kNedf2:
  case kD300RelinkedNedf2:
    state_.r[4] = double_from_words(state_.r[6], state_.r[7]) != double_from_words(state_.r[8], state_.r[9]) ? 1u : 0u;
    return_from_helper();
    return true;
  case kGtdf2:
  case kD300RelinkedGtdf2:
    state_.r[4] = double_from_words(state_.r[6], state_.r[7]) > double_from_words(state_.r[8], state_.r[9]) ? 1u : 0u;
    return_from_helper();
    return true;
  case kGedf2:
  case kD300RelinkedGedf2:
    state_.r[4] = double_from_words(state_.r[6], state_.r[7]) < double_from_words(state_.r[8], state_.r[9])
                      ? 0xffffffffu
                      : 0u;
    return_from_helper();
    return true;
  case kLtdf2:
  case kD300RelinkedLtdf2:
    state_.r[4] = double_from_words(state_.r[6], state_.r[7]) < double_from_words(state_.r[8], state_.r[9])
                      ? 0xffffffffu
                      : 0u;
    return_from_helper();
    return true;
  case kLedf2:
  case kD300RelinkedLedf2:
    state_.r[4] = double_from_words(state_.r[6], state_.r[7]) > double_from_words(state_.r[8], state_.r[9]) ? 1u : 0u;
    return_from_helper();
    return true;
  case kLtsf2:
  case kD300RelinkedLtsf2:
    state_.r[4] = float_from_bits(state_.r[6]) < float_from_bits(state_.r[7]) ? 0xffffffffu : 0;
    return_from_helper();
    return true;
  case kFloatsisf:
  case kD300RelinkedFloatsisf:
    state_.r[4] = float_to_bits(static_cast<float>(std::bit_cast<std::int32_t>(state_.r[6])));
    return_from_helper();
    return true;
  case kFloatsidf:
  case kD300RelinkedFloatsidf:
    double_to_words(static_cast<double>(std::bit_cast<std::int32_t>(state_.r[6])), state_.r[4], state_.r[5]);
    return_from_helper();
    return true;
  case kFixsfsi:
  case kD300RelinkedFixsfsi: {
    const float value = float_from_bits(state_.r[6]);
    if (std::isnan(value)) {
      state_.r[4] = 0;
    } else if (value >= static_cast<float>(std::numeric_limits<std::int32_t>::max())) {
      state_.r[4] = static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max());
    } else if (value <= static_cast<float>(std::numeric_limits<std::int32_t>::min())) {
      state_.r[4] = static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::min());
    } else {
      state_.r[4] = static_cast<std::uint32_t>(static_cast<std::int32_t>(value));
    }
    return_from_helper();
    return true;
  }
  case kFixunsdfsi:
  case kD300RelinkedFixunsdfsi: {
    const double value = double_from_words(state_.r[6], state_.r[7]);
    if (std::isnan(value)) {
      state_.r[4] = 0;
    } else if (value >= static_cast<double>(std::numeric_limits<std::uint32_t>::max())) {
      state_.r[4] = std::numeric_limits<std::uint32_t>::max();
    } else if (value <= 0.0) {
      state_.r[4] = 0;
    } else {
      state_.r[4] = static_cast<std::uint32_t>(value);
    }
    return_from_helper();
    return true;
  }
  default:
    return false;
  }
}

StepResult Cpu::address_error(std::uint32_t pc, std::uint16_t op) {
  state_.pc = pc;
  state_.ext.clear();
  state_.delay.clear();
  enter_trap(6);
  state_.cycles += 4;
  return {true, pc, op, {}};
}

StepResult Cpu::undefined(std::uint32_t pc, std::uint16_t op, const char *reason) {
  state_.faulted = true;
  state_.ext.clear();
  state_.delay.clear();
  state_.repeat.clear();
  state_.external_interrupt.clear();
  return {false, pc, op, format_undefined(pc, op, reason)};
}

StepResult Cpu::execute_class0(std::uint32_t pc, std::uint16_t op) {
  const std::uint8_t low_kind = bits(op, 4, 2);
  const std::uint8_t table_index = bits(op, 6, 5);
  const std::uint8_t reg = bits(op, 0, 4);

  if (bits(op, 9, 4) <= 0b0011 && low_kind == 0) {
    if (state_.ext.pending) {
      return undefined(pc, op, "EXT is not valid for this class 0 opcode");
    }

    switch (table_index) {
    case 0b00000:
      state_.cycles += 1;
      return {true, pc, op, {}};

    case 0b00001:
      state_.halt_mode = HaltMode::Sleep;
      state_.halted = true;
      state_.cycles += 1;
      return {true, pc, op, {}};

    case 0b00010:
      if (reg != 0) {
        return undefined(pc, op, "invalid halt encoding");
      }
      state_.halt_mode = HaltMode::Halt;
      state_.halted = true;
      state_.cycles += 1;
      return {true, pc, op, {}};

    case 0b00011:
      write_special(reg, pop32());
      state_.cycles += 1;
      return {true, pc, op, {}};

    case 0b01000:
      for (int i = reg; i >= 0; --i) {
        push32(state_.r[static_cast<std::size_t>(i)]);
      }
      state_.cycles += reg + 1u;
      return {true, pc, op, {}};

    case 0b01001:
      for (std::uint8_t i = 0; i <= reg; ++i) {
        state_.r[static_cast<std::size_t>(i)] = pop32();
      }
      state_.cycles += reg + 1u;
      return {true, pc, op, {}};

    case 0b01011:
      state_.pc = align_pc(pc + state_.r[reg]);
      state_.cycles += 1;
      return {true, pc, op, {}};

    case 0b01111:
      schedule_delay(pc + state_.r[reg]);
      state_.cycles += 1;
      return {true, pc, op, {}};

    case 0b10000:
      if (reg != 0) {
        return undefined(pc, op, "invalid brk encoding");
      }
      enter_trap(0);
      state_.cycles += 4;
      return {true, pc, op, {}};

    case 0b10001:
      if (reg != 0) {
        return undefined(pc, op, "invalid retd encoding");
      }
      state_.r[0] = bus_.read32(0x0000000cu);
      state_.pc = align_pc(bus_.read32(0x00000008u));
      state_.cycles += 4;
      return {true, pc, op, {}};

    case 0b10010:
      if ((reg & 0x0cu) != 0) {
        return undefined(pc, op, "invalid int encoding");
      }
      enter_trap(static_cast<std::uint8_t>(12u + (reg & 0x03u)));
      state_.cycles += 4;
      return {true, pc, op, {}};

    case 0b10011:
      if (reg != 0) {
        return undefined(pc, op, "invalid reti encoding");
      }
      repair_interrupt_return_frame();
      {
        const auto old_psr = state_.psr;
        const auto new_psr = pop32();
        const auto new_pc = pop32();
        state_.psr.set_value(new_psr);
        state_.pc = align_pc(new_pc);
        restore_stack_mode_after_psr_change(old_psr);
      }
      state_.cycles += 4;
      return {true, pc, op, {}};

    case 0b11000:
      push32(state_.pc);
      state_.pc = align_pc(state_.r[reg]);
      state_.cycles += 2;
      return {true, pc, op, {}};

    case 0b11001:
      if (reg != 0) {
        return undefined(pc, op, "invalid ret encoding");
      }
      state_.pc = align_pc(pop32());
      state_.cycles += 2;
      return {true, pc, op, {}};

    case 0b11010:
      state_.pc = align_pc(state_.r[reg]);
      state_.cycles += 1;
      return {true, pc, op, {}};

    case 0b11011:
      repair_interrupt_return_frame();
      {
        const auto old_psr = state_.psr;
        const auto new_psr = pop32();
        const auto new_pc = pop32();
        state_.psr.set_value(new_psr);
        state_.pc = align_pc(new_pc);
        restore_stack_mode_after_psr_change(old_psr);
      }
      state_.cycles += 4;
      return {true, pc, op, {}};

    case 0b11100:
      push32(state_.pc + 2);
      schedule_delay(state_.r[reg]);
      state_.cycles += 2;
      return {true, pc, op, {}};

    case 0b11101:
      if (reg != 0) {
        return undefined(pc, op, "invalid ret.d encoding");
      }
      schedule_delay(pop32());
      state_.cycles += 2;
      return {true, pc, op, {}};

    case 0b11110:
      schedule_delay(state_.r[reg]);
      state_.cycles += 1;
      return {true, pc, op, {}};

    default:
      return undefined(pc, op, "class 0 opcode is not implemented yet");
    }
  }

  if (bits(op, 9, 4) <= 0b0011 && low_kind == 2 && table_index == 0b00000) {
    if (state_.ext.pending) {
      return undefined(pc, op, "EXT is not valid for nop alias");
    }
    state_.cycles += 1;
    return {true, pc, op, {}};
  }

  if (bits(op, 9, 4) <= 0b0011 &&
      ((low_kind == 0 && table_index == 0b01010) ||
       (low_kind == 2 && table_index >= 0b01000 && table_index <= 0b01011) ||
       (low_kind == 3 && table_index >= 0b01000 && table_index <= 0b01011))) {
    switch (table_index) {
    case 0b01000:
      if (low_kind == 3) {
        const std::uint32_t divisor = state_.r[reg];
        if (divisor == 0) {
          enter_trap(4);
          state_.cycles += 4;
          return {true, pc, op, {}};
        }
        const std::uint32_t dividend = state_.alr;
        state_.alr = dividend / divisor;
        state_.ahr = dividend % divisor;
        state_.psr.set_ds(false);
        state_.psr.set_n(false);
        consume_ext();
        state_.cycles += 1;
        return {true, pc, op, {}};
      }
      for (int i = reg; i >= 0; --i) {
        push32(state_.r[static_cast<std::size_t>(i)]);
      }
      consume_ext();
      state_.cycles += reg + 1u;
      return {true, pc, op, {}};

    case 0b01001:
      if (low_kind == 3) {
        const std::uint32_t divisor = state_.r[reg];
        if (divisor == 0) {
          enter_trap(4);
          state_.cycles += 4;
          return {true, pc, op, {}};
        }
        const auto dividend = std::bit_cast<std::int32_t>(state_.alr);
        const auto signed_divisor = std::bit_cast<std::int32_t>(divisor);
        const std::int64_t quotient = static_cast<std::int64_t>(dividend) / signed_divisor;
        const std::int64_t remainder = static_cast<std::int64_t>(dividend) % signed_divisor;
        state_.alr = static_cast<std::uint32_t>(quotient);
        state_.ahr = static_cast<std::uint32_t>(remainder);
        state_.psr.set_ds(dividend < 0);
        state_.psr.set_n(signed_divisor < 0);
        consume_ext();
        state_.cycles += 1;
        return {true, pc, op, {}};
      }
      for (std::uint8_t i = 0; i <= reg; ++i) {
        state_.r[static_cast<std::size_t>(i)] = pop32();
      }
      consume_ext();
      state_.cycles += reg + 1u;
      return {true, pc, op, {}};

    case 0b01010:
      schedule_repeat(pc + 2, pc + 2, static_cast<std::uint64_t>(state_.r[reg]) + 1u);
      consume_ext();
      state_.cycles += 1;
      return {true, pc, op, {}};

    case 0b01011:
      if (low_kind == 0 || low_kind == 2) {
        state_.pc = align_pc(pc + state_.r[reg]);
        consume_ext();
        state_.cycles += 1;
        return {true, pc, op, {}};
      }
      schedule_repeat(pc + 2, pc + 2, static_cast<std::uint64_t>(reg) + 1u);
      consume_ext();
      state_.cycles += 1;
      return {true, pc, op, {}};

    default:
      break;
    }
  }

  if (bits(op, 9, 4) <= 0b0011 &&
      ((low_kind == 3 && (table_index == 0b00010 || table_index == 0b00011)) ||
       (low_kind == 2 && table_index == 0b00011))) {
    if (state_.ext.pending) {
      return undefined(pc, op, "EXT is not valid for special-register stack opcode");
    }
    if (table_index == 0b00010) {
      push32(read_special(reg));
    } else {
      write_special(reg, pop32());
    }
    state_.cycles += 1;
    return {true, pc, op, {}};
  }

  if (bits(op, 9, 4) <= 0b0011 && low_kind == 1) {
    if (state_.ext.pending && table_index != 0b01101) {
      return undefined(pc, op, "EXT is not valid for this class 0 opcode");
    }

    switch (table_index) {
    case 0b00000:
      push32(state_.r[static_cast<std::size_t>(reg)]);
      state_.cycles += 1;
      return {true, pc, op, {}};

    case 0b00001:
      state_.r[reg] = pop32();
      state_.cycles += 1;
      return {true, pc, op, {}};

    case 0b00010:
      push32(read_special(reg));
      state_.cycles += 1;
      return {true, pc, op, {}};

    case 0b00011:
      write_special(reg, pop32());
      state_.cycles += 1;
      return {true, pc, op, {}};

    case 0b00100:
    case 0b00101: {
      const bool halfword_rhs = table_index == 0b00101;
      const std::uint8_t count_reg = reg;
      const std::uint8_t lhs_reg = static_cast<std::uint8_t>((reg + 1u) & 0x0fu);
      const std::uint8_t rhs_reg = static_cast<std::uint8_t>((reg + 2u) & 0x0fu);
      std::uint32_t lhs_address = state_.r[lhs_reg];
      std::uint32_t rhs_address = state_.r[rhs_reg];
      std::uint64_t accumulator = (static_cast<std::uint64_t>(state_.ahr) << 32) | state_.alr;

      if (state_.r[count_reg] != 0 &&
          (!data_address_aligned(lhs_address, 4) ||
           !data_address_aligned(rhs_address, halfword_rhs ? 2u : 4u))) {
        return address_error(pc, op);
      }

      for (std::uint32_t i = 0; i < state_.r[count_reg]; ++i) {
        const auto lhs = std::bit_cast<std::int32_t>(bus_.read32(lhs_address));
        const auto rhs = halfword_rhs ? static_cast<std::int32_t>(std::bit_cast<std::int16_t>(bus_.read16(rhs_address)))
                                      : std::bit_cast<std::int32_t>(bus_.read32(rhs_address));
        const std::uint64_t term = static_cast<std::uint64_t>(static_cast<std::int64_t>(lhs) * rhs);
        const std::uint64_t result = accumulator + term;

        if (signed_add64_overflow(accumulator, term, result)) {
          state_.psr.set_mo(true);
        }

        accumulator = result;
        lhs_address += 4;
        rhs_address += halfword_rhs ? 2u : 4u;
      }

      state_.alr = static_cast<std::uint32_t>(accumulator);
      state_.ahr = static_cast<std::uint32_t>(accumulator >> 32);
      state_.r[count_reg] = 0;
      state_.r[lhs_reg] = lhs_address;
      state_.r[rhs_reg] = rhs_address;
      state_.cycles += 1;
      return {true, pc, op, {}};
    }

    case 0b00110:
      state_.alr = 0;
      state_.ahr = 0;
      state_.psr.set_mo(false);
      state_.cycles += 1;
      return {true, pc, op, {}};

    case 0b00111:
      state_.psr.set_value((state_.psr.value() & ~0x0fu) | (state_.coprocessor_flags & 0x0fu));
      state_.cycles += 1;
      return {true, pc, op, {}};

    case 0b01101: {
      const std::uint32_t a = state_.ext.pending ? state_.dp : state_.r[reg];
      const std::uint32_t b = state_.ext.pending ? state_.ext.value : state_.dp;
      const std::uint64_t result = static_cast<std::uint64_t>(a) + b;
      state_.r[reg] = static_cast<std::uint32_t>(result);
      state_.psr.set_nzvc_add(a, b, result);
      consume_ext();
      state_.cycles += 1;
      return {true, pc, op, {}};
    }

    case 0b01000:
    case 0b01001: {
      const bool signed_division = table_index == 0b01001;
      const std::uint32_t divisor = state_.r[reg];
      if (divisor == 0) {
        enter_trap(4);
        state_.cycles += 4;
        return {true, pc, op, {}};
      }

      if (signed_division) {
        const auto dividend = std::bit_cast<std::int32_t>(state_.alr);
        const auto signed_divisor = std::bit_cast<std::int32_t>(divisor);
        const std::int64_t quotient = static_cast<std::int64_t>(dividend) / signed_divisor;
        const std::int64_t remainder = static_cast<std::int64_t>(dividend) % signed_divisor;
        state_.alr = static_cast<std::uint32_t>(quotient);
        state_.ahr = static_cast<std::uint32_t>(remainder);
        state_.psr.set_ds(dividend < 0);
        state_.psr.set_n(signed_divisor < 0);
      } else {
        const std::uint32_t dividend = state_.alr;
        state_.alr = dividend / divisor;
        state_.ahr = dividend % divisor;
        state_.psr.set_ds(false);
        state_.psr.set_n(false);
      }
      state_.cycles += 1;
      return {true, pc, op, {}};
    }

    case 0b01010:
      schedule_repeat(pc + 2, pc + 2, static_cast<std::uint64_t>(state_.r[reg]) + 1u);
      state_.cycles += 1;
      return {true, pc, op, {}};

    case 0b01011:
      schedule_repeat(pc + 2, pc + 2, static_cast<std::uint64_t>(reg) + 1u);
      state_.cycles += 1;
      return {true, pc, op, {}};

    default:
      return undefined(pc, op, "class 0 opcode is not implemented yet");
    }
  }

  const std::uint8_t jump_index = bits(op, 9, 5);
  if (jump_index >= 0b00100) {
    const bool delayed = (op & 0x0100u) != 0;

    std::uint32_t raw = bit_field(op, 0, 8) << 1;
    unsigned imm_bits = 9;
    if (state_.ext.pending) {
      raw |= (state_.ext.value & 0x1fffu) << 9;
      imm_bits = 22;
      if (state_.ext.chunks == 2) {
        raw |= ((state_.ext.value >> 16) & 0x03ffu) << 22;
        imm_bits = 32;
      }
    }
    const auto displacement = static_cast<std::uint32_t>(sign_extend(raw, imm_bits));
    const std::uint32_t target = align_pc(pc + displacement);

    bool take = false;
    switch (jump_index) {
    case 0b00100:
      take = !state_.psr.z() && (state_.psr.n() == state_.psr.v());
      break;
    case 0b00101:
      take = state_.psr.n() == state_.psr.v();
      break;
    case 0b00110:
      take = state_.psr.n() != state_.psr.v();
      break;
    case 0b00111:
      take = state_.psr.z() || (state_.psr.n() != state_.psr.v());
      break;
    case 0b01000:
      take = !state_.psr.c() && !state_.psr.z();
      break;
    case 0b01001:
      take = !state_.psr.c();
      break;
    case 0b01010:
      take = state_.psr.c();
      break;
    case 0b01011:
      take = state_.psr.c() || state_.psr.z();
      break;
    case 0b01100:
      take = state_.psr.z();
      break;
    case 0b01101:
      take = !state_.psr.z();
      break;
    case 0b01110:
      push32(delayed ? state_.pc + 2 : state_.pc);
      if (delayed) {
        schedule_delay(target);
      } else {
        state_.pc = target;
      }
      consume_ext();
      state_.cycles += 2;
      return {true, pc, op, {}};
    case 0b01111:
      if (delayed) {
        schedule_delay(target);
      } else {
        state_.pc = target;
      }
      consume_ext();
      state_.cycles += 1;
      return {true, pc, op, {}};
    default:
      return undefined(pc, op, "invalid class 0 jump group");
    }

    if (take) {
      if (delayed) {
        schedule_delay(target);
      } else {
        state_.pc = target;
      }
    }
    consume_ext();
    state_.cycles += 1;
    return {true, pc, op, {}};
  }

  return undefined(pc, op, "class 0 opcode is not implemented yet");
}

StepResult Cpu::execute_class1(std::uint32_t pc, std::uint16_t op) {
  const std::uint8_t subop = bits(op, 8, 5);
  const std::uint8_t rd = bits(op, 0, 4);
  const std::uint8_t rs = bits(op, 4, 4);
  if (subop == 0b11111 || subop == 0b11011) {
    if (state_.ext.pending) {
      return undefined(pc, op, "ADV EXT prefix cannot follow a pending EXT");
    }

    if (subop == 0b11111) {
      if (rd <= 3) {
        state_.ext.mode = ExtMode::Register;
      } else if (rd >= 4 && rd <= 15) {
        state_.ext.mode = ExtMode::RegisterPostShift;
        state_.ext.shift_count = rd & 0x03u;
        if (rd < 8) {
          state_.ext.shift = ExtShift::Sra;
        } else if (rd < 12) {
          state_.ext.shift = ExtShift::Srl;
        } else {
          state_.ext.shift = ExtShift::Sll;
        }
      } else {
        return undefined(pc, op, "unsupported ADV EXT register form");
      }
      state_.ext.reg = rs;
    } else {
      if ((op & 0xfffcu) == 0x3b00u) {
        state_.r[15] = 0;
        state_.psr.set_nz(state_.r[15]);
        state_.cycles += 1;
        return {true, pc, op, {}};
      }
      if (rs == 0 && rd >= 4 && rd <= 15) {
        state_.ext.mode = ExtMode::PostShift;
        state_.ext.shift_count = rd & 0x03u;
        if (rd < 8) {
          state_.ext.shift = ExtShift::Sra;
        } else if (rd < 12) {
          state_.ext.shift = ExtShift::Srl;
        } else {
          state_.ext.shift = ExtShift::Sll;
        }
      } else if (rs >= 1 && rs <= 3) {
        state_.ext.mode = ExtMode::PostShift;
        state_.ext.shift = ExtShift::Sll;
        state_.ext.shift_count = 3;
      } else if (rs >= 4 && rs <= 15) {
        state_.ext.mode = ExtMode::Condition;
        state_.ext.condition = rs >= 14 ? 13 : rs;
      } else {
        return undefined(pc, op, "unsupported ADV EXT prefix form");
      }
    }

    state_.ext.pending = true;
    state_.cycles += 1;
    return {true, pc, op, {}};
  }

  const bool has_ext = state_.ext.pending && state_.ext.mode == ExtMode::Immediate;
  const bool has_register_ext = state_.ext.pending &&
                                (state_.ext.mode == ExtMode::Register ||
                                 state_.ext.mode == ExtMode::RegisterPostShift);
  const bool has_post_shift_ext = state_.ext.pending &&
                                  (state_.ext.mode == ExtMode::PostShift ||
                                   state_.ext.mode == ExtMode::RegisterPostShift);
  const std::uint32_t ext_displacement = state_.ext.value;
  const std::uint32_t ext_operand = state_.ext.value;

  const auto prefixed_lhs = [&]() {
    return has_register_ext ? state_.r[state_.ext.reg] : state_.r[rd];
  };

  const auto prefixed_result = [&](std::uint32_t value) {
    return has_post_shift_ext ? apply_ext_shift(value, state_.ext.shift, state_.ext.shift_count) : value;
  };

  const auto memory_address = [&](std::uint8_t base_reg) {
    std::uint32_t address = state_.r[base_reg];
    if (has_ext) {
      address += ext_displacement;
    }
    if (has_register_ext) {
      address += state_.r[state_.ext.reg];
    }
    return address;
  };

  const auto load = [&](unsigned size, bool signed_load, bool postincrement) {
    const std::uint32_t address = memory_address(rs);
    if (!data_address_aligned(address, size)) {
      return false;
    }
    std::uint32_t value = 0;
    switch (size) {
    case 1:
      value = bus_.read8(address);
      if (signed_load) {
        value = static_cast<std::uint32_t>(sign_extend(value, 8));
      }
      break;
    case 2:
      value = bus_.read16(address);
      if (signed_load) {
        value = static_cast<std::uint32_t>(sign_extend(value, 16));
      }
      break;
    case 4:
      value = bus_.read32(address);
      break;
    }
    value = prefixed_result(value);
    state_.r[rd] = value;
    set_load_nz(value);
    if (postincrement) {
      state_.r[rs] += size;
    }
    return true;
  };

  const auto store = [&](unsigned size, bool postincrement) {
    const std::uint32_t address = memory_address(rs);
    if (!data_address_aligned(address, size)) {
      return false;
    }
    const std::uint32_t value = prefixed_result(state_.r[rd]);
    switch (size) {
    case 1:
      bus_.write8(address, static_cast<std::uint8_t>(value));
      break;
    case 2:
      bus_.write16(address, static_cast<std::uint16_t>(value));
      break;
    case 4:
      bus_.write32(address, value);
      break;
    }
    if (postincrement) {
      state_.r[rs] += size;
    }
    return true;
  };

  switch (subop) {
  case 0b00000:
    if (!load(1, true, false)) {
      return address_error(pc, op);
    }
    break;
  case 0b00001:
    if (state_.ext.pending) {
      return undefined(pc, op, "EXT is not valid for post-increment load");
    }
    if (!load(1, true, true)) {
      return address_error(pc, op);
    }
    break;
  case 0b00010: {
    const std::uint32_t a = has_ext ? state_.r[rs] : prefixed_lhs();
    const std::uint32_t b = has_ext ? ext_operand : state_.r[rs];
    const std::uint64_t result = static_cast<std::uint64_t>(a) + b;
    state_.r[rd] = prefixed_result(static_cast<std::uint32_t>(result));
    state_.psr.set_nzvc_add(a, b, result);
    state_.psr.set_nz(state_.r[rd]);
    break;
  }
  case 0b00011:
    if (has_ext) {
      return undefined(pc, op, "immediate EXT is not valid for class 1 shift");
    }
    state_.r[rd] = prefixed_result(prefixed_lhs() >> (bits(op, 4, 4) + 16u));
    state_.psr.set_nz(state_.r[rd]);
    break;
  case 0b00100:
    if (!load(1, false, false)) {
      return address_error(pc, op);
    }
    break;
  case 0b00101:
    if (state_.ext.pending) {
      return undefined(pc, op, "EXT is not valid for post-increment load");
    }
    if (!load(1, false, true)) {
      return address_error(pc, op);
    }
    break;
  case 0b00110: {
    const std::uint32_t a = has_ext ? state_.r[rs] : prefixed_lhs();
    const std::uint32_t b = has_ext ? ext_operand : state_.r[rs];
    const std::uint64_t result = static_cast<std::uint64_t>(a) - b;
    state_.r[rd] = prefixed_result(static_cast<std::uint32_t>(result));
    state_.psr.set_nzvc_sub(a, b, result);
    state_.psr.set_nz(state_.r[rd]);
    break;
  }
  case 0b00111:
    if (has_ext) {
      return undefined(pc, op, "immediate EXT is not valid for class 1 shift");
    }
    state_.r[rd] = prefixed_result(prefixed_lhs() << (bits(op, 4, 4) + 16u));
    state_.psr.set_nz(state_.r[rd]);
    break;
  case 0b01000:
    if (!load(2, true, false)) {
      return address_error(pc, op);
    }
    break;
  case 0b01001:
    if (state_.ext.pending) {
      return undefined(pc, op, "EXT is not valid for post-increment load");
    }
    if (!load(2, true, true)) {
      return address_error(pc, op);
    }
    break;
  case 0b01010: {
    if (has_ext) {
      return undefined(pc, op, "EXT is not valid for cmp rd,rs");
    }
    const std::uint32_t a = prefixed_lhs();
    const std::uint32_t b = state_.r[rs];
    const std::uint64_t result = static_cast<std::uint64_t>(a) - b;
    const std::uint32_t shifted = prefixed_result(static_cast<std::uint32_t>(result));
    state_.psr.set_nzvc_sub(a, b, result);
    state_.psr.set_nz(shifted);
    break;
  }
  case 0b01011:
    if (has_ext) {
      return undefined(pc, op, "immediate EXT is not valid for class 1 shift");
    }
    state_.r[rd] = prefixed_result(static_cast<std::uint32_t>(static_cast<std::int32_t>(prefixed_lhs()) >>
                                                        (bits(op, 4, 4) + 16u)));
    state_.psr.set_nz(state_.r[rd]);
    break;
  case 0b10011:
    if (has_ext) {
      return undefined(pc, op, "immediate EXT is not valid for class 1 rotate");
    }
    state_.r[rd] = prefixed_result(rotr32(prefixed_lhs(), bits(op, 4, 4) + 16u));
    state_.psr.set_nz(state_.r[rd]);
    break;
  case 0b01100:
    if (!load(2, false, false)) {
      return address_error(pc, op);
    }
    break;
  case 0b01101:
    if (state_.ext.pending) {
      return undefined(pc, op, "EXT is not valid for post-increment load");
    }
    if (!load(2, false, true)) {
      return address_error(pc, op);
    }
    break;
  case 0b01110:
    if (has_ext) {
      return undefined(pc, op, "EXT is not valid for ld.w rd,rs");
    }
    state_.r[rd] = prefixed_result(has_register_ext ? state_.r[state_.ext.reg] : state_.r[rs]);
    break;
  case 0b01111:
    if (has_ext) {
      return undefined(pc, op, "immediate EXT is not valid for class 1 shift");
    }
    state_.r[rd] = prefixed_result(prefixed_lhs() << (bits(op, 4, 4) + 16u));
    state_.psr.set_nz(state_.r[rd]);
    break;
  case 0b10000:
    if (!load(4, false, false)) {
      return address_error(pc, op);
    }
    break;
  case 0b10001:
    if (state_.ext.pending) {
      return undefined(pc, op, "EXT is not valid for post-increment load");
    }
    if (!load(4, false, true)) {
      return address_error(pc, op);
    }
    break;
  case 0b10010:
    state_.r[rd] = prefixed_result((has_ext ? state_.r[rs] : prefixed_lhs()) &
                                   (has_ext ? ext_operand : state_.r[rs]));
    state_.psr.set_nz(state_.r[rd]);
    break;
  case 0b10100:
    if (!store(1, false)) {
      return address_error(pc, op);
    }
    break;
  case 0b10101:
    if (state_.ext.pending) {
      return undefined(pc, op, "EXT is not valid for post-increment store");
    }
    if (!store(1, true)) {
      return address_error(pc, op);
    }
    break;
  case 0b10110:
    state_.r[rd] = prefixed_result((has_ext ? state_.r[rs] : prefixed_lhs()) |
                                   (has_ext ? ext_operand : state_.r[rs]));
    state_.psr.set_nz(state_.r[rd]);
    break;
  case 0b10111:
    if (has_ext) {
      return undefined(pc, op, "immediate EXT is not valid for class 1 rotate");
    }
    state_.r[rd] = prefixed_result(rotl32(prefixed_lhs(), bits(op, 4, 4) + 16u));
    state_.psr.set_nz(state_.r[rd]);
    break;
  case 0b11000:
    if (!store(2, false)) {
      return address_error(pc, op);
    }
    break;
  case 0b11001:
    if (state_.ext.pending) {
      return undefined(pc, op, "EXT is not valid for post-increment store");
    }
    if (!store(2, true)) {
      return address_error(pc, op);
    }
    break;
  case 0b11010:
    state_.r[rd] = prefixed_result((has_ext ? state_.r[rs] : prefixed_lhs()) ^
                                   (has_ext ? ext_operand : state_.r[rs]));
    state_.psr.set_nz(state_.r[rd]);
    break;
  case 0b11100:
    if (!store(4, false)) {
      return address_error(pc, op);
    }
    break;
  case 0b11101:
    if (state_.ext.pending) {
      return undefined(pc, op, "EXT is not valid for post-increment store");
    }
    if (!store(4, true)) {
      return address_error(pc, op);
    }
    break;
  case 0b11110:
    if (has_ext) {
      return undefined(pc, op, "EXT is not valid for not rd,rs");
    }
    state_.r[rd] = prefixed_result(~(has_register_ext ? state_.r[state_.ext.reg] : state_.r[rs]));
    state_.psr.set_nz(state_.r[rd]);
    break;
  default:
    return undefined(pc, op, "class 1 opcode is not implemented yet");
  }

  consume_ext();
  state_.cycles += 1;
  return {true, pc, op, {}};
}

StepResult Cpu::execute_class2(std::uint32_t pc, std::uint16_t op) {
  const std::uint8_t subop = bits(op, 10, 4);
  const std::uint8_t rd = bits(op, 0, 4);

  switch (subop) {
  case 0b0000: {
    const auto value = static_cast<std::uint32_t>(sign_extend(bus_.read8(sp_relative_address(op, 1)), 8));
    state_.r[rd] = value;
    set_load_nz(value);
    break;
  }
  case 0b0001: {
    const auto value = static_cast<std::uint32_t>(bus_.read8(sp_relative_address(op, 1)));
    state_.r[rd] = value;
    set_load_nz(value);
    break;
  }
  case 0b0010: {
    const auto value = static_cast<std::uint32_t>(sign_extend(bus_.read16(sp_relative_address(op, 2)), 16));
    state_.r[rd] = value;
    set_load_nz(value);
    break;
  }
  case 0b0011: {
    const auto value = static_cast<std::uint32_t>(bus_.read16(sp_relative_address(op, 2)));
    state_.r[rd] = value;
    set_load_nz(value);
    break;
  }
  case 0b0100: {
    const auto value = bus_.read32(sp_relative_address(op, 4));
    state_.r[rd] = value;
    set_load_nz(value);
    break;
  }
  case 0b0101:
    bus_.write8(sp_relative_address(op, 1), static_cast<std::uint8_t>(state_.r[rd]));
    break;
  case 0b0110:
    bus_.write16(sp_relative_address(op, 2), static_cast<std::uint16_t>(state_.r[rd]));
    break;
  case 0b0111:
    bus_.write32(sp_relative_address(op, 4), state_.r[rd]);
    break;
  default:
    return undefined(pc, op, "invalid class 2 opcode");
  }

  consume_ext();
  state_.cycles += 1;
  return {true, pc, op, {}};
}

StepResult Cpu::execute_class3(std::uint32_t pc, std::uint16_t op) {
  const std::uint8_t subop = bits(op, 10, 4);
  const std::uint8_t rd = bits(op, 0, 4);

  switch (subop) {
  case 0b1000: {
    const std::uint32_t imm = extended_uimm6(op);
    const std::uint64_t result = static_cast<std::uint64_t>(state_.r[rd]) + imm;
    const std::uint32_t a = state_.r[rd];
    state_.r[rd] = static_cast<std::uint32_t>(result);
    state_.psr.set_nzvc_add(a, imm, result);
    break;
  }
  case 0b1001: {
    const std::uint32_t imm = extended_uimm6(op);
    const std::uint32_t a = state_.r[rd];
    const std::uint64_t result = static_cast<std::uint64_t>(a) - imm;
    state_.r[rd] = static_cast<std::uint32_t>(result);
    state_.psr.set_nzvc_sub(a, imm, result);
    break;
  }
  case 0b1010: {
    const std::uint32_t imm = extended_simm6(op);
    const std::uint32_t a = state_.r[rd];
    const std::uint64_t result = static_cast<std::uint64_t>(a) - imm;
    state_.psr.set_nzvc_sub(a, imm, result);
    break;
  }
  case 0b1011:
    state_.r[rd] = extended_simm6(op);
    state_.psr.set_nz(state_.r[rd]);
    break;
  case 0b1100:
    state_.r[rd] &= extended_simm6(op);
    state_.psr.set_nz(state_.r[rd]);
    break;
  case 0b1101:
    state_.r[rd] |= extended_simm6(op);
    state_.psr.set_nz(state_.r[rd]);
    break;
  case 0b1110:
    state_.r[rd] ^= extended_simm6(op);
    state_.psr.set_nz(state_.r[rd]);
    break;
  case 0b1111:
    state_.r[rd] = ~extended_simm6(op);
    state_.psr.set_nz(state_.r[rd]);
    break;
  default:
    return undefined(pc, op, "class 3 opcode is not implemented yet");
  }

  consume_ext();
  state_.cycles += 1;
  return {true, pc, op, {}};
}

StepResult Cpu::execute_class4(std::uint32_t pc, std::uint16_t op) {
  if (bit_field(op, 11, 2) == 0) {
    if (state_.ext.pending) {
      return undefined(pc, op, "EXT is not valid for stack adjustment");
    }
    const std::uint32_t imm = bit_field(op, 0, 10) * 4u;
    if (op & 0x0400u) {
      state_.sp -= imm;
    } else {
      state_.sp += imm;
    }
    state_.cycles += 1;
    return {true, pc, op, {}};
  }

  const std::uint8_t subop = bits(op, 8, 5);
  const std::uint8_t rd = bits(op, 0, 4);
  const std::uint8_t rs_or_imm = bits(op, 4, 4);
  const bool has_immediate_ext = state_.ext.pending && state_.ext.mode == ExtMode::Immediate;
  const bool has_register_ext = state_.ext.pending &&
                                (state_.ext.mode == ExtMode::Register ||
                                 state_.ext.mode == ExtMode::RegisterPostShift);
  const bool has_post_shift_ext = state_.ext.pending &&
                                  (state_.ext.mode == ExtMode::PostShift ||
                                   state_.ext.mode == ExtMode::RegisterPostShift);
  const bool has_adv_ext = state_.ext.pending && state_.ext.mode != ExtMode::Immediate;

  if (has_immediate_ext) {
    return undefined(pc, op, "immediate EXT is not valid for class 4");
  }

  const auto prefixed_source = [&](std::uint8_t reg) {
    return has_register_ext ? state_.r[state_.ext.reg] : state_.r[reg];
  };

  const auto prefixed_result = [&](std::uint32_t value) {
    return has_post_shift_ext ? apply_ext_shift(value, state_.ext.shift, state_.ext.shift_count) : value;
  };

  const auto finish_nz = [&](std::uint32_t value) {
    state_.r[rd] = prefixed_result(value);
    state_.psr.set_nz(state_.r[rd]);
    consume_ext();
    state_.cycles += 1;
    return StepResult{true, pc, op, {}};
  };

  switch (subop) {
  case 0b01010:
  case 0b01110: {
    const bool scan_one = subop == 0b01110;
    const std::uint8_t high_byte = static_cast<std::uint8_t>(prefixed_source(rs_or_imm) >> 24);
    std::uint32_t position = 8;
    for (std::uint32_t i = 0; i < 8; ++i) {
      const bool bit_set = (high_byte & (0x80u >> i)) != 0;
      if (bit_set == scan_one) {
        position = i;
        break;
      }
    }

    state_.r[rd] = prefixed_result(position);
    state_.psr.set_nz(state_.r[rd]);
    state_.psr.set_v(false);
    state_.psr.set_c(position == 8);
    consume_ext();
    state_.cycles += 1;
    return {true, pc, op, {}};
  }

  case 0b01011:
  case 0b01111: {
    if (has_adv_ext) {
      return undefined(pc, op, "ADV EXT is not valid for division setup");
    }
    const std::uint32_t divisor = state_.r[rs_or_imm];
    if (divisor == 0) {
      enter_trap(4);
      state_.cycles += 4;
      return {true, pc, op, {}};
    }

    if (subop == 0b01011) {
      const bool negative_dividend = (state_.alr & 0x80000000u) != 0;
      state_.ahr = negative_dividend ? 0xffffffffu : 0u;
      state_.psr.set_ds(negative_dividend);
      state_.psr.set_n((divisor & 0x80000000u) != 0);
    } else {
      state_.ahr = 0;
      state_.psr.set_ds(false);
      state_.psr.set_n(false);
    }
    state_.cycles += 1;
    return {true, pc, op, {}};
  }

  case 0b10010:
    return finish_nz(((prefixed_source(rs_or_imm) & 0x000000ffu) << 24) |
                     ((prefixed_source(rs_or_imm) & 0x0000ff00u) << 8) |
                     ((prefixed_source(rs_or_imm) & 0x00ff0000u) >> 8) |
                     ((prefixed_source(rs_or_imm) & 0xff000000u) >> 24));

  case 0b11010:
    return finish_nz((prefixed_source(rs_or_imm) << 16) | (prefixed_source(rs_or_imm) >> 16));

  case 0b10011: {
    if (has_adv_ext) {
      return undefined(pc, op, "ADV EXT is not valid for division step");
    }
    const std::uint32_t divisor = state_.r[rs_or_imm];
    state_.ahr = (state_.ahr << 1) | (state_.alr >> 31);
    state_.alr <<= 1;

    const std::uint32_t ahr = state_.ahr;
    std::uint32_t tmp = 0;
    bool quotient_bit = false;
    const bool ds = state_.psr.ds();
    const bool n = state_.psr.n();
    if (!ds) {
      if (!n) {
        tmp = ahr - divisor;
        quotient_bit = tmp <= ahr;
      } else {
        tmp = ahr + divisor;
        quotient_bit = tmp < ahr;
      }
    } else {
      if (!n) {
        tmp = ahr + divisor;
        quotient_bit = tmp >= ahr;
      } else {
        tmp = ahr - divisor;
        quotient_bit = tmp > ahr;
      }
    }
    if (quotient_bit) {
      state_.ahr = tmp;
      state_.alr |= 1u;
    }
    state_.cycles += 1;
    return {true, pc, op, {}};
  }

  case 0b10110:
    return finish_nz(mirror_bytes(prefixed_source(rs_or_imm)));

  case 0b10111:
    if (has_adv_ext) {
      return undefined(pc, op, "ADV EXT is not valid for division step");
    }
    if (state_.psr.ds()) {
      const std::uint32_t divisor = state_.r[rs_or_imm];
      const std::uint32_t tmp = state_.psr.n() ? (state_.ahr - divisor) : (state_.ahr + divisor);
      if (tmp == 0) {
        state_.ahr = 0;
        state_.alr += 1;
      }
    }
    state_.cycles += 1;
    return {true, pc, op, {}};

  case 0b11011:
    if (has_adv_ext) {
      return undefined(pc, op, "ADV EXT is not valid for division step");
    }
    if (state_.psr.ds() != state_.psr.n()) {
      state_.alr = 0u - state_.alr;
    }
    state_.cycles += 1;
    return {true, pc, op, {}};

  case 0b11110:
    return finish_nz(saturate_signed(prefixed_source(rs_or_imm), -128, 127));

  case 0b11111:
    return finish_nz(saturate_unsigned(prefixed_source(rs_or_imm), 0xffu));

  default:
    break;
  }

  const bool register_count = (subop & 1u) != 0;
  const unsigned count = register_count ? (state_.r[rs_or_imm] & 31u) : rs_or_imm;
  const std::uint32_t original = prefixed_source(rd);
  std::uint32_t result = original;

  switch (subop) {
  case 0b01000:
  case 0b01001:
    result = original >> count;
    break;
  case 0b01100:
  case 0b01101:
  case 0b10100:
  case 0b10101:
    result = original << count;
    break;
  case 0b10000:
  case 0b10001:
    result = static_cast<std::uint32_t>(static_cast<std::int32_t>(original) >> count);
    break;
  case 0b11000:
  case 0b11001:
    result = rotr32(original, count);
    break;
  case 0b11100:
  case 0b11101:
    result = rotl32(original, count);
    break;
  default:
    return undefined(pc, op, "class 4 opcode is not implemented yet");
  }

  state_.r[rd] = prefixed_result(result);
  state_.psr.set_nz(result);
  state_.psr.set_nz(state_.r[rd]);
  consume_ext();
  state_.cycles += 1;
  return {true, pc, op, {}};
}

StepResult Cpu::execute_class5(std::uint32_t pc, std::uint16_t op) {
  const std::uint8_t op1 = bits(op, 10, 3);
  const std::uint8_t op2 = bits(op, 8, 2);
  const std::uint8_t rd = bits(op, 0, 4);
  const std::uint8_t rs = bits(op, 4, 4);
  const bool has_ext = state_.ext.pending;

  const std::uint8_t subop = bits(op, 8, 5);
  if ((op & 0xffc0u) == 0xbf00u) {
    if (has_ext) {
      return undefined(pc, op, "EXT is not valid for do.c");
    }
    state_.last_coprocessor_command = static_cast<std::uint8_t>(op & 0x3fu);
    state_.cycles += 1;
    return {true, pc, op, {}};
  }

  if (subop == 0b10110 || subop == 0b10111 || subop == 0b11101 || subop == 0b11110) {
    if (has_ext) {
      return undefined(pc, op, "EXT is not valid for class 5 saturation forms");
    }
    if (subop == 0b10110) {
      state_.r[rd] = saturate_signed(state_.r[rs], -32768, 32767);
    } else if (subop == 0b10111) {
      state_.r[rd] = saturate_unsigned(state_.r[rs], 0xffffu);
    } else if (subop == 0b11101) {
      if (state_.psr.v()) {
        state_.r[rd] = state_.psr.n() ? 0x7fffffffu : 0x80000000u;
      } else {
        state_.r[rd] = state_.r[rs];
      }
    } else {
      state_.r[rd] = state_.psr.c() ? 0xffffffffu : state_.r[rs];
    }
    state_.psr.set_nz(state_.r[rd]);
    state_.cycles += 1;
    return {true, pc, op, {}};
  }

  const bool psrset_form = (op & 0xffc0u) == 0xbf40u;
  const bool psrclr_form = (op & 0xffc0u) == 0xbf80u;
  if (psrset_form || psrclr_form) {
    if (has_ext) {
      return undefined(pc, op, "EXT is not valid for psrset/psrclr");
    }
    const std::uint32_t mask = 1u << bits(op, 0, 5);
    if (psrset_form) {
      state_.psr.set_value(state_.psr.value() | mask);
    } else {
      state_.psr.set_value(state_.psr.value() & ~mask);
    }
    state_.cycles += 1;
    return {true, pc, op, {}};
  }

  switch (op2) {
  case 0b00:
    switch (op1) {
    case 0b000:
      if (has_ext) {
        return undefined(pc, op, "EXT is not valid for ld.w special,rs");
      }
      write_special(rd, state_.r[rs]);
      break;

    case 0b001:
      if (has_ext) {
        return undefined(pc, op, "EXT is not valid for ld.w rd,special");
      }
      state_.r[rd] = read_special(rs);
      break;

    case 0b010:
    case 0b011:
    case 0b100:
    case 0b101: {
      const std::uint32_t address = state_.r[rs] + (has_ext ? state_.ext.value : 0u);
      const std::uint8_t bit = rd & 0x07u;
      const std::uint8_t mask = static_cast<std::uint8_t>(1u << bit);
      const std::uint8_t value = bus_.read8(address);

      if (op1 == 0b010) {
        state_.psr.set_z((value & mask) == 0);
      } else {
        std::uint8_t updated = value;
        if (op1 == 0b011) {
          updated = static_cast<std::uint8_t>(value & ~mask);
        } else if (op1 == 0b100) {
          updated = static_cast<std::uint8_t>(value | mask);
        } else {
          updated = static_cast<std::uint8_t>(value ^ mask);
        }
        bus_.write8(address, updated);
      }
      break;
    }

    case 0b110: {
      if (has_ext) {
        return undefined(pc, op, "EXT is not valid for adc");
      }
      const std::uint32_t a = state_.r[rd];
      const std::uint32_t b = state_.r[rs];
      const std::uint32_t carry = state_.psr.c() ? 1u : 0u;
      const std::uint64_t result64 = static_cast<std::uint64_t>(a) + b + carry;
      const std::uint32_t result = static_cast<std::uint32_t>(result64);
      const std::int64_t signed_result = static_cast<std::int64_t>(std::bit_cast<std::int32_t>(a)) +
                                         static_cast<std::int64_t>(std::bit_cast<std::int32_t>(b)) +
                                         carry;

      state_.r[rd] = result;
      state_.psr.set_nz(result);
      state_.psr.set_c(result64 > 0xffffffffull);
      state_.psr.set_v(signed_result < std::numeric_limits<std::int32_t>::min() ||
                       signed_result > std::numeric_limits<std::int32_t>::max());
      break;
    }

    case 0b111: {
      if (has_ext) {
        return undefined(pc, op, "EXT is not valid for sbc");
      }
      const std::uint32_t a = state_.r[rd];
      const std::uint32_t b = state_.r[rs];
      const std::uint32_t carry = state_.psr.c() ? 1u : 0u;
      const std::uint64_t subtrahend = static_cast<std::uint64_t>(b) + carry;
      const std::uint64_t result64 = static_cast<std::uint64_t>(a) - subtrahend;
      const std::uint32_t result = static_cast<std::uint32_t>(result64);
      const std::int64_t signed_result = static_cast<std::int64_t>(std::bit_cast<std::int32_t>(a)) -
                                         static_cast<std::int64_t>(std::bit_cast<std::int32_t>(b)) -
                                         carry;

      state_.r[rd] = result;
      state_.psr.set_nz(result);
      state_.psr.set_c(static_cast<std::uint64_t>(a) < subtrahend);
      state_.psr.set_v(signed_result < std::numeric_limits<std::int32_t>::min() ||
                       signed_result > std::numeric_limits<std::int32_t>::max());
      break;
    }
    }
    break;

  case 0b01:
    if (has_ext) {
      return undefined(pc, op, "EXT is not valid for class 5 conversion/coprocessor/loop forms");
    }
    switch (op1) {
    case 0b000:
      state_.r[rd] = static_cast<std::uint32_t>(sign_extend(state_.r[rs] & 0xffu, 8));
      set_load_nz(state_.r[rd]);
      break;
    case 0b001:
      state_.r[rd] = state_.r[rs] & 0xffu;
      set_load_nz(state_.r[rd]);
      break;
    case 0b010:
      state_.r[rd] = static_cast<std::uint32_t>(sign_extend(state_.r[rs] & 0xffffu, 16));
      set_load_nz(state_.r[rd]);
      break;
    case 0b011:
      state_.r[rd] = state_.r[rs] & 0xffffu;
      set_load_nz(state_.r[rd]);
      break;
    case 0b100:
      state_.r[rd] = (state_.r[rd] & 0xffffff00u) | state_.coprocessor[rs];
      break;
    case 0b101:
      state_.coprocessor[rs] = static_cast<std::uint8_t>(state_.r[rd] & 0xffu);
      break;
    case 0b110:
      schedule_repeat(pc + 2, state_.r[rs], static_cast<std::uint64_t>(state_.r[rd]) + 1u);
      break;
    default:
      return undefined(pc, op, "invalid class 5 conversion/coprocessor/loop opcode");
    }
    break;

  case 0b10: {
    if (has_ext) {
      return undefined(pc, op, "EXT is not valid for class 5 multiply/loop forms");
    }

    if (op1 == 0b110) {
      schedule_repeat(pc + 2, pc + 2 + static_cast<std::uint32_t>(rs) * 2u,
                      static_cast<std::uint64_t>(state_.r[rd]) + 1u);
      break;
    }

    std::uint64_t product = 0;
    switch (op1) {
    case 0b000:
      product = static_cast<std::uint64_t>(
          static_cast<std::int64_t>(std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(state_.r[rd]))) *
          static_cast<std::int64_t>(std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(state_.r[rs]))));
      break;
    case 0b001:
      product = static_cast<std::uint64_t>(state_.r[rd] & 0xffffu) * (state_.r[rs] & 0xffffu);
      break;
    case 0b010:
      product = static_cast<std::uint64_t>(
          static_cast<std::int64_t>(std::bit_cast<std::int32_t>(state_.r[rd])) *
          static_cast<std::int64_t>(std::bit_cast<std::int32_t>(state_.r[rs])));
      break;
    case 0b011:
      product = static_cast<std::uint64_t>(state_.r[rd]) * state_.r[rs];
      break;
    case 0b100: {
      const std::uint8_t count_reg = rs;
      const std::uint8_t lhs_reg = static_cast<std::uint8_t>((rs + 1u) & 0x0fu);
      const std::uint8_t rhs_reg = static_cast<std::uint8_t>((rs + 2u) & 0x0fu);
      std::uint32_t lhs_address = state_.r[lhs_reg];
      std::uint32_t rhs_address = state_.r[rhs_reg];
      std::uint64_t accumulator = (static_cast<std::uint64_t>(state_.ahr) << 32) | state_.alr;

      if (state_.r[count_reg] != 0 &&
          (!data_address_aligned(lhs_address, 2) || !data_address_aligned(rhs_address, 2))) {
        return address_error(pc, op);
      }

      for (std::uint32_t i = 0; i < state_.r[count_reg]; ++i) {
        const auto lhs = std::bit_cast<std::int16_t>(bus_.read16(lhs_address));
        const auto rhs = std::bit_cast<std::int16_t>(bus_.read16(rhs_address));
        const auto product32 = static_cast<std::int32_t>(lhs) * static_cast<std::int32_t>(rhs);
        const std::uint64_t term = static_cast<std::uint64_t>(static_cast<std::int64_t>(product32));
        const std::uint64_t result = accumulator + term;

        if (signed_add64_overflow(accumulator, term, result)) {
          state_.psr.set_mo(true);
        }

        accumulator = result;
        lhs_address += 2;
        rhs_address += 2;
      }

      state_.alr = static_cast<std::uint32_t>(accumulator);
      state_.ahr = static_cast<std::uint32_t>(accumulator >> 32);
      state_.r[count_reg] = 0;
      state_.r[lhs_reg] = lhs_address;
      state_.r[rhs_reg] = rhs_address;
      consume_ext();
      state_.cycles += 1;
      return {true, pc, op, {}};
    }
    default:
      return undefined(pc, op, "invalid class 5 multiply opcode");
    }

    state_.alr = static_cast<std::uint32_t>(product);
    state_.ahr = static_cast<std::uint32_t>(product >> 32);
    break;
  }

  case 0b11: {
    if (has_ext) {
      return undefined(pc, op, "EXT is not valid for class 5 MAC1/loop forms");
    }

    if (op1 == 0b110) {
      schedule_repeat(pc + 2, pc + 2 + static_cast<std::uint32_t>(rs) * 2u,
                      static_cast<std::uint64_t>(rd) + 1u);
      break;
    }

    std::uint64_t term = 0;
    bool accumulate = false;
    switch (op1) {
    case 0b000:
      term = static_cast<std::uint64_t>(
          static_cast<std::int64_t>(std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(state_.r[rd]))) *
          static_cast<std::int64_t>(std::bit_cast<std::int32_t>(state_.r[rs])));
      break;
    case 0b001:
      term = static_cast<std::uint64_t>(
          static_cast<std::int64_t>(std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(state_.r[rd]))) *
          static_cast<std::int64_t>(std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(state_.r[rs]))));
      accumulate = true;
      break;
    case 0b010:
      term = static_cast<std::uint64_t>(
          static_cast<std::int64_t>(std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(state_.r[rd]))) *
          static_cast<std::int64_t>(std::bit_cast<std::int32_t>(state_.r[rs])));
      accumulate = true;
      break;
    case 0b100:
      term = static_cast<std::uint64_t>(
          static_cast<std::int64_t>(std::bit_cast<std::int32_t>(state_.r[rd])) *
          static_cast<std::int64_t>(std::bit_cast<std::int32_t>(state_.r[rs])));
      accumulate = true;
      break;
    default:
      return undefined(pc, op, "invalid class 5 MAC1 opcode");
    }

    if (accumulate) {
      const std::uint64_t accumulator = (static_cast<std::uint64_t>(state_.ahr) << 32) | state_.alr;
      const std::uint64_t result = accumulator + term;
      if (signed_add64_overflow(accumulator, term, result)) {
        state_.psr.set_mo(true);
      }
      state_.alr = static_cast<std::uint32_t>(result);
      state_.ahr = static_cast<std::uint32_t>(result >> 32);
    } else {
      state_.alr = static_cast<std::uint32_t>(term);
      state_.ahr = static_cast<std::uint32_t>(term >> 32);
    }
    break;
  }

  default:
    return undefined(pc, op, "class 5 opcode is not implemented yet");
  }

  consume_ext();
  state_.cycles += 1;
  return {true, pc, op, {}};
}

StepResult Cpu::execute_class6(std::uint32_t pc, std::uint16_t op) {
  const std::uint32_t imm13 = op & 0x1fffu;
  if (state_.ext.pending && state_.ext.mode != ExtMode::Immediate) {
    return undefined(pc, op, "immediate EXT cannot follow an ADV EXT prefix");
  }
  if (state_.ext.chunks >= 2) {
    return undefined(pc, op, "more than two consecutive EXT prefixes");
  }

  state_.ext.pending = true;
  state_.ext.mode = ExtMode::Immediate;
  state_.ext.chunks += 1;
  state_.ext.value = (state_.ext.value << 13) | imm13;
  state_.cycles += 1;
  return {true, pc, op, {}};
}

StepResult Cpu::execute_class7(std::uint32_t pc, std::uint16_t op) {
  const std::uint8_t subop = bits(op, 10, 3);
  const std::uint8_t rd = bits(op, 0, 4);

  switch (subop) {
  case 0b000: {
    const auto value = static_cast<std::uint32_t>(sign_extend(bus_.read8(dp_relative_address(op, 1)), 8));
    state_.r[rd] = value;
    set_load_nz(value);
    break;
  }
  case 0b001: {
    const auto value = static_cast<std::uint32_t>(bus_.read8(dp_relative_address(op, 1)));
    state_.r[rd] = value;
    set_load_nz(value);
    break;
  }
  case 0b010: {
    const auto address = dp_relative_address(op, 2);
    if (!data_address_aligned(address, 2)) {
      return address_error(pc, op);
    }
    const auto value = static_cast<std::uint32_t>(sign_extend(bus_.read16(address), 16));
    state_.r[rd] = value;
    set_load_nz(value);
    break;
  }
  case 0b011: {
    const auto address = dp_relative_address(op, 2);
    if (!data_address_aligned(address, 2)) {
      return address_error(pc, op);
    }
    const auto value = static_cast<std::uint32_t>(bus_.read16(address));
    state_.r[rd] = value;
    set_load_nz(value);
    break;
  }
  case 0b100: {
    const auto address = dp_relative_address(op, 4);
    if (!data_address_aligned(address, 4)) {
      return address_error(pc, op);
    }
    const auto value = bus_.read32(address);
    state_.r[rd] = value;
    set_load_nz(value);
    break;
  }
  case 0b101:
    bus_.write8(dp_relative_address(op, 1), static_cast<std::uint8_t>(state_.r[rd]));
    break;
  case 0b110:
  {
    const auto address = dp_relative_address(op, 2);
    if (!data_address_aligned(address, 2)) {
      return address_error(pc, op);
    }
    bus_.write16(address, static_cast<std::uint16_t>(state_.r[rd]));
    break;
  }
  case 0b111:
  {
    const auto address = dp_relative_address(op, 4);
    if (!data_address_aligned(address, 4)) {
      return address_error(pc, op);
    }
    bus_.write32(address, state_.r[rd]);
    break;
  }
  default:
    return undefined(pc, op, "class 7 opcode is not implemented yet");
  }

  consume_ext();
  state_.cycles += 1;
  return {true, pc, op, {}};
}

void Cpu::push32(std::uint32_t value) {
  state_.sp -= 4;
  bus_.write32(state_.sp, value);
}

std::uint32_t Cpu::pop32() {
  const std::uint32_t value = bus_.read32(state_.sp);
  state_.sp += 4;
  return value;
}

void Cpu::set_load_nz(std::uint32_t value) {
  state_.psr.set_nz(value);
}

std::uint32_t Cpu::read_special(std::uint8_t reg) const {
  switch (reg & 0x0fu) {
  case 0:
    return state_.psr.value();
  case 1:
    return state_.sp;
  case 2:
    return state_.alr;
  case 3:
    return state_.ahr;
  case 4:
    return state_.lco;
  case 5:
    return state_.lsa;
  case 6:
    return state_.lea;
  case 7:
    return state_.sor;
  case 8:
    return bus_.ttbr();
  case 9:
    return state_.dp;
  case 10:
    return state_.idir;
  case 11:
    return state_.dbbr;
  case 13:
    return state_.usp;
  case 14:
    return state_.ssp;
  case 15:
    return state_.pc;
  default:
    return 0;
  }
}

void Cpu::write_special(std::uint8_t reg, std::uint32_t value) {
  switch (reg & 0x0fu) {
  case 0:
  {
    const auto old_psr = state_.psr;
    state_.psr.set_value(value);
    restore_stack_mode_after_psr_change(old_psr);
    break;
  }
  case 1:
    state_.sp = value;
    break;
  case 2:
    state_.alr = value;
    break;
  case 3:
    state_.ahr = value;
    break;
  case 4:
    state_.lco = value;
    break;
  case 5:
    state_.lsa = value;
    break;
  case 6:
    state_.lea = value;
    break;
  case 7:
    state_.sor = value;
    break;
  case 8:
    state_.ttbr = mask_ttbr(value);
    bus_.set_ttbr(state_.ttbr);
    break;
  case 9:
    state_.dp = value;
    break;
  case 10:
    state_.idir = value;
    break;
  case 11:
    state_.dbbr = value;
    break;
  case 13:
    state_.usp = value;
    break;
  case 14:
    state_.ssp = value;
    break;
  case 15:
    state_.pc = align_pc(value);
    break;
  }
}

} // namespace c33
