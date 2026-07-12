#include "c33/jit.hpp"

#include "c33/cpu.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <memory>
#include <type_traits>
#include <vector>

#if defined(_WIN32) && defined(_M_X64)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace c33 {
namespace {

constexpr std::uint8_t bits(std::uint16_t op, unsigned start, unsigned count) {
  return static_cast<std::uint8_t>((op >> start) & ((1u << count) - 1u));
}

constexpr std::int32_t sign_extend6(std::uint16_t op) {
  const auto value = static_cast<std::uint32_t>(bits(op, 4, 6));
  return static_cast<std::int32_t>((value ^ 0x20u) - 0x20u);
}

enum class NativeKind : std::uint8_t {
  Nop,
  MoveRegister,
  AddRegister,
  SubRegister,
  CompareRegister,
  AddImmediate,
  SubImmediate,
  CompareImmediate,
  LoadImmediate,
  AndImmediate,
  OrImmediate,
  XorImmediate,
  NotImmediate,
  AddStack,
  SubStack,
  LoadMemory,
  Branch,
};

struct NativeInstruction {
  NativeKind kind{};
  std::uint32_t pc = 0;
  std::uint8_t rd = 0;
  std::uint8_t rs = 0;
  std::uint32_t immediate = 0;
  bool updates_nz = false;
  bool terminates = false;
  bool writes_pc = false;
  bool uses_bus = false;
  bool memory_base_is_sp = false;
  bool memory_signed = false;
  bool memory_postincrement = false;
  std::uint8_t memory_size = 0;
  std::uint16_t condition_mask = 0;
  std::uint32_t branch_target = 0;
  std::uint32_t branch_fallthrough = 0;
};

std::uint16_t branch_condition_mask(std::uint8_t jump_index) {
  std::uint16_t mask = 0;
  for (std::uint32_t flags = 0; flags < 16u; ++flags) {
    const bool n = (flags & Psr::kN) != 0;
    const bool z = (flags & Psr::kZ) != 0;
    const bool v = (flags & Psr::kV) != 0;
    const bool c = (flags & Psr::kC) != 0;
    bool take = false;
    switch (jump_index) {
    case 0b00100: take = !z && n == v; break;
    case 0b00101: take = n == v; break;
    case 0b00110: take = n != v; break;
    case 0b00111: take = z || n != v; break;
    case 0b01000: take = !c && !z; break;
    case 0b01001: take = !c; break;
    case 0b01010: take = c; break;
    case 0b01011: take = c || z; break;
    case 0b01100: take = z; break;
    case 0b01101: take = !z; break;
    case 0b01111: take = true; break;
    default: break;
    }
    if (take) {
      mask = static_cast<std::uint16_t>(mask | (1u << flags));
    }
  }
  return mask;
}

bool decode_native_instruction(std::uint32_t pc, std::uint16_t op, NativeInstruction &decoded) {
  decoded.pc = pc;
  const auto instruction_class = bits(op, 13, 3);
  if (instruction_class == 0u) {
    const auto low_kind = bits(op, 4, 2);
    const auto table_index = bits(op, 6, 5);
    if (bits(op, 9, 4) <= 3u && table_index == 0u && (low_kind == 0u || low_kind == 2u)) {
      decoded.kind = NativeKind::Nop;
      return true;
    }
    const auto jump_index = bits(op, 9, 5);
    if ((op & 0x0100u) == 0u && jump_index >= 0b00100u && jump_index <= 0b01111u &&
        jump_index != 0b01110u) {
      const auto raw = static_cast<std::uint32_t>(op & 0x00ffu) << 1u;
      const auto displacement = static_cast<std::uint32_t>((raw ^ 0x100u) - 0x100u);
      decoded.kind = NativeKind::Branch;
      decoded.terminates = true;
      decoded.writes_pc = true;
      decoded.condition_mask = branch_condition_mask(jump_index);
      decoded.branch_target = (pc + displacement) & 0x0ffffffeu;
      decoded.branch_fallthrough = pc + 2u;
      return true;
    }
    return false;
  }
  if (instruction_class == 1u) {
    const auto subop = bits(op, 8, 5);
    decoded.rd = bits(op, 0, 4);
    decoded.rs = bits(op, 4, 4);
    switch (subop) {
    case 0b00000:
    case 0b00001:
    case 0b00100:
    case 0b00101:
    case 0b01000:
    case 0b01001:
    case 0b01100:
    case 0b01101:
    case 0b10000:
    case 0b10001:
      decoded.kind = NativeKind::LoadMemory;
      decoded.uses_bus = true;
      decoded.memory_size = subop >= 0b10000u ? 4u : (subop >= 0b01000u ? 2u : 1u);
      decoded.memory_signed = subop == 0b00000u || subop == 0b00001u ||
                              subop == 0b01000u || subop == 0b01001u;
      decoded.memory_postincrement = (subop & 1u) != 0u;
      return true;
    case 0b00010: decoded.kind = NativeKind::AddRegister; return true;
    case 0b00110: decoded.kind = NativeKind::SubRegister; return true;
    case 0b01010: decoded.kind = NativeKind::CompareRegister; return true;
    case 0b01110: decoded.kind = NativeKind::MoveRegister; return true;
    default: return false;
    }
  }
  if (instruction_class == 2u) {
    const auto subop = bits(op, 10, 4);
    if (subop > 4u) {
      return false;
    }
    decoded.kind = NativeKind::LoadMemory;
    decoded.uses_bus = true;
    decoded.memory_base_is_sp = true;
    decoded.rd = bits(op, 0, 4);
    decoded.memory_size = subop == 0u || subop == 1u ? 1u : (subop == 2u || subop == 3u ? 2u : 4u);
    decoded.memory_signed = subop == 0u || subop == 2u;
    decoded.immediate = static_cast<std::uint32_t>(bits(op, 4, 6)) * decoded.memory_size;
    return true;
  }
  if (instruction_class == 3u) {
    decoded.rd = bits(op, 0, 4);
    const auto subop = bits(op, 10, 4);
    decoded.immediate = subop == 0b1000u || subop == 0b1001u
                            ? static_cast<std::uint32_t>(bits(op, 4, 6))
                            : static_cast<std::uint32_t>(sign_extend6(op));
    decoded.updates_nz = true;
    switch (subop) {
    case 0b1000:
      decoded.kind = NativeKind::AddImmediate;
      return true;
    case 0b1001:
      decoded.kind = NativeKind::SubImmediate;
      return true;
    case 0b1010:
      decoded.kind = NativeKind::CompareImmediate;
      return true;
    case 0b1011:
      decoded.kind = NativeKind::LoadImmediate;
      return true;
    case 0b1100:
      decoded.kind = NativeKind::AndImmediate;
      return true;
    case 0b1101:
      decoded.kind = NativeKind::OrImmediate;
      return true;
    case 0b1110:
      decoded.kind = NativeKind::XorImmediate;
      return true;
    case 0b1111:
      decoded.kind = NativeKind::NotImmediate;
      return true;
    default:
      return false;
    }
  }
  if (instruction_class == 4u && bits(op, 11, 2) == 0u) {
    decoded.kind = (op & 0x0400u) != 0 ? NativeKind::SubStack : NativeKind::AddStack;
    decoded.immediate = static_cast<std::uint32_t>(op & 0x03ffu) * 4u;
    return true;
  }
  return false;
}

#if defined(_WIN32) && defined(_M_X64)

extern "C" std::uint32_t jit_bus_read8(Bus *bus, std::uint32_t address) {
  return bus->read8(address);
}

extern "C" std::uint32_t jit_bus_read16(Bus *bus, std::uint32_t address) {
  return bus->read16(address);
}

extern "C" std::uint32_t jit_bus_read32(Bus *bus, std::uint32_t address) {
  return bus->read32(address);
}

class X64Emitter {
public:
  void byte(std::uint8_t value) { code_.push_back(value); }
  void dword(std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) {
      byte(static_cast<std::uint8_t>(value >> shift));
    }
  }
  void qword(std::uint64_t value) {
    dword(static_cast<std::uint32_t>(value));
    dword(static_cast<std::uint32_t>(value >> 32u));
  }
  void mov_eax_mem(std::uint32_t displacement) {
    byte(0x8b); byte(0x81); dword(displacement);
  }
  void mov_mem_eax(std::uint32_t displacement) {
    byte(0x89); byte(0x81); dword(displacement);
  }
  void mov_edx_mem(std::uint32_t displacement) {
    byte(0x8b); byte(0x91); dword(displacement);
  }
  void mov_mem_edx(std::uint32_t displacement) {
    byte(0x89); byte(0x91); dword(displacement);
  }
  void mov_eax_imm(std::uint32_t value) { byte(0xb8); dword(value); }
  void mov_edx_imm(std::uint32_t value) { byte(0xba); dword(value); }
  void mov_mem_imm32(std::uint32_t displacement, std::uint32_t value) {
    byte(0xc7); byte(0x81); dword(displacement); dword(value);
  }
  void and_eax_imm(std::uint32_t value) { byte(0x25); dword(value); }
  void or_eax_imm(std::uint32_t value) { byte(0x0d); dword(value); }
  void xor_eax_imm(std::uint32_t value) { byte(0x35); dword(value); }
  void add_eax_imm(std::uint32_t value) { byte(0x05); dword(value); }
  void sub_eax_imm(std::uint32_t value) { byte(0x2d); dword(value); }
  void add_eax_mem(std::uint32_t displacement) {
    byte(0x03); byte(0x81); dword(displacement);
  }
  void sub_eax_mem(std::uint32_t displacement) {
    byte(0x2b); byte(0x81); dword(displacement);
  }
  void not_eax() { byte(0xf7); byte(0xd0); }
  void add_mem_imm32(std::uint32_t displacement, std::uint32_t value) {
    byte(0x81); byte(0x81); dword(displacement); dword(value);
  }
  void sub_mem_imm32(std::uint32_t displacement, std::uint32_t value) {
    byte(0x81); byte(0xa9); dword(displacement); dword(value);
  }
  void add_cycles(std::uint32_t displacement) {
    byte(0x48); byte(0x83); byte(0x81); dword(displacement); byte(0x01);
  }
  void add_edx_imm(std::uint32_t value) {
    byte(0x81); byte(0xc2); dword(value);
  }
  void begin_bus_calls() {
    byte(0x48); byte(0x83); byte(0xec); byte(0x38);             // sub rsp, 56
    byte(0x48); byte(0x89); byte(0x4c); byte(0x24); byte(0x20); // save state
    byte(0x48); byte(0x89); byte(0x54); byte(0x24); byte(0x28); // save bus
  }
  void end_bus_calls() {
    byte(0x48); byte(0x83); byte(0xc4); byte(0x38);             // add rsp, 56
  }
  void load_saved_bus_to_rcx() {
    byte(0x48); byte(0x8b); byte(0x4c); byte(0x24); byte(0x28);
  }
  void restore_state_to_rcx() {
    byte(0x48); byte(0x8b); byte(0x4c); byte(0x24); byte(0x20);
  }
  void call_absolute(const void *function) {
    byte(0x48); byte(0xb8);
    qword(reinterpret_cast<std::uint64_t>(function));
    byte(0xff); byte(0xd0);
  }
  void sign_extend_eax_byte() { byte(0x0f); byte(0xbe); byte(0xc0); }
  void sign_extend_eax_word() { byte(0x0f); byte(0xbf); byte(0xc0); }
  void alignment_bailout(std::uint8_t alignment_mask, std::uint32_t pc_displacement,
                         std::uint32_t instruction_pc, std::uint32_t completed) {
    if (alignment_mask == 0u) {
      return;
    }
    byte(0xf6); byte(0xc2); byte(alignment_mask); // test dl, mask
    byte(0x74); byte(0x14);                       // jz aligned (20-byte bailout)
    mov_mem_imm32(pc_displacement, instruction_pc);
    mov_eax_imm(completed);
    end_bus_calls();
    ret();
  }
  void branch_pc(std::uint32_t psr_displacement, std::uint32_t pc_displacement,
                 std::uint16_t condition_mask, std::uint32_t fallthrough,
                 std::uint32_t target) {
    if (condition_mask == 0xffffu) {
      mov_mem_imm32(pc_displacement, target);
      return;
    }
    mov_eax_mem(psr_displacement);
    and_eax_imm(0x0fu);
    mov_edx_imm(condition_mask);
    byte(0x0f); byte(0xa3); byte(0xc2); // bt edx, eax
    byte(0x72); byte(0x0c);             // jc taken
    mov_mem_imm32(pc_displacement, fallthrough);
    byte(0xeb); byte(0x0a);             // jmp done
    mov_mem_imm32(pc_displacement, target);
  }
  void update_nz(std::uint32_t psr_displacement) {
    mov_edx_mem(psr_displacement);
    byte(0x83); byte(0xe2); byte(0xfc);       // and edx, -4
    byte(0x85); byte(0xc0);                   // test eax, eax
    byte(0x75); byte(0x05);                   // jnz nonzero
    byte(0x83); byte(0xca); byte(0x02);       // or edx, Z
    byte(0xeb); byte(0x07);                   // jmp store
    byte(0x85); byte(0xc0);                   // nonzero: test eax, eax
    byte(0x79); byte(0x03);                   // jns store
    byte(0x83); byte(0xca); byte(0x01);       // or edx, N
    mov_mem_edx(psr_displacement);
  }
  void update_nzvc_from_host_flags(std::uint32_t psr_displacement) {
    // SETcc does not alter the arithmetic flags produced by ADD/SUB.
    byte(0x41); byte(0x0f); byte(0x94); byte(0xc0); // setz r8b
    byte(0x41); byte(0x0f); byte(0x92); byte(0xc1); // setc r9b
    byte(0x41); byte(0x0f); byte(0x90); byte(0xc2); // seto r10b
    byte(0x41); byte(0x0f); byte(0x98); byte(0xc3); // sets r11b
    mov_edx_mem(psr_displacement);
    byte(0x83); byte(0xe2); byte(0xf0);             // and edx, -16
    byte(0x45); byte(0x0f); byte(0xb6); byte(0xc0); // movzx r8d,r8b
    byte(0x41); byte(0xd1); byte(0xe0);             // shl r8d,1
    byte(0x44); byte(0x09); byte(0xc2);             // or edx,r8d
    byte(0x45); byte(0x0f); byte(0xb6); byte(0xc9); // movzx r9d,r9b
    byte(0x41); byte(0xc1); byte(0xe1); byte(0x03); // shl r9d,3
    byte(0x44); byte(0x09); byte(0xca);             // or edx,r9d
    byte(0x45); byte(0x0f); byte(0xb6); byte(0xd2); // movzx r10d,r10b
    byte(0x41); byte(0xc1); byte(0xe2); byte(0x02); // shl r10d,2
    byte(0x44); byte(0x09); byte(0xd2);             // or edx,r10d
    byte(0x45); byte(0x0f); byte(0xb6); byte(0xdb); // movzx r11d,r11b
    byte(0x44); byte(0x09); byte(0xda);             // or edx,r11d
    mov_mem_edx(psr_displacement);
  }
  void ret() { byte(0xc3); }
  [[nodiscard]] const std::vector<std::uint8_t> &code() const { return code_; }

private:
  std::vector<std::uint8_t> code_;
};

struct ExecutableCode {
  using Function = std::uint32_t (*)(CpuState *, Bus *);
  void *memory = nullptr;
  std::size_t size = 0;
  Function function = nullptr;

  ~ExecutableCode() {
    if (memory != nullptr) {
      VirtualFree(memory, 0, MEM_RELEASE);
    }
  }
};

void emit_x64_instruction(X64Emitter &out, const NativeInstruction &instruction,
                          std::uint32_t instruction_index) {
  static_assert(std::is_standard_layout_v<CpuState>);
  static_assert(sizeof(Psr) == sizeof(std::uint32_t));
  const auto reg_offset = [](std::uint8_t reg) {
    return static_cast<std::uint32_t>(offsetof(CpuState, r) + sizeof(std::uint32_t) * reg);
  };
  const auto sp_offset = static_cast<std::uint32_t>(offsetof(CpuState, sp));
  const auto psr_offset = static_cast<std::uint32_t>(offsetof(CpuState, psr));
  const auto pc_offset = static_cast<std::uint32_t>(offsetof(CpuState, pc));
  switch (instruction.kind) {
  case NativeKind::Nop:
    break;
  case NativeKind::MoveRegister:
    out.mov_eax_mem(reg_offset(instruction.rs));
    out.mov_mem_eax(reg_offset(instruction.rd));
    break;
  case NativeKind::AddRegister:
    out.mov_eax_mem(reg_offset(instruction.rd));
    out.add_eax_mem(reg_offset(instruction.rs));
    out.mov_mem_eax(reg_offset(instruction.rd));
    out.update_nzvc_from_host_flags(psr_offset);
    break;
  case NativeKind::SubRegister:
    out.mov_eax_mem(reg_offset(instruction.rd));
    out.sub_eax_mem(reg_offset(instruction.rs));
    out.mov_mem_eax(reg_offset(instruction.rd));
    out.update_nzvc_from_host_flags(psr_offset);
    break;
  case NativeKind::CompareRegister:
    out.mov_eax_mem(reg_offset(instruction.rd));
    out.sub_eax_mem(reg_offset(instruction.rs));
    out.update_nzvc_from_host_flags(psr_offset);
    break;
  case NativeKind::AddImmediate:
    out.mov_eax_mem(reg_offset(instruction.rd));
    out.add_eax_imm(instruction.immediate);
    out.mov_mem_eax(reg_offset(instruction.rd));
    out.update_nzvc_from_host_flags(psr_offset);
    break;
  case NativeKind::SubImmediate:
    out.mov_eax_mem(reg_offset(instruction.rd));
    out.sub_eax_imm(instruction.immediate);
    out.mov_mem_eax(reg_offset(instruction.rd));
    out.update_nzvc_from_host_flags(psr_offset);
    break;
  case NativeKind::CompareImmediate:
    out.mov_eax_mem(reg_offset(instruction.rd));
    out.sub_eax_imm(instruction.immediate);
    out.update_nzvc_from_host_flags(psr_offset);
    break;
  case NativeKind::LoadImmediate:
    out.mov_eax_imm(instruction.immediate);
    out.mov_mem_eax(reg_offset(instruction.rd));
    out.update_nz(psr_offset);
    break;
  case NativeKind::AndImmediate:
    out.mov_eax_mem(reg_offset(instruction.rd));
    out.and_eax_imm(instruction.immediate);
    out.mov_mem_eax(reg_offset(instruction.rd));
    out.update_nz(psr_offset);
    break;
  case NativeKind::OrImmediate:
    out.mov_eax_mem(reg_offset(instruction.rd));
    out.or_eax_imm(instruction.immediate);
    out.mov_mem_eax(reg_offset(instruction.rd));
    out.update_nz(psr_offset);
    break;
  case NativeKind::XorImmediate:
    out.mov_eax_mem(reg_offset(instruction.rd));
    out.xor_eax_imm(instruction.immediate);
    out.mov_mem_eax(reg_offset(instruction.rd));
    out.update_nz(psr_offset);
    break;
  case NativeKind::NotImmediate:
    out.mov_eax_imm(instruction.immediate);
    out.not_eax();
    out.mov_mem_eax(reg_offset(instruction.rd));
    out.update_nz(psr_offset);
    break;
  case NativeKind::AddStack:
    out.add_mem_imm32(sp_offset, instruction.immediate);
    break;
  case NativeKind::SubStack:
    out.sub_mem_imm32(sp_offset, instruction.immediate);
    break;
  case NativeKind::LoadMemory: {
    if (instruction.memory_base_is_sp) {
      out.mov_edx_mem(sp_offset);
      if (instruction.immediate != 0u) {
        out.add_edx_imm(instruction.immediate);
      }
    } else {
      out.mov_edx_mem(reg_offset(instruction.rs));
    }
    out.alignment_bailout(static_cast<std::uint8_t>(instruction.memory_size - 1u), pc_offset,
                          instruction.pc, instruction_index);
    out.load_saved_bus_to_rcx();
    const void *reader = instruction.memory_size == 1u
                             ? reinterpret_cast<const void *>(&jit_bus_read8)
                             : (instruction.memory_size == 2u
                                    ? reinterpret_cast<const void *>(&jit_bus_read16)
                                    : reinterpret_cast<const void *>(&jit_bus_read32));
    out.call_absolute(reader);
    out.restore_state_to_rcx();
    if (instruction.memory_signed && instruction.memory_size == 1u) {
      out.sign_extend_eax_byte();
    } else if (instruction.memory_signed && instruction.memory_size == 2u) {
      out.sign_extend_eax_word();
    }
    out.mov_mem_eax(reg_offset(instruction.rd));
    out.update_nz(psr_offset);
    if (instruction.memory_postincrement) {
      out.add_mem_imm32(reg_offset(instruction.rs), instruction.memory_size);
    }
    break;
  }
  case NativeKind::Branch:
    out.branch_pc(psr_offset, pc_offset, instruction.condition_mask,
                  instruction.branch_fallthrough, instruction.branch_target);
    break;
  }
  out.add_cycles(static_cast<std::uint32_t>(offsetof(CpuState, cycles)));
}

std::unique_ptr<ExecutableCode> finalize_x64(X64Emitter &out) {
  out.ret();
  const auto &bytes = out.code();
  auto executable = std::make_unique<ExecutableCode>();
  executable->size = bytes.size();
  executable->memory = VirtualAlloc(nullptr, bytes.size(), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  if (executable->memory == nullptr) {
    return nullptr;
  }
  std::memcpy(executable->memory, bytes.data(), bytes.size());
  DWORD old_protect = 0;
  if (!VirtualProtect(executable->memory, bytes.size(), PAGE_EXECUTE_READ, &old_protect)) {
    return nullptr;
  }
  FlushInstructionCache(GetCurrentProcess(), executable->memory, bytes.size());
  executable->function = reinterpret_cast<ExecutableCode::Function>(executable->memory);
  return executable;
}

std::unique_ptr<ExecutableCode> compile_x64(const NativeInstruction &instruction) {
  X64Emitter out;
  emit_x64_instruction(out, instruction, 0u);
  out.mov_eax_imm(1u);
  return finalize_x64(out);
}

std::unique_ptr<ExecutableCode> compile_x64_block(const std::vector<NativeInstruction> &instructions) {
  if (instructions.empty()) {
    return nullptr;
  }
  X64Emitter out;
  const bool uses_bus = std::any_of(instructions.begin(), instructions.end(),
                                    [](const auto &instruction) { return instruction.uses_bus; });
  if (uses_bus) {
    out.begin_bus_calls();
  }
  for (std::uint32_t index = 0; index < instructions.size(); ++index) {
    emit_x64_instruction(out, instructions[index], index);
  }
  if (!instructions.back().writes_pc) {
    out.add_mem_imm32(static_cast<std::uint32_t>(offsetof(CpuState, pc)),
                      static_cast<std::uint32_t>(instructions.size() * 2u));
  }
  out.mov_eax_imm(static_cast<std::uint32_t>(instructions.size()));
  if (uses_bus) {
    out.end_bus_calls();
  }
  return finalize_x64(out);
}

#endif

} // namespace

struct BaselineJit::Impl {
  static constexpr std::size_t kSlotCount = 4096;
  static constexpr std::size_t kBlockSlotCount = 16384;
  static constexpr std::uint32_t kCompileThreshold = 32;
  static constexpr std::uint32_t kBlockCompileThreshold = 2;

  struct Slot {
    std::uint64_t key = 0;
    std::uint32_t heat = 0;
#if defined(_WIN32) && defined(_M_X64)
    std::unique_ptr<ExecutableCode> executable;
#endif
  };

  struct BlockSlot {
    std::uint32_t pc = 0;
    std::uint32_t heat = 0;
    std::uint32_t probe_countdown = 0;
    std::uint64_t first_page_generation = 0;
    std::uint64_t last_page_generation = 0;
    std::vector<std::uint16_t> opcodes;
#if defined(_WIN32) && defined(_M_X64)
    std::unique_ptr<ExecutableCode> executable;
#endif
  };

  bool enabled = false;
  JitStats stats{};
  std::array<Slot, kSlotCount> slots{};
  std::array<BlockSlot, kBlockSlotCount> block_slots{};
};

BaselineJit::BaselineJit() : impl_(std::make_unique<Impl>()) {}
BaselineJit::~BaselineJit() = default;
BaselineJit::BaselineJit(BaselineJit &&) noexcept = default;
BaselineJit &BaselineJit::operator=(BaselineJit &&) noexcept = default;

void BaselineJit::set_enabled(bool enabled) { impl_->enabled = enabled && supported(); }
bool BaselineJit::enabled() const { return impl_->enabled; }

bool BaselineJit::supported() const {
#if defined(_WIN32) && defined(_M_X64)
  return true;
#else
  return false;
#endif
}

bool BaselineJit::try_execute(std::uint32_t pc, std::uint16_t opcode, CpuState &state) {
  if (!impl_->enabled) {
    return false;
  }
  ++impl_->stats.lookups;
  NativeInstruction decoded;
  if (!decode_native_instruction(pc, opcode, decoded)) {
    ++impl_->stats.fallback_count;
    return false;
  }
  if (decoded.uses_bus) {
    ++impl_->stats.fallback_count;
    return false;
  }

#if defined(_WIN32) && defined(_M_X64)
  const std::uint64_t key = (static_cast<std::uint64_t>(pc) << 16u) | opcode;
  auto &slot = impl_->slots[(pc >> 1u) & (Impl::kSlotCount - 1u)];
  if (slot.key != key) {
    slot.key = key;
    slot.heat = 0;
    slot.executable.reset();
  }
  if (slot.executable) {
    slot.executable->function(&state, nullptr);
    ++impl_->stats.hits;
    return true;
  }
  if (++slot.heat < Impl::kCompileThreshold) {
    ++impl_->stats.fallback_count;
    return false;
  }
  slot.executable = compile_x64(decoded);
  if (!slot.executable) {
    ++impl_->stats.fallback_count;
    return false;
  }
  ++impl_->stats.compile_count;
  impl_->stats.code_bytes += slot.executable->size;
  slot.executable->function(&state, nullptr);
  ++impl_->stats.hits;
  return true;
#else
  (void)pc;
  (void)state;
  ++impl_->stats.fallback_count;
  return false;
#endif
}

std::uint32_t BaselineJit::try_execute_block(Bus &bus, CpuState &state, std::uint32_t max_instructions,
                                             void *stop_context,
                                             bool (*stop_before)(void *, std::uint32_t)) {
  if (!impl_->enabled || max_instructions < 2u) {
    return 0;
  }
#if defined(_WIN32) && defined(_M_X64)
  max_instructions = std::min<std::uint32_t>(max_instructions, 32u);
  const auto entry_pc = state.pc;
  auto &slot = impl_->block_slots[(entry_pc >> 1u) & (Impl::kBlockSlotCount - 1u)];

  if (slot.pc != entry_pc) {
    slot.pc = entry_pc;
    slot.heat = 0;
    slot.probe_countdown = 1u;
    slot.opcodes.clear();
    slot.executable.reset();
    return 0;
  }

  const auto cached_block_is_valid = [&]() {
    if (slot.pc != entry_pc || !slot.executable || slot.opcodes.size() < 4u ||
        slot.opcodes.size() > max_instructions) {
      return false;
    }
    const auto last_pc = entry_pc + static_cast<std::uint32_t>((slot.opcodes.size() - 1u) * 2u);
    return bus.executable_page_generation(entry_pc) == slot.first_page_generation &&
           bus.executable_page_generation(last_pc) == slot.last_page_generation;
  };

  if (cached_block_is_valid()) {
    const auto executed = slot.executable->function(&state, &bus);
    if (executed == 0u) {
      return 0;
    }
    ++impl_->stats.block_runs;
    impl_->stats.block_instructions += executed;
    impl_->stats.hits += executed;
    return executed;
  }

  if (slot.executable) {
    slot.heat = 0;
    slot.opcodes.clear();
    slot.executable.reset();
    slot.probe_countdown = 1u;
    return 0;
  }
  if (slot.probe_countdown != 0u) {
    --slot.probe_countdown;
    return 0;
  }

  std::vector<std::uint16_t> opcodes;
  std::vector<NativeInstruction> decoded;
  opcodes.reserve(max_instructions);
  decoded.reserve(max_instructions);
  for (std::uint32_t index = 0; index < max_instructions; ++index) {
    const auto pc = entry_pc + index * 2u;
    if (index != 0u && stop_before != nullptr && stop_before(stop_context, pc)) {
      break;
    }
    const auto opcode = bus.fetch16(pc);
    NativeInstruction instruction;
    if (!may_compile(opcode) || !decode_native_instruction(pc, opcode, instruction)) {
      break;
    }
    opcodes.push_back(opcode);
    decoded.push_back(instruction);
    if (instruction.terminates) {
      break;
    }
  }
  if (decoded.size() < 4u) {
    slot.opcodes.clear();
    slot.heat = 0;
    slot.probe_countdown = 8u;
    return 0;
  }

  const bool same_candidate = slot.pc == entry_pc && slot.opcodes == opcodes;
  if (!same_candidate) {
    slot.pc = entry_pc;
    slot.heat = 0;
    slot.probe_countdown = 0;
    slot.opcodes = opcodes;
    slot.first_page_generation = 0;
    slot.last_page_generation = 0;
    slot.executable.reset();
  }
  if (++slot.heat < Impl::kBlockCompileThreshold) {
    slot.probe_countdown = 0u;
    return 0;
  }
  slot.executable = compile_x64_block(decoded);
  if (!slot.executable) {
    return 0;
  }
  ++impl_->stats.compile_count;
  ++impl_->stats.block_compile_count;
  impl_->stats.code_bytes += slot.executable->size;
  const auto last_pc = entry_pc + static_cast<std::uint32_t>((slot.opcodes.size() - 1u) * 2u);
  bus.watch_executable_page(entry_pc);
  bus.watch_executable_page(last_pc);
  slot.first_page_generation = bus.executable_page_generation(entry_pc);
  slot.last_page_generation = bus.executable_page_generation(last_pc);
  const auto bloom_bit = static_cast<std::uint32_t>((entry_pc >> 1u) & 0xffffu);
  block_ready_bloom_[bloom_bit >> 6u] |= std::uint64_t{1} << (bloom_bit & 63u);
  const auto executed = slot.executable->function(&state, &bus);
  if (executed == 0u) {
    return 0;
  }
  ++impl_->stats.block_runs;
  impl_->stats.block_instructions += executed;
  impl_->stats.hits += executed;
  return executed;
#else
  (void)bus;
  (void)state;
  (void)max_instructions;
  (void)stop_context;
  (void)stop_before;
  return 0;
#endif
}

void BaselineJit::clear() {
  const bool was_enabled = impl_->enabled;
  impl_ = std::make_unique<Impl>();
  impl_->enabled = was_enabled;
  block_ready_bloom_.fill(0);
}

const JitStats &BaselineJit::stats() const { return impl_->stats; }

} // namespace c33
