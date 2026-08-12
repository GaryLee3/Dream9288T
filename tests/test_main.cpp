#include "c33/bus.hpp"
#include "c33/cpu.hpp"
#include "c33/disasm.hpp"
#include "c33/vs1003.hpp"

#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {

[[noreturn]] void fail(const std::string &message) {
  std::cerr << "FAIL: " << message << "\n";
  std::exit(1);
}

void expect(bool condition, const std::string &message) {
  if (!condition) {
    fail(message);
  }
}

void set_test_environment(const char *name, const char *value) {
#ifdef _WIN32
  _putenv_s(name, value == nullptr ? "" : value);
#else
  if (value == nullptr) {
    unsetenv(name);
  } else {
    setenv(name, value, 1);
  }
#endif
}

void put16(std::vector<std::uint8_t> &rom, std::size_t offset, std::uint16_t value) {
  rom[offset] = static_cast<std::uint8_t>(value & 0xff);
  rom[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xff);
}

void put32(std::vector<std::uint8_t> &rom, std::size_t offset, std::uint32_t value) {
  rom[offset] = static_cast<std::uint8_t>(value & 0xff);
  rom[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xff);
  rom[offset + 2] = static_cast<std::uint8_t>((value >> 16) & 0xff);
  rom[offset + 3] = static_cast<std::uint8_t>((value >> 24) & 0xff);
}

std::uint16_t ext(std::uint16_t imm13) {
  return static_cast<std::uint16_t>(0xc000u | (imm13 & 0x1fffu));
}

std::uint16_t class0_00(std::uint8_t table_index, std::uint8_t reg = 0) {
  return static_cast<std::uint16_t>(((table_index & 0x1f) << 6) | (reg & 0x0f));
}

std::uint16_t class0_01(std::uint8_t table_index, std::uint8_t reg = 0) {
  return static_cast<std::uint16_t>(((table_index & 0x1f) << 6) | 0x0010u | (reg & 0x0f));
}

std::uint16_t class0_10(std::uint8_t table_index, std::uint8_t reg = 0) {
  return static_cast<std::uint16_t>(((table_index & 0x1f) << 6) | 0x0020u | (reg & 0x0f));
}

std::uint16_t class0_11(std::uint8_t table_index, std::uint8_t reg = 0) {
  return static_cast<std::uint16_t>(((table_index & 0x1f) << 6) | 0x0030u | (reg & 0x0f));
}

std::uint16_t class0_jump(std::uint8_t jump_index, std::int16_t displacement) {
  return static_cast<std::uint16_t>(((jump_index & 0x1f) << 9) | ((displacement >> 1) & 0xff));
}

std::uint16_t class0_jump_d(std::uint8_t jump_index, std::int16_t displacement) {
  return static_cast<std::uint16_t>(class0_jump(jump_index, displacement) | 0x0100u);
}

std::uint16_t class1(std::uint8_t subop, std::uint8_t rd, std::uint8_t rs) {
  return static_cast<std::uint16_t>(0x2000u | ((subop & 0x1f) << 8) | ((rs & 0x0f) << 4) | (rd & 0x0f));
}

std::uint16_t class2(std::uint8_t subop, std::uint8_t rd, std::uint8_t imm6) {
  return static_cast<std::uint16_t>(0x4000u | ((subop & 0x0f) << 10) | ((imm6 & 0x3f) << 4) | (rd & 0x0f));
}

std::uint16_t class3(std::uint8_t subop, std::uint8_t rd, std::uint8_t imm6) {
  return static_cast<std::uint16_t>(0x6000u | ((subop & 0x0f) << 10) | ((imm6 & 0x3f) << 4) | (rd & 0x0f));
}

std::uint16_t class4(std::uint8_t subop, std::uint8_t rd, std::uint8_t rs_or_imm) {
  return static_cast<std::uint16_t>(0x8000u | ((subop & 0x1f) << 8) | ((rs_or_imm & 0x0f) << 4) | (rd & 0x0f));
}

std::uint16_t class5(std::uint8_t subop, std::uint8_t rd, std::uint8_t rs) {
  return static_cast<std::uint16_t>(0xa000u | ((subop & 0x1f) << 8) | ((rs & 0x0f) << 4) | (rd & 0x0f));
}

std::uint16_t class7(std::uint8_t subop, std::uint8_t rd, std::uint8_t imm6) {
  return static_cast<std::uint16_t>(0xe000u | ((subop & 0x07) << 10) | ((imm6 & 0x3f) << 4) | (rd & 0x0f));
}

std::uint16_t adv_ext_reg(std::uint8_t reg) {
  return static_cast<std::uint16_t>(0x3f00u | ((reg & 0x0f) << 4));
}

std::uint16_t adv_ext_shift(std::uint8_t shift_group, std::uint8_t count) {
  return static_cast<std::uint16_t>(0x3b00u | ((shift_group & 0x0c) | (count & 0x03)));
}

std::uint16_t adv_ext_reg_shift(std::uint8_t reg, std::uint8_t shift_group, std::uint8_t count) {
  return static_cast<std::uint16_t>(0x3f00u | ((reg & 0x0f) << 4) | ((shift_group & 0x0c) | (count & 0x03)));
}

std::uint16_t adv_ext_cond(std::uint8_t condition) {
  return static_cast<std::uint16_t>(0x3b00u | ((condition & 0x0f) << 4));
}

std::uint16_t psrset(std::uint8_t bit) {
  return static_cast<std::uint16_t>(0xbf40u | (bit & 0x1fu));
}

std::uint16_t psrclr(std::uint8_t bit) {
  return static_cast<std::uint16_t>(0xbf80u | (bit & 0x1fu));
}

std::vector<std::uint8_t> rom_with(std::initializer_list<std::uint16_t> ops, std::uint32_t boot = c33::Bus::kRomBase + 4) {
  std::vector<std::uint8_t> rom(4 + ops.size() * 2, 0);
  put32(rom, 0, boot);
  std::size_t offset = 4;
  for (const auto op : ops) {
    put16(rom, offset, op);
    offset += 2;
  }
  return rom;
}

std::vector<std::uint8_t> rom_with_words(const std::vector<std::uint16_t> &ops, std::uint32_t boot = c33::Bus::kRomBase + 4) {
  std::vector<std::uint8_t> rom(4 + ops.size() * 2, 0);
  put32(rom, 0, boot);
  std::size_t offset = 4;
  for (const auto op : ops) {
    put16(rom, offset, op);
    offset += 2;
  }
  return rom;
}

c33::Cpu cpu_for(std::vector<std::uint8_t> rom, c33::Bus &bus) {
  bus.set_rom(std::move(rom));
  c33::Cpu cpu(bus);
  cpu.reset();
  return cpu;
}

void test_reset_pc_from_vector() {
  c33::Bus bus;
  auto rom = rom_with({});
  put32(rom, 0, 0xf0c00101u);

  auto cpu = cpu_for(std::move(rom), bus);

  expect(cpu.state().pc == 0x00c00100u, "reset loads PC from ROM vector and masks invalid address bits");
  expect(cpu.state().psr.value() == 0, "reset clears PSR");
}

void test_nop_alias_from_boot_stream() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({0x0024}), bus);

  expect(cpu.step().ok, "boot-stream nop alias executes");
  expect(cpu.state().pc == c33::Bus::kRomBase + 6, "nop alias advances PC");
  expect(c33::disassemble_basic(0x0024) == "nop", "disasm names boot-stream nop alias");

  c33::Bus reg_field_bus;
  auto reg_field_cpu = cpu_for(rom_with({0x0001}), reg_field_bus);
  expect(reg_field_cpu.step().ok, "nop register-field alias executes");
  expect(reg_field_cpu.state().pc == c33::Bus::kRomBase + 6, "nop register-field alias advances PC");
  expect(c33::disassemble_basic(0x0001) == "nop", "disasm names nop register-field alias");
}

void test_slp_and_halt_stop_execution() {
  {
    c33::Bus bus;
    auto cpu = cpu_for(rom_with({class0_00(0b00001)}), bus);

    expect(cpu.step().ok, "slp executes");
    expect(cpu.state().halted, "slp marks the CPU halted");
    expect(cpu.state().halt_mode == c33::HaltMode::Sleep, "slp records SLEEP stop mode");
    expect(cpu.state().pc == c33::Bus::kRomBase + 6, "slp advances PC before halting");
    expect(!cpu.step().ok, "halted CPU refuses another step");

    c33::Bus alias_bus;
    auto alias_cpu = cpu_for(rom_with({0x0045}), alias_bus);
    expect(alias_cpu.step().ok, "slp register-field alias executes");
    expect(alias_cpu.state().halted, "slp alias marks the CPU halted");
    expect(alias_cpu.state().halt_mode == c33::HaltMode::Sleep, "slp alias records SLEEP stop mode");
    expect(c33::disassemble_basic(0x0045) == "slp", "disasm names slp register-field alias");
  }

  {
    c33::Bus bus;
    auto cpu = cpu_for(rom_with({class0_00(0b00010)}), bus);

    expect(cpu.step().ok, "halt executes");
    expect(cpu.state().halted, "halt marks the CPU halted");
    expect(cpu.state().halt_mode == c33::HaltMode::Halt, "halt records HALT stop mode");
    expect(cpu.state().pc == c33::Bus::kRomBase + 6, "halt advances PC before halting");
    expect(!cpu.step().ok, "halted CPU stays stopped");
  }
}

void test_ld_w_sign6() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({class3(0b1011, 1, 0x3f)}), bus);

  const auto result = cpu.step();

  expect(result.ok, result.diagnostic);
  expect(cpu.state().r[1] == 0xffffffffu, "ld.w rd, sign6 sign-extends -1");
  expect(cpu.state().psr.n(), "ld.w sets N");
  expect(!cpu.state().psr.z(), "ld.w clears Z for non-zero");
}

void test_ext_ld_w_sign6() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({ext(0x0001), class3(0b1011, 2, 0x00)}), bus);

  expect(cpu.step().ok, "EXT executes");
  expect(cpu.state().ext.pending, "EXT is pending");
  const auto result = cpu.step();

  expect(result.ok, result.diagnostic);
  expect(cpu.state().r[2] == 64u, "EXT extends ld.w imm6");
  expect(!cpu.state().ext.pending, "target instruction consumes EXT");
}

void test_add_sub_cmp_flags() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class3(0b1011, 1, 1),
                         class3(0b1000, 1, 1),
                         class3(0b1001, 1, 2),
                         class3(0b1010, 1, 1),
                     }),
                     bus);

  expect(cpu.step().ok, "ld.w executes");
  expect(cpu.step().ok, "add executes");
  expect(cpu.state().r[1] == 2u, "add updates destination");
  expect(!cpu.state().psr.n() && !cpu.state().psr.z() && !cpu.state().psr.v() && !cpu.state().psr.c(),
         "add 1 + 1 has clear NZVC");

  expect(cpu.step().ok, "sub executes");
  expect(cpu.state().r[1] == 0u, "sub updates destination");
  expect(cpu.state().psr.z(), "sub sets Z");
  expect(!cpu.state().psr.c(), "sub without borrow clears C");

  expect(cpu.step().ok, "cmp executes");
  expect(cpu.state().r[1] == 0u, "cmp does not update destination");
  expect(cpu.state().psr.n(), "cmp 0 - 1 sets N");
  expect(cpu.state().psr.c(), "cmp 0 - 1 sets borrow C");
}

void test_add_sub_immediates_are_unsigned() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class3(0b1011, 1, 0),
                         class3(0b1000, 1, 0x3f),
                         class3(0b1001, 1, 0x3f),
                     }),
                     bus);

  expect(cpu.step().ok, "ld.w executes");
  expect(cpu.step().ok, "add imm6 executes");
  expect(cpu.state().r[1] == 63u, "add rd, imm6 treats imm6 as unsigned");
  expect(cpu.step().ok, "sub imm6 executes");
  expect(cpu.state().r[1] == 0u, "sub rd, imm6 treats imm6 as unsigned");
  expect(cpu.state().psr.z(), "sub result sets Z");
}

void test_register_alu() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class3(0b1011, 1, 5),
                         class3(0b1011, 2, 7),
                         class1(0b00010, 1, 2),
                         class1(0b01010, 1, 2),
                     }),
                     bus);

  expect(cpu.step().ok, "ld.w r1 executes");
  expect(cpu.step().ok, "ld.w r2 executes");
  expect(cpu.step().ok, "add register executes");
  expect(cpu.state().r[1] == 12u, "add rd, rs updates rd");
  expect(cpu.step().ok, "cmp register executes");
  expect(cpu.state().r[1] == 12u, "cmp rd, rs preserves rd");
  expect(!cpu.state().psr.n() && !cpu.state().psr.z(), "cmp 12 - 7 is positive non-zero");
}

void test_register_memory_load_store() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class1(0b11100, 2, 1),
                         class1(0b10000, 3, 1),
                     }),
                     bus);
  cpu.state().r[1] = 0x20;
  cpu.state().r[2] = 0x12345678;

  expect(cpu.step().ok, "ld.w [rb],rd store executes");
  expect(bus.read32(0x20) == 0x12345678u, "word store writes little-endian RAM");
  expect(cpu.step().ok, "ld.w rd,[rb] load executes");
  expect(cpu.state().r[3] == 0x12345678u, "word load reads back stored value");
}

void test_adv_ext_memory_load_store() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         adv_ext_reg(3),
                         class1(0b10000, 1, 2),
                         adv_ext_reg_shift(3, 0x0c, 1),
                         class1(0b10000, 4, 2),
                         adv_ext_shift(0x0c, 2),
                         class1(0b11100, 5, 2),
                         adv_ext_reg(3),
                         class1(0b11100, 6, 2),
                     }),
                     bus);
  cpu.state().r[2] = 0x100;
  cpu.state().r[3] = 0x10;
  cpu.state().r[5] = 3;
  cpu.state().r[6] = 0xabcdef01u;
  bus.write32(0x110, 0x12);

  expect(cpu.step().ok, "ADV EXT register index prefix executes");
  expect(cpu.step().ok, "ADV EXT indexed word load executes");
  expect(cpu.state().r[1] == 0x12u, "ADV EXT register index is added to the memory base");
  expect(cpu.step().ok, "ADV EXT register index post-shift prefix executes");
  expect(cpu.step().ok, "ADV EXT indexed post-shift word load executes");
  expect(cpu.state().r[4] == 0x24u, "ADV EXT post-shift applies to the loaded value");
  expect(cpu.step().ok, "ADV EXT store post-shift prefix executes");
  expect(cpu.step().ok, "ADV EXT post-shift word store executes");
  expect(bus.read32(0x100) == 0x0cu, "ADV EXT post-shift applies to the stored value");
  expect(cpu.step().ok, "ADV EXT register index store prefix executes");
  expect(cpu.step().ok, "ADV EXT indexed word store executes");
  expect(bus.read32(0x110) == 0xabcdef01u, "ADV EXT register index is added to the store base");
}

void test_postincrement_load() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({class1(0b00101, 3, 1)}), bus);
  bus.write8(0x40, 0xaa);
  cpu.state().r[1] = 0x40;

  expect(cpu.step().ok, "ld.ub rd,[rb]+ executes");
  expect(cpu.state().r[3] == 0xaau, "postincrement load reads byte");
  expect(cpu.state().r[1] == 0x41u, "postincrement load updates base register");
}

void test_sp_relative_load_store() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class2(0b0111, 2, 1),
                         class2(0b0100, 3, 1),
                     }),
                     bus);
  cpu.state().sp = 0x100;
  cpu.state().r[2] = 0xdeadbeef;

  expect(cpu.step().ok, "ld.w [sp+imm6],rd executes");
  expect(bus.read32(0x104) == 0xdeadbeefu, "SP-relative store scales word offset");
  expect(cpu.step().ok, "ld.w rd,[sp+imm6] executes");
  expect(cpu.state().r[3] == 0xdeadbeefu, "SP-relative load reads stored value");
}

void test_shift_and_conversion_forms() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class4(0b01100, 1, 4),
                         class4(0b01000, 1, 1),
                         class5(0b00001, 4, 2),
                         class5(0b00101, 5, 2),
                         class1(0b10011, 6, 0),
                         class1(0b10111, 7, 0),
                     }),
                     bus);
  cpu.state().r[1] = 1;
  cpu.state().r[2] = 0xffffff80u;
  cpu.state().r[6] = 0x00010002u;
  cpu.state().r[7] = 0x00010002u;

  expect(cpu.step().ok, "sll rd,imm executes");
  expect(cpu.state().r[1] == 16u, "sll shifts left");
  expect(cpu.step().ok, "srl rd,imm executes");
  expect(cpu.state().r[1] == 8u, "srl shifts right");
  expect(cpu.step().ok, "ld.b rd,rs executes");
  expect(cpu.state().r[4] == 0xffffff80u, "ld.b register form sign-extends");
  expect(cpu.step().ok, "ld.ub rd,rs executes");
  expect(cpu.state().r[5] == 0x80u, "ld.ub register form zero-extends");
  expect(cpu.step().ok, "class 1 rr 16-bit immediate executes");
  expect(cpu.state().r[6] == 0x00020001u, "class 1 rr rotates by imm4+16 bits");
  expect(cpu.step().ok, "class 1 rl 16-bit immediate executes");
  expect(cpu.state().r[7] == 0x00020001u, "class 1 rl rotates by imm4+16 bits");
}

void test_shifts_preserve_non_nz_flags() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class4(0b01000, 1, 1),
                         class1(0b00111, 2, 0),
                     }),
                     bus);
  cpu.state().r[1] = 2;
  cpu.state().r[2] = 1;
  cpu.state().psr.set_c(true);
  cpu.state().psr.set_v(true);

  expect(cpu.step().ok, "class 4 srl executes");
  expect(cpu.state().r[1] == 1u, "class 4 srl updates destination");
  expect(cpu.state().psr.c() && cpu.state().psr.v(), "class 4 shift preserves C/V");
  expect(cpu.step().ok, "class 1 sll executes");
  expect(cpu.state().r[2] == 0x00010000u, "class 1 16-bit sll updates destination");
  expect(cpu.state().psr.c() && cpu.state().psr.v(), "class 1 shift preserves C/V");
}

void test_scan_swap_mirror_forms() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class4(0b01010, 3, 2),
                         class4(0b01110, 4, 2),
                         class4(0b10010, 5, 2),
                         class4(0b10110, 6, 2),
                     }),
                     bus);
  cpu.state().r[2] = 0xe0402010u;
  cpu.state().psr.set_n(true);
  cpu.state().psr.set_v(true);
  cpu.state().psr.set_c(true);

  expect(cpu.step().ok, "scan0 executes");
  expect(cpu.state().r[3] == 3u, "scan0 scans the source high byte from MSB");
  expect(!cpu.state().psr.n() && !cpu.state().psr.z() && !cpu.state().psr.v() && !cpu.state().psr.c(),
         "scan0 updates NZVC");
  expect(cpu.step().ok, "scan1 executes");
  expect(cpu.state().r[4] == 0u, "scan1 finds the first high-byte one bit at position 0");
  expect(cpu.state().psr.z() && !cpu.state().psr.c(), "scan1 flags position zero and found");
  expect(cpu.step().ok, "swap executes");
  expect(cpu.state().r[5] == 0x102040e0u, "swap reverses byte order");
  expect(cpu.step().ok, "mirror executes");
  expect(cpu.state().r[6] == 0x07020408u, "mirror reverses bits inside each byte");
}

void test_swaph_and_psr_bit_forms() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class3(0b1011, 1, 0x12),
                         class4(0b11010, 2, 1),
                         psrset(4),
                         psrclr(4),
                     }),
                     bus);

  expect(cpu.step().ok, "ld.w source for swaph executes");
  expect(cpu.step().ok, "swaph executes");
  expect(cpu.state().r[2] == 0x00120000u, "swaph swaps 16-bit halfwords");
  expect(!cpu.state().psr.n() && !cpu.state().psr.z(), "swaph updates NZ");
  expect(cpu.step().ok, "psrset executes");
  expect(cpu.state().psr.ie(), "psrset can set IE");
  expect(cpu.step().ok, "psrclr executes");
  expect(!cpu.state().psr.ie(), "psrclr can clear IE");

  c33::Bus alias_bus;
  auto alias_cpu = cpu_for(rom_with({
                                static_cast<std::uint16_t>(0xbf64u),
                                static_cast<std::uint16_t>(0xbfa4u),
                            }),
                            alias_bus);

  expect(alias_cpu.step().ok, "psrset accepts GNU33 high-half immediate alias");
  expect(alias_cpu.state().psr.ie(), "psrset alias uses the low five immediate bits");
  expect(alias_cpu.step().ok, "psrclr accepts GNU33 high-half immediate alias");
  expect(!alias_cpu.state().psr.ie(), "psrclr alias uses the low five immediate bits");
}

void test_saturation_forms() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class4(0b11110, 2, 1),
                         class4(0b11110, 3, 4),
                         class4(0b11111, 5, 4),
                         class4(0b11111, 6, 7),
                         class5(0b10110, 8, 9),
                         class5(0b10110, 10, 11),
                         class5(0b10111, 12, 11),
                         class5(0b10111, 13, 14),
                         class5(0b11101, 0, 4),
                         class5(0b11101, 1, 14),
                         class5(0b11110, 2, 4),
                         class5(0b11110, 3, 14),
                     }),
                     bus);
  cpu.state().r[1] = 128;
  cpu.state().r[4] = 0xffffff00u;
  cpu.state().r[7] = 0x123;
  cpu.state().r[9] = 32768;
  cpu.state().r[11] = 0xffff0000u;
  cpu.state().r[14] = 0x12345;

  expect(cpu.step().ok, "sat.b positive overflow executes");
  expect(cpu.state().r[2] == 0x7fu, "sat.b clamps above int8 max");
  expect(!cpu.state().psr.n() && !cpu.state().psr.z(), "sat.b updates NZ for positive result");
  expect(cpu.step().ok, "sat.b negative overflow executes");
  expect(cpu.state().r[3] == 0xffffff80u, "sat.b clamps below int8 min and sign-extends");
  expect(cpu.state().psr.n(), "sat.b sets N for negative saturated result");
  expect(cpu.step().ok, "sat.ub negative executes");
  expect(cpu.state().r[5] == 0u && cpu.state().psr.z(), "sat.ub clamps negative source to zero");
  expect(cpu.step().ok, "sat.ub positive overflow executes");
  expect(cpu.state().r[6] == 0xffu, "sat.ub clamps above uint8 max");
  expect(cpu.step().ok, "sat.h positive overflow executes");
  expect(cpu.state().r[8] == 0x7fffu, "sat.h clamps above int16 max");
  expect(cpu.step().ok, "sat.h negative overflow executes");
  expect(cpu.state().r[10] == 0xffff8000u, "sat.h clamps below int16 min and sign-extends");
  expect(cpu.step().ok, "sat.uh negative executes");
  expect(cpu.state().r[12] == 0u, "sat.uh clamps negative source to zero");
  expect(cpu.step().ok, "sat.uh positive overflow executes");
  expect(cpu.state().r[13] == 0xffffu, "sat.uh clamps above uint16 max");
  expect(cpu.step().ok, "sat.w negative executes");
  expect(cpu.state().r[0] == 0xffffff00u && cpu.state().psr.n(), "sat.w keeps signed word values");
  expect(cpu.step().ok, "sat.w positive executes");
  expect(cpu.state().r[1] == 0x12345u && !cpu.state().psr.n() && !cpu.state().psr.z(),
         "sat.w keeps positive signed word values");
  expect(cpu.step().ok, "sat.uw negative executes");
  expect(cpu.state().r[2] == 0xffffff00u && cpu.state().psr.n(), "sat.uw preserves source when C is clear");
  expect(cpu.step().ok, "sat.uw positive executes");
  expect(cpu.state().r[3] == 0x12345u && !cpu.state().psr.n() && !cpu.state().psr.z(),
         "sat.uw keeps unsigned word values");
}

void test_word_saturation_uses_flags() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class5(0b11101, 2, 1),
                         class5(0b11101, 3, 1),
                         class5(0b11110, 4, 1),
                         class5(0b11110, 5, 1),
                     }),
                     bus);
  cpu.state().r[1] = 0x12345678u;

  cpu.state().psr.set_v(true);
  cpu.state().psr.set_n(false);
  expect(cpu.step().ok, "sat.w overflow negative-bound executes");
  expect(cpu.state().r[2] == 0x80000000u && cpu.state().psr.n(),
         "sat.w uses V=1,N=0 to select the negative word bound");

  cpu.state().psr.set_v(true);
  cpu.state().psr.set_n(true);
  expect(cpu.step().ok, "sat.w overflow positive-bound executes");
  expect(cpu.state().r[3] == 0x7fffffffu && !cpu.state().psr.n(),
         "sat.w uses V=1,N=1 to select the positive word bound");

  cpu.state().psr.set_c(false);
  expect(cpu.step().ok, "sat.uw C-clear executes");
  expect(cpu.state().r[4] == 0x12345678u, "sat.uw preserves source when C is clear");

  cpu.state().psr.set_c(true);
  expect(cpu.step().ok, "sat.uw C-set executes");
  expect(cpu.state().r[5] == 0xffffffffu && cpu.state().psr.n(), "sat.uw saturates to uint32 max when C is set");
}

void test_special_register_moves() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class5(0b00000, 1, 1),
                         class5(0b00100, 2, 1),
                         class5(0b00000, 0, 3),
                         class5(0b00100, 4, 0),
                         class5(0b00000, 8, 5),
                         class5(0b00100, 6, 8),
                     }),
                     bus);
  cpu.state().r[1] = 0x120;
  cpu.state().r[3] = c33::Psr::kN | c33::Psr::kC | 0x00002000u;
  cpu.state().r[5] = 0x00c01234u;

  expect(cpu.step().ok, "ld.w %sp,rs executes");
  expect(cpu.state().sp == 0x120u, "special register write updates SP");
  expect(cpu.step().ok, "ld.w rd,%sp executes");
  expect(cpu.state().r[2] == 0x120u, "special register read returns SP");
  expect(cpu.step().ok, "ld.w %psr,rs executes");
  expect(cpu.state().psr.value() == (c33::Psr::kN | c33::Psr::kC), "PSR writes are masked to visible bits");
  expect(cpu.step().ok, "ld.w rd,%psr executes");
  expect(cpu.state().r[4] == (c33::Psr::kN | c33::Psr::kC), "PSR read exposes visible bits");
  expect(cpu.step().ok, "ld.w %ttbr,rs executes");
  expect(cpu.state().ttbr == 0x00c01000u, "TTBR writes are masked to a 1KB boundary");
  expect(bus.ttbr() == 0x00c01000u, "TTBR special write updates the mapped TTBR register");
  expect(cpu.step().ok, "ld.w rd,%ttbr executes");
  expect(cpu.state().r[6] == 0x00c01000u, "TTBR read exposes the masked base address");
}

void test_advanced_special_register_latches() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class5(0b00000, 4, 1),
                         class5(0b00000, 5, 2),
                         class5(0b00000, 6, 3),
                         class5(0b00000, 7, 4),
                         class5(0b00000, 10, 5),
                         class5(0b00000, 11, 6),
                         class5(0b00000, 13, 7),
                         class5(0b00000, 14, 8),
                         class5(0b00100, 9, 4),
                         class5(0b00100, 10, 5),
                         class5(0b00100, 11, 6),
                         class5(0b00100, 12, 7),
                         class5(0b00100, 13, 10),
                         class5(0b00100, 14, 11),
                         class5(0b00100, 15, 13),
                         class5(0b00100, 0, 14),
                         class0_01(0b00010, 4),
                         class0_01(0b00011, 6),
                     }),
                     bus);
  cpu.state().sp = 0x200;
  cpu.state().r[1] = 0x11111111u;
  cpu.state().r[2] = 0x22222222u;
  cpu.state().r[3] = 0x33333333u;
  cpu.state().r[4] = 0x44444444u;
  cpu.state().r[5] = 0x55555555u;
  cpu.state().r[6] = 0x66666666u;
  cpu.state().r[7] = 0x77777777u;
  cpu.state().r[8] = 0x88888888u;

  for (int i = 0; i < 18; ++i) {
    const auto result = cpu.step();
    expect(result.ok, result.diagnostic);
  }

  expect(cpu.state().lco == 0x11111111u, "ld.w %lco,%rs writes LCO");
  expect(cpu.state().lsa == 0x22222222u, "ld.w %lsa,%rs writes LSA");
  expect(cpu.state().lea == 0x11111111u, "pops %lea restores the pushed LCO value");
  expect(cpu.state().sor == 0x44444444u, "ld.w %sor,%rs writes SOR");
  expect(cpu.state().idir == 0x55555555u, "ld.w %idir,%rs writes IDIR latch");
  expect(cpu.state().dbbr == 0x66666666u, "ld.w %dbbr,%rs writes DBBR latch");
  expect(cpu.state().usp == 0x77777777u, "ld.w %usp,%rs writes USP");
  expect(cpu.state().ssp == 0x88888888u, "ld.w %ssp,%rs writes SSP");
  expect(cpu.state().r[9] == 0x11111111u && cpu.state().r[10] == 0x22222222u,
         "advanced special reads return LCO/LSA");
  expect(cpu.state().r[11] == 0x33333333u && cpu.state().r[12] == 0x44444444u,
         "advanced special reads return LEA/SOR before the later pop");
  expect(cpu.state().r[13] == 0x55555555u && cpu.state().r[14] == 0x66666666u,
         "advanced special reads return IDIR/DBBR");
  expect(cpu.state().r[15] == 0x77777777u && cpu.state().r[0] == 0x88888888u,
         "advanced special reads return USP/SSP");
  expect(cpu.state().sp == 0x200u, "pushs/pops advanced special registers restore SP");
}

void test_bit_operations() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class5(0b01000, 1, 1),
                         ext(4),
                         class5(0b01100, 1, 1),
                         class5(0b10000, 2, 1),
                         class5(0b10100, 0, 1),
                         class5(0b10000, 8, 1),
                     }),
                     bus);
  cpu.state().r[1] = 0x30;
  bus.write8(0x30, 0x02);
  bus.write8(0x34, 0x02);

  expect(cpu.step().ok, "btst executes");
  expect(!cpu.state().psr.z(), "btst clears Z when the bit is set");
  expect(cpu.step().ok, "EXT before bit op executes");
  expect(cpu.state().ext.pending, "EXT remains pending for bit op");
  expect(cpu.step().ok, "bclr with EXT executes");
  expect(bus.read8(0x34) == 0x00u, "bclr uses EXT as address displacement");
  expect(!cpu.state().ext.pending, "bit op consumes EXT");
  expect(cpu.step().ok, "bset executes");
  expect(bus.read8(0x30) == 0x06u, "bset updates selected byte bit");
  expect(cpu.step().ok, "bnot executes");
  expect(bus.read8(0x30) == 0x07u, "bnot toggles selected byte bit");
  bus.write8(0x30, 0x00);
  expect(cpu.step().ok, "bset high-bit-index alias executes");
  expect(bus.read8(0x30) == 0x01u, "bit operation aliases mask the encoded bit index to three bits");
}

void test_adc_sbc_forms() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class5(0b11000, 1, 2),
                         class5(0b11100, 1, 2),
                     }),
                     bus);
  cpu.state().r[1] = 0xffffffffu;
  cpu.state().r[2] = 0;
  cpu.state().psr.set_c(true);

  expect(cpu.step().ok, "adc executes");
  expect(cpu.state().r[1] == 0u, "adc includes carry input");
  expect(cpu.state().psr.z() && cpu.state().psr.c() && !cpu.state().psr.v(), "adc updates NZVC");
  expect(cpu.step().ok, "sbc executes");
  expect(cpu.state().r[1] == 0xffffffffu, "sbc subtracts carry input");
  expect(cpu.state().psr.n() && cpu.state().psr.c() && !cpu.state().psr.z(), "sbc updates NZVC");
}

void test_multiply_forms() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class5(0b00010, 1, 2),
                         class5(0b00011, 9, 10),
                         class5(0b00110, 3, 4),
                         class5(0b01010, 5, 6),
                         class5(0b01110, 7, 8),
                     }),
                     bus);
  cpu.state().r[1] = 0xffff;
  cpu.state().r[2] = 2;
  cpu.state().r[3] = 0xffff;
  cpu.state().r[4] = 2;
  cpu.state().r[5] = 0xffffffffu;
  cpu.state().r[6] = 3;
  cpu.state().r[7] = 0xffffffffu;
  cpu.state().r[8] = 2;
  cpu.state().r[9] = 0xfffeu;
  cpu.state().r[10] = 0x00010000u;

  expect(cpu.step().ok, "mlt.h executes");
  expect(cpu.state().alr == 0xfffffffeu && cpu.state().ahr == 0xffffffffu, "mlt.h writes signed 64-bit product");
  expect(cpu.step().ok, "mlt.hw executes");
  expect(cpu.state().alr == 0xfffe0000u && cpu.state().ahr == 0xffffffffu,
         "mlt.hw multiplies signed low halfword by signed word");
  expect(cpu.step().ok, "mltu.h executes");
  expect(cpu.state().alr == 0x0001fffeu && cpu.state().ahr == 0u, "mltu.h writes unsigned 16-bit product");
  expect(cpu.step().ok, "mlt.w executes");
  expect(cpu.state().alr == 0xfffffffdu && cpu.state().ahr == 0xffffffffu, "mlt.w writes signed 32-bit product");
  expect(cpu.step().ok, "mltu.w executes");
  expect(cpu.state().alr == 0xfffffffeu && cpu.state().ahr == 1u, "mltu.w writes unsigned 32-bit product");
}

void test_dp_special_register() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         ext(4),
                         class3(0b1011, 1, 0),
                         class5(0b00000, 9, 1),
                         class5(0b00100, 2, 9),
                     }),
                     bus);

  expect(cpu.step().ok, "EXT for DP value executes");
  expect(cpu.step().ok, "load DP value into GPR executes");
  expect(cpu.step().ok, "ld.w %dp,%r1 executes");
  expect(cpu.state().dp == 0x100u, "DP special register is writable");
  expect(cpu.step().ok, "ld.w %r2,%dp executes");
  expect(cpu.state().r[2] == 0x100u, "DP special register is readable");
}

void test_coprocessor_forms() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class5(0b10101, 1, 3),
                          class5(0b10001, 2, 3),
                          class5(0b11111, 10, 2),
                          class0_01(0b00111, 0),
                          class0_01(0b00111, 5),
                      }),
                      bus);
  cpu.state().r[1] = 0xabcd3456u;
  cpu.state().r[2] = 0xffffff00u;
  cpu.state().coprocessor_flags = c33::Psr::kZ | c33::Psr::kC;
  cpu.state().psr.set_ie(true);
  cpu.state().psr.set_mo(true);

  expect(cpu.step().ok, "ld.c imm4,rs executes");
  expect(cpu.state().coprocessor[3] == 0x56u, "ld.c stores the source low byte to a coprocessor register");
  expect(cpu.state().psr.value() == (c33::Psr::kIE | c33::Psr::kMO), "ld.c store leaves PSR unchanged");
  expect(cpu.step().ok, "ld.c rd,imm4 executes");
  expect(cpu.state().r[2] == 0xffffff56u, "ld.c load updates only the destination low byte");
  expect(cpu.state().psr.value() == (c33::Psr::kIE | c33::Psr::kMO), "ld.c load leaves PSR unchanged");
  expect(cpu.step().ok, "do.c executes");
  expect(cpu.state().last_coprocessor_command == 0x2au, "do.c records the issued command");
  expect(cpu.state().psr.value() == (c33::Psr::kIE | c33::Psr::kMO), "do.c leaves PSR unchanged");
  expect(cpu.step().ok, "ld.cf executes");
  expect(cpu.state().psr.value() == (c33::Psr::kIE | c33::Psr::kMO | c33::Psr::kZ | c33::Psr::kC),
         "ld.cf replaces only PSR low coprocessor flag bits");

  cpu.state().coprocessor_flags = c33::Psr::kN | c33::Psr::kV;
  expect(cpu.step().ok, "ld.cf alias ignores the unused low nibble");
  expect(cpu.state().psr.value() == (c33::Psr::kIE | c33::Psr::kMO | c33::Psr::kN | c33::Psr::kV),
         "ld.cf alias still replaces only PSR low coprocessor flag bits");
}

void test_repeat_and_loop_forms() {
  {
    c33::Bus bus;
    auto cpu = cpu_for(rom_with({
                           class0_01(0b01010, 1),
                           class3(0b1000, 2, 1),
                           class3(0b1011, 3, 5),
                       }),
                       bus);
    cpu.state().r[1] = 2;

    expect(cpu.step().ok, "repeat rc executes");
    expect(cpu.state().repeat.active, "repeat rc schedules the following instruction");
    for (std::uint32_t i = 1; i <= 3; ++i) {
      expect(cpu.step().ok, "repeated add executes");
      expect(cpu.state().r[2] == i, "repeat rc executes the following instruction rc+1 times");
    }
    expect(!cpu.state().repeat.active, "repeat rc clears after the final iteration");
    expect(cpu.step().ok, "instruction after repeat executes");
    expect(cpu.state().r[3] == 5u, "repeat rc resumes after the repeated instruction");
  }

  {
    c33::Bus bus;
    auto cpu = cpu_for(rom_with({
                           class0_01(0b01011, 1),
                           class3(0b1000, 2, 1),
                           class3(0b1011, 3, 7),
                       }),
                       bus);

    expect(cpu.step().ok, "repeat imm4 executes");
    expect(cpu.step().ok, "first immediate repeat iteration executes");
    expect(cpu.step().ok, "second immediate repeat iteration executes");
    expect(cpu.state().r[2] == 2u, "repeat imm4 executes the following instruction imm4+1 times");
    expect(cpu.step().ok, "instruction after immediate repeat executes");
    expect(cpu.state().r[3] == 7u, "repeat imm4 resumes after the repeated instruction");
  }

  {
    c33::Bus bus;
    auto cpu = cpu_for(rom_with({
                           class5(0b11001, 1, 3),
                           class3(0b1000, 2, 1),
                           class3(0b1000, 4, 1),
                           class3(0b1011, 5, 9),
                       }),
                       bus);
    cpu.state().r[1] = 1;
    cpu.state().r[3] = c33::Bus::kRomBase + 8;

    expect(cpu.step().ok, "loop rc,ra executes");
    expect(cpu.state().repeat.active, "loop schedules a repeated block");
    expect(cpu.step().ok, "loop first block instruction executes");
    expect(cpu.step().ok, "loop end instruction executes");
    expect(cpu.step().ok, "loop second block first instruction executes");
    expect(cpu.step().ok, "loop second block end instruction executes");
    expect(cpu.state().r[2] == 2u && cpu.state().r[4] == 2u, "loop repeats the inclusive block rc+1 times");
    expect(!cpu.state().repeat.active, "loop clears after final block iteration");
    expect(cpu.step().ok, "instruction after loop executes");
    expect(cpu.state().r[5] == 9u, "loop resumes after the block end");
  }

  {
    c33::Bus bus;
    auto cpu = cpu_for(rom_with({
                           class5(0b11010, 1, 2),
                           class3(0b1000, 2, 1),
                           class3(0b1000, 3, 1),
                           class3(0b1000, 4, 1),
                           class3(0b1011, 5, 9),
                       }),
                       bus);
    cpu.state().r[1] = 1;

    expect(cpu.step().ok, "loop rc,imm4 executes");
    expect(cpu.state().repeat.active, "loop rc,imm4 schedules an immediate block");
    for (std::uint32_t i = 0; i < 6; ++i) {
      expect(cpu.step().ok, "loop rc,imm4 repeated block instruction executes");
    }
    expect(cpu.state().r[2] == 2u && cpu.state().r[3] == 2u && cpu.state().r[4] == 2u,
           "loop rc,imm4 repeats the inclusive immediate block rc+1 times");
    expect(!cpu.state().repeat.active, "loop rc,imm4 clears after the final block iteration");
    expect(cpu.step().ok, "instruction after loop rc,imm4 executes");
    expect(cpu.state().r[5] == 9u, "loop rc,imm4 resumes after the immediate block end");
  }

  {
    c33::Bus bus;
    auto cpu = cpu_for(rom_with({
                           class5(0b11011, 1, 1),
                           class3(0b1000, 6, 1),
                           class3(0b1000, 7, 1),
                           class3(0b1011, 8, 9),
                       }),
                       bus);

    expect(cpu.step().ok, "loop imm4,imm4 executes");
    expect(cpu.state().repeat.active, "loop imm4,imm4 schedules an immediate block");
    for (std::uint32_t i = 0; i < 4; ++i) {
      expect(cpu.step().ok, "loop imm4,imm4 repeated block instruction executes");
    }
    expect(cpu.state().r[6] == 2u && cpu.state().r[7] == 2u,
           "loop imm4,imm4 repeats the inclusive immediate block imm4'+1 times");
    expect(!cpu.state().repeat.active, "loop imm4,imm4 clears after the final block iteration");
    expect(cpu.step().ok, "instruction after loop imm4,imm4 executes");
    expect(cpu.state().r[8] == 9u, "loop imm4,imm4 resumes after the immediate block end");
  }
}

void test_adv_ext_prefix_forms() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         adv_ext_reg(3),
                         class1(0b00010, 1, 2),
                         adv_ext_shift(0x0c, 1),
                         class1(0b00010, 1, 2),
                         adv_ext_reg_shift(4, 0x04, 1),
                         class1(0b00110, 5, 2),
                         class3(0b1011, 6, 1),
                         class3(0b1010, 6, 1),
                         adv_ext_cond(0b1101),
                         class3(0b1000, 7, 1),
                         adv_ext_cond(0b1100),
                         class3(0b1000, 7, 1),
                         adv_ext_reg(3),
                         class4(0b01000, 8, 2),
                         adv_ext_shift(0x0c, 1),
                         class4(0b01000, 8, 1),
                          adv_ext_reg_shift(4, 0x0c, 1),
                          class4(0b01000, 9, 2),
                          adv_ext_reg_shift(4, 0x04, 1),
                          class1(0b01011, 10, 0),
                          static_cast<std::uint16_t>(0x3f11u),
                          class1(0b00010, 11, 2),
                          static_cast<std::uint16_t>(0x3b12u),
                          class1(0b01110, 12, 2),
                          static_cast<std::uint16_t>(0x3bf7u),
                          class3(0b1000, 13, 1),
                          static_cast<std::uint16_t>(0x3b00u),
                      }),
                      bus);
  cpu.state().r[1] = 1;
  cpu.state().r[2] = 5;
  cpu.state().r[3] = 10;
  cpu.state().r[4] = 0xfffffff6u;
  cpu.state().r[15] = 0x12345678u;

  expect(cpu.step().ok, "ext register prefix executes");
  expect(cpu.state().ext.pending && cpu.state().ext.mode == c33::ExtMode::Register, "ext register prefix is latched");
  expect(cpu.step().ok, "prefixed add executes");
  expect(cpu.state().r[1] == 15u, "ext %rs expands register add into a 3-operand form");
  expect(!cpu.state().ext.pending, "register prefix is consumed");
  expect(cpu.step().ok, "post-shift prefix executes");
  expect(cpu.step().ok, "post-shifted add executes");
  expect(cpu.state().r[1] == 40u, "ext sll,imm2 shifts the following ALU result");
  expect(cpu.step().ok, "register post-shift prefix executes");
  expect(cpu.step().ok, "register post-shifted sub executes");
  expect(cpu.state().r[5] == 0xfffffff8u, "ext %rs,sra,imm2 applies a shifted 3-operand result");
  expect(cpu.step().ok, "condition source load executes");
  expect(cpu.step().ok, "condition source compare executes");
  expect(cpu.state().psr.z(), "compare sets Z for ext eq");
  expect(cpu.step().ok, "ext ne executes");
  expect(cpu.step().ok, "conditional add is skipped when ext ne is false");
  expect(cpu.state().r[7] == 0u, "ext ne skips the next instruction when Z is set");
  expect(cpu.step().ok, "ext eq executes");
  expect(cpu.step().ok, "conditional add executes when ext eq is true");
  expect(cpu.state().r[7] == 1u, "ext eq allows the next instruction when Z is set");
  expect(cpu.step().ok, "ext register prefix for class 4 executes");
  expect(cpu.step().ok, "prefixed class 4 shift executes");
  expect(cpu.state().r[8] == 2u, "ext %rs feeds the class 4 shift source operand");
  expect(cpu.step().ok, "post-shift prefix for class 4 executes");
  expect(cpu.step().ok, "post-shifted class 4 shift executes");
  expect(cpu.state().r[8] == 2u, "ext op,imm2 post-shifts the class 4 result");
  expect(cpu.step().ok, "register post-shift prefix for class 4 executes");
  expect(cpu.step().ok, "register post-shifted class 4 shift executes");
  expect(cpu.state().r[9] == 0x7ffffffau, "ext %rs,op,imm2 combines class 4 source and result shift");
  expect(cpu.step().ok, "register post-shift prefix for class 1 shift executes");
  expect(cpu.step().ok, "register post-shifted class 1 shift executes");
  expect(cpu.state().r[10] == 0xffffffffu, "ADV EXT applies to class 1 16-bit shift forms");
  expect(cpu.step().ok, "register ext alias prefix executes");
  expect(cpu.step().ok, "register ext alias is consumed by the following ALU op");
  expect(cpu.state().r[11] == 45u, "register ext alias expands the following instruction into a 3-operand form");
  expect(cpu.step().ok, "post-shift sll alias prefix executes");
  expect(cpu.step().ok, "post-shift sll alias is consumed by the following load op");
  expect(cpu.state().r[12] == 40u, "post-shift sll alias shifts the following result by three");
  expect(cpu.step().ok, "conditional ne alias prefix executes");
  expect(cpu.step().ok, "conditional ne alias allows execution when Z is clear");
  expect(cpu.state().r[13] == 1u, "conditional ne alias uses GNU33's ne condition");
  expect(cpu.step().ok, "xor alias executes");
  expect(cpu.state().r[15] == 0u && cpu.state().psr.z(), "0x3b00 aliases xor %r15,%r15");
}

void test_add_dp_forms() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         ext(4),
                         class3(0b1011, 1, 0),
                         class5(0b00000, 9, 1),
                         class3(0b1011, 2, 0x10),
                         class0_01(0b01101, 2),
                         ext(0x24),
                         class0_01(0b01101, 3),
                     }),
                     bus);
  cpu.state().r[3] = 0xffffffffu;

  expect(cpu.step().ok, "EXT for DP executes");
  expect(cpu.step().ok, "load DP value executes");
  expect(cpu.step().ok, "write DP executes");
  expect(cpu.step().ok, "load DP-relative offset executes");
  expect(cpu.step().ok, "add %r2,%dp executes");
  expect(cpu.state().r[2] == 0x110u, "add %rd,%dp adds DP to the destination register");
  expect(!cpu.state().psr.n() && !cpu.state().psr.z() && !cpu.state().psr.c() && !cpu.state().psr.v(),
         "add %rd,%dp updates NZVC for a normal positive result");
  expect(cpu.step().ok, "EXT for xadd DP executes");
  expect(cpu.step().ok, "xadd %r3,%dp,imm executes");
  expect(cpu.state().r[3] == 0x124u, "EXT add %rd,%dp forms DP plus the immediate displacement");
}

void test_dp_relative_adv_load_store_forms() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class7(0b111, 1, 4),
                         class7(0b100, 2, 4),
                         class7(0b110, 3, 11),
                         class7(0b010, 4, 11),
                         class7(0b101, 5, 31),
                         class7(0b000, 6, 31),
                         ext(1),
                         class7(0b111, 7, 0),
                         ext(1),
                         class7(0b100, 8, 0),
                     }),
                     bus);
  cpu.state().dp = 0x100;
  cpu.state().r[1] = 0x12345678u;
  cpu.state().r[3] = 0xffff8001u;
  cpu.state().r[5] = 0x80u;
  cpu.state().r[7] = 0xfeedfaceu;

  expect(cpu.step().ok, "DP-relative word store executes");
  expect(bus.read32(0x110) == 0x12345678u, "DP-relative word store scales imm6 by four");
  expect(cpu.step().ok, "DP-relative word load executes");
  expect(cpu.state().r[2] == 0x12345678u, "DP-relative word load reads stored data");
  expect(cpu.step().ok, "DP-relative halfword store executes");
  expect(bus.read16(0x116) == 0x8001u, "DP-relative halfword store scales imm6 by two");
  expect(cpu.step().ok, "DP-relative signed halfword load executes");
  expect(cpu.state().r[4] == 0xffff8001u, "DP-relative signed halfword load sign-extends");
  expect(cpu.step().ok, "DP-relative byte store executes");
  expect(bus.read8(0x11f) == 0x80u, "DP-relative byte store uses unscaled imm6");
  expect(cpu.step().ok, "DP-relative signed byte load executes");
  expect(cpu.state().r[6] == 0xffffff80u, "DP-relative signed byte load sign-extends");
  expect(cpu.step().ok, "EXT for DP-relative word store executes");
  expect(cpu.step().ok, "extended DP-relative word store executes");
  expect(bus.read32(0x140) == 0xfeedfaceu, "EXT DP-relative word store uses a byte displacement");
  expect(cpu.step().ok, "EXT for DP-relative word load executes");
  expect(cpu.step().ok, "extended DP-relative word load executes");
  expect(cpu.state().r[8] == 0xfeedfaceu, "EXT DP-relative word load reads the byte-displaced address");
}

void test_mac1_forms() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class5(0b00111, 1, 2),
                         class5(0b01011, 3, 4),
                         class5(0b10011, 5, 6),
                     }),
                     bus);
  cpu.state().alr = 5;
  cpu.state().r[1] = 0xfffeu;
  cpu.state().r[2] = 3;
  cpu.state().r[3] = 2;
  cpu.state().r[4] = 0x00010000u;
  cpu.state().r[5] = 0xffffffffu;
  cpu.state().r[6] = 5;

  expect(cpu.step().ok, "mac1.h executes");
  expect(cpu.state().ahr == 0xffffffffu && cpu.state().alr == 0xffffffffu,
         "mac1.h accumulates a signed halfword product");
  expect(cpu.step().ok, "mac1.hw executes");
  expect(cpu.state().ahr == 0u && cpu.state().alr == 0x0001ffffu,
         "mac1.hw accumulates signed halfword by signed word");
  expect(cpu.step().ok, "mac1.w executes");
  expect(cpu.state().ahr == 0u && cpu.state().alr == 0x0001fffau,
         "mac1.w accumulates a signed word product");
  expect(!cpu.state().psr.mo(), "mac1 leaves MO clear without signed 64-bit overflow");

  c33::Bus overflow_bus;
  auto overflow_cpu = cpu_for(rom_with({class5(0b00111, 1, 2)}), overflow_bus);
  overflow_cpu.state().ahr = 0x7fffffffu;
  overflow_cpu.state().alr = 0xffffffffu;
  overflow_cpu.state().r[1] = 1;
  overflow_cpu.state().r[2] = 1;

  expect(overflow_cpu.step().ok, "overflowing mac1.h executes");
  expect(overflow_cpu.state().ahr == 0x80000000u && overflow_cpu.state().alr == 0u,
         "mac1 wraps the 64-bit accumulator");
  expect(overflow_cpu.state().psr.mo(), "mac1 sets MO on signed 64-bit overflow");
}

void test_mac_form() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({class5(0b10010, 0, 1)}), bus);
  cpu.state().r[1] = 2;
  cpu.state().r[2] = 0x100;
  cpu.state().r[3] = 0x120;
  bus.write16(0x100, 2);
  bus.write16(0x102, 0xfffd);
  bus.write16(0x120, 4);
  bus.write16(0x122, 5);

  expect(cpu.step().ok, "mac executes");
  expect(cpu.state().alr == 0xfffffff9u && cpu.state().ahr == 0xffffffffu,
         "mac accumulates signed 16-bit products into AHR:ALR");
  expect(cpu.state().r[1] == 0u, "mac clears the count register");
  expect(cpu.state().r[2] == 0x104u && cpu.state().r[3] == 0x124u, "mac advances the two source pointers");
  expect(!cpu.state().psr.mo(), "mac leaves MO clear when signed 64-bit accumulation does not overflow");

  c33::Bus alias_bus;
  auto alias_cpu = cpu_for(rom_with({class5(0b10010, 4, 1)}), alias_bus);
  alias_cpu.state().r[1] = 1;
  alias_cpu.state().r[2] = 0x100;
  alias_cpu.state().r[3] = 0x120;
  alias_cpu.state().r[4] = 0xdeadbeefu;
  alias_bus.write16(0x100, 2);
  alias_bus.write16(0x120, 3);

  expect(alias_cpu.step().ok, "mac ignores unused low-nibble alias bits");
  expect(alias_cpu.state().alr == 6u && alias_cpu.state().ahr == 0u,
         "mac alias accumulates the same halfword stream product");
  expect(alias_cpu.state().r[1] == 0u && alias_cpu.state().r[2] == 0x102u &&
             alias_cpu.state().r[3] == 0x122u,
         "mac alias updates the count and pointer registers");
  expect(alias_cpu.state().r[4] == 0xdeadbeefu, "mac alias does not write the unused low-nibble register");

  c33::Bus overflow_bus;
  auto overflow_cpu = cpu_for(rom_with({class5(0b10010, 0, 1)}), overflow_bus);
  overflow_cpu.state().r[1] = 1;
  overflow_cpu.state().r[2] = 0x100;
  overflow_cpu.state().r[3] = 0x120;
  overflow_cpu.state().ahr = 0x7fffffffu;
  overflow_cpu.state().alr = 0xffffffffu;
  overflow_bus.write16(0x100, 1);
  overflow_bus.write16(0x120, 1);

  expect(overflow_cpu.step().ok, "overflowing mac executes");
  expect(overflow_cpu.state().ahr == 0x80000000u && overflow_cpu.state().alr == 0u,
         "mac wraps the 64-bit accumulator");
  expect(overflow_cpu.state().psr.mo(), "mac sets MO on signed 64-bit overflow");
}

void test_adv_mac_w_and_mac_hw_forms() {
  c33::Bus word_bus;
  auto word_cpu = cpu_for(rom_with({class0_01(0b00100, 1)}), word_bus);
  word_cpu.state().r[1] = 2;
  word_cpu.state().r[2] = 0x100;
  word_cpu.state().r[3] = 0x120;
  word_bus.write32(0x100, 2);
  word_bus.write32(0x104, 0xfffffffdu);
  word_bus.write32(0x120, 4);
  word_bus.write32(0x124, 5);

  expect(word_cpu.step().ok, "mac.w executes");
  expect(word_cpu.state().alr == 0xfffffff9u && word_cpu.state().ahr == 0xffffffffu,
         "mac.w accumulates signed 32-bit stream products");
  expect(word_cpu.state().r[1] == 0u, "mac.w clears the count register");
  expect(word_cpu.state().r[2] == 0x108u && word_cpu.state().r[3] == 0x128u,
         "mac.w advances both source pointers by words");

  c33::Bus mixed_bus;
  auto mixed_cpu = cpu_for(rom_with({class0_01(0b00101, 4)}), mixed_bus);
  mixed_cpu.state().r[4] = 2;
  mixed_cpu.state().r[5] = 0x140;
  mixed_cpu.state().r[6] = 0x160;
  mixed_bus.write32(0x140, 0xfffffffeu);
  mixed_bus.write32(0x144, 3);
  mixed_bus.write16(0x160, 7);
  mixed_bus.write16(0x162, 0xfffc);

  expect(mixed_cpu.step().ok, "mac.hw executes");
  expect(mixed_cpu.state().alr == 0xffffffe6u && mixed_cpu.state().ahr == 0xffffffffu,
         "mac.hw accumulates signed word by signed halfword products");
  expect(mixed_cpu.state().r[4] == 0u, "mac.hw clears the count register");
  expect(mixed_cpu.state().r[5] == 0x148u && mixed_cpu.state().r[6] == 0x164u,
         "mac.hw advances word and halfword source pointers");
}

void test_unsigned_division_steps() {
  std::vector<std::uint16_t> ops;
  ops.push_back(class4(0b01111, 0, 2));
  for (int i = 0; i < 32; ++i) {
    ops.push_back(class4(0b10011, 0, 2));
  }

  c33::Bus bus;
  auto cpu = cpu_for(rom_with_words(ops), bus);
  cpu.state().alr = 10;
  cpu.state().r[2] = 3;

  for (std::size_t i = 0; i < ops.size(); ++i) {
    const auto result = cpu.step();
    expect(result.ok, result.diagnostic);
  }

  expect(cpu.state().alr == 3u, "div0u/div1 sequence leaves unsigned quotient in ALR");
  expect(cpu.state().ahr == 1u, "div0u/div1 sequence leaves unsigned remainder in AHR");
  expect(!cpu.state().psr.ds() && !cpu.state().psr.n(), "div0u clears DS/N setup flags");

  c33::Bus alias_bus;
  auto alias_cpu = cpu_for(rom_with({
                               class4(0b01111, 5, 2),
                               class4(0b10011, 6, 2),
                               class4(0b10111, 7, 2),
                               class4(0b11011, 8, 2),
                           }),
                           alias_bus);
  alias_cpu.state().alr = 10;
  alias_cpu.state().r[2] = 3;
  alias_cpu.state().r[5] = 0x55555555u;
  alias_cpu.state().r[6] = 0x66666666u;
  alias_cpu.state().r[7] = 0x77777777u;
  alias_cpu.state().r[8] = 0x88888888u;

  for (int i = 0; i < 4; ++i) {
    const auto result = alias_cpu.step();
    expect(result.ok, result.diagnostic);
  }

  expect(alias_cpu.state().r[5] == 0x55555555u && alias_cpu.state().r[6] == 0x66666666u &&
             alias_cpu.state().r[7] == 0x77777777u && alias_cpu.state().r[8] == 0x88888888u,
         "division setup and step aliases ignore unused low-nibble registers");
}

void test_adv_word_division_forms() {
  c33::Bus unsigned_bus;
  auto unsigned_cpu = cpu_for(rom_with({class0_01(0b01000, 2)}), unsigned_bus);
  unsigned_cpu.state().alr = 10;
  unsigned_cpu.state().r[2] = 3;
  unsigned_cpu.state().psr.set_ds(true);
  unsigned_cpu.state().psr.set_n(true);

  expect(unsigned_cpu.step().ok, "divu.w executes");
  expect(unsigned_cpu.state().alr == 3u, "divu.w writes quotient to ALR");
  expect(unsigned_cpu.state().ahr == 1u, "divu.w writes remainder to AHR");
  expect(!unsigned_cpu.state().psr.ds() && !unsigned_cpu.state().psr.n(), "divu.w clears DS/N");

  c33::Bus signed_bus;
  auto signed_cpu = cpu_for(rom_with({class0_01(0b01001, 2)}), signed_bus);
  signed_cpu.state().alr = 0xfffffff6u;
  signed_cpu.state().r[2] = 3;

  expect(signed_cpu.step().ok, "div.w executes");
  expect(signed_cpu.state().alr == 0xfffffffdu, "div.w writes signed quotient to ALR");
  expect(signed_cpu.state().ahr == 0xffffffffu, "div.w writes signed remainder to AHR");
  expect(signed_cpu.state().psr.ds() && !signed_cpu.state().psr.n(), "div.w records dividend/divisor signs");
}

void test_division_by_zero_vectors_to_trap() {
  c33::Bus bus;
  std::vector<std::uint8_t> rom(0x48, 0);
  const std::uint32_t boot = c33::Bus::kRomBase + 0x20;
  const std::uint32_t handler = c33::Bus::kRomBase + 0x40;
  put32(rom, 0, boot);
  put32(rom, 4 * 4, handler);
  put16(rom, 0x20, class4(0b01111, 0, 2));
  put16(rom, 0x22, class3(0b1011, 4, 7));
  put16(rom, 0x40, class3(0b1011, 5, 8));
  put16(rom, 0x42, class0_00(0b10011));
  auto cpu = cpu_for(std::move(rom), bus);
  cpu.state().sp = 0x100;
  cpu.state().alr = 10;
  cpu.state().r[2] = 0;
  cpu.state().psr.set_ie(true);

  const auto result = cpu.step();

  expect(result.ok, result.diagnostic);
  expect(cpu.state().pc == handler, "division by zero vectors through trap table entry 4");
  expect(cpu.state().sp == 0xf8u, "trap entry saves PSR and return PC");
  expect(bus.read32(0xf8) == c33::Psr::kIE, "trap stack stores PSR at SP");
  expect(bus.read32(0xfc) == boot + 2, "trap stack stores return PC above PSR");
  expect(!cpu.state().psr.ie(), "trap entry disables IE");
  expect(cpu.step().ok, "division handler instruction executes");
  expect(cpu.state().r[5] == 8u, "division handler ran");
  expect(cpu.step().ok, "reti from division handler executes");
  expect(cpu.state().pc == boot + 2, "reti returns after the trapped instruction");
  expect(cpu.state().sp == 0x100u, "reti restores SP");
  expect(cpu.state().psr.ie(), "reti restores PSR");
  expect(cpu.step().ok, "post-trap instruction executes");
  expect(cpu.state().r[4] == 7u, "execution resumes after div0u");
}

void test_address_error_vectors_to_trap_on_unaligned_word_load() {
  c33::Bus bus;
  std::vector<std::uint8_t> rom(0x128, 0);
  const std::uint32_t boot = c33::Bus::kRomBase + 0x100;
  const std::uint32_t handler = c33::Bus::kRomBase + 0x120;
  put32(rom, 0, boot);
  put32(rom, 6 * 4, handler);
  put16(rom, 0x100, ext(0));
  put16(rom, 0x102, class1(0b10000, 2, 1));
  put16(rom, 0x120, class3(0b1011, 5, 8));
  put16(rom, 0x122, class0_00(0b10011));
  auto cpu = cpu_for(std::move(rom), bus);
  cpu.state().sp = 0x200;
  cpu.state().r[1] = 0x101;
  cpu.state().r[2] = 0xabcdef01u;
  cpu.state().psr.set_ie(true);
  cpu.state().psr.set_c(true);

  expect(cpu.step().ok, "EXT before unaligned load executes");
  const auto result = cpu.step();

  expect(result.ok, result.diagnostic);
  expect(cpu.state().pc == handler, "address error vectors through trap table entry 6");
  expect(cpu.state().sp == 0x1f8u, "address error saves PSR and faulting PC");
  expect(bus.read32(0x1f8) == (c33::Psr::kIE | c33::Psr::kC), "address error stack stores PSR");
  expect(bus.read32(0x1fc) == boot + 2, "address error stack stores the faulting load instruction PC");
  expect(cpu.state().r[1] == 0x101u, "unaligned load does not postincrement or alter the base register");
  expect(cpu.state().r[2] == 0xabcdef01u, "unaligned load does not write the destination register");
  expect(!cpu.state().ext.pending, "address error clears the preceding EXT prefix");
  expect(!cpu.state().psr.ie() && cpu.state().psr.c(), "address error disables IE but preserves flags");
}

void test_int_and_reti_trap_roundtrip() {
  c33::Bus bus;
  std::vector<std::uint8_t> rom(0xa8, 0);
  const std::uint32_t boot = c33::Bus::kRomBase + 0x80;
  const std::uint32_t handler = c33::Bus::kRomBase + 0xa0;
  put32(rom, 0, boot);
  put32(rom, (12 + 2) * 4, handler);
  put16(rom, 0x80, class0_00(0b10010, 2));
  put16(rom, 0x82, class3(0b1011, 3, 9));
  put16(rom, 0xa0, class3(0b1011, 2, 5));
  put16(rom, 0xa2, class0_00(0b10011));
  auto cpu = cpu_for(std::move(rom), bus);
  cpu.state().sp = 0x100;
  cpu.state().psr.set_ie(true);
  cpu.state().psr.set_c(true);

  expect(cpu.step().ok, "int imm2 executes");
  expect(cpu.state().pc == handler, "int 2 vectors to software exception 2");
  expect(cpu.state().sp == 0xf8u, "int saves PSR and return PC");
  expect(bus.read32(0xf8) == (c33::Psr::kIE | c33::Psr::kC), "int stack stores visible PSR");
  expect(bus.read32(0xfc) == boot + 2, "int stack stores return PC");
  expect(!cpu.state().psr.ie() && cpu.state().psr.c(), "int disables IE but preserves other flags");
  expect(cpu.step().ok, "software exception handler instruction executes");
  expect(cpu.state().r[2] == 5u, "software exception handler ran");
  expect(cpu.step().ok, "reti executes");
  expect(cpu.state().pc == boot + 2, "reti returns to post-int instruction");
  expect(cpu.state().sp == 0x100u, "reti restores SP after int");
  expect(cpu.state().psr.ie() && cpu.state().psr.c(), "reti restores saved PSR");
  expect(cpu.step().ok, "post-int instruction executes");
  expect(cpu.state().r[3] == 9u, "program resumes after int");
}

void test_brk_vectors_to_debug_trap() {
  c33::Bus bus;
  std::vector<std::uint8_t> rom(0x88, 0);
  const std::uint32_t boot = c33::Bus::kRomBase + 0x80;
  const std::uint32_t handler = c33::Bus::kRomBase + 0x40;
  put32(rom, 0, handler);
  put16(rom, 0x40, class3(0b1011, 5, 6));
  put16(rom, 0x42, class0_00(0b10011));
  put16(rom, 0x80, class0_00(0b10000));
  put16(rom, 0x82, class3(0b1011, 4, 7));
  auto cpu = cpu_for(std::move(rom), bus);
  cpu.state().pc = boot;
  cpu.state().sp = 0x100;
  cpu.state().psr.set_ie(true);
  cpu.state().psr.set_c(true);

  const auto result = cpu.step();

  expect(result.ok, result.diagnostic);
  expect(cpu.state().pc == handler, "brk vectors through trap table entry 0");
  expect(cpu.state().sp == 0xf8u, "brk saves PSR and return PC");
  expect(bus.read32(0xf8) == (c33::Psr::kIE | c33::Psr::kC), "brk stack stores visible PSR");
  expect(bus.read32(0xfc) == boot + 2, "brk stack stores return PC");
  expect(!cpu.state().psr.ie() && cpu.state().psr.c(), "brk disables IE but preserves other flags");
  expect(cpu.step().ok, "debug trap handler instruction executes");
  expect(cpu.state().r[5] == 6u, "debug trap handler ran");
  expect(cpu.step().ok, "reti can return from brk trap frame");
  expect(cpu.state().pc == boot + 2, "reti returns after brk");
  expect(cpu.state().sp == 0x100u, "reti restores SP after brk");
  expect(cpu.state().psr.ie() && cpu.state().psr.c(), "reti restores saved PSR after brk");
  expect(cpu.step().ok, "post-brk instruction executes");
  expect(cpu.state().r[4] == 7u, "program resumes after brk");
}

void test_retd_restores_debug_stack_slots() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class0_00(0b10001),
                         class3(0b1011, 4, 1),
                         class3(0b1011, 5, 2),
                     }),
                     bus);
  const std::uint32_t target = c33::Bus::kRomBase + 8;
  bus.write32(0x00000008u, target);
  bus.write32(0x0000000cu, 0x12345678u);
  cpu.state().r[0] = 0xffffffffu;
  cpu.state().sp = 0x100u;
  cpu.state().psr.set_ie(true);
  cpu.state().psr.set_c(true);

  expect(cpu.step().ok, "retd executes");
  expect(cpu.state().pc == target, "retd restores PC from the debug stack PC slot");
  expect(cpu.state().r[0] == 0x12345678u, "retd restores R0 from the debug stack R0 slot");
  expect(cpu.state().sp == 0x100u, "retd does not use the normal SP");
  expect(cpu.state().psr.ie() && cpu.state().psr.c(), "retd leaves PSR unchanged");
  expect(cpu.step().ok, "retd target instruction executes");
  expect(cpu.state().r[5] == 2u, "retd resumes at restored PC");
  expect(cpu.state().r[4] == 0u, "retd skips fallthrough instruction");
}

void test_external_interrupt_priority_and_reti_roundtrip() {
  c33::Bus bus;
  std::vector<std::uint8_t> rom(0x128, 0);
  const std::uint32_t boot = c33::Bus::kRomBase + 0x100;
  const std::uint32_t handler = c33::Bus::kRomBase + 0x120;
  put32(rom, 0, boot);
  put32(rom, (16 + 2) * 4, handler);
  put16(rom, 0x100, class3(0b1011, 1, 1));
  put16(rom, 0x120, class3(0b1011, 2, 5));
  put16(rom, 0x122, class0_00(0b10011));
  auto cpu = cpu_for(std::move(rom), bus);
  cpu.state().sp = 0x100;
  cpu.state().psr.set_ie(true);
  cpu.state().psr.set_c(true);
  cpu.state().psr.set_il(1);

  expect(cpu.request_external_interrupt(2, 3), "external interrupt request is recorded");
  expect(cpu.state().pc == boot, "external interrupt is sampled on step boundaries");
  expect(cpu.step().ok, "pending external interrupt is accepted");
  expect(cpu.state().pc == handler, "external interrupt vectors through trap table entry 16+n");
  expect(cpu.state().sp == 0xf8u, "external interrupt saves PSR and return PC");
  expect(bus.read32(0xf8) == (c33::Psr::kIE | c33::Psr::kC | (1u << 8)),
         "external interrupt stack stores previous visible PSR");
  expect(bus.read32(0xfc) == boot, "external interrupt stack stores interrupted PC");
  expect(!cpu.state().psr.ie() && cpu.state().psr.c(), "external interrupt disables IE only");
  expect(cpu.state().psr.il() == 3, "external interrupt raises IL to the accepted level");
  expect(cpu.step().ok, "external interrupt handler instruction executes");
  expect(cpu.state().r[2] == 5u, "external interrupt handler ran");
  expect(cpu.step().ok, "reti returns from external interrupt");
  expect(cpu.state().pc == boot, "reti returns to interrupted instruction");
  expect(cpu.state().sp == 0x100u, "reti restores SP after external interrupt");
  expect(cpu.state().psr.ie() && cpu.state().psr.c() && cpu.state().psr.il() == 1,
         "reti restores pre-interrupt PSR and IL");
  expect(cpu.step().ok, "interrupted instruction executes after reti");
  expect(cpu.state().r[1] == 1u, "program resumes after external interrupt");
}

void test_retm_restores_interrupt_stack_frame() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class0_00(0b11011),
                         class3(0b1011, 3, 1),
                         class3(0b1011, 4, 2),
                     }),
                     bus);
  const std::uint32_t target = c33::Bus::kRomBase + 8;
  cpu.state().sp = 0x80;
  cpu.state().psr.set_n(true);
  bus.write32(0x80, c33::Psr::kIE | c33::Psr::kC);
  bus.write32(0x84, target);

  expect(cpu.step().ok, "retm executes");
  expect(cpu.state().pc == target, "retm restores PC from the interrupt stack frame");
  expect(cpu.state().sp == 0x88u, "retm pops PSR and PC");
  expect(cpu.state().psr.ie() && cpu.state().psr.c(), "retm restores the saved PSR");
  expect(!cpu.state().psr.n(), "retm replaces the live PSR");
  expect(cpu.step().ok, "retm target instruction executes");
  expect(cpu.state().r[3] == 0u, "retm skips fallthrough instruction");
  expect(cpu.state().r[4] == 2u, "retm resumes at restored PC");

  c33::Bus alias_bus;
  auto alias_cpu = cpu_for(rom_with({
                                class0_00(0b11011, 5),
                                class3(0b1011, 5, 1),
                                class3(0b1011, 6, 2),
                            }),
                            alias_bus);
  const std::uint32_t alias_target = c33::Bus::kRomBase + 8;
  alias_cpu.state().sp = 0xa0;
  alias_cpu.state().r[5] = 0x55555555u;
  alias_bus.write32(0xa0, c33::Psr::kIE);
  alias_bus.write32(0xa4, alias_target);

  expect(alias_cpu.step().ok, "retm alias ignores the unused low nibble");
  expect(alias_cpu.state().pc == alias_target, "retm alias restores PC from the interrupt stack frame");
  expect(alias_cpu.state().r[5] == 0x55555555u, "retm alias does not write the unused low-nibble register");
  expect(alias_cpu.step().ok, "retm alias target instruction executes");
  expect(alias_cpu.state().r[6] == 2u, "retm alias resumes at restored PC");
}

void test_external_interrupt_waits_for_ie_and_higher_priority() {
  c33::Bus bus;
  std::vector<std::uint8_t> rom(0x128, 0);
  const std::uint32_t boot = c33::Bus::kRomBase + 0x80;
  const std::uint32_t handler = c33::Bus::kRomBase + 0x100;
  put32(rom, 0, boot);
  put32(rom, (16 + 1) * 4, handler);
  put16(rom, 0x80, psrset(4));
  put16(rom, 0x82, class3(0b1011, 1, 7));
  put16(rom, 0x100, class3(0b1011, 2, 6));
  put16(rom, 0x102, class0_00(0b10011));
  auto cpu = cpu_for(std::move(rom), bus);
  cpu.state().sp = 0x100;
  cpu.state().psr.set_il(2);

  expect(cpu.request_external_interrupt(1, 2), "equal-level external interrupt request is recorded");
  expect(cpu.step().ok, "instruction executes while IE is disabled");
  expect(cpu.state().pc == boot + 2, "equal-level interrupt is still pending after IE is set");
  expect(cpu.state().psr.ie() && cpu.state().psr.il() == 2, "psrset opened IE without changing IL");
  expect(cpu.state().r[2] == 0u, "equal-level interrupt did not run");

  expect(cpu.request_external_interrupt(1, 3), "higher-level external interrupt request replaces pending one");
  expect(cpu.step().ok, "higher-level external interrupt is accepted before the next instruction");
  expect(cpu.state().pc == handler, "higher-level external interrupt vectors to its handler");
  expect(cpu.state().psr.il() == 3 && !cpu.state().psr.ie(), "accepted interrupt updates IL and clears IE");
  expect(cpu.step().ok, "higher-level handler instruction executes");
  expect(cpu.state().r[2] == 6u, "higher-level handler ran");
  expect(cpu.step().ok, "reti returns from higher-level interrupt");
  expect(cpu.state().pc == boot + 2, "reti returns to the skipped mainline instruction");
  expect(cpu.state().psr.ie() && cpu.state().psr.il() == 2, "reti restores the previous IE/IL state");
  expect(cpu.step().ok, "mainline resumes after higher-level interrupt");
  expect(cpu.state().r[1] == 7u, "mainline instruction executes after external interrupt");
}

void test_external_interrupt_selects_lowest_vector_when_levels_tie() {
  c33::Bus bus;
  std::vector<std::uint8_t> rom(0x168, 0);
  const std::uint32_t boot = c33::Bus::kRomBase + 0x80;
  const std::uint32_t handler3 = c33::Bus::kRomBase + 0x120;
  const std::uint32_t handler5 = c33::Bus::kRomBase + 0x140;
  put32(rom, 0, boot);
  put32(rom, (16 + 3) * 4, handler3);
  put32(rom, (16 + 5) * 4, handler5);
  put16(rom, 0x80, class3(0b1011, 1, 1));
  put16(rom, 0x120, class3(0b1011, 2, 3));
  put16(rom, 0x122, class0_00(0b10011));
  put16(rom, 0x140, class3(0b1011, 3, 5));
  put16(rom, 0x142, class0_00(0b10011));
  auto cpu = cpu_for(std::move(rom), bus);
  cpu.state().sp = 0x120u;
  cpu.state().psr.set_ie(true);

  expect(cpu.request_external_interrupt(5, 3), "external interrupt 5 request is recorded");
  expect(cpu.request_external_interrupt(3, 3), "external interrupt 3 request is recorded");
  expect(cpu.step().ok, "first same-level external interrupt is accepted");
  expect(cpu.state().pc == handler3, "lower vector number wins same-level arbitration");
  expect(cpu.step().ok, "external interrupt 3 handler instruction executes");
  expect(cpu.state().r[2] == 3u, "external interrupt 3 handler ran");
  expect(cpu.step().ok, "reti from external interrupt 3 executes");
  expect(cpu.state().pc == handler5, "pending same-level external interrupt 5 is accepted after reti");
  expect(cpu.state().psr.il() == 3 && !cpu.state().psr.ie(), "second external interrupt updates IL and clears IE");
  expect(cpu.step().ok, "external interrupt 5 handler instruction executes");
  expect(cpu.state().r[3] == 5u, "external interrupt 5 handler ran");
  expect(cpu.step().ok, "reti from external interrupt 5 executes");
  expect(cpu.state().pc == boot, "reti returns to mainline after all pending interrupts");
  expect(cpu.state().psr.ie() && cpu.state().psr.il() == 0, "final reti restores original interrupt state");
  expect(cpu.step().ok, "mainline executes after pending interrupts drain");
  expect(cpu.state().r[1] == 1u, "mainline instruction ran after both interrupts");
}

void test_interrupt_flags_and_timer16_request() {
  c33::Bus bus;

  bus.write8(0x00040282u, 0x40u);
  expect(bus.read8(0x00040282u) == 0u, "interrupt flags default to reset-only writes");
  bus.write8(0x0004029fu, 0x00u);
  bus.write8(0x00040282u, 0x40u);
  expect(bus.read8(0x00040282u) == 0x40u, "interrupt flag read/write mode can set a flag");
  bus.write8(0x0004029fu, 0x01u);
  bus.write8(0x00040282u, 0x40u);
  expect(bus.read8(0x00040282u) == 0u, "interrupt reset-only mode clears a written-one flag");

  bus.write8(0x00040266u, 0x30u);
  bus.write8(0x00040272u, 0x40u);
  bus.write16(0x0004818au, 3u);
  bus.write8(0x00040148u, 0x08u);
  bus.write8(0x0004818eu, 0x03u);
  bus.advance_peripherals(3);

  const auto requests = bus.interrupt_requests();
  bool found = false;
  for (const auto &request : requests) {
    found = found || (request.index == 18u && request.level == 3u);
  }
  expect(found, "16-bit timer compare B1 raises external interrupt vector 34 at configured priority");
}

void test_os_tick_timer5_compare_b_request() {
  c33::Bus bus;

  bus.write8(0x00040268u, 0x40u);
  bus.write8(0x00040274u, 0x40u);
  bus.write8(0x00040284u, 0xc0u);
  bus.write8(0x0004014cu, 0x0eu);
  bus.write16(0x000481a8u, 0xffffu);
  bus.write16(0x000481aau, 500u);
  bus.write8(0x000481aeu, 0x03u);
  bus.advance_peripherals(1024u * 500u);

  bool found = false;
  for (const auto &request : bus.interrupt_requests()) {
    found = found || (request.index == 34u && request.level == 4u);
  }
  expect(found, "16-bit timer5 compare B raises the OS tick external interrupt vector 50");
}

void test_timer16_compare_b_wrap_suppresses_later_compare_a() {
  c33::Bus bus;

  bus.write8(0x00040268u, 0x01u);
  bus.write8(0x00040274u, 0x0cu);
  bus.write8(0x00040284u, 0x0cu);
  bus.write8(0x0004014bu, 0x08u);
  bus.write16(0x000481a0u, 0xffffu);
  bus.write16(0x000481a2u, 48000u);
  bus.write8(0x000481a6u, 0x03u);
  bus.advance_peripherals(70000u);

  const auto flags = bus.read8(0x00040284u);
  expect((flags & 0x04u) != 0, "16-bit timer4 compare B raises its periodic interrupt flag");
  expect((flags & 0x08u) == 0, "16-bit timer4 compare B wraps before the later compare A flag");
}

void test_gui_timer2_compare_b_request() {
  c33::Bus bus;

  bus.write8(0x00040267u, 0x03u);
  bus.write8(0x00040273u, 0x04u);
  bus.write8(0x00040283u, 0x04u);
  bus.write8(0x00040149u, 0x08u);
  bus.write16(0x00048192u, 4u);
  bus.write8(0x00048196u, 0x03u);
  bus.advance_peripherals(4u);

  bool found = false;
  for (const auto &request : bus.interrupt_requests()) {
    found = found || (request.index == 22u && request.level == 3u);
  }
  expect(found, "16-bit timer2 compare B raises the GUI timer external interrupt vector 38");
}

void test_sleep_wakeup_does_not_advance_internal_timers() {
  c33::Bus bus;

  bus.write8(0x00040266u, 0x30u);
  bus.write8(0x00040272u, 0x40u);
  bus.write16(0x0004818au, 3u);
  bus.write8(0x00040148u, 0x08u);
  bus.write8(0x0004818eu, 0x03u);
  bus.advance_sleep_wakeup(3);

  bool found = false;
  for (const auto &request : bus.interrupt_requests()) {
    found = found || (request.index == 18u && request.level == 3u);
  }
  expect(!found, "SLEEP wake advancement does not run 16-bit timers");

  bus.advance_peripherals(3);
  for (const auto &request : bus.interrupt_requests()) {
    found = found || (request.index == 18u && request.level == 3u);
  }
  expect(found, "normal peripheral advancement still runs 16-bit timers");
}

void test_clock_timer_calendar_registers_advance_from_firmware_seed() {
  c33::Bus bus;

  bus.write8(0x00040151u, 0x02u);
  bus.write8(0x00040155u, 59u);
  bus.write8(0x00040156u, 23u);
  bus.write8(0x00040157u, 0xcfu);
  bus.write8(0x00040158u, 0x95u);
  bus.write8(0x00040151u, 0x01u);

  bus.advance_peripherals(58u * 48000000u);
  expect(bus.read8(0x00040154u) == 58u, "RTC seconds advance from the read-only divider chain");
  bus.advance_peripherals(2u * 48000000u);

  expect(bus.read8(0x00040154u) == 0u, "RTC seconds carry into minutes");
  expect(bus.read8(0x00040155u) == 0u, "RTC minutes carry into hours");
  expect(bus.read8(0x00040156u) == 0u, "RTC hours wrap at midnight");
  expect(bus.read8(0x00040157u) == 0xd0u && bus.read8(0x00040158u) == 0x95u,
         "RTC day count advances after midnight");

  bus.write8(0x00040151u, 0x02u);
  expect(bus.read8(0x00040153u) == 0u && bus.read8(0x00040154u) == 0u &&
             bus.read8(0x00040155u) == 0u && bus.read8(0x00040156u) == 0u &&
             bus.read8(0x00040157u) == 0u && bus.read8(0x00040158u) == 0u,
         "RTC reset clears divider and calendar registers");
}

void test_clock_timer_alarm_interrupt_wakes_sleeping_cpu() {
  c33::Bus bus;
  std::vector<std::uint8_t> rom(0x410, 0);
  const std::uint32_t boot = c33::Bus::kRomBase + 0x300;
  const std::uint32_t handler = c33::Bus::kRomBase + 0x400;
  put32(rom, 0, boot);
  put32(rom, 65u * 4u, handler);
  put16(rom, 0x300, psrset(4));
  put16(rom, 0x302, class0_00(0b00001));
  put16(rom, 0x304, class3(0b1011, 1, 1));
  put16(rom, 0x400, class3(0b1011, 2, 9));
  put16(rom, 0x402, class0_00(0b10011));
  auto cpu = cpu_for(std::move(rom), bus);
  cpu.state().sp = 0x300u;

  bus.write8(0x00040151u, 0x02u);
  bus.write8(0x00040155u, 5u);
  bus.write8(0x00040156u, 10u);
  bus.write8(0x00040157u, 3u);
  bus.write8(0x00040159u, 6u);
  bus.write8(0x0004015au, 10u);
  bus.write8(0x0004015bu, 3u);
  bus.write8(0x00040152u, 0xfcu); // no periodic factor; day/hour/minute alarm
  bus.write8(0x0004026bu, 0x03u);
  bus.write8(0x00040277u, 0x02u);
  bus.write8(0x00040151u, 0x01u);

  expect(cpu.step().ok, "psrset enables interrupts before RTC wakeup");
  expect(cpu.step().ok, "slp executes before RTC alarm wakeup");
  expect(cpu.state().halt_mode == c33::HaltMode::Sleep, "CPU enters SLEEP before the RTC alarm");

  bus.advance_sleep_wakeup(60u * 48000000u);
  expect((bus.read8(0x00040152u) & 0x01u) != 0u, "RTC comparison match sets TCAF");
  expect((bus.read8(0x00040287u) & 0x02u) != 0u, "RTC alarm sets the interrupt-controller FCTM flag");
  for (const auto &request : bus.interrupt_requests()) {
    cpu.request_external_interrupt(request.index, request.level);
  }
  expect(cpu.step().ok, "RTC alarm interrupt wakes the sleeping CPU");
  expect(cpu.state().pc == handler, "RTC alarm vectors through external interrupt 65");
  expect(!cpu.state().halted, "accepted RTC alarm clears SLEEP state");
  expect(cpu.step().ok, "RTC alarm handler executes");
  expect(cpu.state().r[2] == 9u, "RTC alarm handler ran");

  bus.write8(0x00040152u, 0xfdu);
  expect((bus.read8(0x00040152u) & 0x01u) == 0u, "writing one clears TCAF without changing alarm selection");
}

void test_timer_interrupt_wakes_halted_cpu() {
  c33::Bus bus;
  std::vector<std::uint8_t> rom(0x128, 0);
  const std::uint32_t boot = c33::Bus::kRomBase + 0x100;
  const std::uint32_t handler = c33::Bus::kRomBase + 0x120;
  put32(rom, 0, boot);
  put32(rom, 34 * 4, handler);
  put16(rom, 0x100, psrset(4));
  put16(rom, 0x102, class0_00(0b00010));
  put16(rom, 0x104, class3(0b1011, 1, 1));
  put16(rom, 0x120, class3(0b1011, 2, 6));
  put16(rom, 0x122, class0_00(0b10011));
  auto cpu = cpu_for(std::move(rom), bus);
  cpu.state().sp = 0x100;

  bus.write8(0x00040266u, 0x30u);
  bus.write8(0x00040272u, 0x40u);
  bus.write16(0x0004818au, 3u);
  bus.write8(0x00040148u, 0x08u);
  bus.write8(0x0004818eu, 0x03u);

  expect(cpu.step().ok, "psrset enables maskable interrupts");
  expect(cpu.step().ok, "halt executes before timer wakeup");
  expect(cpu.state().halted, "CPU is halted before the timer interrupt");
  bus.advance_peripherals(3);
  for (const auto &request : bus.interrupt_requests()) {
    cpu.request_external_interrupt(request.index, request.level);
  }
  expect(cpu.step().ok, "pending timer interrupt wakes the halted CPU");
  expect(cpu.state().pc == handler, "timer interrupt vectors to the configured handler");
  expect(!cpu.state().halted, "accepted timer interrupt clears halted state");
  expect(cpu.step().ok, "timer interrupt handler executes");
  expect(cpu.state().r[2] == 6u, "timer handler ran");
  expect(cpu.step().ok, "timer interrupt reti executes");
  expect(cpu.state().pc == boot + 4u, "reti returns to the instruction after halt");
  expect(cpu.step().ok, "mainline resumes after halt");
  expect(cpu.state().r[1] == 1u, "mainline instruction after halt executes");
}

void test_key_input_transition_interrupt_request() {
  c33::Bus bus;

  bus.write8(0x00040262u, 0x30u);
  bus.write8(0x00040270u, 0x20u);
  bus.write8(0x000402cau, 0x00u);
  bus.write8(0x000402cdu, 0x0fu);
  bus.write8(0x000402cfu, 0x0fu);
  bus.advance_peripherals(1);
  expect((bus.read8(0x00040280u) & 0x20u) == 0u, "matched K1 input does not raise FK1");

  bus.set_key_input(0x1fu, 0xf0u);
  bus.advance_peripherals(1);
  expect((bus.read8(0x00040280u) & 0x20u) != 0u, "K1 match-to-mismatch transition raises FK1");

  bool found = false;
  for (const auto &request : bus.interrupt_requests()) {
    found = found || (request.index == 5u && request.level == 3u);
  }
  expect(found, "K1 input flag requests external interrupt vector 21 at configured priority");
}

void test_key_matrix_input_interrupt_request_is_immediate() {
  c33::Bus bus;

  bus.write8(0x00040262u, 0x03u);
  bus.write8(0x00040270u, 0x10u);
  bus.write8(0x000402cau, 0x00u);
  bus.write8(0x000402ccu, 0x0fu);
  bus.write8(0x000402ceu, 0x0fu);
  bus.write8(0x00300f46u, 0xfeu);
  bus.advance_peripherals(1);
  expect((bus.read8(0x00040280u) & 0x10u) == 0u, "matched K0 matrix input starts with no FK0 flag");

  bus.set_key_matrix(0u, 0u, true);
  bool found = false;
  for (const auto &request : bus.interrupt_requests()) {
    found = found || (request.index == 4u && request.level == 3u);
  }
  expect((bus.read8(0x00040280u) & 0x10u) != 0u, "matrix key press immediately raises FK0");
  expect(found, "matrix key press immediately requests the key input interrupt");
}

void test_key_matrix_interrupt_comparator_samples_without_cpu_port_read() {
  c33::Bus bus;

  bus.write8(0x00040262u, 0x03u);
  bus.write8(0x00040270u, 0x10u);
  bus.write8(0x000402cau, 0x00u);
  bus.write8(0x000402ccu, 0x0fu);
  bus.write8(0x000402ceu, 0x0fu);
  bus.write8(0x00300f46u, 0xfeu);
  const auto samples_before = bus.key_matrix_sample_read_count();

  bus.set_key_matrix(0u, 0u, true);
  (void)bus.interrupt_requests();

  expect(bus.key_matrix_sample_read_count() > samples_before,
         "key input comparator samples the matrix without a CPU K5/P0 read");
  expect(bus.last_key_matrix_sample_read() == 0xfeu,
         "hardware comparator sample records the selected pressed column");
}

void test_sleep_wakeup_reasserts_held_key_level() {
  c33::Bus bus;

  bus.write8(0x000402cau, 0x00u);
  bus.write8(0x000402cdu, 0x0fu);
  bus.write8(0x000402cfu, 0x0fu);
  bus.advance_peripherals(1);
  expect((bus.read8(0x00040280u) & 0x20u) == 0u, "matched K1 input starts with no FK1 flag");

  bus.set_key_input(0x1fu, 0xf0u);
  bus.advance_sleep_wakeup(1);
  expect((bus.read8(0x00040280u) & 0x20u) != 0u, "held K1 input level wakes SLEEP");

  bus.write8(0x00040280u, 0x20u);
  expect((bus.read8(0x00040280u) & 0x20u) == 0u, "test clears FK1 before the next SLEEP window");
  bus.advance_sleep_wakeup(1);
  expect((bus.read8(0x00040280u) & 0x20u) != 0u, "held K1 input level reasserts FK1 on the next SLEEP window");
}

void test_key_matrix_scan_row_drives_active_low_columns() {
  c33::Bus bus;

  bus.set_key_matrix(2u, 5u, true);
  bus.write8(0x00300f46u, 0xffu);
  expect((bus.read8(0x000402c1u) & 0x0fu) == 0x0fu, "unselected key matrix row leaves K5 low columns high");
  expect((bus.read8(0x000402d1u) & 0xf0u) == 0xf0u, "unselected key matrix row leaves P0 high columns high");

  bus.write8(0x00300f46u, 0xfbu);
  expect((bus.read8(0x000402c1u) & 0x0fu) == 0x0fu, "matrix column 5 does not affect K5 low columns");
  expect((bus.read8(0x000402d1u) & 0xf0u) == 0xd0u, "selected matrix row pulls P0 column 5 low");

  bus.set_key_matrix(2u, 5u, false);
  bus.set_key_matrix(2u, 6u, true);
  bus.write8(0x00300f46u, 0xfbu);
  expect((bus.read8(0x000402d1u) & 0xf0u) == 0xb0u, "selected matrix row pulls P0 column 6 low");
  bus.set_key_matrix(2u, 6u, false);
  bus.set_key_matrix(2u, 7u, true);
  bus.write8(0x00300f46u, 0xfbu);
  expect((bus.read8(0x000402d1u) & 0xf0u) == 0x70u, "selected matrix row pulls P0 column 7 low");
  bus.set_key_matrix(2u, 7u, false);
  expect((bus.read8(0x000402d1u) & 0xf0u) == 0xf0u, "released matrix key restores high columns");
  bus.set_key_matrix(0u, 0u, true);
  bus.write8(0x00300f46u, 0xfeu);
  expect((bus.read8(0x000402c1u) & 0x0fu) == 0x0eu, "selected matrix row pulls K5 column 0 low");
}

void test_key_matrix_p0_high_column_4_raises_port_input_interrupt() {
  c33::Bus bus;

  bus.write8(0x000402c7u, 0xaau);
  bus.write8(0x000402c8u, 0x0fu);
  bus.write8(0x000402c9u, 0xffu);
  bus.write8(0x00040277u, 0x3cu);
  bus.write8(0x00300f46u, 0xdfu);
  bus.advance_peripherals(1);
  expect((bus.read8(0x00040287u) & 0x04u) == 0u, "unpressed P0 high column starts quiet");

  bus.set_key_matrix(5u, 4u, true);
  bus.advance_peripherals(1);
  expect((bus.read8(0x00040287u) & 0x04u) != 0u, "P0 high matrix column raises port input interrupt");
}

void test_key_matrix_p0_high_column_6_raises_port_input_interrupt() {
  c33::Bus bus;

  bus.write8(0x000402c7u, 0xaau);
  bus.write8(0x000402c8u, 0x0fu);
  bus.write8(0x000402c9u, 0xffu);
  bus.write8(0x00040277u, 0x3cu);
  bus.write8(0x00300f46u, 0xfbu);
  bus.advance_peripherals(1);
  expect((bus.read8(0x00040287u) & 0x10u) == 0u, "unpressed P0 column 6 starts quiet");

  bus.set_key_matrix(2u, 6u, true);
  bus.advance_peripherals(1);
  expect((bus.read8(0x00040287u) & 0x10u) != 0u, "P0 column 6 matrix key raises port input interrupt");
}

void test_key_matrix_any_key_drives_k6_wake_low() {
  c33::Bus bus;

  expect((bus.read8(0x000402c4u) & 0x01u) != 0u, "released matrix starts with K6 wake high");
  bus.set_key_matrix(5u, 4u, true);
  expect((bus.read8(0x000402c4u) & 0x01u) == 0u, "pressed matrix key pulls K6 wake low");
  bus.set_key_matrix(5u, 4u, false);
  expect((bus.read8(0x000402c4u) & 0x01u) != 0u, "releasing all matrix keys restores K6 wake high");
}

void test_input_ports_read_external_high_when_configured_as_inputs() {
  c33::Bus bus;

  bus.write8(0x000402d1u, 0x00u);
  bus.write8(0x000402d2u, 0x0fu);
  expect(bus.read8(0x000402d1u) == 0xf0u, "P0 input pins read external high instead of the data latch");

  bus.set_key_matrix(2u, 5u, true);
  bus.write8(0x00300f46u, 0xfbu);
  expect(bus.read8(0x000402d1u) == 0xd0u, "P0 matrix input pin can still be pulled low");

  bus.write8(0x000402d9u, 0x00u);
  bus.write8(0x000402dau, 0xbfu);
  expect(bus.read8(0x000402d9u) == 0x40u, "P2 input pin reads high while output pins read the latch");
}

void test_itc_enable_registers_mask_reserved_bits() {
  c33::Bus bus;

  bus.write8(0x00040277u, 0xfcu);
  expect(bus.read8(0x00040277u) == 0x3cu, "port input 4-7 enable register masks reserved high bits");
  bus.write8(0x00040277u, 0xc0u);
  expect(bus.read8(0x00040277u) == 0u, "reserved high bits do not remain enabled after write");
}

void test_ad_converter_software_conversion_sets_flags_and_result() {
  c33::Bus bus;

  expect(bus.read8(0x00040244u) == 0x10u, "A/D enable starts with conversion-complete interrupt enabled");
  expect(bus.read8(0x00040245u) == 0x03u, "A/D sampling time starts at the reset value");
  expect(bus.read8(0x0004025cu) == 0xffu, "A/D conversion-complete interrupt mask starts enabled");

  bus.write8(0x0004026au, 0x40u);
  bus.write8(0x00040277u, 0x01u);
  bus.write8(0x00040243u, 0x00u);
  bus.write8(0x00040244u, 0x16u);

  expect((bus.read8(0x00040244u) & 0x0au) == 0x08u,
         "A/D software conversion completes immediately and clears ADST");
  expect((bus.read8(0x00040246u) & 0x01u) != 0u, "A/D channel 0 completion flag is set");
  expect((bus.read8(0x00040287u) & 0x01u) != 0u, "A/D conversion-complete factor flag is set");

  bool found = false;
  for (const auto &request : bus.interrupt_requests()) {
    found = found || (request.index == 48u && request.level == 4u);
  }
  expect(found, "A/D conversion-complete flag requests external interrupt vector 64 at configured priority");

  const auto low = bus.read8(0x00040240u);
  const auto high = bus.read8(0x00040241u);
  expect(((static_cast<std::uint16_t>(high & 0x03u) << 8u) | low) == 0x0200u,
         "A/D result register exposes a stable 10-bit sample");
  expect((bus.read8(0x00040244u) & 0x08u) == 0u, "reading A/D result clears the global ADF bit");

  (void)bus.read8(0x00040248u);
  expect((bus.read8(0x00040246u) & 0x01u) == 0u, "reading channel data clears that channel completion bit");
}

void test_key_input_interrupt_wakes_halted_cpu() {
  c33::Bus bus;
  std::vector<std::uint8_t> rom(0x148, 0);
  const std::uint32_t boot = c33::Bus::kRomBase + 0x100;
  const std::uint32_t handler = c33::Bus::kRomBase + 0x140;
  put32(rom, 0, boot);
  put32(rom, 21 * 4, handler);
  put16(rom, 0x100, psrset(4));
  put16(rom, 0x102, class0_00(0b00001));
  put16(rom, 0x104, class3(0b1011, 1, 1));
  put16(rom, 0x140, class3(0b1011, 2, 7));
  put16(rom, 0x142, class0_00(0b10011));
  auto cpu = cpu_for(std::move(rom), bus);
  cpu.state().sp = 0x100;

  bus.write8(0x00040262u, 0x30u);
  bus.write8(0x00040270u, 0x20u);
  bus.write8(0x000402cau, 0x00u);
  bus.write8(0x000402cdu, 0x0fu);
  bus.write8(0x000402cfu, 0x0fu);

  expect(cpu.step().ok, "psrset enables maskable interrupts before key wakeup");
  expect(cpu.step().ok, "slp executes before key wakeup");
  expect(cpu.state().halted, "CPU is halted before the key input interrupt");
  bus.set_key_input(0x1fu, 0xf0u);
  bus.advance_peripherals(1);
  for (const auto &request : bus.interrupt_requests()) {
    cpu.request_external_interrupt(request.index, request.level);
  }
  expect(cpu.step().ok, "pending key input interrupt wakes the halted CPU");
  expect(cpu.state().pc == handler, "key input interrupt vectors to the configured handler");
  expect(!cpu.state().halted, "accepted key input interrupt clears halted state");
  expect(cpu.step().ok, "key input interrupt handler executes");
  expect(cpu.state().r[2] == 7u, "key input handler ran");
  expect(cpu.step().ok, "key input interrupt reti executes");
  expect(cpu.state().pc == boot + 4u, "reti returns to the instruction after slp");
}

void test_memory_mapped_ttbr_register_vectors_interrupts() {
  c33::Bus bus;
  std::vector<std::uint8_t> rom(0x108, 0);
  const std::uint32_t boot = c33::Bus::kRomBase + 0x100;
  const std::uint32_t table = 0x00001400u;
  const std::uint32_t handler = 0x00001500u;
  put32(rom, 0, boot);
  put16(rom, 0x100, psrset(4));
  put16(rom, 0x102, class3(0b1011, 1, 1));
  auto cpu = cpu_for(std::move(rom), bus);
  cpu.state().sp = 0x200u;

  bus.write32(0x00048134u, table);
  bus.write32(table + 18u * 4u, handler);
  bus.write16(handler, class3(0b1011, 2, 5));
  bus.write16(handler + 2u, class0_00(0b10011));

  expect(cpu.step().ok, "psrset enables maskable interrupts before mapped TTBR trap");
  expect(bus.ttbr() == table, "mapped TTBR write is visible to the bus");
  expect(cpu.request_external_interrupt(2, 3), "external interrupt request is recorded");
  expect(cpu.step().ok, "external interrupt vectors through mapped TTBR register");
  expect(cpu.state().pc == handler, "mapped TTBR table selects the external interrupt handler");
  expect(cpu.state().ttbr == table, "CPU TTBR shadow follows the mapped TTBR register on trap entry");
  expect(cpu.step().ok, "mapped TTBR interrupt handler executes");
  expect(cpu.state().r[2] == 5u, "mapped TTBR interrupt handler ran");
}

void test_jp_register() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class0_00(0b11010, 1),
                         class3(0b1011, 2, 1),
                         class3(0b1011, 2, 2),
                     }),
                     bus);
  cpu.state().r[1] = 0xf0c00009u;

  expect(cpu.step().ok, "jp rd executes");
  expect(cpu.state().pc == c33::Bus::kRomBase + 8, "jp rd masks invalid PC bits");
  expect(cpu.step().ok, "target instruction executes");
  expect(cpu.state().r[2] == 2u, "jp skipped fallthrough instruction");
}

void test_jpr_register_relative() {
  {
    c33::Bus bus;
    auto cpu = cpu_for(rom_with({
                           class3(0b1011, 1, 6),
                           class0_00(0b01011, 1),
                           class3(0b1011, 2, 1),
                           class3(0b1011, 3, 2),
                           class3(0b1011, 2, 3),
                       }),
                       bus);

    expect(cpu.step().ok, "jpr displacement setup executes");
    expect(cpu.step().ok, "jpr rd executes");
    expect(cpu.state().pc == c33::Bus::kRomBase + 12, "jpr rd adds the register to the current PC");
    expect(cpu.step().ok, "jpr target instruction executes");
    expect(cpu.state().r[2] == 3u && cpu.state().r[3] == 0u, "jpr skipped fallthrough instructions");
  }

  {
    c33::Bus bus;
    auto cpu = cpu_for(rom_with({
                           class3(0b1011, 1, 6),
                           class0_00(0b01111, 1),
                           class3(0b1011, 2, 1),
                           class3(0b1011, 3, 2),
                           class3(0b1011, 2, 3),
                       }),
                       bus);

    expect(cpu.step().ok, "jpr.d displacement setup executes");
    expect(cpu.step().ok, "jpr.d rd executes");
    expect(cpu.state().pc == c33::Bus::kRomBase + 8, "jpr.d advances to the delay slot before jumping");
    expect(cpu.step().ok, "jpr.d delay slot executes");
    expect(cpu.state().r[2] == 1u, "jpr.d executes the delay slot before the target");
    expect(cpu.state().pc == c33::Bus::kRomBase + 12, "jpr.d adds the register to the branch instruction PC");
    expect(cpu.step().ok, "jpr.d target instruction executes");
    expect(cpu.state().r[2] == 3u && cpu.state().r[3] == 0u, "jpr.d skips only the post-slot fallthrough instruction");
  }
}

void test_call_and_ret() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class0_00(0b11000, 1),
                         class3(0b1011, 4, 3),
                         class0_00(0b00000),
                         class3(0b1011, 3, 7),
                         class0_00(0b11001),
                     }),
                     bus);
  cpu.state().sp = 0x100;
  cpu.state().r[1] = c33::Bus::kRomBase + 10;

  expect(cpu.step().ok, "call rd executes");
  expect(cpu.state().pc == c33::Bus::kRomBase + 10, "call jumps to register target");
  expect(cpu.state().sp == 0xfcu, "call pushes return address");
  expect(bus.read32(0xfc) == c33::Bus::kRomBase + 6, "call stores fallthrough return address");
  expect(cpu.step().ok, "subroutine instruction executes");
  expect(cpu.state().r[3] == 7u, "subroutine updated r3");
  expect(cpu.step().ok, "ret executes");
  expect(cpu.state().pc == c33::Bus::kRomBase + 6, "ret restores PC");
  expect(cpu.state().sp == 0x100u, "ret restores SP");
  expect(cpu.step().ok, "return target executes");
  expect(cpu.state().r[4] == 3u, "returned to fallthrough instruction");
}

void test_conditional_relative_branch() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class3(0b1011, 1, 0),
                         class3(0b1010, 1, 0),
                         class0_jump(0b01100, 4),
                         class3(0b1011, 2, 1),
                         class3(0b1011, 2, 2),
                     }),
                     bus);

  expect(cpu.step().ok, "ld.w executes");
  expect(cpu.step().ok, "cmp executes");
  expect(cpu.state().psr.z(), "cmp equal sets Z");
  expect(cpu.step().ok, "jreq executes");
  expect(cpu.state().pc == c33::Bus::kRomBase + 12, "jreq branches relative to branch PC");
  expect(cpu.step().ok, "branch target executes");
  expect(cpu.state().r[2] == 2u, "jreq skipped fallthrough instruction");
}

void test_cmp_jrlt_copy_loop_exits_on_equal_addresses() {
  const auto branch_result = [](std::uint32_t r8, std::uint32_t r7) {
    c33::Bus bus;
    auto cpu = cpu_for(rom_with({
                           class1(0b01010, 8, 7),
                           class0_jump(0b00110, 4),
                           class3(0b1011, 1, 1),
                           class3(0b1011, 1, 2),
                       }),
                       bus);
    cpu.state().r[7] = r7;
    cpu.state().r[8] = r8;

    expect(cpu.step().ok, "cmp r8,r7 executes");
    expect(cpu.step().ok, "jrlt executes");
    expect(cpu.step().ok, "selected fallthrough or branch target executes");
    return cpu.state().r[1];
  };

  expect(branch_result(0x024f4538u, 0x024f4538u) == 1u,
         "jrlt does not continue the copy loop when r8 has caught r7");
  expect(branch_result(0x024f4534u, 0x024f4538u) == 2u,
         "jrlt continues the copy loop while r8 is still below r7");
}

void test_conditional_branch_condition_matrix() {
  const auto branch_taken = [](std::uint8_t condition, const auto &set_flags) {
    c33::Bus bus;
    auto cpu = cpu_for(rom_with({
                           class0_jump(condition, 4),
                           class3(0b1011, 0, 1),
                           class3(0b1011, 0, 2),
                       }),
                       bus);
    set_flags(cpu.state().psr);

    const auto branch = cpu.step();
    expect(branch.ok, branch.diagnostic);
    const auto next = cpu.step();
    expect(next.ok, next.diagnostic);
    return cpu.state().r[0] == 2u;
  };

  expect(branch_taken(0b00100, [](c33::Psr &psr) { psr.set_z(false); psr.set_n(false); psr.set_v(false); }),
         "jrgt is taken when Z=0 and N==V");
  expect(!branch_taken(0b00100, [](c33::Psr &psr) { psr.set_z(true); psr.set_n(false); psr.set_v(false); }),
         "jrgt is not taken when Z=1");
  expect(branch_taken(0b00101, [](c33::Psr &psr) { psr.set_n(true); psr.set_v(true); }),
         "jrge is taken when N==V");
  expect(!branch_taken(0b00101, [](c33::Psr &psr) { psr.set_n(true); psr.set_v(false); }),
         "jrge is not taken when N!=V");
  expect(branch_taken(0b00110, [](c33::Psr &psr) { psr.set_n(true); psr.set_v(false); }),
         "jrlt is taken when N!=V");
  expect(!branch_taken(0b00110, [](c33::Psr &psr) { psr.set_n(false); psr.set_v(false); }),
         "jrlt is not taken when N==V");
  expect(branch_taken(0b00111, [](c33::Psr &psr) { psr.set_z(true); psr.set_n(false); psr.set_v(false); }),
         "jrle is taken when Z=1");
  expect(!branch_taken(0b00111, [](c33::Psr &psr) { psr.set_z(false); psr.set_n(false); psr.set_v(false); }),
         "jrle is not taken when Z=0 and N==V");
  expect(branch_taken(0b01000, [](c33::Psr &psr) { psr.set_c(false); psr.set_z(false); }),
         "jrugt is taken when C=0 and Z=0");
  expect(!branch_taken(0b01000, [](c33::Psr &psr) { psr.set_c(true); psr.set_z(false); }),
         "jrugt is not taken when C=1");
  expect(branch_taken(0b01001, [](c33::Psr &psr) { psr.set_c(false); }),
         "jruge is taken when C=0");
  expect(!branch_taken(0b01001, [](c33::Psr &psr) { psr.set_c(true); }),
         "jruge is not taken when C=1");
  expect(branch_taken(0b01010, [](c33::Psr &psr) { psr.set_c(true); }),
         "jrult is taken when C=1");
  expect(!branch_taken(0b01010, [](c33::Psr &psr) { psr.set_c(false); }),
         "jrult is not taken when C=0");
  expect(branch_taken(0b01011, [](c33::Psr &psr) { psr.set_z(true); psr.set_c(false); }),
         "jrule is taken when Z=1");
  expect(!branch_taken(0b01011, [](c33::Psr &psr) { psr.set_z(false); psr.set_c(false); }),
         "jrule is not taken when C=0 and Z=0");
  expect(branch_taken(0b01100, [](c33::Psr &psr) { psr.set_z(true); }), "jreq is taken when Z=1");
  expect(!branch_taken(0b01100, [](c33::Psr &psr) { psr.set_z(false); }), "jreq is not taken when Z=0");
  expect(branch_taken(0b01101, [](c33::Psr &psr) { psr.set_z(false); }), "jrne is taken when Z=0");
  expect(!branch_taken(0b01101, [](c33::Psr &psr) { psr.set_z(true); }), "jrne is not taken when Z=1");
}

void test_extended_cmp_jrle_falls_through_for_greater_value() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         ext(0x2),
                         class3(0b1011, 2, 0x31),
                         ext(0x1),
                         class3(0b1010, 2, 0x20),
                         class0_jump(0b00111, 0x88),
                         class3(0b1011, 1, 1),
                         class3(0b1011, 1, 2),
                     }),
                     bus);

  expect(cpu.step().ok, "extended ld prefix executes");
  expect(cpu.step().ok, "ld.w r2,0xb1 executes");
  expect(cpu.state().r[2] == 0xb1u, "extended ld.w forms 0xb1");
  expect(cpu.step().ok, "extended cmp prefix executes");
  expect(cpu.step().ok, "cmp r2,0x60 executes");
  expect(!cpu.state().psr.n() && !cpu.state().psr.z() && !cpu.state().psr.v(),
         "cmp 0xb1 - 0x60 is positive non-zero");
  expect(cpu.step().ok, "jrle executes");
  expect(cpu.step().ok, "fallthrough executes");
  expect(cpu.state().r[1] == 1u, "jrle falls through when lhs is greater than rhs");
}

void test_extended_cmp_jrle_branches_for_smaller_value() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         ext(0x1),
                         class3(0b1010, 2, 0x20),
                         class0_jump(0b00111, 4),
                         class3(0b1011, 1, 1),
                         class3(0b1011, 1, 2),
                     }),
                     bus);
  cpu.state().r[2] = 0x25u;

  expect(cpu.step().ok, "extended cmp prefix executes");
  expect(cpu.step().ok, "cmp r2,0x60 executes");
  expect(cpu.state().psr.n() && !cpu.state().psr.z() && !cpu.state().psr.v(),
         "cmp 0x25 - 0x60 is negative non-zero");
  expect(cpu.step().ok, "jrle executes");
  expect(cpu.step().ok, "branch target executes");
  expect(cpu.state().r[1] == 2u, "jrle branches when lhs is smaller than rhs");
}

void test_register_move_delay_slot_preserves_cmp_flags_for_following_branch() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         ext(0x1),
                         class3(0b1010, 2, 0x20),
                         class0_jump_d(0b01100, 4),
                         class1(0b01110, 3, 8),
                         class0_jump(0b00111, 4),
                         class3(0b1011, 1, 1),
                         class3(0b1011, 1, 2),
                     }),
                     bus);
  cpu.state().r[2] = 0x25u;
  cpu.state().r[8] = 0x0253a3c8u;

  expect(cpu.step().ok, "extended cmp prefix executes");
  expect(cpu.step().ok, "cmp r2,0x60 executes");
  expect(cpu.step().ok, "not-taken delayed jreq executes");
  expect(cpu.step().ok, "delay slot register move executes");
  expect(cpu.state().r[3] == 0x0253a3c8u, "delay slot register move executes");
  expect(cpu.state().psr.n() && !cpu.state().psr.z(), "register move preserves cmp flags");
  expect(cpu.step().ok, "jrle executes using preserved flags");
  expect(cpu.step().ok, "branch target executes");
  expect(cpu.state().r[1] == 2u, "jrle branches after register move delay slot");
}

void test_delayed_conditional_branch_taken_executes_slot() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class3(0b1011, 1, 0),
                         class3(0b1010, 1, 0),
                         class0_jump_d(0b01100, 6),
                         class3(0b1011, 2, 1),
                         class3(0b1011, 3, 9),
                         class3(0b1011, 2, 2),
                     }),
                     bus);

  expect(cpu.step().ok, "ld.w executes");
  expect(cpu.step().ok, "cmp executes");
  expect(cpu.step().ok, "jreq.d executes");
  expect(cpu.state().pc == c33::Bus::kRomBase + 10, "taken jreq.d leaves PC at the delay slot");
  expect(cpu.step().ok, "delay slot executes");
  expect(cpu.state().r[2] == 1u, "taken jreq.d executes the delay slot before branching");
  expect(cpu.state().pc == c33::Bus::kRomBase + 14, "taken jreq.d applies target after the delay slot");
  expect(cpu.step().ok, "delayed branch target executes");
  expect(cpu.state().r[2] == 2u && cpu.state().r[3] == 0u, "taken jreq.d skips fallthrough after the delay slot");
}

void test_delayed_conditional_branch_not_taken_executes_slot() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class3(0b1011, 1, 1),
                         class3(0b1010, 1, 0),
                         class0_jump_d(0b01100, 6),
                         class3(0b1011, 2, 1),
                         class3(0b1011, 3, 9),
                         class3(0b1011, 2, 2),
                     }),
                     bus);

  expect(cpu.step().ok, "ld.w executes");
  expect(cpu.step().ok, "cmp executes");
  expect(cpu.step().ok, "not-taken jreq.d executes");
  expect(cpu.step().ok, "not-taken delay slot executes naturally");
  expect(cpu.state().r[2] == 1u, "not-taken jreq.d still executes delay slot");
  expect(cpu.state().pc == c33::Bus::kRomBase + 12, "not-taken jreq.d falls through after the delay slot");
  expect(cpu.step().ok, "fallthrough instruction executes");
  expect(cpu.state().r[3] == 9u, "not-taken jreq.d executes fallthrough after slot");
}

void test_delayed_relative_call_returns_after_slot() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class0_jump_d(0b01110, 8),
                         class3(0b1011, 4, 1),
                         class3(0b1011, 5, 9),
                         class0_00(0b00000),
                         class3(0b1011, 3, 7),
                         class0_00(0b11001),
                     }),
                     bus);
  cpu.state().sp = 0x100;

  expect(cpu.step().ok, "call.d executes");
  expect(cpu.state().pc == c33::Bus::kRomBase + 6, "call.d leaves PC at delay slot");
  expect(cpu.state().sp == 0xfcu, "call.d pushes a return address");
  expect(bus.read32(0xfc) == c33::Bus::kRomBase + 8, "call.d return address follows the delay slot");
  expect(cpu.step().ok, "call.d delay slot executes");
  expect(cpu.state().r[4] == 1u, "call.d delay slot side effect is visible");
  expect(cpu.state().pc == c33::Bus::kRomBase + 12, "call.d applies target after delay slot");
  expect(cpu.step().ok, "subroutine instruction executes");
  expect(cpu.state().r[3] == 7u, "call.d subroutine runs");
  expect(cpu.step().ok, "ret from call.d executes");
  expect(cpu.state().pc == c33::Bus::kRomBase + 8, "ret returns after call.d delay slot");
  expect(cpu.step().ok, "return instruction executes");
  expect(cpu.state().r[5] == 9u, "call.d resumes at the post-slot return address");
}

void test_pushn_popn_roundtrip() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class0_00(0b01000, 2),
                         class0_00(0b01001, 2),
                     }),
                     bus);
  cpu.state().sp = 0x100;
  cpu.state().r[0] = 0x11;
  cpu.state().r[1] = 0x22;
  cpu.state().r[2] = 0x33;

  expect(cpu.step().ok, "pushn executes");
  expect(cpu.state().sp == 0xf4u, "pushn pushes r0..rn");
  expect(bus.read32(0xf4) == 0x11u && bus.read32(0xf8) == 0x22u && bus.read32(0xfc) == 0x33u,
         "pushn lays out r0 at the final SP followed by higher registers");
  cpu.state().r[0] = 0;
  cpu.state().r[1] = 0;
  cpu.state().r[2] = 0;
  expect(cpu.step().ok, "popn executes");
  expect(cpu.state().sp == 0x100u, "popn restores SP");
  expect(cpu.state().r[0] == 0x11u && cpu.state().r[1] == 0x22u && cpu.state().r[2] == 0x33u,
         "pushn/popn round-trips registers");
}

void test_class0_low_kind_aliases() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class0_10(0b01000, 0),
                         class0_10(0b01001, 0),
                     }),
                     bus);
  cpu.state().sp = 0x100;
  cpu.state().r[0] = 0x12345678u;

  expect(cpu.step().ok, "pushn low-kind alias executes");
  expect(cpu.state().sp == 0xfcu && bus.read32(0xfc) == 0x12345678u, "pushn alias pushes r0");
  cpu.state().r[0] = 0;
  expect(cpu.step().ok, "popn low-kind alias executes");
  expect(cpu.state().sp == 0x100u && cpu.state().r[0] == 0x12345678u, "popn alias restores r0");

  expect(c33::disassemble_basic(class0_10(0b01001, 0)) == "popn %r0", "disasm names popn alias");
  expect(c33::disassemble_basic(class0_11(0b01000, 0)) == "divu.w %r0", "disasm names divu.w alias");
  expect(c33::disassemble_basic(class0_10(0b01010, 0)) == "repeat %r0", "disasm names repeat register alias");
  expect(c33::disassemble_basic(class0_11(0b01011, 0)) == "repeat 0x0", "disasm names repeat immediate alias");
  expect(c33::disassemble_basic(class0_10(0b01011, 0)) == "jpr %r0", "disasm names jpr alias");

  c33::Bus ext_bus;
  auto ext_cpu = cpu_for(rom_with({ext(0x3e6), class0_10(0b01001, 0)}), ext_bus);
  ext_cpu.state().sp = 0xfc;
  ext_bus.write32(0xfc, 0x55667788u);
  expect(ext_cpu.step().ok, "EXT before popn alias is accepted");
  expect(ext_cpu.step().ok, "popn alias consumes a pending EXT");
  expect(ext_cpu.state().sp == 0x100u && ext_cpu.state().r[0] == 0x55667788u,
         "EXT-prefixed popn alias restores r0");
}

void test_single_push_pop_special_and_macclr() {
  c33::Bus bus;
  auto cpu = cpu_for(rom_with({
                         class0_01(0b00000, 2),
                         class0_01(0b00001, 3),
                         class0_01(0b00010, 0),
                         psrclr(3),
                         class0_01(0b00011, 0),
                         class0_01(0b00110),
                     }),
                     bus);
  cpu.state().sp = 0x100;
  cpu.state().r[2] = 0x12345678u;
  cpu.state().psr.set_ie(true);
  cpu.state().psr.set_c(true);
  cpu.state().psr.set_mo(true);
  cpu.state().alr = 0x11223344u;
  cpu.state().ahr = 0x55667788u;

  expect(cpu.step().ok, "push r2 executes");
  expect(cpu.state().sp == 0xfcu && bus.read32(0xfc) == 0x12345678u, "push stores one register");
  expect(cpu.step().ok, "pop r3 executes");
  expect(cpu.state().sp == 0x100u && cpu.state().r[3] == 0x12345678u, "pop restores one register");
  expect(cpu.step().ok, "pushs psr executes");
  expect(bus.read32(0xfc) == (c33::Psr::kIE | c33::Psr::kC | c33::Psr::kMO), "pushs stores visible PSR");
  expect(cpu.step().ok, "psrclr executes between pushs and pops");
  expect(!cpu.state().psr.c(), "psrclr changed PSR before pops");
  expect(cpu.step().ok, "pops psr executes");
  expect(cpu.state().psr.ie() && cpu.state().psr.c() && cpu.state().psr.mo(), "pops restores PSR");
  expect(cpu.step().ok, "macclr executes");
  expect(cpu.state().alr == 0u && cpu.state().ahr == 0u, "macclr clears AHR:ALR");
  expect(cpu.state().psr.ie() && cpu.state().psr.c() && !cpu.state().psr.mo(), "macclr clears MO only");

  c33::Bus alias_bus;
  auto alias_cpu = cpu_for(rom_with({class0_01(0b00110, 7)}), alias_bus);
  alias_cpu.state().r[7] = 0x77777777u;
  alias_cpu.state().alr = 0xaabbccddu;
  alias_cpu.state().ahr = 0x11223344u;
  alias_cpu.state().psr.set_mo(true);

  expect(alias_cpu.step().ok, "macclr alias ignores the unused low nibble");
  expect(alias_cpu.state().alr == 0u && alias_cpu.state().ahr == 0u, "macclr alias clears AHR:ALR");
  expect(!alias_cpu.state().psr.mo(), "macclr alias clears MO");
  expect(alias_cpu.state().r[7] == 0x77777777u, "macclr alias does not write the unused low-nibble register");
}

void test_bus_boundary_does_not_wrap() {
  c33::Bus bus;

  const auto value = bus.read32(0xffffffffu);

  expect(value == 0xffffffffu, "unknown read32 returns open-bus value");
  expect(!bus.unknown_accesses().empty(), "wrapped address is logged as unknown");
  expect(bus.unknown_accesses().back().address == 0xffffffffu, "unknown log preserves wrapped address");
}

void test_unknown_access_log_limit() {
  c33::Bus bus;
  bus.set_unknown_access_limit(2);

  (void)bus.read8(0x10000000u);
  (void)bus.read8(0x10000001u);
  (void)bus.read8(0x10000002u);

  expect(bus.unknown_accesses().size() == 2, "unknown access log respects configured limit");
  expect(bus.unknown_accesses()[0].address == 0x10000001u && bus.unknown_accesses()[1].address == 0x10000002u,
         "unknown access log keeps the latest capped entries");
  expect(bus.suppressed_unknown_access_count() == 1u, "unknown access log counts suppressed entries");
  bus.clear_unknown_accesses();
  expect(bus.unknown_accesses().empty(), "clear_unknown_accesses clears kept entries");
  expect(bus.suppressed_unknown_access_count() == 0u, "clear_unknown_accesses clears suppressed count");
}

void test_minimal_nand_large_page_protocol() {
  static constexpr std::uint32_t port2 = 0x000402d9u;
  static constexpr std::uint32_t nand = 0x04000000u;
  static constexpr std::size_t page_data = 2048u;
  static constexpr std::size_t page_spare = 64u;

  std::vector<std::uint8_t> dump((page_data + page_spare) * 2, 0xff);
  dump[0x400] = 0xa5;
  dump[0x401] = 0x5a;
  dump[page_data - 1] = 0xcc;
  dump[page_data] = 0xee;
  dump[page_data + 5] = 0x3c;
  dump[page_data + page_spare] = 0xdd;
  dump[page_data + page_spare + page_data] = 0xbc;

  c33::Bus bus;
  bus.set_nand_dump(std::move(dump));

  bus.write8(port2, 0x10);
  bus.write8(nand, 0x90);
  bus.write8(port2, 0x20);
  bus.write8(nand, 0x00);
  bus.write8(port2, 0x00);
  expect(bus.read8(nand) == 0xec, "NAND read-id returns Samsung manufacturer byte");
  expect(bus.read8(nand) == 0xda, "NAND read-id returns K9F2G08 device byte");

  bus.write8(port2, 0x10);
  bus.write8(nand, 0x70);
  bus.write8(port2, 0x00);
  expect((bus.read8(nand) & 0xc1u) == 0xc0u, "NAND read-status reports ready, pass, and not write-protected");

  bus.write8(port2, 0x10);
  bus.write8(nand, 0x00);
  bus.write8(port2, 0x20);
  for (const auto byte : {0x00u, 0x04u, 0x00u, 0x00u, 0x00u}) {
    bus.write8(nand, static_cast<std::uint8_t>(byte));
  }
  bus.write8(port2, 0x10);
  bus.write8(nand, 0x30);
  bus.write8(port2, 0x00);
  expect(bus.read8(nand) == 0xa5, "large-page NAND address maps column 0x400");
  expect(bus.read8(nand) == 0x5a, "NAND data reads advance sequentially");

  bus.write8(port2, 0x10);
  bus.write8(nand, 0x00);
  bus.write8(port2, 0x20);
  for (const auto byte : {0xffu, 0x07u, 0x00u, 0x00u, 0x00u}) {
    bus.write8(nand, static_cast<std::uint8_t>(byte));
  }
  bus.write8(port2, 0x10);
  bus.write8(nand, 0x30);
  bus.write8(port2, 0x00);
  expect(bus.read8(nand) == 0xcc, "NAND can read the last data byte of a page");
  expect(bus.read8(nand) == 0xee, "NAND sequential read enters the page spare area");

  bus.write8(port2, 0x10);
  bus.write8(nand, 0x00);
  bus.write8(port2, 0x20);
  for (const auto byte : {0x00u, 0x08u, 0x00u, 0x00u, 0x00u}) {
    bus.write8(nand, static_cast<std::uint8_t>(byte));
  }
  bus.write8(port2, 0x10);
  bus.write8(nand, 0x30);
  bus.write8(port2, 0x00);
  expect(bus.read8(nand) == 0xee, "large-page NAND column 0x800 maps to spare/OOB byte 0");

  bus.write8(port2, 0x10);
  bus.write8(nand, 0x50);
  bus.write8(port2, 0x20);
  for (const auto byte : {0x05u, 0x00u, 0x00u, 0x00u}) {
    bus.write8(nand, static_cast<std::uint8_t>(byte));
  }
  bus.write8(port2, 0x00);
  expect(bus.read8(nand) == 0x3cu, "legacy NAND command 0x50 reads from the page spare/OOB area");

  bus.write8(port2, 0x10);
  bus.write8(nand, 0x50);
  bus.write8(port2, 0x20);
  for (const auto byte : {0x00u, 0x00u, 0x01u, 0x00u, 0x00u}) {
    bus.write8(nand, static_cast<std::uint8_t>(byte));
  }
  bus.write8(port2, 0x00);
  expect(bus.read8(nand) == 0xbcu, "legacy NAND command 0x50 supports 5-cycle large-page row addresses");

  bus.write8(port2, 0x10);
  bus.write8(nand, 0x00);
  bus.write8(port2, 0x20);
  for (const auto byte : {0x00u, 0x00u, 0x00u, 0x00u, 0x00u}) {
    bus.write8(nand, static_cast<std::uint8_t>(byte));
  }
  bus.write8(port2, 0x10);
  bus.write8(nand, 0x35);
  bus.write8(port2, 0x00);
  expect(bus.read8(nand) == 0xffu, "NAND copyback read confirm 0x35 enters data-read mode");

  bus.write8(port2, 0x10);
  bus.write8(nand, 0x00);
  bus.write8(port2, 0x20);
  for (const auto byte : {0x00u, 0x00u, 0x01u, 0x00u, 0x00u}) {
    bus.write8(nand, static_cast<std::uint8_t>(byte));
  }
  bus.write8(port2, 0x10);
  bus.write8(nand, 0x30);
  bus.write8(port2, 0x00);
  expect(bus.read8(nand) == 0xdd, "NAND row address advances by full data-plus-spare page stride");
  expect((bus.read8(port2) & 0x40u) != 0, "Port 2 ready bit is visible for NAND wait loops");
  expect((bus.read8(0x00300101u) & 0x01u) == 0, "NAND ECC ready starts busy before a 512-byte transfer");
  bus.write8(0x00300101u, 0x01u);
  expect((bus.read8(0x00300101u) & 0x01u) == 0, "NAND ECC reset clears the ready bit");
  bus.write8(0x00300102u, 0x01u);
  expect((bus.read8(0x00300102u) & 0x01u) != 0, "NAND ECC enable register stores enable bit");
  expect(bus.read8(0x00300104u) == 0xffu, "NAND ECC parity registers default to erased state");
}

void test_nand_internal_copyback_copies_page_cache() {
  static constexpr std::uint32_t port2 = 0x000402d9u;
  static constexpr std::uint32_t nand = 0x04000000u;
  static constexpr std::size_t page_data = 2048u;
  static constexpr std::size_t page_spare = 64u;
  static constexpr std::size_t page_size = page_data + page_spare;

  std::vector<std::uint8_t> dump(page_size * 3, 0xff);
  dump[page_size + 0x000] = 0x4b;
  dump[page_size + 0x001] = 0x46;
  dump[page_size + 0x17f] = 0x27;
  dump[page_size + page_data + 6] = 0xd1;
  dump[page_size + page_data + 7] = 0x05;

  c33::Bus bus;
  bus.set_nand_dump(std::move(dump));

  bus.write8(port2, 0x10);
  bus.write8(nand, 0x00);
  bus.write8(port2, 0x20);
  for (const auto byte : {0x00u, 0x00u, 0x01u, 0x00u, 0x00u}) {
    bus.write8(nand, static_cast<std::uint8_t>(byte));
  }
  bus.write8(port2, 0x10);
  bus.write8(nand, 0x35);

  bus.write8(nand, 0x85);
  bus.write8(port2, 0x20);
  for (const auto byte : {0x00u, 0x00u, 0x02u, 0x00u, 0x00u}) {
    bus.write8(nand, static_cast<std::uint8_t>(byte));
  }
  bus.write8(port2, 0x10);
  bus.write8(nand, 0x10);

  bus.write8(nand, 0x00);
  bus.write8(port2, 0x20);
  for (const auto byte : {0x00u, 0x00u, 0x02u, 0x00u, 0x00u}) {
    bus.write8(nand, static_cast<std::uint8_t>(byte));
  }
  bus.write8(port2, 0x10);
  bus.write8(nand, 0x30);
  bus.write8(port2, 0x00);
  expect(bus.read8(nand) == 0x4bu, "NAND internal copyback copies source page byte 0");
  expect(bus.read8(nand) == 0x46u, "NAND internal copyback copies source page byte 1");

  bus.write8(port2, 0x10);
  bus.write8(nand, 0x50);
  bus.write8(port2, 0x20);
  for (const auto byte : {0x06u, 0x00u, 0x02u, 0x00u, 0x00u}) {
    bus.write8(nand, static_cast<std::uint8_t>(byte));
  }
  bus.write8(port2, 0x00);
  expect(bus.read8(nand) == 0xd1u, "NAND internal copyback copies source OOB byte 6");
  expect(bus.read8(nand) == 0x05u, "NAND internal copyback copies source OOB byte 7");
}

void test_nand_dirty_ranges_cover_program_copyback_and_erase() {
  static constexpr std::uint32_t port2 = 0x000402d9u;
  static constexpr std::uint32_t nand = 0x04000000u;
  static constexpr std::size_t page_size = 2048u + 64u;
  static constexpr std::size_t block_size = page_size * 64u;

  c33::Bus bus;
  bus.set_nand_dump(std::vector<std::uint8_t>(block_size * 2u, 0xffu));
  expect(bus.nand_dirty_ranges().empty(), "loading a NAND dump starts with no persistence dirt");

  bus.write8(port2, 0x10u);
  bus.write8(nand, 0x80u);
  bus.write8(port2, 0x20u);
  for (const auto byte : {0x10u, 0x00u, 0x01u, 0x00u, 0x00u}) {
    bus.write8(nand, static_cast<std::uint8_t>(byte));
  }
  bus.write8(port2, 0x00u);
  bus.write8(nand, 0x12u);
  bus.write8(nand, 0x34u);
  bus.write8(port2, 0x10u);
  bus.write8(nand, 0x10u);

  const auto programmed_offset = page_size + 0x10u;
  expect(bus.nand_dump()[programmed_offset] == 0x12u && bus.nand_dump()[programmed_offset + 1u] == 0x34u,
         "NAND page programming updates the writable backing image");
  auto dirty = bus.take_nand_dirty_ranges();
  expect(dirty.size() == 1u && dirty[0].offset == programmed_offset && dirty[0].size == 2u,
         "sequential NAND programming coalesces into one persistence range");
  expect(bus.nand_dirty_ranges().empty(), "taking NAND dirty ranges acknowledges persisted data");

  bus.write8(nand, 0x00u);
  bus.write8(port2, 0x20u);
  for (const auto byte : {0x00u, 0x00u, 0x01u, 0x00u, 0x00u}) {
    bus.write8(nand, static_cast<std::uint8_t>(byte));
  }
  bus.write8(port2, 0x10u);
  bus.write8(nand, 0x35u);
  bus.write8(nand, 0x85u);
  bus.write8(port2, 0x20u);
  for (const auto byte : {0x00u, 0x00u, 0x02u, 0x00u, 0x00u}) {
    bus.write8(nand, static_cast<std::uint8_t>(byte));
  }
  bus.write8(port2, 0x10u);
  bus.write8(nand, 0x10u);
  dirty = bus.take_nand_dirty_ranges();
  expect(dirty.size() == 1u && dirty[0].offset == page_size * 2u && dirty[0].size == page_size,
         "NAND copyback marks the complete destination page for persistence");

  bus.write8(nand, 0x60u);
  bus.write8(port2, 0x20u);
  for (const auto byte : {0x40u, 0x00u, 0x00u}) {
    bus.write8(nand, static_cast<std::uint8_t>(byte));
  }
  bus.write8(port2, 0x10u);
  bus.write8(nand, 0xd0u);
  dirty = bus.take_nand_dirty_ranges();
  expect(dirty.size() == 1u && dirty[0].offset == block_size && dirty[0].size == block_size,
         "NAND block erase marks the whole physical block for persistence");

  bus.set_nand_writable(false);
  bus.write8(nand, 0x80u);
  bus.write8(port2, 0x20u);
  for (const auto byte : {0x10u, 0x00u, 0x01u, 0x00u, 0x00u}) {
    bus.write8(nand, static_cast<std::uint8_t>(byte));
  }
  bus.write8(port2, 0x00u);
  bus.write8(nand, 0x56u);
  bus.write8(port2, 0x10u);
  bus.write8(nand, 0x10u);
  expect(bus.nand_dump()[programmed_offset] == 0x12u && bus.nand_dirty_ranges().empty(),
         "read-only NAND ignores page programming and produces no persistence ranges");
}

void test_nand_ecc_generator_8bit_512_byte_mode() {
  static constexpr std::uint32_t port2 = 0x000402d9u;
  static constexpr std::uint32_t nand = 0x04000000u;
  static constexpr std::uint32_t ecc_reset_ready = 0x00300101u;
  static constexpr std::uint32_t ecc_enable = 0x00300102u;
  static constexpr std::size_t page_data = 2048u;
  static constexpr std::size_t page_spare = 64u;

  std::vector<std::uint8_t> dump(page_data + page_spare, 0);
  dump[0] = 0x01;
  dump[256] = 0x02;

  c33::Bus bus;
  bus.set_nand_dump(std::move(dump));

  bus.write8(port2, 0x10);
  bus.write8(nand, 0x00);
  bus.write8(port2, 0x20);
  for (const auto byte : {0x00u, 0x00u, 0x00u, 0x00u, 0x00u}) {
    bus.write8(nand, static_cast<std::uint8_t>(byte));
  }
  bus.write8(port2, 0x10);
  bus.write8(nand, 0x30);
  bus.write8(port2, 0x00);

  bus.write8(ecc_reset_ready, 0x01u);
  bus.write8(ecc_enable, 0x01u);
  for (std::size_t i = 0; i < 512; ++i) {
    (void)bus.read8(nand);
  }
  expect((bus.read8(ecc_reset_ready) & 0x01u) != 0, "NAND ECC reports ready after 512 data bytes");
  bus.write8(ecc_enable, 0x00u);

  expect(bus.read8(0x00300104u) == 0xabu, "NAND ECC area 0 column parity follows the S1C33L05 algorithm");
  expect(bus.read8(0x00300105u) == 0xaau, "NAND ECC area 0 line parity low byte follows the S1C33L05 algorithm");
  expect(bus.read8(0x00300106u) == 0xaau, "NAND ECC area 0 line parity high byte follows the S1C33L05 algorithm");
  expect(bus.read8(0x00300107u) == 0xa7u, "NAND ECC area 1 column parity follows the S1C33L05 algorithm");
  expect(bus.read8(0x00300108u) == 0xaau, "NAND ECC area 1 line parity low byte follows the S1C33L05 algorithm");
  expect(bus.read8(0x00300109u) == 0xaau, "NAND ECC area 1 line parity high byte follows the S1C33L05 algorithm");
}

void test_minimal_sdram_initial_register() {
  c33::Bus bus;

  expect(bus.read16(0x003a0206u) == 0x007fu, "SDRAM self-refresh counter reset value is visible");
  bus.write16(0x003a0206u, 0x0180u);
  expect(bus.read16(0x003a0206u) == 0x0380u, "SDRAM SELEN reports SELDO and preserves SCKON");
  bus.write16(0x003a0206u, 0xff00u);
  expect(bus.read16(0x003a0206u) == 0x0100u, "SDRAM self-refresh high reserved bits read as zero");

  bus.write16(0x003a0200u, 0x0009u);
  bus.write16(0x003a0202u, 0x0004u);
  expect((bus.read16(0x003a0202u) & 0x0008u) != 0, "SDRAM MRS trigger raises SDEN");
  bus.write16(0x003a0200u, 0x0009u);
  bus.write16(0x003a0202u, 0x0001u);
  expect((bus.read16(0x003a0202u) & 0x0008u) != 0, "SDRAM init trigger raises SDEN");

  bus.write16(0x003a0200u, 0x0000u);
  expect((bus.read16(0x003a0202u) & 0x0008u) == 0, "clearing SDON clears SDEN");
  bus.write8(0x003a021fu, 0x5au);
  expect(bus.read8(0x003a021fu) == 0x5au, "SDRAMC diagnostic window stores upper setup bytes");
  expect(bus.unknown_accesses().empty(), "SDRAMC setup window is modeled");
}

void test_area0_internal_ram_mirror() {
  c33::Bus bus;

  bus.write32(0x000044b4u, 0x12345678u);
  expect(bus.read32(0x000004b4u) == 0x12345678u, "Area 0 mirror writes land in internal RAM");
  bus.write8(0x000004b6u, 0xa5u);
  expect(bus.read8(0x000044b6u) == 0xa5u, "Area 0 mirror reads reflect internal RAM");
  expect(bus.unknown_accesses().empty(), "Area 0 internal RAM mirror is modeled");
}

void test_external_sdram_region() {
  c33::Bus bus;
  bus.set_sdram_size(0x1000);

  bus.write32(c33::Bus::kExternalSdramBase + 4, 0x12345678u);
  expect(bus.read32(c33::Bus::kExternalSdramBase + 4) == 0x12345678u, "external SDRAM stores words");
  bus.write16(c33::Bus::kExternalSdramBase + 8, 0x6c04u);
  expect(bus.fetch16(c33::Bus::kExternalSdramBase + 8) == 0x6c04u, "external SDRAM supports instruction fetch");
  bus.write32(0x01fffffcu, 0xaabbccddu);
  expect(bus.read32(0x01fffffcu) == 0xaabbccddu, "low external scratch window stores HSDMA boundary writes");
}

void test_minimal_usb_dma_register_window() {
  c33::Bus bus;

  bus.write8(0x01000090u, 0xc0u);
  expect(bus.read8(0x01000090u) == 0x40u, "USB DMA FIFO control keeps writable bits and reports not running");
  bus.write8(0x01000092u, 0xffu);
  expect(bus.read8(0x01000092u) == 0x00u, "USB DMA control reports idle by default");
  bus.write32(0x0100009cu, 0x12345678u);
  expect(bus.read32(0x0100009cu) == 0x12345678u, "USB DMA count registers store byte values");
  expect(bus.unknown_accesses().empty(), "minimal USB DMA register access is modeled");
}

void test_usb_cpu_join_fifo_window() {
  c33::Bus bus;

  bus.write8(0x01000080u, 0x03u);
  expect(bus.read8(0x01000080u) == 0x02u, "USB CPU read join keeps only the highest selected endpoint");
  bus.write8(0x01000081u, 0x00u);
  expect(bus.read8(0x01000081u) == 0x00u, "USB CPU write join zero selects EP0");

  bus.write8(0x01000082u, 0x02u);
  bus.write8(0x01000083u, 0xffu);
  bus.write8(0x01000083u, 0x55u);
  bus.write8(0x01000083u, 0xaau);
  bus.write8(0x01000083u, 0x00u);
  expect(bus.read8(0x01000086u) == 0x03u, "USB CPU FIFO write remaining high reflects 1020 bytes free");
  expect(bus.read8(0x01000087u) == 0xfcu, "USB CPU FIFO write remaining low reflects 1020 bytes free");

  bus.write8(0x01000080u, 0x00u);
  expect(bus.read8(0x01000084u) == 0x00u, "USB CPU FIFO read remaining high is zero for 4 bytes");
  expect(bus.read8(0x01000085u) == 0x04u, "USB CPU FIFO read remaining low tracks queued bytes");
  expect(bus.read8(0x01000083u) == 0x00u, "USB CPU FIFO data reads zero while read access is disabled");

  bus.write8(0x01000082u, 0x01u);
  expect(bus.read8(0x01000083u) == 0xffu, "USB CPU FIFO preserves first byte");
  expect(bus.read8(0x01000083u) == 0x55u, "USB CPU FIFO preserves second byte");
  expect(bus.read8(0x01000083u) == 0xaau, "USB CPU FIFO preserves third byte");
  expect(bus.read8(0x01000083u) == 0x00u, "USB CPU FIFO preserves fourth byte");
  expect(bus.read8(0x01000085u) == 0x00u, "USB CPU FIFO read remaining drains to zero");
  expect(bus.read8(0x01000083u) == 0x00u, "USB CPU FIFO empty reads as zero");
}

void test_minimal_serial_status_register_window() {
  c33::Bus bus;

  expect(bus.read8(0x000401e2u) == 0x02u, "Serial Ch.0 status reports idle transmit buffer empty");
  expect(bus.read8(0x000401e7u) == 0x02u, "Serial Ch.1 status reports idle transmit buffer empty");
  expect(bus.read8(0x000401f2u) == 0x02u, "Serial Ch.2 status reports idle transmit buffer empty");
  expect(bus.read8(0x000401f7u) == 0x02u, "Serial Ch.3 status reports idle transmit buffer empty");

  bus.write8(0x000401e0u, 0xa5u);
  expect(bus.read8(0x000401e0u) == 0xa5u, "Serial transmit data register latches the last byte");
  expect(bus.read8(0x000401e1u) == 0x00u, "Serial receive data register is empty without an input source");

  bus.write8(0x000401e2u, 0x00u);
  expect(bus.read8(0x000401e2u) == 0x02u, "Serial status keeps read-only TDBE set and clears writable error bits");
  bus.write8(0x000401e3u, 0xffu);
  expect(bus.read8(0x000401e3u) == 0xffu, "Serial control register stores mode and enable bits");
  bus.write8(0x000401e4u, 0xffu);
  expect(bus.read8(0x000401e4u) == 0x1fu, "Serial IrDA register masks reserved high bits");
  expect(bus.unknown_accesses().empty(), "minimal serial register access is modeled");
}

void test_minimal_hsdma_channel_completes_and_copies() {
  static constexpr std::uint32_t hsdma_ch1 = 0x00048230u;
  static constexpr std::uint32_t vram = c33::Bus::kInternalVramBase;

  c33::Bus bus;
  bus.write8(vram + 0, 0x11u);
  bus.write8(vram + 1, 0x22u);
  bus.write8(vram + 2, 0x33u);
  bus.write8(vram + 3, 0x44u);

  bus.write8(0x00040298u, 0x00u);
  expect(bus.read8(0x00040298u) == 0x00u, "HSDMA Ch.0/1 trigger setup register stores software trigger mode");
  bus.write32(hsdma_ch1 + 0x00, 0x80000004u);
  bus.write32(hsdma_ch1 + 0x04, 0x303c0000u);
  bus.write32(hsdma_ch1 + 0x08, 0x703c0010u);
  bus.write8(hsdma_ch1 + 0x0c, 0x01u);
  expect((bus.read8(hsdma_ch1 + 0x0c) & 0x01u) != 0, "HSDMA enable bit stays armed before trigger");
  bus.write8(0x0004029au, 0x02u);

  expect((bus.read8(hsdma_ch1 + 0x0c) & 0x01u) == 0, "HSDMA enable bit auto-clears after completion");
  expect(bus.read8(0x0004029au) == 0, "HSDMA software trigger register reads as zero");
  expect(bus.read16(hsdma_ch1 + 0x00) == 0, "HSDMA successive transfer count reaches zero");
  expect(bus.read8(vram + 0x10) == 0x11u && bus.read8(vram + 0x11) == 0x22u &&
             bus.read8(vram + 0x12) == 0x33u && bus.read8(vram + 0x13) == 0x44u,
         "HSDMA dual-address successive transfer copies VRAM bytes");
  expect((bus.read8(hsdma_ch1 + 0x0e) & 0x01u) == 0, "HSDMA trigger flag clears when transfer starts");
  bus.write8(0x0004029au, 0x02u);
  expect((bus.read8(hsdma_ch1 + 0x0e) & 0x01u) != 0, "HSDMA software trigger queues when channel is disabled");
  bus.write8(hsdma_ch1 + 0x0e, 0x01u);
  expect((bus.read8(hsdma_ch1 + 0x0e) & 0x01u) == 0, "HSDMA trigger flag clears on write-one");
  expect(bus.unknown_accesses().empty(), "minimal HSDMA register access is modeled");
}

void test_nand_hsdma_enable_runs_boot_transfer_and_ecc() {
  static constexpr std::uint32_t port2 = 0x000402d9u;
  static constexpr std::uint32_t nand = 0x04000000u;
  static constexpr std::uint32_t ecc_reset_ready = 0x00300101u;
  static constexpr std::uint32_t ecc_enable = 0x00300102u;
  static constexpr std::uint32_t hsdma_ch2 = 0x00048240u;
  static constexpr std::uint32_t dest = 0x00001000u;
  static constexpr std::size_t page_data = 2048u;
  static constexpr std::size_t page_spare = 64u;

  std::vector<std::uint8_t> dump(page_data + page_spare, 0xffu);
  for (std::size_t i = 0; i < page_data; ++i) {
    dump[i] = static_cast<std::uint8_t>((i * 37u + 0x21u) & 0xffu);
  }

  const auto setup_read_page0 = [](c33::Bus &bus) {
    bus.write8(port2, 0x10u);
    bus.write8(nand, 0x00u);
    bus.write8(port2, 0x20u);
    for (const auto byte : {0x00u, 0x00u, 0x00u, 0x00u, 0x00u}) {
      bus.write8(nand, static_cast<std::uint8_t>(byte));
    }
    bus.write8(port2, 0x10u);
    bus.write8(nand, 0x30u);
    bus.write8(port2, 0x00u);
  };

  c33::Bus expected_bus;
  expected_bus.set_nand_dump(dump);
  setup_read_page0(expected_bus);
  expected_bus.write8(ecc_reset_ready, 0x01u);
  expected_bus.write8(ecc_enable, 0x01u);
  for (std::size_t i = 0; i < 512u; ++i) {
    (void)expected_bus.read8(nand);
  }
  expected_bus.write8(ecc_enable, 0x00u);

  c33::Bus bus;
  bus.set_nand_dump(std::move(dump));
  setup_read_page0(bus);
  bus.write8(ecc_reset_ready, 0x01u);
  bus.write8(ecc_enable, 0x01u);
  bus.write32(hsdma_ch2 + 0x00u, 0x80000200u);
  bus.write32(hsdma_ch2 + 0x04u, 0x04000000u);
  bus.write32(hsdma_ch2 + 0x08u, 0x70001000u);
  bus.write8(hsdma_ch2 + 0x0cu, 0x01u);

  expect((bus.read8(hsdma_ch2 + 0x0cu) & 0x01u) == 0, "NAND HSDMA boot transfer clears HS2_EN");
  expect(bus.read16(hsdma_ch2 + 0x00u) == 0, "NAND HSDMA boot transfer consumes the 512-byte counter");
  expect((bus.read8(ecc_reset_ready) & 0x01u) != 0, "NAND HSDMA boot transfer accumulates ECC readiness");
  for (std::size_t i = 0; i < 512u; ++i) {
    const auto expected = static_cast<std::uint8_t>((i * 37u + 0x21u) & 0xffu);
    expect(bus.read8(dest + static_cast<std::uint32_t>(i)) == expected, "NAND HSDMA copies data bytes to RAM");
  }
  for (std::uint32_t address = 0x00300104u; address <= 0x00300109u; ++address) {
    expect(bus.read8(address) == expected_bus.read8(address), "NAND HSDMA ECC parity matches CPU read parity");
  }
  expect(bus.unknown_accesses().empty(), "NAND HSDMA boot transfer is fully modeled");
}

void test_minimal_latched_peripheral_register_windows() {
  c33::Bus bus;

  bus.write8(0x000402b0u, 0xa5u);
  bus.write8(0x00048120u, 0x42u);
  bus.write8(0x00300f46u, 0x5au);

  expect(bus.read8(0x000402b0u) == 0xa5u, "peripheral register mirror stores low I/O bytes");
  expect(bus.read8(0x00048120u) == 0x42u, "bus control register mirror stores setup bytes");
  expect(bus.read8(0x00300f46u) == 0x5au, "extended I/O register mirror stores port bytes");
  bus.write8(0x000402d9u, 0x00u);
  expect((bus.read8(0x000402d9u) & 0x40u) != 0, "specific Port 2 ready behavior overrides generic mirror");
  expect(bus.unknown_accesses().empty(), "latched peripheral register windows suppress benign unknowns");
}

void test_minimal_lcdc_register_window() {
  c33::Bus bus;

  expect((bus.read16(0x00380014u) & 0x00c0u) == 0x00c0u, "LCDC status reports idle VRAM/non-display bits");
  bus.write16(0x00380014u, 0xffffu);
  expect((bus.read16(0x00380014u) & 0x00c0u) == 0x00c0u, "LCDC status idle bits survive write-one flag clear");
  bus.write16(0x00380210u, 0x8001u);
  expect(bus.read16(0x00380210u) == 0x8001u, "LCDC screen-start register stores mode/address bits");
  bus.write32(0x0038040cu, 0x003f00fcu);
  expect(bus.read32(0x0038040cu) == 0x003f00fcu, "LCDC LUT region stores words");
  expect(bus.unknown_accesses().empty(), "minimal LCDC register access is modeled");
}

void test_lcdc_frame_interrupt_request() {
  c33::Bus bus;

  bus.write16(0x00380010u, 0x8000u);
  bus.write8(0x000402a2u, 0x30u);
  bus.write8(0x000402a6u, 0x20u);
  bus.advance_peripherals(800000u);

  expect((bus.read16(0x00380014u) & 0x8000u) != 0, "LCDC frame completion sets FRINTF");
  expect((bus.read8(0x000402a9u) & 0x20u) != 0, "LCDC frame completion sets ITC LCDC factor");
  bool found = false;
  for (const auto &request : bus.interrupt_requests()) {
    found = found || (request.index == 73u && request.level == 3u);
  }
  expect(found, "LCDC frame factor requests external interrupt vector 89 at configured priority");
}

void test_idma_software_successive_transfer() {
  c33::Bus bus;
  const auto base = 0x00000100u;
  const auto channel = 2u;
  const auto control = base + channel * 12u;

  bus.write8(0x00000200u, 0x11u);
  bus.write8(0x00000201u, 0x22u);
  bus.write8(0x00000202u, 0x33u);
  bus.write8(0x00000203u, 0x44u);
  bus.write32(control, 4u);
  bus.write32(control + 4u, 0x80000000u | (3u << 28u) | 0x00000200u);
  bus.write32(control + 8u, (1u << 30u) | (3u << 28u) | 0x003c0010u);
  bus.write32(0x00048200u, base);
  bus.write8(0x00048205u, 0x01u);
  bus.write8(0x00048204u, static_cast<std::uint8_t>(0x80u | channel));

  expect(bus.read8(0x003c0010u) == 0x11u && bus.read8(0x003c0011u) == 0x22u &&
             bus.read8(0x003c0012u) == 0x33u && bus.read8(0x003c0013u) == 0x44u,
         "IDMA software successive transfer copies bytes to IVRAM");
  expect((bus.read32(control) & 0x00ffffffu) == 0, "IDMA software transfer counter reaches zero");
  expect((bus.read8(0x00040281u) & 0x10u) != 0, "IDMA software completion can set FIDMA");
  expect(bus.unknown_accesses().empty(), "IDMA software path is modeled");
}

void test_lcdc_frame_idma_channel43_transfer() {
  c33::Bus bus;
  const auto base = 0x00000100u;
  const auto control = base + 43u * 12u;

  bus.write8(0x00000220u, 0xaau);
  bus.write8(0x00000221u, 0x55u);
  bus.write32(control, 2u);
  bus.write32(control + 4u, (3u << 28u) | 0x00000220u);
  bus.write32(control + 8u, (1u << 30u) | (3u << 28u) | 0x003c0020u);
  bus.write32(0x00048200u, base);
  bus.write8(0x00048205u, 0x01u);
  bus.write8(0x000402acu, 0x20u);
  bus.write8(0x000402aeu, 0x20u);
  bus.write16(0x00380010u, 0x8000u);

  bus.advance_peripherals(800000u);

  expect(bus.read8(0x003c0020u) == 0xaau && bus.read8(0x003c0021u) == 0x55u,
         "LCDC frame event invokes IDMA channel 43 into IVRAM");
  expect((bus.read8(0x000402a9u) & 0x20u) == 0, "LCDC IDMA without DINTEN clears the ITC factor");
  expect((bus.read8(0x000402acu) & 0x20u) != 0, "LCDC IDMA request bit remains set without DINTEN");
  expect((bus.read8(0x000402aeu) & 0x20u) == 0, "LCDC IDMA enable bit clears without DINTEN");
  expect(bus.unknown_accesses().empty(), "LCDC-triggered IDMA path is modeled");
}

void test_minimal_bus_arbiter_register_window() {
  c33::Bus bus;

  expect((bus.read16(0x00390002u) & 0x000fu) == 0x000fu, "bus arbiter wait control reset value is visible");
  bus.write16(0x00390000u, 0x0005u);
  bus.write16(0x00390002u, 0x0007u);
  expect(bus.read16(0x00390000u) == 0x0005u, "bus arbiter control register stores enabled/park bits");
  expect(bus.read16(0x00390002u) == 0x0007u, "bus arbiter wait control register stores wait bits");
  expect(bus.unknown_accesses().empty(), "minimal bus arbiter register access is modeled");
}

void test_vs1003_device_dreq_and_mp3_header_state() {
  c33::vs1003::Device device;

  expect(!device.dreq(), "VS1003 reset starts DREQ busy");
  device.advance(16600u);
  expect(device.dreq(), "VS1003 raises DREQ after reset busy clocks");

  device.sci_write(c33::vs1003::Device::kSciVol, 0x2020u);
  expect(!device.dreq(), "VS1003 SCI write briefly lowers DREQ");
  device.advance(2100u);
  expect(device.sci_read(c33::vs1003::Device::kSciVol) == 0x2020u, "VS1003 SCI register write is readable");

  for (const auto value : {0xffu, 0xfbu, 0x90u, 0x64u}) {
    device.sdi_write(static_cast<std::uint8_t>(value));
  }
  expect(device.stream_kind() == c33::vs1003::StreamKind::Mp3, "VS1003 detects an MP3 frame header");
  expect(device.sci_read(c33::vs1003::Device::kSciHdat1) == 0xfffbu, "VS1003 exposes MP3 HDAT1");
  expect(device.sci_read(c33::vs1003::Device::kSciHdat0) == 0x9064u, "VS1003 exposes MP3 HDAT0");
  expect(device.sci_read(c33::vs1003::Device::kSciAudata) != 0u, "VS1003 exposes decoded audio format");
  expect(device.audio_stream_bytes_pending() == 4u, "VS1003 keeps accepted SDI stream bytes for host playback");
  auto head = device.take_audio_stream_bytes(2u);
  expect(head.size() == 2u && head[0] == 0xffu && head[1] == 0xfbu,
         "VS1003 audio stream can be drained in chunks");
  auto tail = device.take_audio_stream_bytes();
  expect(tail.size() == 2u && tail[0] == 0x90u && tail[1] == 0x64u,
         "VS1003 audio stream drains remaining bytes");
}

void test_vs1003_mp3_decode_time_follows_complete_frames() {
  c33::vs1003::Device device;
  device.advance(16600u);

  constexpr std::size_t kFrameBytes = 418u;
  constexpr std::size_t kFrames = 39u;
  for (std::size_t frame = 0; frame < kFrames; ++frame) {
    const std::uint8_t header[] = {0xffu, 0xfau, 0x93u, 0xc0u};
    for (const auto value : header) {
      device.sdi_write(value);
    }
    for (std::size_t index = sizeof(header); index < kFrameBytes; ++index) {
      device.sdi_write(0u);
    }
    device.advance(kFrameBytes * 1152u);
    if (frame == 0) {
      expect(device.sci_read(c33::vs1003::Device::kSciDecodeTime) == 0u,
             "VS1003 keeps sub-second MP3 frame time below one decoded second");
      device.advance(48000000ull * 120u);
      expect(device.sci_read(c33::vs1003::Device::kSciDecodeTime) == 0u,
             "VS1003 MP3 decode time does not run ahead on peripheral wall clocks");
    }
  }

  expect(device.sci_read(c33::vs1003::Device::kSciDecodeTime) == 1u,
         "VS1003 derives MP3 decode time from the 39 complete 128 kbps frames");
  device.advance(48000000ull * 120u);
  expect(device.sci_read(c33::vs1003::Device::kSciDecodeTime) == 1u,
         "VS1003 MP3 decode time stops when no additional complete frames arrive");
}

void test_vs1003_id3_and_mp3_bitrate_metadata() {
  const auto inspect = [](std::uint8_t bitrate_index) {
    c33::vs1003::Device device;
    for (const auto value : {0xffu, 0xfbu, static_cast<unsigned>(bitrate_index << 4u), 0x64u}) {
      device.sdi_write(static_cast<std::uint8_t>(value));
    }
    return device;
  };

  auto low = inspect(1u);
  auto medium = inspect(9u);
  auto high = inspect(14u);
  expect(low.mp3_bitrate_kbps() == 32u && medium.mp3_bitrate_kbps() == 128u &&
             high.mp3_bitrate_kbps() == 320u,
         "VS1003 reports MPEG-1 Layer III bitrate across low, medium, and high-rate streams");
  expect(medium.sample_rate_hz() == 44100u && medium.channel_count() == 2u,
         "VS1003 reports MP3 sample rate and stereo channel count");

  c33::vs1003::Device tagged;
  const std::uint8_t id3_header[] = {'I', 'D', '3', 4u, 0u, 0u, 0u, 0u, 0u, 20u};
  for (const auto value : id3_header) {
    tagged.sdi_write(value);
  }
  for (unsigned index = 0; index < 20u; ++index) {
    tagged.sdi_write(0u);
  }
  for (const auto value : {0xffu, 0xfbu, 0x90u, 0x64u}) {
    tagged.sdi_write(static_cast<std::uint8_t>(value));
  }
  expect(tagged.id3_tag_bytes() == 30u, "VS1003 parses the ID3v2 synchsafe tag length");
  expect(tagged.stream_kind() == c33::vs1003::StreamKind::Mp3 && tagged.mp3_bitrate_kbps() == 128u,
         "VS1003 finds the MP3 frame after an ID3v2 tag");
}

void test_vs1003_sdi_test_commands_are_control_not_audio() {
  c33::vs1003::Device device;

  const std::uint8_t sine_test[] = {0x53u, 0xefu, 0x6eu, 0x7eu, 0x00u, 0x00u, 0x00u, 0x00u};
  for (const auto value : sine_test) {
    device.sdi_write(value);
  }
  expect(device.audio_stream_bytes_pending() == 0u,
         "VS1003 sine command is control-only and is not exposed as host audio when SM_TESTS is clear");
  expect(device.stream_kind() == c33::vs1003::StreamKind::None,
         "VS1003 sine command without SM_TESTS does not start a synthetic stream");

  device.sci_write(c33::vs1003::Device::kSciMode, 0x0820u);
  for (const auto value : sine_test) {
    device.sdi_write(value);
  }
  expect(device.audio_stream_bytes_pending() == 0u, "VS1003 sine test command is not exposed as audio stream");
  expect(device.stream_kind() == c33::vs1003::StreamKind::None, "VS1003 sine test is modeled as control state only");

  const std::uint8_t exit_test[] = {0x45u, 0x78u, 0x69u, 0x74u, 0x00u, 0x00u, 0x00u, 0x00u};
  for (const auto value : exit_test) {
    device.sdi_write(value);
  }
  expect(device.audio_stream_bytes_pending() == 0u, "VS1003 sine test exit command is not exposed as audio stream");

  const std::uint8_t memory_test[] = {0x4du, 0xeau, 0x6du, 0x54u, 0x00u, 0x00u, 0x00u, 0x00u};
  for (const auto value : memory_test) {
    device.sdi_write(value);
  }
  expect(device.audio_stream_bytes_pending() == 0u, "VS1003 memory test command is not exposed as audio stream");
  expect(device.sci_read(c33::vs1003::Device::kSciHdat0) == 0x807fu,
         "VS1003 memory test reports an all-ok functional result");

  const std::uint8_t sci_test[] = {0x53u, 0x70u, 0xeeu, c33::vs1003::Device::kSciMode,
                                   0x00u, 0x00u, 0x00u, 0x00u};
  for (const auto value : sci_test) {
    device.sdi_write(value);
  }
  expect(device.audio_stream_bytes_pending() == 0u, "VS1003 SCI test command is not exposed as audio stream");
  expect(device.sci_read(c33::vs1003::Device::kSciHdat0) == 0x0820u,
         "VS1003 SCI test copies selected register into HDAT0");

  for (const auto value : {0xffu, 0xfbu, 0x90u, 0x64u}) {
    device.sdi_write(static_cast<std::uint8_t>(value));
  }
  expect(device.audio_stream_bytes_pending() == 4u, "VS1003 standard stream still reaches host playback buffer");
  expect(device.stream_kind() == c33::vs1003::StreamKind::Mp3, "VS1003 standard MP3 detection remains active");
}

void test_vs1003_wav_header_state_stream_end_and_flow_control() {
  c33::vs1003::Device device;
  device.advance(16600u);

  const std::uint8_t wav_header[] = {
      'R', 'I', 'F', 'F', 0x00u, 0x00u, 0x00u, 0x00u, 'W', 'A', 'V', 'E',
      'f', 'm', 't', ' ', 0x10u, 0x00u, 0x00u, 0x00u, 0x01u, 0x00u, 0x01u, 0x00u,
      0x40u, 0x1fu, 0x00u, 0x00u, 0x80u, 0x3eu, 0x00u, 0x00u, 0x02u, 0x00u,
      0x10u, 0x00u, 'd', 'a', 't', 'a', 0x00u, 0x00u, 0x00u, 0x00u,
  };
  for (const auto value : wav_header) {
    device.sdi_write(value);
  }

  expect(device.stream_kind() == c33::vs1003::StreamKind::Wav, "VS1003 detects a PCM WAV stream");
  expect(device.sci_read(c33::vs1003::Device::kSciHdat1) == 0x7665u &&
             device.sci_read(c33::vs1003::Device::kSciHdat0) == 0x7761u,
         "VS1003 exposes WAV identity through HDAT1 and HDAT0");
  expect(device.sci_read(c33::vs1003::Device::kSciAudata) == 8000u,
         "VS1003 exposes an 8 kHz mono WAV format through AUDATA");

  const auto generation_before_end = device.audio_stream_generation();
  device.sci_write(c33::vs1003::Device::kSciMode, 0x0808u);
  expect(device.stream_kind() == c33::vs1003::StreamKind::None,
         "VS1003 SM_OUTOFWAV ends the active WAV stream");
  expect(device.audio_stream_bytes_pending() == 0u &&
             device.audio_stream_generation() > generation_before_end,
         "VS1003 stream end clears host audio and advances its generation");

  const auto accepted_before_reset = device.sdi_bytes_accepted_total();
  expect(accepted_before_reset == sizeof(wav_header),
         "VS1003 lifetime accepted-byte counter includes the WAV header");
  device.reset();
  expect(device.sdi_bytes_accepted() == 0u &&
             device.sdi_bytes_accepted_total() == accepted_before_reset,
         "VS1003 reset clears generation counters without hiding lifetime flow-control history");
  device.advance(16600u);
  for (std::size_t index = 0; index < 2017u; ++index) {
    device.sdi_write(0x55u);
  }
  expect(!device.dreq(), "VS1003 lowers DREQ when fewer than 32 FIFO bytes remain free");
  expect(device.sdi_bytes_dropped() == 0u, "VS1003 accepts data up to its DREQ flow-control threshold");
  expect(device.sdi_bytes_accepted_total() == accepted_before_reset + 2017u &&
             device.sdi_bytes_dropped_total() == 0u,
         "VS1003 lifetime counters retain accepted bytes and zero drops across decoder resets");
  device.advance(1152u);
  expect(device.dreq(), "VS1003 raises DREQ after draining enough FIFO space for 32 bytes");
}

void test_vs1003_wram_and_additional_stream_identification() {
  c33::vs1003::Device device;
  device.advance(16600u);

  device.sci_write(c33::vs1003::Device::kSciWramAddr, 0x1234u);
  device.sci_write(c33::vs1003::Device::kSciWram, 0xbeefu);
  device.sci_write(c33::vs1003::Device::kSciWramAddr, 0x1234u);
  expect(device.sci_read(c33::vs1003::Device::kSciWram) == 0xbeefu,
         "VS1003 exposes WRAM writes through the addressed SCI window");

  device.reset();
  const std::uint8_t midi_header[] = {'M', 'T', 'h', 'd'};
  for (const auto value : midi_header) {
    device.sdi_write(value);
  }
  expect(device.stream_kind() == c33::vs1003::StreamKind::Midi,
         "VS1003 identifies a standard MIDI header");

  device.reset();
  const std::uint8_t asf_header[] = {
      0x30u, 0x26u, 0xb2u, 0x75u, 0x8eu, 0x66u, 0xcfu, 0x11u,
      0xa6u, 0xd9u, 0x00u, 0xaau, 0x00u, 0x62u, 0xceu, 0x6cu,
  };
  for (const auto value : asf_header) {
    device.sdi_write(value);
  }
  expect(device.stream_kind() == c33::vs1003::StreamKind::Wma,
         "VS1003 identifies a WMA ASF header");
}

std::uint16_t bus_vs1003_sci_read(c33::Bus &bus, std::uint8_t index) {
  bus.write8(0x00300020u, 0x00u);
  bus.write8(0x003a0002u, 0x03u);
  bus.write8(0x003a0002u, index);
  bus.write8(0x003a0002u, 0x00u);
  const auto high = bus.read8(0x003a0000u);
  bus.write8(0x003a0002u, 0x00u);
  const auto low = bus.read8(0x003a0000u);
  bus.write8(0x00300020u, 0x02u);
  return static_cast<std::uint16_t>((static_cast<std::uint16_t>(high) << 8u) | low);
}

void bus_vs1003_sci_write(c33::Bus &bus, std::uint8_t index, std::uint16_t value) {
  bus.write8(0x00300020u, 0x00u);
  bus.write8(0x003a0002u, 0x02u);
  bus.write8(0x003a0002u, index);
  bus.write8(0x003a0002u, static_cast<std::uint8_t>((value >> 8u) & 0xffu));
  bus.write8(0x003a0002u, static_cast<std::uint8_t>(value & 0xffu));
  bus.write8(0x00300020u, 0x02u);
}

void test_9288t_mp3_duration_field_uses_parsed_frames() {
  c33::Bus bus;
  bus.set_sdram_size(16u * 1024u * 1024u);
  constexpr std::uint32_t kDurationField = 0x02290000u;
  bus.set_current_pc(0x0214471au);
  bus.write32(kDurationField, 0x7fffffffu);
  expect(bus.read32(kDurationField) == 0u,
         "9288T MP3 duration sentinel is hidden until decoder frames provide a duration");

  bus.set_current_pc(0x02141d30u);
  bus.advance_peripherals(16600u);
  bus.write8(0x00300020u, 0x02u);
  constexpr std::size_t kFrameBytes = 418u;
  for (std::size_t frame = 0; frame < 39u; ++frame) {
    const std::uint8_t header[] = {0xffu, 0xfau, 0x93u, 0xc0u};
    for (const auto value : header) {
      bus.write8(0x003a0002u, value);
    }
    for (std::size_t index = sizeof(header); index < kFrameBytes; ++index) {
      bus.write8(0x003a0002u, 0u);
    }
    bus.advance_peripherals(kFrameBytes * 1152u);
  }

  const auto duration_ms = bus.read32(kDurationField);
  expect(duration_ms >= 1000u && duration_ms < 1050u,
         "9288T MP3 total-duration field receives parsed frame milliseconds");
  bus.advance_peripherals(48000000ull * 120u);
  expect(bus.read32(kDurationField) == duration_ms,
         "9288T MP3 total duration stops changing when no more frames arrive");
}

void test_9288t_dictionary_copy_terminator_preserves_saved_return() {
  const char *mode_value = std::getenv("C33_PREVIEW_MODE");
  const char *profile_value = std::getenv("DREAM9288T_DEVICE_PROFILE");
  const std::string saved_mode = mode_value == nullptr ? std::string{} : mode_value;
  const std::string saved_profile = profile_value == nullptr ? std::string{} : profile_value;
  const bool had_mode = mode_value != nullptr;
  const bool had_profile = profile_value != nullptr;
  set_test_environment("C33_PREVIEW_MODE", "interactive");
  set_test_environment("DREAM9288T_DEVICE_PROFILE", "9288T");
  c33::Bus bus;
  set_test_environment("C33_PREVIEW_MODE", had_mode ? saved_mode.c_str() : nullptr);
  set_test_environment("DREAM9288T_DEVICE_PROFILE", had_profile ? saved_profile.c_str() : nullptr);

  bus.set_sdram_size(16u * 1024u * 1024u);
  constexpr std::uint32_t kRomHelperSp = c33::Bus::kExternalSdramBase + 0x1000u;
  constexpr std::uint32_t kGuardStart = kRomHelperSp + 0xb0u;
  constexpr std::uint32_t kSavedReturn = 0x0215a750u;
  bus.set_current_sp(kRomHelperSp);
  bus.write8(kGuardStart - 1u, 0x5au);
  bus.write32(kGuardStart, kSavedReturn);

  bus.set_current_pc(0x0000087cu);
  bus.write8(kGuardStart + 3u, 0x00u);
  expect(bus.read32(kGuardStart) == kSavedReturn,
         "9288T dictionary copy terminator cannot clear the saved SDRAM return address");
  expect(bus.read8(kGuardStart - 1u) == 0u,
         "9288T dictionary copy guard terminates the bounded local string");

  bus.set_current_pc(0x00000900u);
  bus.write8(kGuardStart + 3u, 0x00u);
  expect(bus.read32(kGuardStart) == 0x0015a750u,
         "9288T stack guard remains scoped to the identified low-RAM copy helper");
}

void test_vs1003_bus_bridge_sci_sdi_and_dreq() {
  c33::Bus bus;

  expect((bus.read8(0x00300022u) & 0x01u) == 0u, "VS1003 DREQ starts low through P51 bit0");
  bus.advance_peripherals(16600u);
  expect((bus.read8(0x00300022u) & 0x01u) != 0u,
         "VS1003 DREQ drives P51 bit0 high after reset initialization");

  bus_vs1003_sci_write(bus, c33::vs1003::Device::kSciVol, 0x3030u);
  expect((bus.read8(0x00300022u) & 0x01u) == 0u,
         "VS1003 SCI writes drive DREQ low through P51 bit0 while busy");
  bus.advance_peripherals(2100u);
  expect((bus.read8(0x00300022u) & 0x01u) != 0u,
         "VS1003 DREQ returns high through P51 bit0 after the SCI busy period");
  expect(bus_vs1003_sci_read(bus, c33::vs1003::Device::kSciVol) == 0x3030u,
         "VS1003 bus bridge writes and reads SCI registers");

  bus.write8(0x00300020u, 0x02u);
  for (const auto value : {0xffu, 0xfbu, 0x90u, 0x64u}) {
    bus.write8(0x003a0002u, static_cast<std::uint8_t>(value));
  }
  expect(bus_vs1003_sci_read(bus, c33::vs1003::Device::kSciHdat1) == 0xfffbu,
         "VS1003 bus bridge feeds SDI bytes into MP3 header detection");
  expect(bus_vs1003_sci_read(bus, c33::vs1003::Device::kSciHdat0) == 0x9064u,
         "VS1003 bus bridge exposes MP3 header details through SCI");
  expect(bus.vs1003_audio_stream_bytes_pending() == 4u,
         "VS1003 bus bridge preserves accepted SDI stream bytes for host playback");
  const auto stream = bus.take_vs1003_audio_stream_bytes();
  expect(stream.size() == 4u && stream[0] == 0xffu && stream[1] == 0xfbu &&
             stream[2] == 0x90u && stream[3] == 0x64u,
         "VS1003 bus bridge drains standard stream bytes for host playback");

  for (std::size_t index = 0; index < 4096u; ++index) {
    bus.write8(0x003a0002u, static_cast<std::uint8_t>(index));
  }
  expect(bus.vs1003_sdi_bytes_dropped() == 0u,
         "VS1003 SPI wire timing prevents zero-time SDI bursts from overflowing its FIFO");
  expect(bus.vs1003_sdi_bytes_accepted() == 4100u &&
             bus.vs1003_audio_stream_bytes_pending() == 4096u,
         "VS1003 bus bridge preserves a stream larger than the physical FIFO end to end");
}

void test_basic_disasm_labels_traceable_opcodes() {
  expect(c33::disassemble_basic(class3(0b1011, 1, 1)) == "ld.w %r1,0x1", "disasm names ld.w imm6");
  expect(c33::disassemble_basic(class1(0b11100, 2, 1)) == "ld.w [%r1],%r2", "disasm names register store");
  expect(c33::disassemble_basic(class0_00(0b00001)) == "slp", "disasm names slp");
  expect(c33::disassemble_basic(class0_00(0b10000)) == "brk", "disasm names brk");
  expect(c33::disassemble_basic(class0_00(0b10001)) == "retd", "disasm names retd");
  expect(c33::disassemble_basic(class0_00(0b10010, 3)) == "int 3", "disasm names software exception");
  expect(c33::disassemble_basic(class0_00(0b10011)) == "reti", "disasm names reti");
  expect(c33::disassemble_basic(class0_01(0b00000, 2)) == "push %r2", "disasm names single push");
  expect(c33::disassemble_basic(class0_01(0b00001, 3)) == "pop %r3", "disasm names single pop");
  expect(c33::disassemble_basic(class0_01(0b00010, 0)) == "pushs %psr", "disasm names special push");
  expect(c33::disassemble_basic(class0_01(0b00011, 0)) == "pops %psr", "disasm names special pop");
  expect(c33::disassemble_basic(class0_01(0b00010, 4)) == "pushs %lco", "disasm names advanced special push");
  expect(c33::disassemble_basic(class0_01(0b00011, 14)) == "pops %ssp", "disasm names advanced special pop");
  expect(c33::disassemble_basic(class0_01(0b00100, 1)) == "mac.w %r1", "disasm names mac.w");
  expect(c33::disassemble_basic(class0_01(0b00101, 1)) == "mac.hw %r1", "disasm names mac.hw");
  expect(c33::disassemble_basic(class0_01(0b00110)) == "macclr", "disasm names macclr");
  expect(c33::disassemble_basic(class0_01(0b00110, 7)) == "macclr", "disasm names macclr alias");
  expect(c33::disassemble_basic(class0_01(0b00111)) == "ld.cf", "disasm names ld.cf");
  expect(c33::disassemble_basic(class0_01(0b00111, 7)) == "ld.cf", "disasm names ld.cf alias");
  expect(c33::disassemble_basic(class0_01(0b01000, 2)) == "divu.w %r2", "disasm names divu.w");
  expect(c33::disassemble_basic(class0_01(0b01001, 2)) == "div.w %r2", "disasm names div.w");
  expect(c33::disassemble_basic(class0_01(0b01010, 2)) == "repeat %r2", "disasm names repeat rc");
  expect(c33::disassemble_basic(class0_01(0b01011, 2)) == "repeat 0x2", "disasm names repeat imm4");
  expect(c33::disassemble_basic(class0_00(0b01011, 2)) == "jpr %r2", "disasm names jpr register-relative");
  expect(c33::disassemble_basic(class0_00(0b01111, 2)) == "jpr.d %r2", "disasm names delayed jpr register-relative");
  expect(c33::disassemble_basic(class0_00(0b11010, 1)) == "jp %r1", "disasm names jp register");
  expect(c33::disassemble_basic(class0_00(0b11011)) == "retm", "disasm names retm");
  expect(c33::disassemble_basic(class0_00(0b11011, 7)) == "retm", "disasm names retm alias");
  expect(c33::disassemble_basic(class0_00(0b11100, 1)) == "call.d %r1", "disasm names delayed register call");
  expect(c33::disassemble_basic(class0_00(0b11101, 0)) == "ret.d", "disasm names delayed ret");
  expect(c33::disassemble_basic(class0_00(0b11110, 1)) == "jp.d %r1", "disasm names delayed register jp");
  expect(c33::disassemble_basic(class0_01(0b01101, 2)) == "add %r2,%dp", "disasm names add rd,dp");
  expect(c33::disassemble_basic(adv_ext_reg(3)) == "ext %r3", "disasm names ADV register ext");
  expect(c33::disassemble_basic(adv_ext_shift(0x08, 1)) == "ext srl,0x1", "disasm names ADV shift ext");
  expect(c33::disassemble_basic(adv_ext_reg_shift(3, 0x0c, 2)) == "ext %r3,sll,0x2",
         "disasm names ADV register shift ext");
  expect(c33::disassemble_basic(adv_ext_cond(0b1100)) == "ext eq", "disasm names ADV conditional ext");
  expect(c33::disassemble_basic(0x3f11u) == "ext %r1", "disasm names ADV register ext alias");
  expect(c33::disassemble_basic(0x3b12u) == "ext sll,0x3", "disasm names ADV shift ext alias");
  expect(c33::disassemble_basic(0x3bf7u) == "ext ne", "disasm names ADV conditional ext alias");
  expect(c33::disassemble_basic(0x3b00u) == "xor %r15,%r15", "disasm names xor alias");
  expect(c33::disassemble_basic(class1(0b10011, 1, 0)) == "rr %r1,0x10",
         "disasm names class 1 extended rr immediate");
  expect(c33::disassemble_basic(class1(0b10111, 1, 0)) == "rl %r1,0x10",
         "disasm names class 1 extended rl immediate");
  expect(c33::disassemble_basic(class0_jump_d(0b01100, 6)) == "jreq.d 0x6", "disasm names delayed relative branch");
  expect(c33::disassemble_basic(class4(0b01010, 3, 2)) == "scan0 %r3,%r2", "disasm names scan register form");
  expect(c33::disassemble_basic(class4(0b11010, 3, 2)) == "swaph %r3,%r2", "disasm names swaph");
  expect(c33::disassemble_basic(class4(0b11110, 3, 2)) == "sat.b %r3,%r2", "disasm names sat.b");
  expect(c33::disassemble_basic(class4(0b11111, 3, 2)) == "sat.ub %r3,%r2", "disasm names sat.ub");
  expect(c33::disassemble_basic(class4(0b01111, 0, 2)) == "div0u %r2", "disasm names division setup form");
  expect(c33::disassemble_basic(psrset(4)) == "psrset 4", "disasm names psrset");
  expect(c33::disassemble_basic(0xbf64u) == "psrset 4", "disasm names psrset alias");
  expect(c33::disassemble_basic(psrclr(4)) == "psrclr 4", "disasm names psrclr");
  expect(c33::disassemble_basic(0xbfa4u) == "psrclr 4", "disasm names psrclr alias");
  expect(c33::disassemble_basic(class5(0b00000, 1, 2)) == "ld.w %sp,%r2", "disasm names special write");
  expect(c33::disassemble_basic(class5(0b00000, 8, 2)) == "ld.w %ttbr,%r2", "disasm names TTBR special write");
  expect(c33::disassemble_basic(class5(0b00000, 4, 2)) == "ld.w %lco,%r2",
         "disasm names advanced special write");
  expect(c33::disassemble_basic(class5(0b00100, 2, 14)) == "ld.w %r2,%ssp",
         "disasm names advanced special read");
  expect(c33::disassemble_basic(class5(0b10110, 3, 2)) == "sat.h %r3,%r2", "disasm names sat.h");
  expect(c33::disassemble_basic(class5(0b10111, 3, 2)) == "sat.uh %r3,%r2", "disasm names sat.uh");
  expect(c33::disassemble_basic(class5(0b11101, 3, 2)) == "sat.w %r3,%r2", "disasm names sat.w");
  expect(c33::disassemble_basic(class5(0b11110, 3, 2)) == "sat.uw %r3,%r2", "disasm names sat.uw");
  expect(c33::disassemble_basic(class5(0b01000, 1, 1)) == "btst [%r1],1", "disasm names bit test");
  expect(c33::disassemble_basic(class5(0b10001, 2, 3)) == "ld.c %r2,0x3", "disasm names coprocessor load");
  expect(c33::disassemble_basic(class5(0b10101, 2, 3)) == "ld.c 0x3,%r2", "disasm names coprocessor store");
  expect(c33::disassemble_basic(class5(0b11111, 10, 2)) == "do.c 0x2a", "disasm names coprocessor command");
  expect(c33::disassemble_basic(class5(0b11001, 2, 3)) == "loop %r2,%r3", "disasm names loop");
  expect(c33::disassemble_basic(class5(0b11010, 2, 3)) == "loop %r2,0x3", "disasm names register-count immediate loop");
  expect(c33::disassemble_basic(class5(0b11011, 2, 3)) == "loop 0x2,0x3", "disasm names immediate-count immediate loop");
  expect(c33::disassemble_basic(class5(0b00010, 1, 2)) == "mlt.h %r1,%r2", "disasm names multiply");
  expect(c33::disassemble_basic(class5(0b10010, 0, 1)) == "mac %r1", "disasm names mac");
  expect(c33::disassemble_basic(class7(0b100, 2, 3)) == "ld.w %r2,[%dp+0xc]",
         "disasm names DP-relative word load");
  expect(c33::disassemble_basic(class7(0b111, 2, 3)) == "ld.w [%dp+0xc],%r2",
         "disasm names DP-relative word store");
}

void test_x64_baseline_jit_matches_interpreter() {
  c33::Bus interpreter_bus;
  c33::Bus block_bus;
  const std::vector<std::uint16_t> block_ops = {
      class3(0b1011, 1, 0x3f),
      class3(0b1000, 1, 0x01),
      class3(0b1001, 2, 0x03),
      class3(0b1010, 2, 0x3f),
      class1(0b00010, 3, 2),
      class1(0b00110, 3, 1),
      class1(0b01010, 3, 2),
      class3(0b1100, 2, 0x1f),
      class3(0b1101, 3, 0x08),
      class1(0b01110, 4, 3),
      class0_jump(0b01111, 8),
  };
  auto interpreter = cpu_for(rom_with_words(block_ops), interpreter_bus);
  auto block_jit = cpu_for(rom_with_words(block_ops), block_bus);
  block_jit.set_jit_enabled(true);
  interpreter.state().r[2] = block_jit.state().r[2] = 0x800000ffu;
  const auto entry = interpreter.state().pc;
  for (int iteration = 0; iteration < 24; ++iteration) {
    interpreter.state().pc = entry;
    block_jit.state().pc = entry;
    for (std::size_t index = 0; index < block_ops.size(); ++index) {
      expect(interpreter.step().ok, "block JIT interpreter oracle executes");
    }
    const auto executed = block_jit.run_jit_block(static_cast<std::uint32_t>(block_ops.size()));
    if (executed == 0) {
      for (std::size_t index = 0; index < block_ops.size(); ++index) {
        expect(block_jit.step().ok, "block JIT warmup fallback executes");
      }
    } else {
      expect(executed == block_ops.size(), "block JIT executes the complete pure block");
    }
  }
  expect(block_jit.state().r == interpreter.state().r, "block JIT registers match interpreter");
  expect(block_jit.state().psr.value() == interpreter.state().psr.value(),
         "block JIT PSR matches interpreter");
  expect(block_jit.state().cycles == interpreter.state().cycles, "block JIT cycles match interpreter");
  if (block_jit.jit_supported()) {
    expect(block_jit.jit_stats().block_compile_count >= 1, "block JIT compiles a native basic block");
    expect(block_jit.jit_stats().block_runs >= 1, "block JIT runs a native basic block");
    expect(block_jit.jit_stats().block_instructions >= block_ops.size(),
           "block JIT counts native block instructions");
  }
}

void test_x64_baseline_jit_conditional_branch_matches_interpreter() {
  const auto run_case = [](std::uint8_t compare_value, const char *label) {
    c33::Bus interpreter_bus;
    c33::Bus block_bus;
    const std::vector<std::uint16_t> block_ops = {
        class0_00(0b00000),
        class3(0b1011, 1, 7),
        class3(0b1010, 1, compare_value),
        class0_jump(0b01100, 6),
    };
    auto interpreter = cpu_for(rom_with_words(block_ops), interpreter_bus);
    auto block_jit = cpu_for(rom_with_words(block_ops), block_bus);
    block_jit.set_jit_enabled(true);
    const auto entry = interpreter.state().pc;
    for (int iteration = 0; iteration < 16; ++iteration) {
      interpreter.state().pc = entry;
      block_jit.state().pc = entry;
      for (std::size_t index = 0; index < block_ops.size(); ++index) {
        expect(interpreter.step().ok, std::string(label) + " interpreter executes");
      }
      const auto executed = block_jit.run_jit_block(static_cast<std::uint32_t>(block_ops.size()));
      if (executed == 0u) {
        for (std::size_t index = 0; index < block_ops.size(); ++index) {
          expect(block_jit.step().ok, std::string(label) + " JIT warmup executes");
        }
      }
    }
    expect(block_jit.state().pc == interpreter.state().pc,
           std::string(label) + " native branch PC matches interpreter");
    expect(block_jit.state().psr.value() == interpreter.state().psr.value(),
           std::string(label) + " native branch flags match interpreter");
    expect(block_jit.state().cycles == interpreter.state().cycles,
           std::string(label) + " native branch cycles match interpreter");
    if (block_jit.jit_supported()) {
      expect(block_jit.jit_stats().block_runs >= 1u,
             std::string(label) + " executes a native branch block");
    }
  };

  run_case(7u, "taken conditional branch");
  run_case(6u, "fallthrough conditional branch");
}

void test_x64_baseline_jit_memory_loads_match_interpreter() {
  c33::Bus interpreter_bus;
  c33::Bus block_bus;
  const std::vector<std::uint16_t> block_ops = {
      class1(0b10000, 2, 3),
      class1(0b01100, 4, 5),
      class1(0b00000, 6, 7),
      class1(0b00001, 8, 9),
      class2(0b0100, 10, 2),
      class0_jump(0b01111, 8),
  };
  auto interpreter = cpu_for(rom_with_words(block_ops), interpreter_bus);
  auto block_jit = cpu_for(rom_with_words(block_ops), block_bus);
  block_jit.set_jit_enabled(true);

  const auto seed_memory = [](c33::Bus &bus) {
    bus.write32(0x100u, 0x89abcdefu);
    bus.write16(0x120u, 0x8001u);
    bus.write8(0x130u, 0x80u);
    bus.write8(0x140u, 0x81u);
    bus.write32(0x208u, 0x10203040u);
  };
  seed_memory(interpreter_bus);
  seed_memory(block_bus);
  const auto entry = interpreter.state().pc;
  for (int iteration = 0; iteration < 16; ++iteration) {
    const auto seed_registers = [entry](c33::Cpu &cpu) {
      cpu.state().pc = entry;
      cpu.state().r[3] = 0x100u;
      cpu.state().r[5] = 0x120u;
      cpu.state().r[7] = 0x130u;
      cpu.state().r[9] = 0x140u;
      cpu.state().sp = 0x200u;
    };
    seed_registers(interpreter);
    seed_registers(block_jit);
    for (std::size_t index = 0; index < block_ops.size(); ++index) {
      expect(interpreter.step().ok, "memory JIT interpreter oracle executes");
    }
    const auto executed = block_jit.run_jit_block(static_cast<std::uint32_t>(block_ops.size()));
    if (executed == 0u) {
      for (std::size_t index = 0; index < block_ops.size(); ++index) {
        expect(block_jit.step().ok, "memory JIT warmup fallback executes");
      }
    }
  }

  expect(block_jit.state().r == interpreter.state().r, "memory JIT registers match interpreter");
  expect(block_jit.state().psr.value() == interpreter.state().psr.value(),
         "memory JIT PSR matches interpreter");
  expect(block_jit.state().cycles == interpreter.state().cycles,
         "memory JIT cycles match interpreter");
  expect(block_jit.state().r[4] == 0x8001u, "memory JIT zero-extends halfword loads");
  expect(block_jit.state().r[6] == 0xffffff80u && block_jit.state().r[8] == 0xffffff81u,
         "memory JIT sign-extends byte loads");
  expect(block_jit.state().r[9] == 0x141u, "memory JIT applies postincrement after loading");
  if (block_jit.jit_supported()) {
    expect(block_jit.jit_stats().block_runs >= 1u, "memory JIT executes a native block");
    block_jit.state().pc = entry;
    block_jit.state().r[3] = 0x101u;
    const auto cycles_before = block_jit.state().cycles;
    expect(block_jit.run_jit_block(static_cast<std::uint32_t>(block_ops.size())) == 0u,
           "memory JIT exits before a dynamically misaligned word load");
    expect(block_jit.state().pc == entry && block_jit.state().cycles == cycles_before,
           "memory JIT misalignment bailout leaves the faulting instruction to the interpreter");
  }
}

void test_jit_code_page_generation_tracks_watched_writes() {
  c33::Bus bus;
  bus.set_sdram_size(0x3000u);
  const auto first = c33::Bus::kExternalSdramBase + 0x100u;
  const auto second_page = c33::Bus::kExternalSdramBase + 0x1100u;
  expect(bus.executable_page_generation(first) == 0u, "unwritten code page starts at generation zero");
  bus.write8(first, 0x11u);
  expect(bus.executable_page_generation(first) == 0u, "unwatched data write does not tax JIT generations");
  bus.watch_executable_page(first);
  bus.write32(first, 0x12345678u);
  expect(bus.executable_page_generation(first) == 1u, "watched code page write increments generation");
  expect(bus.executable_page_generation(second_page) == 0u, "other code page generation remains stable");
}

} // namespace

int main() {
  test_reset_pc_from_vector();
  test_nop_alias_from_boot_stream();
  test_slp_and_halt_stop_execution();
  test_ld_w_sign6();
  test_ext_ld_w_sign6();
  test_add_sub_cmp_flags();
  test_add_sub_immediates_are_unsigned();
  test_register_alu();
  test_register_memory_load_store();
  test_adv_ext_memory_load_store();
  test_postincrement_load();
  test_sp_relative_load_store();
  test_shift_and_conversion_forms();
  test_shifts_preserve_non_nz_flags();
  test_scan_swap_mirror_forms();
  test_swaph_and_psr_bit_forms();
  test_saturation_forms();
  test_word_saturation_uses_flags();
  test_special_register_moves();
  test_advanced_special_register_latches();
  test_bit_operations();
  test_adc_sbc_forms();
  test_multiply_forms();
  test_dp_special_register();
  test_coprocessor_forms();
  test_repeat_and_loop_forms();
  test_adv_ext_prefix_forms();
  test_add_dp_forms();
  test_dp_relative_adv_load_store_forms();
  test_mac1_forms();
  test_mac_form();
  test_adv_mac_w_and_mac_hw_forms();
  test_unsigned_division_steps();
  test_adv_word_division_forms();
  test_division_by_zero_vectors_to_trap();
  test_address_error_vectors_to_trap_on_unaligned_word_load();
  test_int_and_reti_trap_roundtrip();
  test_brk_vectors_to_debug_trap();
  test_retd_restores_debug_stack_slots();
  test_external_interrupt_priority_and_reti_roundtrip();
  test_retm_restores_interrupt_stack_frame();
  test_external_interrupt_waits_for_ie_and_higher_priority();
  test_external_interrupt_selects_lowest_vector_when_levels_tie();
  test_interrupt_flags_and_timer16_request();
  test_os_tick_timer5_compare_b_request();
  test_timer16_compare_b_wrap_suppresses_later_compare_a();
  test_gui_timer2_compare_b_request();
  test_sleep_wakeup_does_not_advance_internal_timers();
  test_clock_timer_calendar_registers_advance_from_firmware_seed();
  test_clock_timer_alarm_interrupt_wakes_sleeping_cpu();
  test_timer_interrupt_wakes_halted_cpu();
  test_key_input_transition_interrupt_request();
  test_key_matrix_input_interrupt_request_is_immediate();
  test_key_matrix_interrupt_comparator_samples_without_cpu_port_read();
  test_sleep_wakeup_reasserts_held_key_level();
  test_key_matrix_scan_row_drives_active_low_columns();
  test_key_matrix_p0_high_column_4_raises_port_input_interrupt();
  test_key_matrix_p0_high_column_6_raises_port_input_interrupt();
  test_key_matrix_any_key_drives_k6_wake_low();
  test_input_ports_read_external_high_when_configured_as_inputs();
  test_itc_enable_registers_mask_reserved_bits();
  test_ad_converter_software_conversion_sets_flags_and_result();
  test_key_input_interrupt_wakes_halted_cpu();
  test_memory_mapped_ttbr_register_vectors_interrupts();
  test_jp_register();
  test_jpr_register_relative();
  test_call_and_ret();
  test_conditional_relative_branch();
  test_cmp_jrlt_copy_loop_exits_on_equal_addresses();
  test_conditional_branch_condition_matrix();
  test_extended_cmp_jrle_falls_through_for_greater_value();
  test_extended_cmp_jrle_branches_for_smaller_value();
  test_register_move_delay_slot_preserves_cmp_flags_for_following_branch();
  test_delayed_conditional_branch_taken_executes_slot();
  test_delayed_conditional_branch_not_taken_executes_slot();
  test_delayed_relative_call_returns_after_slot();
  test_pushn_popn_roundtrip();
  test_class0_low_kind_aliases();
  test_single_push_pop_special_and_macclr();
  test_bus_boundary_does_not_wrap();
  test_unknown_access_log_limit();
  test_minimal_nand_large_page_protocol();
  test_nand_internal_copyback_copies_page_cache();
  test_nand_dirty_ranges_cover_program_copyback_and_erase();
  test_nand_ecc_generator_8bit_512_byte_mode();
  test_minimal_sdram_initial_register();
  test_area0_internal_ram_mirror();
  test_external_sdram_region();
  test_minimal_usb_dma_register_window();
  test_usb_cpu_join_fifo_window();
  test_minimal_serial_status_register_window();
  test_minimal_hsdma_channel_completes_and_copies();
  test_nand_hsdma_enable_runs_boot_transfer_and_ecc();
  test_minimal_latched_peripheral_register_windows();
  test_minimal_lcdc_register_window();
  test_lcdc_frame_interrupt_request();
  test_idma_software_successive_transfer();
  test_lcdc_frame_idma_channel43_transfer();
  test_minimal_bus_arbiter_register_window();
  test_vs1003_device_dreq_and_mp3_header_state();
  test_vs1003_mp3_decode_time_follows_complete_frames();
  test_vs1003_id3_and_mp3_bitrate_metadata();
  test_vs1003_sdi_test_commands_are_control_not_audio();
  test_vs1003_wav_header_state_stream_end_and_flow_control();
  test_vs1003_wram_and_additional_stream_identification();
  test_vs1003_bus_bridge_sci_sdi_and_dreq();
  test_9288t_mp3_duration_field_uses_parsed_frames();
  test_9288t_dictionary_copy_terminator_preserves_saved_return();
  test_x64_baseline_jit_matches_interpreter();
  test_x64_baseline_jit_conditional_branch_matches_interpreter();
  test_x64_baseline_jit_memory_loads_match_interpreter();
  test_jit_code_page_generation_tracks_watched_writes();
  test_basic_disasm_labels_traceable_opcodes();
  std::cout << "PASS\n";
  return 0;
}
