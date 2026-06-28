#include "c33/disasm.hpp"

#include <array>
#include <cstdint>
#include <iomanip>
#include <sstream>

namespace c33 {
namespace {

constexpr std::uint32_t bits(std::uint16_t op, unsigned start, unsigned count) {
  return (static_cast<std::uint32_t>(op) >> start) & ((1u << count) - 1u);
}

std::int32_t sign_extend(std::uint32_t value, unsigned width) {
  const std::uint32_t sign = 1u << (width - 1);
  const std::uint32_t mask = (width == 32) ? 0xffffffffu : ((1u << width) - 1u);
  value &= mask;
  return static_cast<std::int32_t>((value ^ sign) - sign);
}

std::string reg(unsigned r) {
  return "%r" + std::to_string(r);
}

std::string special_reg(unsigned r) {
  switch (r & 0x0fu) {
  case 0:
    return "%psr";
  case 1:
    return "%sp";
  case 2:
    return "%alr";
  case 3:
    return "%ahr";
  case 4:
    return "%lco";
  case 5:
    return "%lsa";
  case 6:
    return "%lea";
  case 7:
    return "%sor";
  case 8:
    return "%ttbr";
  case 9:
    return "%dp";
  case 10:
    return "%idir";
  case 11:
    return "%dbbr";
  case 13:
    return "%usp";
  case 14:
    return "%ssp";
  case 15:
    return "%pc";
  default:
    return "%unknown";
  }
}

std::string hex_value(std::uint32_t value) {
  std::ostringstream out;
  out << "0x" << std::hex << value;
  return out.str();
}

std::string signed_value(std::int32_t value) {
  if (value < 0) {
    return "-" + hex_value(0u - static_cast<std::uint32_t>(value));
  }
  return hex_value(static_cast<std::uint32_t>(value));
}

const char *condition_name(unsigned condition) {
  switch (condition & 0x0fu) {
  case 0b0100:
    return "gt";
  case 0b0101:
    return "ge";
  case 0b0110:
    return "lt";
  case 0b0111:
    return "le";
  case 0b1000:
    return "ugt";
  case 0b1001:
    return "uge";
  case 0b1010:
    return "ult";
  case 0b1011:
    return "ule";
  case 0b1100:
    return "eq";
  case 0b1101:
  case 0b1110:
  case 0b1111:
    return "ne";
  default:
    return nullptr;
  }
}

const char *ext_shift_name(unsigned op) {
  if (op >= 4 && op <= 7) {
    return "sra";
  }
  if (op >= 8 && op <= 11) {
    return "srl";
  }
  if (op >= 12 && op <= 15) {
    return "sll";
  }
  return nullptr;
}

} // namespace

std::string disassemble_basic(std::uint16_t op) {
  const unsigned cls = bits(op, 13, 3);
  std::ostringstream out;

  switch (cls) {
  case 0: {
    const unsigned low_kind = bits(op, 4, 2);
    const unsigned table_index = bits(op, 6, 5);
    const unsigned r = bits(op, 0, 4);
    if (bits(op, 9, 4) <= 0b0011 && low_kind == 0) {
      switch (table_index) {
      case 0b00000:
        return "nop";
      case 0b00001:
        return "slp";
      case 0b00010:
        return r ? "<invalid-halt>" : "halt";
      case 0b01000:
        return "pushn " + reg(r);
      case 0b01001:
        return "popn " + reg(r);
      case 0b01011:
        return "jpr " + reg(r);
      case 0b01111:
        return "jpr.d " + reg(r);
      case 0b10000:
        return r ? "<invalid-brk>" : "brk";
      case 0b10001:
        return r ? "<invalid-retd>" : "retd";
      case 0b10010:
        return (r & 0x0cu) ? "<invalid-int>" : "int " + std::to_string(r & 0x03u);
      case 0b10011:
        return r ? "<invalid-reti>" : "reti";
      case 0b11000:
        return "call " + reg(r);
      case 0b11001:
        return r ? "<invalid-ret>" : "ret";
      case 0b11010:
        return "jp " + reg(r);
      case 0b11011:
        return "retm";
      case 0b11100:
        return "call.d " + reg(r);
      case 0b11101:
        return r ? "<invalid-ret.d>" : "ret.d";
      case 0b11110:
        return "jp.d " + reg(r);
      default:
          break;
      }
    }
    if (bits(op, 9, 4) <= 0b0011 && low_kind == 1) {
      switch (table_index) {
      case 0b00000:
        return "push " + reg(r);
      case 0b00001:
        return "pop " + reg(r);
      case 0b00010:
        return "pushs " + special_reg(r);
      case 0b00011:
        return "pops " + special_reg(r);
      case 0b00100:
        return "mac.w " + reg(r);
      case 0b00101:
        return "mac.hw " + reg(r);
      case 0b00110:
        return "macclr";
      case 0b00111:
        return "ld.cf";
      case 0b01000:
        return "divu.w " + reg(r);
      case 0b01001:
        return "div.w " + reg(r);
      case 0b01010:
        return "repeat " + reg(r);
      case 0b01011:
        return "repeat " + hex_value(r);
      case 0b01101:
        return "add " + reg(r) + ",%dp";
      default:
        break;
      }
    }
    if (bits(op, 9, 4) <= 0b0011 && low_kind == 2 && table_index == 0b00000) {
      return "nop";
    }
    if (bits(op, 9, 4) <= 0b0011 &&
        ((low_kind == 0 && table_index == 0b01010) ||
         (low_kind == 2 && table_index >= 0b01000 && table_index <= 0b01011) ||
         (low_kind == 3 && table_index >= 0b01000 && table_index <= 0b01011))) {
      switch (table_index) {
      case 0b01000:
        return std::string(low_kind == 3 ? "divu.w " : "pushn ") + reg(r);
      case 0b01001:
        return std::string(low_kind == 3 ? "div.w " : "popn ") + reg(r);
      case 0b01010:
        return "repeat " + reg(r);
      case 0b01011:
        return low_kind == 3 ? "repeat " + hex_value(r) : "jpr " + reg(r);
      default:
        break;
      }
    }

    static constexpr std::array<const char *, 16> kJumpNames = {
        nullptr, nullptr, nullptr, nullptr, "jrgt", "jrge", "jrlt", "jrle",
        "jrugt", "jruge", "jrult", "jrule", "jreq", "jrne", "call", "jp"};
    const unsigned jump = bits(op, 9, 5);
    if (jump < kJumpNames.size() && kJumpNames[jump]) {
      out << kJumpNames[jump];
      if (op & 0x0100u) {
        out << ".d";
      }
      out << " " << signed_value(sign_extend(bits(op, 0, 8) << 1, 9));
      return out.str();
    }
    break;
  }

  case 1: {
    const unsigned subop = bits(op, 8, 5);
    const unsigned rd = bits(op, 0, 4);
    const unsigned rs = bits(op, 4, 4);
    if ((op & 0xfffcu) == 0x3b00u) {
      return "xor %r15,%r15";
    }
    if (subop == 0b11111) {
      if (rd <= 3) {
        return "ext " + reg(rs);
      }
      if (const char *shift = ext_shift_name(rd)) {
        out << "ext " << reg(rs) << "," << shift << "," << hex_value(rd & 0x03u);
        return out.str();
      }
      break;
    }
    if (subop == 0b11011) {
      if (rs == 0) {
        if (const char *shift = ext_shift_name(rd)) {
          out << "ext " << shift << "," << hex_value(rd & 0x03u);
          return out.str();
        }
      }
      if (rs >= 1 && rs <= 3) {
        return "ext sll,0x3";
      }
      if (const char *condition = condition_name(rs)) {
        return std::string("ext ") + condition;
      }
      break;
    }

    static constexpr std::array<const char *, 32> kNames = {
        "ld.b",  "ld.b",  "add", "srl", "ld.ub", "ld.ub", "sub", "sll",
        "ld.h",  "ld.h",  "cmp", "sra", "ld.uh", "ld.uh", "ld.w", "sla",
        "ld.w",  "ld.w",  "and", "rr",  "ld.b",  "ld.b",  "or",  "rl",
        "ld.h",  "ld.h",  "xor", nullptr, "ld.w",  "ld.w",  "not", nullptr};
    if (!kNames[subop]) {
      break;
    }

    switch (subop) {
    case 0b00000:
    case 0b00100:
    case 0b01000:
    case 0b01100:
    case 0b10000:
      out << kNames[subop] << " " << reg(rd) << ",[" << reg(rs) << "]";
      return out.str();
    case 0b00001:
    case 0b00101:
    case 0b01001:
    case 0b01101:
    case 0b10001:
      out << kNames[subop] << " " << reg(rd) << ",[" << reg(rs) << "]+";
      return out.str();
    case 0b10100:
    case 0b11000:
    case 0b11100:
      out << kNames[subop] << " [" << reg(rs) << "]," << reg(rd);
      return out.str();
    case 0b10101:
    case 0b11001:
    case 0b11101:
      out << kNames[subop] << " [" << reg(rs) << "]+," << reg(rd);
      return out.str();
    case 0b00011:
    case 0b00111:
    case 0b01011:
    case 0b01111:
    case 0b10011:
    case 0b10111:
      out << kNames[subop] << " " << reg(rd) << "," << hex_value(rs + 16u);
      return out.str();
    default:
      out << kNames[subop] << " " << reg(rd) << "," << reg(rs);
      return out.str();
    }
  }

  case 2: {
    const unsigned subop = bits(op, 10, 4);
    const unsigned rd = bits(op, 0, 4);
    const unsigned imm = bits(op, 4, 6);
    static constexpr std::array<const char *, 8> kNames = {
        "ld.b", "ld.ub", "ld.h", "ld.uh", "ld.w", "ld.b", "ld.h", "ld.w"};
    if (subop >= kNames.size()) {
      break;
    }
    const unsigned scale = (subop == 0 || subop == 1 || subop == 5) ? 1 : ((subop == 2 || subop == 3 || subop == 6) ? 2 : 4);
    if (subop <= 4) {
      out << kNames[subop] << " " << reg(rd) << ",[%sp+" << hex_value(imm * scale) << "]";
    } else {
      out << kNames[subop] << " [%sp+" << hex_value(imm * scale) << "]," << reg(rd);
    }
    return out.str();
  }

  case 3: {
    const unsigned subop = bits(op, 10, 4);
    const unsigned rd = bits(op, 0, 4);
    const unsigned imm6 = bits(op, 4, 6);
    static constexpr std::array<const char *, 8> kNames = {
        "add", "sub", "cmp", "ld.w", "and", "or", "xor", "not"};
    if (subop < 0b1000) {
      break;
    }
    out << kNames[subop - 0b1000] << " " << reg(rd) << ",";
    if (subop == 0b1000 || subop == 0b1001) {
      out << hex_value(imm6);
    } else {
      out << signed_value(sign_extend(imm6, 6));
    }
    return out.str();
  }

  case 4: {
    if (bits(op, 11, 2) == 0) {
      out << ((op & 0x0400u) ? "sub" : "add") << " %sp," << hex_value(bits(op, 0, 10) * 4);
      return out.str();
    }
    const unsigned subop = bits(op, 8, 5);
    const unsigned rd = bits(op, 0, 4);
    const unsigned rs = bits(op, 4, 4);
    static constexpr std::array<const char *, 32> kNames = {
        nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
        "srl",  "srl",  "scan0", "div0s", "sll", "sll", "scan1", "div0u",
        "sra",  "sra",  "swap",  "div1",  "sla", "sla", "mirror", "div2s",
        "rr",   "rr",   "swaph", "div3s", "rl",  "rl",  "sat.b",  "sat.ub"};
    if (!kNames[subop]) {
      break;
    }
    if (subop == 0b01011 || subop == 0b01111 || subop == 0b10011 || subop == 0b10111 || subop == 0b11011) {
      out << kNames[subop] << " " << reg(rs);
      return out.str();
    }
    out << kNames[subop] << " " << reg(rd) << ",";
    if (subop == 0b01010 || subop == 0b01110 || subop == 0b10010 || subop == 0b10110 || subop == 0b11010 ||
        subop == 0b11110 || subop == 0b11111) {
      out << reg(rs);
    } else if (subop & 1u) {
      out << reg(rs);
    } else {
      out << rs;
    }
    return out.str();
  }

  case 5: {
    const unsigned op1 = bits(op, 10, 3);
    const unsigned op2 = bits(op, 8, 2);
    const unsigned rd = bits(op, 0, 4);
    const unsigned rs = bits(op, 4, 4);
    const unsigned subop = bits(op, 8, 5);

    if ((op & 0xffc0u) == 0xbf40u) {
      out << "psrset " << bits(op, 0, 5);
      return out.str();
    }
    if ((op & 0xffc0u) == 0xbf80u) {
      out << "psrclr " << bits(op, 0, 5);
      return out.str();
    }
    if ((op & 0xffc0u) == 0xbf00u) {
      out << "do.c " << hex_value(bits(op, 0, 6));
      return out.str();
    }
    if (subop == 0b10110 || subop == 0b10111 || subop == 0b11101 || subop == 0b11110) {
      const char *name = nullptr;
      switch (subop) {
      case 0b10110:
        name = "sat.h";
        break;
      case 0b10111:
        name = "sat.uh";
        break;
      case 0b11101:
        name = "sat.w";
        break;
      default:
        name = "sat.uw";
        break;
      }
      out << name << " " << reg(rd) << "," << reg(rs);
      return out.str();
    }

    if (op2 == 0b00) {
      static constexpr std::array<const char *, 8> kNames = {
          "ld.w", "ld.w", "btst", "bclr", "bset", "bnot", "adc", "sbc"};
      if (op1 == 0) {
        return std::string(kNames[op1]) + " " + special_reg(rd) + "," + reg(rs);
      }
      if (op1 == 1) {
        return std::string(kNames[op1]) + " " + reg(rd) + "," + special_reg(rs);
      }
      if (op1 >= 2 && op1 <= 5) {
        out << kNames[op1] << " [" << reg(rs) << "]," << (rd & 0x07u);
        return out.str();
      }
      out << kNames[op1] << " " << reg(rd) << "," << reg(rs);
      return out.str();
    }

    if (op2 == 0b01) {
      static constexpr std::array<const char *, 4> kNames = {"ld.b", "ld.ub", "ld.h", "ld.uh"};
      if (op1 < kNames.size()) {
        return std::string(kNames[op1]) + " " + reg(rd) + "," + reg(rs);
      }
      if (op1 == 0b100) {
        return "ld.c " + reg(rd) + "," + hex_value(rs);
      }
      if (op1 == 0b101) {
        return "ld.c " + hex_value(rs) + "," + reg(rd);
      }
      if (op1 == 0b110) {
        return "loop " + reg(rd) + "," + reg(rs);
      }
      break;
    }

    if (op2 == 0b10) {
      static constexpr std::array<const char *, 5> kNames = {"mlt.h", "mltu.h", "mlt.w", "mltu.w", "mac"};
      if (op1 == 0b110) {
        return "loop " + reg(rd) + "," + hex_value(rs);
      }
      if (op1 < kNames.size()) {
        if (op1 == 4) {
          return std::string(kNames[op1]) + " " + reg(rs);
        }
        return std::string(kNames[op1]) + " " + reg(rd) + "," + reg(rs);
      }
      break;
    }

    if (op2 == 0b11) {
      switch (op1) {
      case 0b000:
        return "mlt.hw " + reg(rd) + "," + reg(rs);
      case 0b001:
        return "mac1.h " + reg(rd) + "," + reg(rs);
      case 0b010:
        return "mac1.hw " + reg(rd) + "," + reg(rs);
      case 0b100:
        return "mac1.w " + reg(rd) + "," + reg(rs);
      case 0b110:
        return "loop " + hex_value(rd) + "," + hex_value(rs);
      default:
        break;
      }
    }
    break;
  }

  case 6:
    out << "ext " << hex_value(bits(op, 0, 13));
    return out.str();

  case 7: {
    const unsigned subop = bits(op, 10, 3);
    const unsigned rd = bits(op, 0, 4);
    const unsigned imm = bits(op, 4, 6);
    static constexpr std::array<const char *, 8> kNames = {
        "ld.b", "ld.ub", "ld.h", "ld.uh", "ld.w", "ld.b", "ld.h", "ld.w"};
    if (subop >= kNames.size()) {
      break;
    }
    const unsigned scale = (subop == 0 || subop == 1 || subop == 5) ? 1 : ((subop == 2 || subop == 3 || subop == 6) ? 2 : 4);
    if (subop <= 4) {
      out << kNames[subop] << " " << reg(rd) << ",[%dp+" << hex_value(imm * scale) << "]";
    } else {
      out << kNames[subop] << " [%dp+" << hex_value(imm * scale) << "]," << reg(rd);
    }
    return out.str();
  }

  default:
    break;
  }

  out << "<class " << cls << " op=" << hex_value(op) << ">";
  return out.str();
}

} // namespace c33
