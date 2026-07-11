#include "elf_loader.hpp"

#include <algorithm>
#include <cstdio>
#include <limits>
#include <vector>

namespace c33emu_cli {
namespace {

constexpr std::uint8_t kElfClass32 = 1;
constexpr std::uint8_t kElfDataLittle = 1;
constexpr std::uint32_t kPtLoad = 1;
constexpr std::uint32_t kShfAlloc = 0x02;
constexpr std::uint32_t kShtNoBits = 8;

std::uint16_t read_u16(const std::vector<std::uint8_t> &bytes, std::size_t offset) {
  return static_cast<std::uint16_t>(bytes[offset] | (static_cast<std::uint16_t>(bytes[offset + 1]) << 8));
}

std::uint32_t read_u32(const std::vector<std::uint8_t> &bytes, std::size_t offset) {
  return static_cast<std::uint32_t>(bytes[offset]) |
         (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) |
         (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) |
         (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

bool slice_fits(const std::vector<std::uint8_t> &bytes, std::uint32_t offset, std::uint32_t length) {
  return offset <= bytes.size() && length <= bytes.size() - static_cast<std::size_t>(offset);
}

bool read_entire_file(const std::string &path, std::vector<std::uint8_t> &bytes, std::string &error) {
  std::FILE *file = std::fopen(path.c_str(), "rb");
  if (!file) {
    error = "failed to open ELF file: " + path;
    return false;
  }

  if (std::fseek(file, 0, SEEK_END) != 0) {
    std::fclose(file);
    error = "failed to determine ELF file size: " + path;
    return false;
  }
  const long file_size = std::ftell(file);
  if (file_size < 0) {
    std::fclose(file);
    error = "failed to determine ELF file size: " + path;
    return false;
  }
  if (std::fseek(file, 0, SEEK_SET) != 0) {
    std::fclose(file);
    error = "failed to seek ELF file: " + path;
    return false;
  }

  bytes.assign(static_cast<std::size_t>(file_size), 0);
  if (!bytes.empty()) {
    const auto read = std::fread(bytes.data(), 1, bytes.size(), file);
    if (read != bytes.size()) {
      std::fclose(file);
      error = "failed to read ELF file: " + path;
      return false;
    }
  }

  std::fclose(file);
  return true;
}

bool range_fits(std::uint32_t address, std::uint32_t base, std::size_t size, std::size_t length,
                std::size_t &relative) {
  if (address < base) {
    return false;
  }
  const auto offset = static_cast<std::uint64_t>(address - base);
  if (offset > size) {
    return false;
  }
  relative = static_cast<std::size_t>(offset);
  return length <= size - relative;
}

bool copy_to_mutable_region(std::vector<std::uint8_t> &region, std::uint32_t address, std::uint32_t base,
                            const std::vector<std::uint8_t> &bytes) {
  std::size_t relative = 0;
  if (!range_fits(address, base, region.size(), bytes.size(), relative)) {
    return false;
  }
  std::copy(bytes.begin(), bytes.end(), region.begin() + static_cast<std::ptrdiff_t>(relative));
  return true;
}

bool copy_to_rom(std::vector<std::uint8_t> &rom, std::uint32_t address, const std::vector<std::uint8_t> &bytes,
                 std::string &error) {
  if (address < c33::Bus::kRomBase) {
    return false;
  }
  const auto relative = static_cast<std::uint64_t>(address - c33::Bus::kRomBase);
  if (relative > std::numeric_limits<std::size_t>::max() ||
      bytes.size() > std::numeric_limits<std::size_t>::max() - static_cast<std::size_t>(relative)) {
    error = "ELF ROM segment is too large";
    return false;
  }
  const auto required = static_cast<std::size_t>(relative) + bytes.size();
  if (required > rom.size()) {
    rom.resize(required, 0);
  }
  std::copy(bytes.begin(), bytes.end(), rom.begin() + static_cast<std::ptrdiff_t>(relative));
  return true;
}

bool copy_to_address(c33::Bus &bus, std::vector<std::uint8_t> &rom, std::uint32_t address,
                     const std::vector<std::uint8_t> &bytes, std::string &error) {
  if (copy_to_mutable_region(bus.ram(), address, c33::Bus::kRamBase, bytes)) {
    return true;
  }
  if (copy_to_mutable_region(bus.vram(), address, c33::Bus::kInternalVramBase, bytes)) {
    return true;
  }
  if (copy_to_mutable_region(bus.sdram(), address, c33::Bus::kExternalSdramBase, bytes)) {
    return true;
  }
  if (address >= c33::Bus::kRomBase) {
    return copy_to_rom(rom, address, bytes, error);
  }

  error = "ELF load segment does not fit RAM/VRAM/SDRAM/ROM at address 0x";
  char buffer[9] = {};
  std::snprintf(buffer, sizeof(buffer), "%08x", address);
  error += buffer;
  return false;
}

bool materialize_segment(const std::vector<std::uint8_t> &elf, std::uint32_t file_offset, std::uint32_t file_size,
                         std::uint32_t mem_size, bool nobits, std::vector<std::uint8_t> &segment,
                         std::string &error) {
  if (file_size > mem_size) {
    error = "ELF segment file size is larger than memory size";
    return false;
  }
  if (!nobits && !slice_fits(elf, file_offset, file_size)) {
    error = "ELF segment extends past EOF";
    return false;
  }
  segment.assign(mem_size, 0);
  if (!nobits && file_size != 0) {
    std::copy(elf.begin() + static_cast<std::ptrdiff_t>(file_offset),
              elf.begin() + static_cast<std::ptrdiff_t>(file_offset + file_size), segment.begin());
  }
  return true;
}

bool load_program_headers(const std::vector<std::uint8_t> &elf, c33::Bus &bus, std::vector<std::uint8_t> &rom,
                          std::uint32_t phoff, std::uint16_t phentsize, std::uint16_t phnum,
                          bool &loaded_any, std::string &error) {
  if (phnum == 0) {
    return true;
  }
  if (phentsize < 32) {
    error = "ELF program header entry is too small";
    return false;
  }
  const auto table_size = static_cast<std::uint64_t>(phentsize) * phnum;
  if (phoff > elf.size() || table_size > elf.size() - static_cast<std::size_t>(phoff)) {
    error = "ELF program header table extends past EOF";
    return false;
  }

  for (std::uint16_t i = 0; i < phnum; ++i) {
    const auto header = static_cast<std::size_t>(phoff) + static_cast<std::size_t>(i) * phentsize;
    const auto type = read_u32(elf, header + 0);
    if (type != kPtLoad) {
      continue;
    }
    const auto offset = read_u32(elf, header + 4);
    const auto vaddr = read_u32(elf, header + 8);
    const auto filesz = read_u32(elf, header + 16);
    const auto memsz = read_u32(elf, header + 20);
    std::vector<std::uint8_t> segment;
    if (!materialize_segment(elf, offset, filesz, memsz, false, segment, error)) {
      return false;
    }
    if (!copy_to_address(bus, rom, vaddr, segment, error)) {
      return false;
    }
    const auto paddr = read_u32(elf, header + 12);
    if (paddr != vaddr && !copy_to_address(bus, rom, paddr, segment, error)) {
      return false;
    }
    loaded_any = true;
  }
  return true;
}

bool load_alloc_sections(const std::vector<std::uint8_t> &elf, c33::Bus &bus, std::vector<std::uint8_t> &rom,
                         std::uint32_t shoff, std::uint16_t shentsize, std::uint16_t shnum,
                         bool &loaded_any, std::string &error) {
  if (shnum == 0) {
    return true;
  }
  if (shentsize < 40) {
    error = "ELF section header entry is too small";
    return false;
  }
  const auto table_size = static_cast<std::uint64_t>(shentsize) * shnum;
  if (shoff > elf.size() || table_size > elf.size() - static_cast<std::size_t>(shoff)) {
    error = "ELF section header table extends past EOF";
    return false;
  }

  for (std::uint16_t i = 0; i < shnum; ++i) {
    const auto header = static_cast<std::size_t>(shoff) + static_cast<std::size_t>(i) * shentsize;
    const auto type = read_u32(elf, header + 4);
    const auto flags = read_u32(elf, header + 8);
    const auto addr = read_u32(elf, header + 12);
    const auto offset = read_u32(elf, header + 16);
    const auto size = read_u32(elf, header + 20);
    if ((flags & kShfAlloc) == 0 || size == 0) {
      continue;
    }
    std::vector<std::uint8_t> section;
    if (!materialize_segment(elf, offset, type == kShtNoBits ? 0u : size, size, type == kShtNoBits, section, error)) {
      return false;
    }
    if (!copy_to_address(bus, rom, addr, section, error)) {
      return false;
    }
    loaded_any = true;
  }
  return true;
}

bool validate_header(const std::vector<std::uint8_t> &elf, std::string &error) {
  if (elf.size() < 52) {
    error = "ELF file is too small";
    return false;
  }
  if (elf[0] != 0x7f || elf[1] != 'E' || elf[2] != 'L' || elf[3] != 'F') {
    error = "file is not an ELF object";
    return false;
  }
  if (elf[4] != kElfClass32 || elf[5] != kElfDataLittle) {
    error = "only ELF32 little-endian objects are supported";
    return false;
  }
  return true;
}

} // namespace

bool load_elf32_file(const std::string &path, c33::Bus &bus, ElfLoadResult &result, std::string &error) {
  std::vector<std::uint8_t> elf;
  if (!read_entire_file(path, elf, error)) {
    return false;
  }
  if (!validate_header(elf, error)) {
    return false;
  }

  result.entry = read_u32(elf, 24);
  result.has_entry = true;

  const auto phoff = read_u32(elf, 28);
  const auto shoff = read_u32(elf, 32);
  const auto phentsize = read_u16(elf, 42);
  const auto phnum = read_u16(elf, 44);
  const auto shentsize = read_u16(elf, 46);
  const auto shnum = read_u16(elf, 48);

  std::vector<std::uint8_t> rom;
  bool loaded_any = false;
  if (!load_program_headers(elf, bus, rom, phoff, phentsize, phnum, loaded_any, error)) {
    return false;
  }
  if (!load_alloc_sections(elf, bus, rom, shoff, shentsize, shnum, loaded_any, error)) {
    return false;
  }
  if (!loaded_any) {
    error = "ELF contains no loadable program headers or allocated sections";
    return false;
  }
  if (!rom.empty()) {
    bus.set_rom(std::move(rom));
  }
  return true;
}

} // namespace c33emu_cli
