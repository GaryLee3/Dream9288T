#pragma once

#include "c33/bus.hpp"

#include <cstdint>
#include <string>

namespace c33emu_cli {

struct ElfLoadResult {
  std::uint32_t entry = 0;
  bool has_entry = false;
};

bool load_elf32_file(const std::string &path, c33::Bus &bus, ElfLoadResult &result, std::string &error);

} // namespace c33emu_cli
