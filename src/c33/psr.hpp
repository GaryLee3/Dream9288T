#pragma once

#include <cstdint>

namespace c33 {

class Psr {
public:
  static constexpr std::uint32_t kN = 1u << 0;
  static constexpr std::uint32_t kZ = 1u << 1;
  static constexpr std::uint32_t kV = 1u << 2;
  static constexpr std::uint32_t kC = 1u << 3;
  static constexpr std::uint32_t kIE = 1u << 4;
  static constexpr std::uint32_t kDS = 1u << 6;
  static constexpr std::uint32_t kMO = 1u << 7;
  static constexpr std::uint32_t kILMask = 0x0fu << 8;
  static constexpr std::uint32_t kVisibleMask = 0x00000fdfu;

  constexpr Psr() = default;
  explicit constexpr Psr(std::uint32_t value) : value_(value & kVisibleMask) {}

  [[nodiscard]] constexpr std::uint32_t value() const { return value_ & kVisibleMask; }
  constexpr void set_value(std::uint32_t value) { value_ = value & kVisibleMask; }

  [[nodiscard]] constexpr bool n() const { return value_ & kN; }
  [[nodiscard]] constexpr bool z() const { return value_ & kZ; }
  [[nodiscard]] constexpr bool v() const { return value_ & kV; }
  [[nodiscard]] constexpr bool c() const { return value_ & kC; }
  [[nodiscard]] constexpr bool ie() const { return value_ & kIE; }
  [[nodiscard]] constexpr bool ds() const { return value_ & kDS; }
  [[nodiscard]] constexpr bool mo() const { return value_ & kMO; }
  [[nodiscard]] constexpr std::uint8_t il() const { return static_cast<std::uint8_t>((value_ >> 8) & 0x0f); }

  constexpr void set_n(bool set) { set_bit(kN, set); }
  constexpr void set_z(bool set) { set_bit(kZ, set); }
  constexpr void set_v(bool set) { set_bit(kV, set); }
  constexpr void set_c(bool set) { set_bit(kC, set); }
  constexpr void set_ie(bool set) { set_bit(kIE, set); }
  constexpr void set_ds(bool set) { set_bit(kDS, set); }
  constexpr void set_mo(bool set) { set_bit(kMO, set); }
  constexpr void set_il(std::uint8_t il) { value_ = (value_ & ~kILMask) | ((static_cast<std::uint32_t>(il) & 0x0f) << 8); }

  constexpr void set_nz(std::uint32_t result) {
    set_n((result & 0x80000000u) != 0);
    set_z(result == 0);
  }

  constexpr void set_nzvc_add(std::uint32_t a, std::uint32_t b, std::uint64_t result64) {
    const auto result = static_cast<std::uint32_t>(result64);
    set_nz(result);
    set_c(result64 > 0xffffffffull);
    set_v(((~(a ^ b) & (a ^ result)) & 0x80000000u) != 0);
  }

  constexpr void set_nzvc_sub(std::uint32_t a, std::uint32_t b, std::uint64_t result64) {
    const auto result = static_cast<std::uint32_t>(result64);
    set_nz(result);
    set_c(a < b);
    set_v((((a ^ b) & (a ^ result)) & 0x80000000u) != 0);
  }

private:
  constexpr void set_bit(std::uint32_t mask, bool set) {
    if (set) {
      value_ |= mask;
    } else {
      value_ &= ~mask;
    }
  }

  std::uint32_t value_ = 0;
};

} // namespace c33
