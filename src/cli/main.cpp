#include "elf_loader.hpp"

#include "c33/bus.hpp"
#include "c33/cpu.hpp"
#include "c33/disasm.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

struct MemoryDumpRequest {
  std::uint32_t address = 0;
  std::uint32_t length = 0;
};

struct AddressRange {
  std::uint32_t address = 0;
  std::uint32_t length = 0;
};

struct RamLoadRequest {
  std::uint32_t address = 0;
  std::uint32_t offset = 0;
  std::uint32_t length = 0;
  std::string path;
};

struct NandBootLoadRequest {
  std::uint32_t address = 0;
  std::uint32_t page = 0;
  std::string path;
};

struct VramImageDumpRequest {
  std::string path;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t bpp = 0;
  std::uint32_t offset = 0;
  std::uint32_t live_interval = 0;
  bool bmp = false;
  bool lcdc = false;
};

struct LiveStatusRequest {
  std::string path;
  std::uint32_t interval = 0;
};

struct Options {
  std::string rom_path;
  std::string elf_path;
  std::string nand_dump_path;
  std::vector<RamLoadRequest> ram_loads;
  std::vector<NandBootLoadRequest> nand_boot_loads;
  std::vector<NandBootLoadRequest> nand_raw_boot_loads;
  std::vector<VramImageDumpRequest> vram_image_dumps;
  std::uint32_t entry = 0;
  std::uint32_t ram_size = c33::Bus::kRamSize;
  std::uint32_t sdram_size = 0;
  std::uint32_t max_unknown_accesses = 0;
  std::uint32_t trace_tail = 0;
  std::uint32_t pc_outside_after_hit = 0;
  int steps = 1000;
  LiveStatusRequest live_status;
  bool has_entry = false;
  bool has_sdram_size = false;
  bool has_max_unknown_accesses = false;
  bool has_pc_outside_range = false;
  bool has_pc_outside_after_hit = false;
  bool trace = false;
  bool state_json = false;
  bool coverage = false;
  bool stop_on_unknown_access = false;
  std::vector<MemoryDumpRequest> memory_dumps;
  std::vector<std::uint32_t> stop_pcs;
  AddressRange pc_outside_range;
};

struct CoverageStats {
  std::uint64_t instructions = 0;
  std::map<std::string, std::uint64_t> mnemonics;
  std::map<std::uint16_t, std::uint64_t> opcodes;
};

struct TraceTailEntry {
  std::uint32_t pc = 0;
  std::uint16_t opcode = 0;
  std::string disasm;
};

void usage() {
  std::cerr << "usage: c33emu [--steps N] [--trace] [--trace-tail N] [--coverage] [--state-json]\n"
               "              [--dump-mem ADDR:LEN]\n"
               "              [--ram-size N] [--sdram-size N] [--max-unknown-accesses N]\n"
               "              [--stop-on-unknown-access] [--stop-on-pc ADDR]\n"
               "              [--stop-on-pc-outside ADDR:LEN] [--stop-on-pc-outside-after ADDR]\n"
               "              [--entry ADDR]\n"
               "              [--load-elf FILE]\n"
               "              [--load-ram-slice ADDR FILE OFFSET LENGTH]\n"
               "              [--load-nand-boot-page ADDR FILE PAGE]\n"
               "              [--dump-vram-bmp FILE WIDTH HEIGHT BPP OFFSET]\n"
               "              [--dump-vram-ppm FILE WIDTH HEIGHT BPP OFFSET]\n"
               "              [--dump-lcdc-bmp FILE WIDTH HEIGHT] (use 0 0 for LCDC size)\n"
               "              [--live-lcdc-bmp FILE WIDTH HEIGHT INTERVAL_STEPS] (use 0 0 for LCDC size)\n"
               "              [--live-status-js FILE INTERVAL_STEPS]\n"
               "              [--load-nand-raw-boot ADDR FILE PAGE] [--nand-dump FILE] [rom.bin]\n";
}

bool parse_u32(const std::string &text, std::uint32_t &value) {
  char *end = nullptr;
  const auto parsed = std::strtoull(text.c_str(), &end, 0);
  if (end == text.c_str() || *end != '\0' || parsed > 0xffffffffull) {
    return false;
  }
  value = static_cast<std::uint32_t>(parsed);
  return true;
}

bool parse_memory_dump(const std::string &text, MemoryDumpRequest &dump) {
  const auto colon = text.find(':');
  if (colon == std::string::npos) {
    return false;
  }

  const auto address = text.substr(0, colon);
  const auto length = text.substr(colon + 1);
  return parse_u32(address, dump.address) && parse_u32(length, dump.length);
}

bool parse_address_range(const std::string &text, AddressRange &range) {
  const auto colon = text.find(':');
  if (colon == std::string::npos) {
    return false;
  }

  const auto address = text.substr(0, colon);
  const auto length = text.substr(colon + 1);
  return parse_u32(address, range.address) && parse_u32(length, range.length) && range.length != 0;
}

bool parse_args(int argc, char **argv, Options &options) {
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--trace") {
      options.trace = true;
    } else if (arg == "--trace-tail") {
      if (++i >= argc || !parse_u32(argv[i], options.trace_tail)) {
        return false;
      }
    } else if (arg == "--coverage") {
      options.coverage = true;
    } else if (arg == "--state-json") {
      options.state_json = true;
    } else if (arg == "--stop-on-unknown-access") {
      options.stop_on_unknown_access = true;
    } else if (arg == "--stop-on-pc") {
      std::uint32_t pc = 0;
      if (++i >= argc || !parse_u32(argv[i], pc)) {
        return false;
      }
      options.stop_pcs.push_back(pc & 0xfffffffeu);
    } else if (arg == "--stop-on-pc-outside") {
      if (++i >= argc || !parse_address_range(argv[i], options.pc_outside_range)) {
        return false;
      }
      options.has_pc_outside_range = true;
    } else if (arg == "--stop-on-pc-outside-after") {
      if (++i >= argc || !parse_u32(argv[i], options.pc_outside_after_hit)) {
        return false;
      }
      options.pc_outside_after_hit &= 0xfffffffeu;
      options.has_pc_outside_after_hit = true;
    } else if (arg == "--dump-mem") {
      if (++i >= argc) {
        return false;
      }
      MemoryDumpRequest dump;
      if (!parse_memory_dump(argv[i], dump)) {
        return false;
      }
      options.memory_dumps.push_back(dump);
    } else if (arg == "--steps") {
      if (++i >= argc) {
        return false;
      }
      options.steps = std::atoi(argv[i]);
      if (options.steps < 0) {
        return false;
      }
    } else if (arg == "--entry") {
      if (++i >= argc || !parse_u32(argv[i], options.entry)) {
        return false;
      }
      options.has_entry = true;
    } else if (arg == "--load-elf") {
      if (++i >= argc) {
        return false;
      }
      options.elf_path = argv[i];
    } else if (arg == "--ram-size") {
      if (++i >= argc || !parse_u32(argv[i], options.ram_size) || options.ram_size == 0) {
        return false;
      }
    } else if (arg == "--sdram-size") {
      if (++i >= argc || !parse_u32(argv[i], options.sdram_size)) {
        return false;
      }
      options.has_sdram_size = true;
    } else if (arg == "--max-unknown-accesses") {
      if (++i >= argc || !parse_u32(argv[i], options.max_unknown_accesses)) {
        return false;
      }
      options.has_max_unknown_accesses = true;
    } else if (arg == "--load-ram-slice") {
      if (i + 4 >= argc) {
        return false;
      }
      RamLoadRequest load;
      if (!parse_u32(argv[++i], load.address)) {
        return false;
      }
      load.path = argv[++i];
      if (!parse_u32(argv[++i], load.offset) || !parse_u32(argv[++i], load.length)) {
        return false;
      }
      options.ram_loads.push_back(std::move(load));
    } else if (arg == "--load-nand-boot-page") {
      if (i + 3 >= argc) {
        return false;
      }
      NandBootLoadRequest load;
      if (!parse_u32(argv[++i], load.address)) {
        return false;
      }
      load.path = argv[++i];
      if (!parse_u32(argv[++i], load.page)) {
        return false;
      }
      options.nand_boot_loads.push_back(std::move(load));
    } else if (arg == "--load-nand-raw-boot") {
      if (i + 3 >= argc) {
        return false;
      }
      NandBootLoadRequest load;
      if (!parse_u32(argv[++i], load.address)) {
        return false;
      }
      load.path = argv[++i];
      if (!parse_u32(argv[++i], load.page)) {
        return false;
      }
      options.nand_raw_boot_loads.push_back(std::move(load));
    } else if (arg == "--nand-dump") {
      if (++i >= argc) {
        return false;
      }
      options.nand_dump_path = argv[i];
    } else if (arg == "--dump-vram-bmp" || arg == "--dump-vram-ppm") {
      if (i + 5 >= argc) {
        return false;
      }
      VramImageDumpRequest dump;
      dump.bmp = arg == "--dump-vram-bmp";
      dump.path = argv[++i];
      if (!parse_u32(argv[++i], dump.width) || !parse_u32(argv[++i], dump.height) ||
          !parse_u32(argv[++i], dump.bpp) || !parse_u32(argv[++i], dump.offset)) {
        return false;
      }
      options.vram_image_dumps.push_back(std::move(dump));
    } else if (arg == "--dump-lcdc-bmp") {
      if (i + 3 >= argc) {
        return false;
      }
      VramImageDumpRequest dump;
      dump.bmp = true;
      dump.lcdc = true;
      dump.path = argv[++i];
      if (!parse_u32(argv[++i], dump.width) || !parse_u32(argv[++i], dump.height)) {
        return false;
      }
      options.vram_image_dumps.push_back(std::move(dump));
    } else if (arg == "--live-lcdc-bmp") {
      if (i + 4 >= argc) {
        return false;
      }
      VramImageDumpRequest dump;
      dump.bmp = true;
      dump.lcdc = true;
      dump.path = argv[++i];
      if (!parse_u32(argv[++i], dump.width) || !parse_u32(argv[++i], dump.height) ||
          !parse_u32(argv[++i], dump.live_interval) || dump.live_interval == 0) {
        return false;
      }
      options.vram_image_dumps.push_back(std::move(dump));
    } else if (arg == "--live-status-js") {
      if (i + 2 >= argc) {
        return false;
      }
      options.live_status.path = argv[++i];
      if (!parse_u32(argv[++i], options.live_status.interval) || options.live_status.interval == 0) {
        return false;
      }
    } else if (arg == "--help" || arg == "-h") {
      return false;
    } else if (options.rom_path.empty()) {
      options.rom_path = arg;
    } else {
      return false;
    }
  }
  if (!options.rom_path.empty() && !options.elf_path.empty()) {
    return false;
  }
  if (options.has_pc_outside_after_hit && !options.has_pc_outside_range) {
    return false;
  }
  return !options.rom_path.empty() || !options.elf_path.empty() || !options.ram_loads.empty() ||
         !options.nand_boot_loads.empty() || !options.nand_raw_boot_loads.empty() ||
         !options.vram_image_dumps.empty() || !options.live_status.path.empty();
}

void dump_state(const c33::CpuState &state) {
  std::cout << std::hex << std::setfill('0');
  std::cout << "PC=0x" << std::setw(8) << state.pc << " PSR=0x" << std::setw(8) << state.psr.value()
            << " SP=0x" << std::setw(8) << state.sp << "\n";
  for (int i = 0; i < 16; ++i) {
    std::cout << "R" << std::dec << i << std::hex << "=0x" << std::setw(8) << state.r[i] << "\n";
  }
  std::cout << "ALR=0x" << std::setw(8) << state.alr << "\n";
  std::cout << "AHR=0x" << std::setw(8) << state.ahr << "\n";
  std::cout << "DP=0x" << std::setw(8) << state.dp << "\n";
}

const char *unknown_kind(c33::UnknownAccess::Kind kind) {
  switch (kind) {
  case c33::UnknownAccess::Kind::Fetch16:
    return "fetch16";
  case c33::UnknownAccess::Kind::Read8:
    return "read8";
  case c33::UnknownAccess::Kind::Read16:
    return "read16";
  case c33::UnknownAccess::Kind::Read32:
    return "read32";
  case c33::UnknownAccess::Kind::Write8:
    return "write8";
  case c33::UnknownAccess::Kind::Write16:
    return "write16";
  case c33::UnknownAccess::Kind::Write32:
    return "write32";
  }
  return "unknown";
}

void dump_hex32_json(std::ostream &out, std::uint32_t value) {
  out << "\"0x" << std::hex << std::setw(8) << std::setfill('0') << value << "\"";
}

void dump_hex16_json(std::ostream &out, std::uint16_t value) {
  out << "\"0x" << std::hex << std::setw(4) << std::setfill('0') << value << "\"";
}

void dump_json_string(std::ostream &out, const std::string &text) {
  out << "\"";
  for (const char ch : text) {
    switch (ch) {
    case '\\':
      out << "\\\\";
      break;
    case '"':
      out << "\\\"";
      break;
    case '\n':
      out << "\\n";
      break;
    case '\r':
      out << "\\r";
      break;
    case '\t':
      out << "\\t";
      break;
    default:
      out << ch;
      break;
    }
  }
  out << "\"";
}

void dump_coverage_json(std::ostream &out, const CoverageStats &coverage) {
  out << ",\n  \"instruction_coverage\": {\n";
  out << "    \"instructions\": " << std::dec << coverage.instructions << ",\n";
  out << "    \"unique_mnemonics\": " << coverage.mnemonics.size() << ",\n";
  out << "    \"unique_opcodes\": " << coverage.opcodes.size() << ",\n";
  out << "    \"mnemonics\": {";
  bool first = true;
  for (const auto &[mnemonic, count] : coverage.mnemonics) {
    if (!first) {
      out << ",";
    }
    first = false;
    out << "\n      ";
    dump_json_string(out, mnemonic);
    out << ": " << std::dec << count;
  }
  if (!coverage.mnemonics.empty()) {
    out << "\n    ";
  }
  out << "},\n";
  out << "    \"opcodes\": {";
  first = true;
  for (const auto &[opcode, count] : coverage.opcodes) {
    if (!first) {
      out << ",";
    }
    first = false;
    out << "\n      \"0x" << std::hex << std::setw(4) << std::setfill('0') << opcode << "\": " << std::dec
        << count;
  }
  if (!coverage.opcodes.empty()) {
    out << "\n    ";
  }
  out << "}\n";
  out << "  }";
}

std::string coverage_mnemonic(std::uint16_t opcode) {
  const auto disasm = c33::disassemble_basic(opcode);
  const auto end = disasm.find_first_of(" \t");
  if (end == std::string::npos) {
    return disasm;
  }
  return disasm.substr(0, end);
}

void record_coverage(CoverageStats &coverage, std::uint16_t opcode) {
  coverage.instructions += 1;
  coverage.opcodes[opcode] += 1;
  coverage.mnemonics[coverage_mnemonic(opcode)] += 1;
}

void dump_coverage_text(const CoverageStats &coverage) {
  std::cout << "Coverage: instructions=" << std::dec << coverage.instructions
            << " unique_mnemonics=" << coverage.mnemonics.size() << " unique_opcodes=" << coverage.opcodes.size()
            << "\n";
  for (const auto &[mnemonic, count] : coverage.mnemonics) {
    std::cout << "  " << mnemonic << ": " << count << "\n";
  }
}

void dump_trace_tail_json(std::ostream &out, const std::vector<TraceTailEntry> &trace_tail,
                          std::size_t trace_tail_next) {
  out << ",\n  \"trace_tail\": [";
  for (std::size_t i = 0; i < trace_tail.size(); ++i) {
    if (i != 0) {
      out << ",";
    }
    const auto index = trace_tail.empty() ? 0 : (trace_tail_next + i) % trace_tail.size();
    out << "\n    {\"pc\": ";
    dump_hex32_json(out, trace_tail[index].pc);
    out << ", \"opcode\": ";
    dump_hex16_json(out, trace_tail[index].opcode);
    out << ", \"disasm\": ";
    dump_json_string(out, trace_tail[index].disasm);
    out << "}";
  }
  if (!trace_tail.empty()) {
    out << "\n  ";
  }
  out << "]";
}

void record_trace_tail(std::vector<TraceTailEntry> &trace_tail, std::size_t &trace_tail_next,
                       std::uint32_t trace_tail_limit, std::uint32_t pc, std::uint16_t opcode) {
  if (trace_tail_limit == 0) {
    return;
  }

  TraceTailEntry entry;
  entry.pc = pc;
  entry.opcode = opcode;
  entry.disasm = c33::disassemble_basic(opcode);
  if (trace_tail.size() < trace_tail_limit) {
    trace_tail.push_back(std::move(entry));
    return;
  }

  trace_tail[trace_tail_next] = std::move(entry);
  trace_tail_next = (trace_tail_next + 1) % trace_tail.size();
}

bool pc_in_range(std::uint32_t pc, const AddressRange &range) {
  const auto relative = static_cast<unsigned long long>(pc) - range.address;
  return pc >= range.address && relative < range.length;
}

bool should_stop_on_pc(std::uint32_t pc, const std::vector<std::uint32_t> &stop_pcs) {
  return std::find(stop_pcs.begin(), stop_pcs.end(), pc) != stop_pcs.end();
}

void dump_state_json(const c33::CpuState &state, c33::Bus &bus, const std::vector<MemoryDumpRequest> &memory_dumps,
                     const CoverageStats *coverage, const std::vector<TraceTailEntry> *trace_tail,
                     std::size_t trace_tail_next) {
  std::cout << std::hex << std::setfill('0');
  std::cout << "{\n";
  std::cout << "  \"pc\": ";
  dump_hex32_json(std::cout, state.pc);
  std::cout << ",\n  \"psr\": ";
  dump_hex32_json(std::cout, state.psr.value());
  std::cout << ",\n  \"sp\": ";
  dump_hex32_json(std::cout, state.sp);
  std::cout << ",\n  \"r\": [";
  for (int i = 0; i < 16; ++i) {
    if (i != 0) {
      std::cout << ", ";
    }
    dump_hex32_json(std::cout, state.r[i]);
  }
  std::cout << "],\n  \"alr\": ";
  dump_hex32_json(std::cout, state.alr);
  std::cout << ",\n  \"ahr\": ";
  dump_hex32_json(std::cout, state.ahr);
  std::cout << ",\n  \"dp\": ";
  dump_hex32_json(std::cout, state.dp);
  std::cout << ",\n  \"halted\": " << (state.halted ? "true" : "false");
  std::cout << ",\n  \"faulted\": " << (state.faulted ? "true" : "false");
  std::cout << ",\n  \"cycles\": " << std::dec << state.cycles;
  std::cout << ",\n  \"memory\": [";
  for (std::size_t i = 0; i < memory_dumps.size(); ++i) {
    if (i != 0) {
      std::cout << ",";
    }
    std::cout << "\n    {\"address\": ";
    dump_hex32_json(std::cout, memory_dumps[i].address);
    std::cout << ", \"bytes\": [";
    for (std::uint32_t j = 0; j < memory_dumps[i].length; ++j) {
      if (j != 0) {
        std::cout << ", ";
      }
      std::cout << "\"0x" << std::hex << std::setw(2) << std::setfill('0')
                << static_cast<unsigned>(bus.read8(memory_dumps[i].address + j)) << "\"";
    }
    std::cout << "]}";
  }
  if (!memory_dumps.empty()) {
    std::cout << "\n  ";
  }
  std::cout << "]";
  if (coverage != nullptr) {
    dump_coverage_json(std::cout, *coverage);
  }
  if (trace_tail != nullptr) {
    dump_trace_tail_json(std::cout, *trace_tail, trace_tail_next);
  }
  std::cout << ",\n  \"suppressed_unknown_accesses\": " << std::dec << bus.suppressed_unknown_access_count();
  std::cout << ",\n  \"unknown_accesses\": [";
  const auto &unknown = bus.unknown_accesses();
  for (std::size_t i = 0; i < unknown.size(); ++i) {
    if (i != 0) {
      std::cout << ",";
    }
    std::cout << "\n    {\"kind\": \"" << unknown_kind(unknown[i].kind) << "\", \"address\": ";
    dump_hex32_json(std::cout, unknown[i].address);
    std::cout << ", \"value\": ";
    dump_hex32_json(std::cout, unknown[i].value);
    std::cout << "}";
  }
  if (!unknown.empty()) {
    std::cout << "\n  ";
  }
  std::cout << "]\n}\n";
}

bool read_file_slice(const std::string &path, std::uint32_t offset, std::uint32_t length,
                     std::vector<std::uint8_t> &bytes, std::string &error) {
  std::FILE *file = std::fopen(path.c_str(), "rb");
  if (!file) {
    error = "failed to open file: " + path;
    return false;
  }

  if (std::fseek(file, 0, SEEK_END) != 0) {
    std::fclose(file);
    error = "failed to determine file size: " + path;
    return false;
  }
  const long file_size = std::ftell(file);
  if (file_size < 0) {
    std::fclose(file);
    error = "failed to determine file size: " + path;
    return false;
  }
  if (static_cast<unsigned long long>(offset) > static_cast<unsigned long long>(file_size)) {
    std::fclose(file);
    error = "file slice offset is past EOF: " + path;
    return false;
  }
  if (static_cast<unsigned long long>(length) > static_cast<unsigned long long>(file_size) - offset) {
    std::fclose(file);
    error = "file slice extends past EOF: " + path;
    return false;
  }
  if (std::fseek(file, static_cast<long>(offset), SEEK_SET) != 0) {
    std::fclose(file);
    error = "failed to seek file: " + path;
    return false;
  }

  bytes.assign(length, 0);
  if (!bytes.empty()) {
    const auto read = std::fread(bytes.data(), 1, bytes.size(), file);
    if (read != bytes.size()) {
      std::fclose(file);
      error = "failed to read requested file slice: " + path;
      return false;
    }
  }

  std::fclose(file);
  return true;
}

bool read_entire_file(const std::string &path, std::vector<std::uint8_t> &bytes, std::string &error) {
  std::FILE *file = std::fopen(path.c_str(), "rb");
  if (!file) {
    error = "failed to open file: " + path;
    return false;
  }

  if (std::fseek(file, 0, SEEK_END) != 0) {
    std::fclose(file);
    error = "failed to determine file size: " + path;
    return false;
  }
  const long file_size = std::ftell(file);
  if (file_size < 0) {
    std::fclose(file);
    error = "failed to determine file size: " + path;
    return false;
  }
  if (std::fseek(file, 0, SEEK_SET) != 0) {
    std::fclose(file);
    error = "failed to seek file: " + path;
    return false;
  }

  bytes.assign(static_cast<std::size_t>(file_size), 0);
  if (!bytes.empty()) {
    const auto read = std::fread(bytes.data(), 1, bytes.size(), file);
    if (read != bytes.size()) {
      std::fclose(file);
      error = "failed to read complete file: " + path;
      return false;
    }
  }

  std::fclose(file);
  return true;
}

bool copy_bytes_to_ram(c33::Bus &bus, std::uint32_t address, const std::vector<std::uint8_t> &bytes, std::string &error) {
  const auto relative = static_cast<unsigned long long>(address - c33::Bus::kRamBase);
  if (address < c33::Bus::kRamBase || relative > bus.ram().size() ||
      bytes.size() > bus.ram().size() - static_cast<std::size_t>(relative)) {
    error = "RAM load does not fit in configured RAM";
    return false;
  }

  std::copy(bytes.begin(), bytes.end(), bus.ram().begin() + static_cast<std::ptrdiff_t>(relative));
  return true;
}

bool load_ram_slice(c33::Bus &bus, const RamLoadRequest &load, std::string &error) {
  std::vector<std::uint8_t> bytes;
  if (!read_file_slice(load.path, load.offset, load.length, bytes, error)) {
    return false;
  }
  return copy_bytes_to_ram(bus, load.address, bytes, error);
}

bool load_nand_boot_page(c33::Bus &bus, const NandBootLoadRequest &load, std::string &error) {
  static constexpr std::uint32_t kNandPageDataSize = 2048u;
  static constexpr std::uint32_t kNandPageSpareSize = 64u;
  static constexpr std::uint32_t kBootGroups = 15u;
  static constexpr std::uint32_t kBootGroupDataSize = 16u;
  static constexpr std::uint32_t kBootGroupRawSize = 17u;
  static constexpr std::uint32_t kBootRawSize = kBootGroups * kBootGroupRawSize;

  const auto page_stride = kNandPageDataSize + kNandPageSpareSize;
  const auto page_offset = static_cast<unsigned long long>(load.page) * page_stride;
  if (page_offset > 0xffffffffull) {
    error = "NAND boot page offset exceeds supported file offset range";
    return false;
  }

  std::vector<std::uint8_t> raw;
  if (!read_file_slice(load.path, static_cast<std::uint32_t>(page_offset), kBootRawSize, raw, error)) {
    return false;
  }

  std::vector<std::uint8_t> bytes;
  bytes.reserve(kBootGroups * kBootGroupDataSize);
  for (std::uint32_t group = 0; group < kBootGroups; ++group) {
    const auto offset = group * kBootGroupRawSize;
    std::uint8_t sum = 0;
    for (std::uint32_t i = 0; i < kBootGroupDataSize; ++i) {
      sum = static_cast<std::uint8_t>(sum + raw[offset + i]);
      bytes.push_back(raw[offset + i]);
    }
    const auto expected = static_cast<std::uint8_t>(~sum);
    const auto actual = raw[offset + kBootGroupDataSize];
    if (actual != expected) {
      error = "NAND boot page checksum mismatch";
      return false;
    }
  }

  return copy_bytes_to_ram(bus, load.address, bytes, error);
}

bool load_nand_raw_boot(c33::Bus &bus, const NandBootLoadRequest &load, std::string &error) {
  static constexpr std::uint32_t kNandPageDataSize = 2048u;
  static constexpr std::uint32_t kNandPageSpareSize = 64u;
  static constexpr std::uint32_t kRawBootSize = 256u;

  const auto page_stride = kNandPageDataSize + kNandPageSpareSize;
  const auto page_offset = static_cast<unsigned long long>(load.page) * page_stride;
  if (page_offset > 0xffffffffull) {
    error = "NAND raw boot page offset exceeds supported file offset range";
    return false;
  }

  std::vector<std::uint8_t> bytes;
  if (!read_file_slice(load.path, static_cast<std::uint32_t>(page_offset), kRawBootSize, bytes, error)) {
    return false;
  }

  return copy_bytes_to_ram(bus, load.address, bytes, error);
}

std::string hex_string(std::uint32_t value, unsigned width) {
  char buffer[16] = {};
  std::snprintf(buffer, sizeof(buffer), "0x%0*x", static_cast<int>(width), value);
  return buffer;
}

bool write_live_status_js(const c33::CpuState &state, c33::Bus &bus, std::uint64_t executed_steps,
                          const LiveStatusRequest &request, std::string &error) {
  static constexpr std::uint32_t kLcdcHorizontalPanelSize = 0x00380042u;
  static constexpr std::uint32_t kLcdcVerticalPanelSize = 0x0038004cu;
  static constexpr std::uint32_t kLcdcMode0 = 0x00380200u;
  static constexpr std::uint32_t kLcdcMode1 = 0x00380202u;
  static constexpr std::uint32_t kLcdcScreenStart = 0x00380210u;

  const auto hsize = static_cast<std::uint32_t>(bus.read16(kLcdcHorizontalPanelSize) & 0x007fu);
  const auto vsize = static_cast<std::uint32_t>(bus.read16(kLcdcVerticalPanelSize) & 0x03ffu);
  const auto mode0 = bus.read16(kLcdcMode0);
  const auto mode1 = bus.read16(kLcdcMode1);
  const auto screen_start = bus.read16(kLcdcScreenStart);
  const auto bpp_bits = static_cast<std::uint32_t>(mode0 & 0x0007u);
  std::uint32_t bpp = 0;
  switch (bpp_bits) {
  case 0u:
    bpp = 1;
    break;
  case 1u:
    bpp = 2;
    break;
  case 2u:
    bpp = 4;
    break;
  case 3u:
    bpp = 8;
    break;
  case 4u:
    bpp = 12;
    break;
  case 5u:
    bpp = 16;
    break;
  default:
    bpp = 0;
    break;
  }

  const auto unknown_total =
      static_cast<std::uint64_t>(bus.unknown_accesses().size()) + bus.suppressed_unknown_access_count();
  const bool external_vram = (screen_start & 0x8000u) != 0;
  const auto saddr = static_cast<std::uint32_t>(screen_start & 0x7fffu);
  const auto source_offset = external_vram ? saddr * 32u : saddr * 2u;
  const char *status = state.faulted ? "faulted" : (state.halted ? "halted" : "running");

  std::FILE *file = std::fopen(request.path.c_str(), "wb");
  if (!file) {
    error = "failed to open live status output: " + request.path;
    return false;
  }

  const auto write_ok = std::fprintf(
                            file,
                            "window.C33EMU_STATUS = {\n"
                            "  version: 1,\n"
                            "  status: \"%s\",\n"
                            "  executedSteps: %llu,\n"
                            "  cycles: %llu,\n"
                            "  pc: \"%s\",\n"
                            "  psr: \"%s\",\n"
                            "  sp: \"%s\",\n"
                            "  halted: %s,\n"
                            "  faulted: %s,\n"
                            "  unknownAccesses: %llu,\n"
                            "  lcdc: {\n"
                            "    width: %u,\n"
                            "    height: %u,\n"
                            "    bpp: %u,\n"
                            "    mode0: \"%s\",\n"
                            "    mode1: \"%s\",\n"
                            "    screenStart: \"%s\",\n"
                            "    source: \"%s\",\n"
                            "    sourceOffset: %u,\n"
                            "    lutPass: %s,\n"
                            "    blank: %s,\n"
                            "    color: %s\n"
                            "  }\n"
                            "};\n",
                            status, static_cast<unsigned long long>(executed_steps),
                            static_cast<unsigned long long>(state.cycles), hex_string(state.pc, 8).c_str(),
                            hex_string(state.psr.value(), 8).c_str(), hex_string(state.sp, 8).c_str(),
                            state.halted ? "true" : "false", state.faulted ? "true" : "false",
                            static_cast<unsigned long long>(unknown_total), (hsize + 1u) * 8u, vsize + 1u, bpp,
                            hex_string(mode0, 4).c_str(), hex_string(mode1, 4).c_str(),
                            hex_string(screen_start, 4).c_str(), external_vram ? "external SDRAM" : "internal VRAM",
                            source_offset, (mode0 & 0x0010u) != 0 ? "true" : "false",
                            (mode1 & 0x0100u) != 0 ? "true" : "false",
                            (mode1 & 0x4000u) != 0 ? "true" : "false") >= 0;
  const auto close_ok = std::fclose(file) == 0;
  if (!write_ok || !close_ok) {
    error = "failed to write live status output: " + request.path;
    return false;
  }
  return true;
}

bool write_vram_image(c33::Bus &bus, const VramImageDumpRequest &dump, std::string &error) {
  static constexpr std::uint32_t kLcdcHorizontalPanelSize = 0x00380042u;
  static constexpr std::uint32_t kLcdcVerticalPanelSize = 0x0038004cu;
  static constexpr std::uint32_t kLcdcMode0 = 0x00380200u;
  static constexpr std::uint32_t kLcdcMode1 = 0x00380202u;
  static constexpr std::uint32_t kLcdcScreenStart = 0x00380210u;
  static constexpr std::uint32_t kLcdcLutBase = 0x00380400u;

  const std::vector<std::uint8_t> *source = &bus.vram();
  std::uint32_t source_offset = dump.offset;
  std::uint32_t width = dump.width;
  std::uint32_t height = dump.height;
  std::uint32_t source_width = dump.width;
  std::uint32_t bpp = dump.bpp;
  std::string source_name = "internal VRAM";
  bool lcdc_lutpass = true;
  bool lcdc_color = false;
  bool lcdc_blank = false;
  std::vector<std::uint8_t> lcdc_palette;

  if (dump.lcdc) {
    const auto hsize = static_cast<std::uint32_t>(bus.read16(kLcdcHorizontalPanelSize) & 0x007fu);
    const auto vsize = static_cast<std::uint32_t>(bus.read16(kLcdcVerticalPanelSize) & 0x03ffu);
    const auto lcdc_width = (hsize + 1u) * 8u;
    const auto lcdc_height = vsize + 1u;
    const auto mode0 = bus.read16(kLcdcMode0);
    const auto mode1 = bus.read16(kLcdcMode1);
    const auto screen_start = bus.read16(kLcdcScreenStart);

    if (width == 0) {
      width = lcdc_width;
    }
    if (height == 0) {
      height = lcdc_height;
    }
    source_width = lcdc_width;
    if (width > lcdc_width || height > lcdc_height) {
      error = "LCDC image dimensions exceed configured panel size";
      return false;
    }

    switch (mode0 & 0x0007u) {
    case 0u:
      bpp = 1;
      break;
    case 1u:
      bpp = 2;
      break;
    case 2u:
      bpp = 4;
      break;
    case 3u:
      bpp = 8;
      break;
    case 4u:
      bpp = 12;
      break;
    case 5u:
      bpp = 16;
      break;
    default:
      error = "LCDC image bpp mode is reserved";
      return false;
    }
    lcdc_lutpass = (mode0 & 0x0010u) != 0;
    lcdc_color = (mode1 & 0x4000u) != 0;
    lcdc_blank = (mode1 & 0x0100u) != 0;

    const auto saddr = static_cast<std::uint32_t>(screen_start & 0x7fffu);
    if ((screen_start & 0x8000u) != 0) {
      source = &bus.sdram();
      source_offset = saddr * 32u;
      source_name = "external SDRAM";
    } else {
      source = &bus.vram();
      source_offset = saddr * 2u;
      source_name = "internal VRAM";
    }

    if (!lcdc_lutpass) {
      lcdc_palette.assign(256u * 3u, 0);
      const auto scale6 = [](std::uint8_t value) -> std::uint8_t {
        return static_cast<std::uint8_t>(static_cast<unsigned>(value) * 255u / 63u);
      };
      for (std::uint32_t index = 0; index < 256u; ++index) {
        const auto rg = bus.read16(kLcdcLutBase + index * 4u);
        const auto blue = bus.read16(kLcdcLutBase + index * 4u + 2u);
        const auto r = scale6(static_cast<std::uint8_t>((rg >> 2u) & 0x3fu));
        const auto g = scale6(static_cast<std::uint8_t>((rg >> 10u) & 0x3fu));
        const auto b = scale6(static_cast<std::uint8_t>((blue >> 2u) & 0x3fu));
        const auto base = static_cast<std::size_t>(index * 3u);
        lcdc_palette[base] = lcdc_color ? r : g;
        lcdc_palette[base + 1u] = g;
        lcdc_palette[base + 2u] = lcdc_color ? b : g;
      }
    }
  } else if (width == 0 || height == 0) {
    error = "VRAM image width and height must be non-zero";
    return false;
  }

  if (bpp != 1 && bpp != 2 && bpp != 4 && bpp != 8 && bpp != 16) {
    error = "VRAM image bpp must be one of 1, 2, 4, 8, or 16";
    return false;
  }

  const auto pixel_count = static_cast<unsigned long long>(width) * height;
  const auto max_source_pixels =
      static_cast<unsigned long long>(height - 1u) * source_width + static_cast<unsigned long long>(width);
  const auto source_bytes = bpp == 16 ? max_source_pixels * 2ull : (max_source_pixels * bpp + 7ull) / 8ull;
  if (source_offset > source->size() || source_bytes > source->size() - source_offset) {
    error = "VRAM image source rectangle exceeds " + source_name + " size";
    return false;
  }
  if (pixel_count > static_cast<unsigned long long>(std::numeric_limits<std::size_t>::max() / 3u)) {
    error = "VRAM image is too large";
    return false;
  }

  std::vector<std::uint8_t> rgb(static_cast<std::size_t>(pixel_count * 3ull), 0);
  const auto &pixels = *source;
  const auto gray_to_rgb = [&](unsigned long long pixel, std::uint8_t value) {
    const auto out = static_cast<std::size_t>(pixel * 3ull);
    rgb[out] = value;
    rgb[out + 1] = value;
    rgb[out + 2] = value;
  };
  const auto lut_to_rgb = [&](unsigned long long pixel, std::uint8_t index) {
    const auto palette_index = static_cast<std::size_t>(index) * 3u;
    const auto out = static_cast<std::size_t>(pixel * 3ull);
    rgb[out] = lcdc_palette[palette_index];
    rgb[out + 1] = lcdc_palette[palette_index + 1u];
    rgb[out + 2] = lcdc_palette[palette_index + 2u];
  };

  if (lcdc_blank) {
    std::fill(rgb.begin(), rgb.end(), 0x00u);
  } else {
    for (unsigned long long pixel = 0; pixel < pixel_count; ++pixel) {
      const auto source_pixel =
          (pixel / width) * static_cast<unsigned long long>(source_width) + (pixel % width);
      if (bpp == 16) {
        const auto src = static_cast<std::size_t>(source_offset + source_pixel * 2ull);
        const auto word =
            static_cast<std::uint16_t>(pixels[src] | (static_cast<std::uint16_t>(pixels[src + 1]) << 8));
        if (dump.lcdc && !lcdc_lutpass && !lcdc_color) {
          lut_to_rgb(pixel, static_cast<std::uint8_t>((word >> 5u) & 0x3fu));
          continue;
        }
        const auto out = static_cast<std::size_t>(pixel * 3ull);
        rgb[out] = static_cast<std::uint8_t>(((word >> 11) & 0x1fu) * 255u / 31u);
        rgb[out + 1] = static_cast<std::uint8_t>(((word >> 5) & 0x3fu) * 255u / 63u);
        rgb[out + 2] = static_cast<std::uint8_t>((word & 0x1fu) * 255u / 31u);
        continue;
      }

      std::uint8_t index = 0;
      if (bpp == 8) {
        index = pixels[static_cast<std::size_t>(source_offset + source_pixel)];
      } else if (bpp == 4) {
        const auto byte = pixels[static_cast<std::size_t>(source_offset + source_pixel / 2ull)];
        index = static_cast<std::uint8_t>((source_pixel & 1ull) == 0 ? (byte >> 4) : byte & 0x0fu);
      } else if (bpp == 2) {
        const auto byte = pixels[static_cast<std::size_t>(source_offset + source_pixel / 4ull)];
        const auto shift = static_cast<unsigned>((3ull - (source_pixel & 3ull)) * 2ull);
        index = static_cast<std::uint8_t>((byte >> shift) & 0x03u);
      } else {
        const auto byte = pixels[static_cast<std::size_t>(source_offset + source_pixel / 8ull)];
        const auto bit = static_cast<unsigned>(7ull - (source_pixel & 7ull));
        index = ((byte >> bit) & 0x01u) != 0 ? 1u : 0u;
      }

      if (dump.lcdc && !lcdc_lutpass) {
        lut_to_rgb(pixel, index);
      } else {
        const auto max_index = (1u << bpp) - 1u;
        gray_to_rgb(pixel, static_cast<std::uint8_t>(static_cast<unsigned>(index) * 255u / max_index));
      }
    }
  }

  std::FILE *file = std::fopen(dump.path.c_str(), "wb");
  if (!file) {
    error = "failed to open VRAM image output: " + dump.path;
    return false;
  }

  bool ok = true;
  if (dump.bmp) {
    if (width > 0x7fffffffu || height > 0x7fffffffu) {
      std::fclose(file);
      error = "VRAM BMP dimensions exceed supported range";
      return false;
    }
    const auto row_stride = ((static_cast<unsigned long long>(width) * 3ull) + 3ull) & ~3ull;
    const auto pixel_bytes = row_stride * height;
    const auto file_size = 14ull + 40ull + pixel_bytes;
    if (file_size > 0xffffffffull) {
      std::fclose(file);
      error = "VRAM BMP image is too large";
      return false;
    }

    std::vector<std::uint8_t> header(54, 0);
    const auto put16 = [&](std::size_t offset, std::uint16_t value) {
      header[offset] = static_cast<std::uint8_t>(value & 0xffu);
      header[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xffu);
    };
    const auto put32 = [&](std::size_t offset, std::uint32_t value) {
      header[offset] = static_cast<std::uint8_t>(value & 0xffu);
      header[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xffu);
      header[offset + 2] = static_cast<std::uint8_t>((value >> 16) & 0xffu);
      header[offset + 3] = static_cast<std::uint8_t>((value >> 24) & 0xffu);
    };
    header[0] = 'B';
    header[1] = 'M';
    put32(2, static_cast<std::uint32_t>(file_size));
    put32(10, 54u);
    put32(14, 40u);
    put32(18, width);
    put32(22, height);
    put16(26, 1u);
    put16(28, 24u);
    put32(34, static_cast<std::uint32_t>(pixel_bytes));
    ok = std::fwrite(header.data(), 1, header.size(), file) == header.size();

    std::vector<std::uint8_t> row(static_cast<std::size_t>(row_stride), 0);
    for (std::uint32_t y = height; ok && y != 0; --y) {
      std::fill(row.begin(), row.end(), 0);
      const auto source_y = static_cast<unsigned long long>(y - 1u);
      for (std::uint32_t x = 0; x < width; ++x) {
        const auto source = static_cast<std::size_t>((source_y * width + x) * 3ull);
        const auto target = static_cast<std::size_t>(x * 3ull);
        row[target] = rgb[source + 2];
        row[target + 1] = rgb[source + 1];
        row[target + 2] = rgb[source];
      }
      ok = std::fwrite(row.data(), 1, row.size(), file) == row.size();
    }
  } else {
    const auto header =
        std::string("P6\n") + std::to_string(width) + " " + std::to_string(height) + "\n255\n";
    ok = std::fwrite(header.data(), 1, header.size(), file) == header.size() &&
         std::fwrite(rgb.data(), 1, rgb.size(), file) == rgb.size();
  }

  const auto close_ok = std::fclose(file) == 0;
  if (!ok || !close_ok) {
    error = "failed to write VRAM image output: " + dump.path;
    return false;
  }

  return true;
}

} // namespace

int main(int argc, char **argv) {
  Options options;
  if (!parse_args(argc, argv, options)) {
    usage();
    return 2;
  }

  c33::Bus bus(options.ram_size);
  if (options.has_max_unknown_accesses) {
    bus.set_unknown_access_limit(options.max_unknown_accesses);
  }
  if (options.has_sdram_size || !options.nand_dump_path.empty()) {
    const auto sdram_size = options.has_sdram_size ? options.sdram_size : (32u * 1024u * 1024u);
    if (sdram_size != 0) {
      bus.set_sdram_size(sdram_size);
    }
  }

  std::string error;
  if (!options.elf_path.empty()) {
    c33emu_cli::ElfLoadResult elf_load;
    if (!c33emu_cli::load_elf32_file(options.elf_path, bus, elf_load, error)) {
      std::cerr << error << "\n";
      return 1;
    }
    if (!options.has_entry && elf_load.has_entry) {
      options.entry = elf_load.entry;
      options.has_entry = true;
    }
  }

  if (!options.rom_path.empty()) {
    std::vector<std::uint8_t> rom;
    if (!read_entire_file(options.rom_path, rom, error)) {
      std::cerr << error << "\n";
      return 1;
    }
    bus.set_rom(std::move(rom));
  }

  if (!options.nand_dump_path.empty()) {
    std::vector<std::uint8_t> nand;
    if (!read_entire_file(options.nand_dump_path, nand, error)) {
      std::cerr << error << "\n";
      return 1;
    }
    bus.set_nand_dump(std::move(nand));
  }

  for (const auto &load : options.ram_loads) {
    if (!load_ram_slice(bus, load, error)) {
      std::cerr << error << "\n";
      return 1;
    }
  }

  for (const auto &load : options.nand_boot_loads) {
    if (!load_nand_boot_page(bus, load, error)) {
      std::cerr << error << "\n";
      return 1;
    }
  }

  for (const auto &load : options.nand_raw_boot_loads) {
    if (!load_nand_raw_boot(bus, load, error)) {
      std::cerr << error << "\n";
      return 1;
    }
  }

  c33::Cpu cpu(bus);
  if (options.has_entry) {
    cpu.state().clear();
    cpu.state().pc = options.entry & 0xfffffffeu;
  } else {
    cpu.reset();
  }

  const auto unknown_total = [&]() {
    return static_cast<std::uint64_t>(bus.unknown_accesses().size()) + bus.suppressed_unknown_access_count();
  };

  CoverageStats coverage;
  std::vector<TraceTailEntry> trace_tail;
  std::size_t trace_tail_next = 0;
  bool pc_outside_armed = !options.has_pc_outside_after_hit;
  std::uint64_t executed_steps = 0;
  if (options.trace_tail != 0) {
    trace_tail.reserve(options.trace_tail);
  }
  if (!options.live_status.path.empty() && !write_live_status_js(cpu.state(), bus, executed_steps, options.live_status, error)) {
    std::cerr << error << "\n";
    return 1;
  }
  for (int i = 0; i < options.steps && !cpu.state().halted && !cpu.state().faulted; ++i) {
    const auto pc = cpu.state().pc;
    if (options.has_pc_outside_after_hit && pc == options.pc_outside_after_hit) {
      pc_outside_armed = true;
    }
    if (should_stop_on_pc(pc, options.stop_pcs)) {
      break;
    }
    if (options.has_pc_outside_range && pc_outside_armed && !pc_in_range(pc, options.pc_outside_range)) {
      break;
    }
    if (options.trace || options.trace_tail != 0) {
      const auto op = bus.fetch16(pc);
      if (options.trace_tail != 0) {
        record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, op);
      }
      if (options.trace) {
        std::cout << std::hex << std::setfill('0') << std::setw(8) << pc << "  " << std::setw(4) << op << "  "
                  << c33::disassemble_basic(op) << "\n";
      }
    }
    const auto unknown_before = unknown_total();
    const auto result = cpu.step();
    executed_steps += 1;
    if (options.coverage) {
      record_coverage(coverage, result.opcode);
    }
    if (!result.ok) {
      std::cerr << result.diagnostic << "\n";
      if (!options.live_status.path.empty()) {
        write_live_status_js(cpu.state(), bus, executed_steps, options.live_status, error);
      }
      if (options.state_json) {
        dump_state_json(cpu.state(), bus, options.memory_dumps, options.coverage ? &coverage : nullptr,
                        options.trace_tail != 0 ? &trace_tail : nullptr, trace_tail_next);
      } else {
        dump_state(cpu.state());
        if (options.coverage) {
          dump_coverage_text(coverage);
        }
      }
      return 1;
    }
    if (options.stop_on_unknown_access && unknown_total() != unknown_before) {
      break;
    }

    for (const auto &dump : options.vram_image_dumps) {
      if (dump.live_interval == 0 || (executed_steps % dump.live_interval) != 0) {
        continue;
      }
      if (!write_vram_image(bus, dump, error)) {
        std::cerr << error << "\n";
        return 1;
      }
    }
    if (!options.live_status.path.empty() && (executed_steps % options.live_status.interval) == 0) {
      if (!write_live_status_js(cpu.state(), bus, executed_steps, options.live_status, error)) {
        std::cerr << error << "\n";
        return 1;
      }
    }
  }

  for (const auto &dump : options.vram_image_dumps) {
    if (!write_vram_image(bus, dump, error)) {
      std::cerr << error << "\n";
      return 1;
    }
  }
  if (!options.live_status.path.empty() && !write_live_status_js(cpu.state(), bus, executed_steps, options.live_status, error)) {
    std::cerr << error << "\n";
    return 1;
  }

  if (options.state_json) {
    dump_state_json(cpu.state(), bus, options.memory_dumps, options.coverage ? &coverage : nullptr,
                    options.trace_tail != 0 ? &trace_tail : nullptr, trace_tail_next);
  } else {
    dump_state(cpu.state());
    if (options.coverage) {
      dump_coverage_text(coverage);
    }
    for (const auto &access : bus.unknown_accesses()) {
      std::cerr << "unknown bus access: " << c33::describe_unknown_access(access) << "\n";
    }
    if (bus.suppressed_unknown_access_count() != 0) {
      std::cerr << "unknown bus accesses suppressed: " << bus.suppressed_unknown_access_count() << "\n";
    }
  }
  return 0;
}
