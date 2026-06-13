#include "elf_loader.hpp"

#include "c33/bus.hpp"
#include "c33/cpu.hpp"
#include "c33/disasm.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <sstream>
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

struct MatrixKeyRequest {
  std::uint8_t row = 0;
  std::uint8_t column = 0;
};

constexpr std::array<std::uint8_t, 64> kDream9288TKeyCodes = {
    0x71, 0x73, 0x39, 0x00, 0x3f, 0x24, 0x09, 0x3b,
    0x02, 0x10, 0x00, 0x00, 0x6f, 0x25, 0x0a, 0x74,
    0x03, 0x11, 0x1e, 0x70, 0x78, 0x26, 0x0b, 0x75,
    0x04, 0x12, 0x1f, 0x2c, 0x57, 0x68, 0x40, 0x76,
    0x05, 0x13, 0x20, 0x2d, 0x01, 0x31, 0x17, 0x79,
    0x06, 0x14, 0x21, 0x2e, 0x1c, 0x32, 0x18, 0x00,
    0x07, 0x15, 0x22, 0x2f, 0x69, 0x67, 0x19, 0x00,
    0x08, 0x16, 0x23, 0x30, 0x6c, 0x6d, 0x72, 0x6a,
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
  std::uint32_t peripheral_quantum = 1;
  std::uint32_t pc_sample_interval = 0;
  std::uint32_t wake_key1_release_steps = 0;
  std::uint32_t matrix_key_release_steps = 0;
  std::uint32_t pc_outside_after_hit = 0;
  std::uint32_t pc_inside_after_hit = 0;
  std::uint64_t steps = 1000;
  LiveStatusRequest live_status;
  bool has_entry = false;
  bool has_sdram_size = false;
  bool has_max_unknown_accesses = false;
  bool has_pc_outside_range = false;
  bool has_pc_outside_after_hit = false;
  bool has_pc_inside_range = false;
  bool has_pc_inside_after_hit = false;
  bool trace = false;
  bool state_json = false;
  bool coverage = false;
  bool stop_on_unknown_access = false;
  bool run_peripherals = false;
  bool wake_key1_on_halt = false;
  bool wake_key1_repeat = false;
  bool fast_forward_delay_loops = false;
  bool skip_wait_loops = false;
  bool compress_wait_skip_steps = false;
  std::vector<MemoryDumpRequest> memory_dumps;
  std::vector<MemoryDumpRequest> memory_watches;
  std::vector<MatrixKeyRequest> matrix_keys;
  std::vector<std::uint32_t> stop_pcs;
  std::vector<std::uint32_t> printf_hook_pcs;
  std::string debug_output_path;
  AddressRange pc_outside_range;
  AddressRange pc_inside_range;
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

struct DelayLoopSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t initial = 0;
  std::uint32_t limit = 0;
  std::uint64_t iterations = 0;
  std::uint64_t instructions = 0;
  bool completed = false;
};

struct PollWaitSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t address = 0;
  std::uint32_t mask = 0;
  std::uint32_t value = 0;
  std::uint32_t count = 0;
  std::uint64_t instructions = 0;
};

struct MemoryCountdownSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t address = 0;
  std::uint32_t count = 0;
  std::uint64_t instructions = 0;
};

struct MemoryIncrementSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t address = 0;
  std::uint32_t initial = 0;
  std::uint32_t limit = 0;
  std::uint64_t iterations = 0;
  std::uint64_t instructions = 0;
};

struct RegisterIncrementSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t initial = 0;
  std::uint32_t limit = 0;
  std::uint64_t iterations = 0;
  std::uint64_t instructions = 0;
};

struct RegisterDecrementDelaySkipResult {
  std::uint32_t pc = 0;
  std::uint32_t initial = 0;
  std::uint64_t iterations = 0;
  std::uint64_t instructions = 0;
};

struct WordCopySkipResult {
  std::uint32_t pc = 0;
  std::uint32_t source = 0;
  std::uint32_t destination = 0;
  std::uint32_t end = 0;
  std::uint32_t final_source = 0;
  std::uint64_t bytes = 0;
  std::uint64_t instructions = 0;
};

struct ByteCopySkipResult {
  std::uint32_t pc = 0;
  std::uint32_t source = 0;
  std::uint32_t destination = 0;
  std::uint32_t final_source = 0;
  std::uint32_t final_destination = 0;
  std::uint64_t bytes = 0;
  std::uint64_t instructions = 0;
};

struct ByteFillSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t destination = 0;
  std::uint32_t final_destination = 0;
  std::uint8_t value = 0;
  std::uint64_t bytes = 0;
  std::uint64_t instructions = 0;
};

struct WordFillSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t destination = 0;
  std::uint32_t final_destination = 0;
  std::uint32_t value = 0;
  std::uint64_t words = 0;
  std::uint64_t bytes = 0;
  std::uint64_t instructions = 0;
};

struct HalfwordCopySkipResult {
  std::uint32_t pc = 0;
  std::uint32_t source = 0;
  std::uint32_t destination = 0;
  std::uint32_t final_source = 0;
  std::uint32_t final_destination = 0;
  std::uint32_t final_index = 0;
  std::uint32_t limit = 0;
  std::uint16_t last = 0;
  std::uint64_t bytes = 0;
  std::uint64_t instructions = 0;
};

struct ByteSumSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t source = 0;
  std::uint32_t initial_index = 0;
  std::uint32_t limit = 0;
  std::uint32_t final_index = 0;
  std::uint32_t initial_sum = 0;
  std::uint32_t final_sum = 0;
  std::uint8_t last = 0;
  std::uint64_t bytes = 0;
  std::uint64_t instructions = 0;
};

struct BitCountSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t input = 0;
  std::uint32_t result = 0;
  std::uint32_t return_pc = 0;
  std::uint64_t instructions = 0;
};

struct BitParity16SkipResult {
  std::uint32_t pc = 0;
  std::uint32_t input = 0;
  std::uint32_t one_bits = 0;
  std::uint32_t result = 0;
  std::uint32_t return_pc = 0;
  std::uint64_t instructions = 0;
};

struct ReadyPollFunctionSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t address = 0;
  std::uint32_t mask = 0;
  std::uint32_t initial_count = 0;
  std::uint32_t final_count = 0;
  std::uint32_t return_pc = 0;
  std::uint64_t instructions = 0;
};

struct NandSpare16ReadSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t page = 0;
  std::uint32_t destination = 0;
  std::uint32_t final_destination = 0;
  std::uint32_t return_pc = 0;
  std::uint8_t last = 0;
  std::uint64_t bytes = 0;
  std::uint64_t instructions = 0;
};

struct NandMarkerCheckSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t page = 0;
  std::uint32_t return_pc = 0;
  std::uint8_t first = 0;
  std::uint8_t second = 0;
  std::uint32_t first_zero_bits = 0;
  std::uint32_t second_zero_bits = 0;
  std::uint32_t result = 0;
  std::uint64_t bytes = 0;
  std::uint64_t instructions = 0;
};

struct NandDmaPageReadSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t page = 0;
  std::uint32_t destination = 0;
  std::uint32_t result = 0;
  std::uint32_t return_pc = 0;
  std::uint64_t bytes = 0;
  std::uint64_t instructions = 0;
};

struct EccBlockCheckSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t page = 0;
  std::uint32_t data = 0;
  std::uint32_t blocks = 0;
  std::uint32_t return_pc = 0;
  std::uint64_t bytes = 0;
  std::uint64_t instructions = 0;
};

struct TableLookupSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t table = 0;
  std::uint32_t key = 0;
  std::uint32_t index = 0;
  std::uint32_t value = 0;
  std::uint32_t next_pc = 0;
  std::uint64_t probes = 0;
  std::uint64_t instructions = 0;
  bool found = false;
};

struct ResourceFatLookupSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t table = 0;
  std::uint32_t key = 0;
  std::uint32_t index = 0;
  std::uint32_t slot = 0;
  std::uint32_t cache_data = 0;
  std::uint32_t result = 0;
  std::uint32_t return_pc = 0;
  std::uint64_t instructions = 0;
};

struct ResourceFatScanSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t start_cursor = 0;
  std::uint32_t final_cursor = 0;
  std::uint32_t start_count = 0;
  std::uint32_t final_count = 0;
  std::uint32_t result = 0;
  std::uint32_t next_pc = 0;
  std::uint64_t iterations = 0;
  std::uint64_t instructions = 0;
  bool zero_found = false;
};

struct ResourceFatCountSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t start_index = 0;
  std::uint32_t final_index = 0;
  std::uint32_t limit = 0;
  std::uint32_t start_zero_count = 0;
  std::uint32_t final_zero_count = 0;
  std::uint32_t last_result = 0;
  std::uint32_t next_pc = 0;
  std::uint64_t iterations = 0;
  std::uint64_t instructions = 0;
};

struct ResourceFatThresholdScanSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t start_index = 0;
  std::uint32_t final_index = 0;
  std::uint32_t lower_bound = 0;
  std::uint32_t table = 0;
  std::uint32_t value = 0;
  std::uint32_t next_pc = 0;
  std::uint64_t iterations = 0;
  std::uint64_t instructions = 0;
  bool found = false;
};

struct ResourceFatCacheHit {
  std::uint32_t entry = 0;
  std::uint32_t key = 0;
  std::uint32_t slot = 0;
  std::uint32_t cache_data = 0;
  std::uint32_t result = 0;
};

struct HeapScanSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t start_index = 0;
  std::uint32_t final_index = 0;
  std::uint32_t limit = 0;
  std::uint32_t start_descriptor = 0;
  std::uint32_t final_descriptor = 0;
  std::uint32_t key = 0;
  std::uint32_t next_pc = 0;
  std::uint64_t iterations = 0;
  std::uint64_t instructions = 0;
  bool found = false;
};

struct WaitSkipStats {
  std::uint64_t count = 0;
  std::uint64_t bytes = 0;
  std::uint64_t instructions = 0;
  std::uint32_t last_source = 0;
  std::uint32_t last_destination = 0;
};

struct PcSampleStats {
  std::uint64_t samples = 0;
  std::uint16_t last_opcode = 0;
};

void usage() {
  std::cerr << "usage: c33emu [--steps N] [--trace] [--trace-tail N] [--coverage] [--state-json]\n"
               "              [--dump-mem ADDR:LEN]\n"
               "              [--ram-size N] [--sdram-size N] [--max-unknown-accesses N]\n"
               "              [--stop-on-unknown-access] [--stop-on-pc ADDR]\n"
               "              [--stop-on-pc-outside ADDR:LEN] [--stop-on-pc-outside-after ADDR]\n"
               "              [--stop-on-pc-inside ADDR:LEN] [--stop-on-pc-inside-after ADDR]\n"
               "              [--watch-mem ADDR:LEN]\n"
               "              [--entry ADDR]\n"
               "              [--load-elf FILE]\n"
               "              [--load-ram-slice ADDR FILE OFFSET LENGTH]\n"
               "              [--load-nand-boot-page ADDR FILE PAGE]\n"
               "              [--dump-vram-bmp FILE WIDTH HEIGHT BPP OFFSET]\n"
               "              [--dump-vram-ppm FILE WIDTH HEIGHT BPP OFFSET]\n"
               "              [--dump-lcdc-bmp FILE WIDTH HEIGHT] (use 0 0 for LCDC size)\n"
               "              [--live-lcdc-bmp FILE WIDTH HEIGHT INTERVAL_STEPS] (use 0 0 for LCDC size)\n"
               "              [--live-status-js FILE INTERVAL_STEPS]\n"
               "              [--run-peripherals] [--peripheral-quantum CYCLES] [--wake-key1-on-halt]\n"
               "              [--wake-key1-release-steps STEPS] [--wake-key1-repeat]\n"
               "              [--fast-forward-delay-loops] [--skip-wait-loops] [--compress-wait-skip-steps]\n"
               "              [--pc-sample-interval STEPS]\n"
               "              [--matrix-key ROW:COL] [--matrix-key-code CODE] [--matrix-key-release-steps STEPS]\n"
               "              [--hook-printf ADDR] [--debug-output FILE]\n"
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

bool parse_u64(const std::string &text, std::uint64_t &value) {
  char *end = nullptr;
  const auto parsed = std::strtoull(text.c_str(), &end, 0);
  if (end == text.c_str() || *end != '\0') {
    return false;
  }
  value = static_cast<std::uint64_t>(parsed);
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

bool parse_matrix_key(const std::string &text, MatrixKeyRequest &key) {
  const auto colon = text.find(':');
  if (colon == std::string::npos) {
    return false;
  }

  std::uint32_t row = 0;
  std::uint32_t column = 0;
  if (!parse_u32(text.substr(0, colon), row) || !parse_u32(text.substr(colon + 1), column)) {
    return false;
  }
  if (row >= 8u || column >= 8u) {
    return false;
  }
  key.row = static_cast<std::uint8_t>(row);
  key.column = static_cast<std::uint8_t>(column);
  return true;
}

bool key_code_to_matrix_key(std::uint8_t code, MatrixKeyRequest &key) {
  if (code == 0) {
    return false;
  }
  for (std::size_t index = 0; index < kDream9288TKeyCodes.size(); ++index) {
    if (kDream9288TKeyCodes[index] != code) {
      continue;
    }
    key.row = static_cast<std::uint8_t>(index / 8u);
    key.column = static_cast<std::uint8_t>(index % 8u);
    return true;
  }
  return false;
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
    } else if (arg == "--run-peripherals") {
      options.run_peripherals = true;
    } else if (arg == "--peripheral-quantum") {
      if (++i >= argc || !parse_u32(argv[i], options.peripheral_quantum) || options.peripheral_quantum == 0) {
        return false;
      }
    } else if (arg == "--wake-key1-on-halt") {
      options.wake_key1_on_halt = true;
    } else if (arg == "--wake-key1-repeat") {
      options.wake_key1_repeat = true;
    } else if (arg == "--fast-forward-delay-loops") {
      options.fast_forward_delay_loops = true;
    } else if (arg == "--skip-wait-loops") {
      options.skip_wait_loops = true;
    } else if (arg == "--compress-wait-skip-steps") {
      options.compress_wait_skip_steps = true;
    } else if (arg == "--pc-sample-interval") {
      if (++i >= argc || !parse_u32(argv[i], options.pc_sample_interval) || options.pc_sample_interval == 0) {
        return false;
      }
    } else if (arg == "--wake-key1-release-steps") {
      if (++i >= argc || !parse_u32(argv[i], options.wake_key1_release_steps)) {
        return false;
      }
    } else if (arg == "--matrix-key") {
      MatrixKeyRequest key;
      if (++i >= argc || !parse_matrix_key(argv[i], key)) {
        return false;
      }
      options.matrix_keys.push_back(key);
    } else if (arg == "--matrix-key-code") {
      std::uint32_t code = 0;
      MatrixKeyRequest key;
      if (++i >= argc || !parse_u32(argv[i], code) || code > 0xffu ||
          !key_code_to_matrix_key(static_cast<std::uint8_t>(code), key)) {
        return false;
      }
      options.matrix_keys.push_back(key);
    } else if (arg == "--matrix-key-release-steps") {
      if (++i >= argc || !parse_u32(argv[i], options.matrix_key_release_steps)) {
        return false;
      }
    } else if (arg == "--stop-on-pc") {
      std::uint32_t pc = 0;
      if (++i >= argc || !parse_u32(argv[i], pc)) {
        return false;
      }
      options.stop_pcs.push_back(pc & 0x0ffffffeu);
    } else if (arg == "--hook-printf") {
      std::uint32_t pc = 0;
      if (++i >= argc || !parse_u32(argv[i], pc)) {
        return false;
      }
      options.printf_hook_pcs.push_back(pc & 0x0ffffffeu);
    } else if (arg == "--debug-output") {
      if (++i >= argc) {
        return false;
      }
      options.debug_output_path = argv[i];
    } else if (arg == "--stop-on-pc-outside") {
      if (++i >= argc || !parse_address_range(argv[i], options.pc_outside_range)) {
        return false;
      }
      options.has_pc_outside_range = true;
    } else if (arg == "--stop-on-pc-outside-after") {
      if (++i >= argc || !parse_u32(argv[i], options.pc_outside_after_hit)) {
        return false;
      }
      options.pc_outside_after_hit &= 0x0ffffffeu;
      options.has_pc_outside_after_hit = true;
    } else if (arg == "--stop-on-pc-inside") {
      if (++i >= argc || !parse_address_range(argv[i], options.pc_inside_range)) {
        return false;
      }
      options.has_pc_inside_range = true;
    } else if (arg == "--stop-on-pc-inside-after") {
      if (++i >= argc || !parse_u32(argv[i], options.pc_inside_after_hit)) {
        return false;
      }
      options.pc_inside_after_hit &= 0x0ffffffeu;
      options.has_pc_inside_after_hit = true;
    } else if (arg == "--dump-mem") {
      if (++i >= argc) {
        return false;
      }
      MemoryDumpRequest dump;
      if (!parse_memory_dump(argv[i], dump)) {
        return false;
      }
      options.memory_dumps.push_back(dump);
    } else if (arg == "--watch-mem") {
      if (++i >= argc) {
        return false;
      }
      MemoryDumpRequest watch;
      if (!parse_memory_dump(argv[i], watch) || watch.length == 0) {
        return false;
      }
      options.memory_watches.push_back(watch);
    } else if (arg == "--steps") {
      if (++i >= argc || !parse_u64(argv[i], options.steps)) {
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

void format_hex32(std::ostream &out, std::uint32_t value);

bool has_pending_external_interrupt(const c33::CpuState &state) {
  if (state.ext.pending || state.delay.pending || state.repeat.active || !state.psr.ie()) {
    return false;
  }
  for (std::size_t index = 0; index < state.external_interrupt.pending.size(); ++index) {
    if (!state.external_interrupt.pending[index]) {
      continue;
    }
    const auto level = static_cast<std::uint8_t>(state.external_interrupt.level[index] & 0x0fu);
    if (level > state.psr.il()) {
      return true;
    }
  }
  return false;
}

std::uint32_t pop_return_address(c33::CpuState &state, c33::Bus &bus) {
  const auto return_pc = bus.read32(state.sp) & 0x0ffffffeu;
  state.sp += 4;
  return return_pc;
}

std::uint32_t count_zero_bits8(std::uint32_t value) {
  value &= 0xffu;
  std::uint32_t zero_bits = 0;
  for (std::uint32_t bit = 0; bit < 8u; ++bit) {
    if ((value & (1u << bit)) == 0) {
      ++zero_bits;
    }
  }
  return zero_bits;
}

std::uint32_t count_one_bits16(std::uint32_t value) {
  value &= 0xffffu;
  std::uint32_t one_bits = 0;
  for (std::uint32_t bit = 0; bit < 16u; ++bit) {
    if ((value & (1u << bit)) != 0) {
      ++one_bits;
    }
  }
  return one_bits;
}

bool plain_memory_range_contains(std::uint32_t base, std::size_t size,
                                 std::uint32_t address, std::uint64_t bytes) {
  if (bytes == 0 || bytes > size || address < base) {
    return false;
  }
  const auto relative = static_cast<std::uint64_t>(address - base);
  return relative <= static_cast<std::uint64_t>(size) - bytes;
}

bool is_plain_memory_write_range(const c33::Bus &bus, std::uint32_t address, std::uint64_t bytes) {
  return plain_memory_range_contains(c33::Bus::kRamBase, bus.ram().size(), address, bytes) ||
         plain_memory_range_contains(c33::Bus::kInternalVramBase, bus.vram().size(), address, bytes) ||
         plain_memory_range_contains(c33::Bus::kExternalSdramBase, bus.sdram().size(), address, bytes);
}

bool is_plain_memory_read_range(const c33::Bus &bus, std::uint32_t address, std::uint64_t bytes) {
  return is_plain_memory_write_range(bus, address, bytes) ||
         plain_memory_range_contains(c33::Bus::kRomBase, bus.rom().size(), address, bytes);
}

void set_io_bit(c33::Bus &bus, std::uint32_t address, std::uint8_t bit) {
  bus.write8(address, static_cast<std::uint8_t>(bus.read8(address) | (1u << bit)));
}

void clear_io_bit(c33::Bus &bus, std::uint32_t address, std::uint8_t bit) {
  bus.write8(address, static_cast<std::uint8_t>(bus.read8(address) & ~(1u << bit)));
}

bool try_fast_forward_delay_loop(c33::Cpu &cpu, c33::Bus &bus, std::uint64_t max_iterations,
                                 DelayLoopSkipResult *skip_result) {
  auto &state = cpu.state();
  if (skip_result != nullptr) {
    *skip_result = {};
  }
  if (max_iterations == 0) {
    return false;
  }
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  if (bus.fetch16(pc) != 0x0000u || bus.fetch16(pc + 2u) != 0x6014u ||
      bus.fetch16(pc + 4u) != 0xad44u || bus.fetch16(pc + 6u) != 0x2a74u ||
      bus.fetch16(pc + 8u) != 0x16fcu) {
    return false;
  }

  const auto initial = static_cast<std::uint16_t>(state.r[4]);
  const auto limit = state.r[7];
  if (limit >= 0xffffu || initial > limit) {
    return false;
  }

  const auto remaining = static_cast<std::uint64_t>(limit - initial + 1u);
  const auto iterations = std::min(remaining, max_iterations);
  const auto final_r4 = static_cast<std::uint32_t>(static_cast<std::uint16_t>(initial + iterations));
  state.r[4] = final_r4;
  state.psr.set_nzvc_sub(final_r4, limit, static_cast<std::uint64_t>(final_r4) - limit);
  state.pc = iterations == remaining ? ((pc + 10u) & 0x0ffffffeu) : pc;
  state.cycles += iterations * 5u;
  if (skip_result != nullptr) {
    skip_result->pc = pc;
    skip_result->initial = initial;
    skip_result->limit = limit;
    skip_result->iterations = iterations;
    skip_result->instructions = iterations * 5u;
    skip_result->completed = iterations == remaining;
  }
  return true;
}

bool try_skip_poll_wait_loop(c33::Cpu &cpu, c33::Bus &bus, PollWaitSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  if (bus.fetch16(pc) != 0x2474u || bus.fetch16(pc + 2u) != 0x3254u ||
      bus.fetch16(pc + 4u) != 0x19fcu || bus.fetch16(pc + 6u) != 0x6416u ||
      bus.fetch16(pc + 8u) != 0x6016u || bus.fetch16(pc + 10u) != 0x6806u ||
      bus.fetch16(pc + 12u) != 0x1b03u || bus.fetch16(pc + 14u) != 0x6c04u ||
      bus.fetch16(pc + 18u) != 0x0640u) {
    return false;
  }

  const auto address = state.r[7];
  const auto mask = state.r[5] & 0xffu;
  if (mask == 0) {
    return false;
  }
  const auto value = bus.read8(address);
  if ((value & mask) != 0) {
    return false;
  }

  skip_result.pc = pc;
  skip_result.address = address;
  skip_result.mask = mask;
  skip_result.value = value;
  skip_result.count = state.r[6];
  skip_result.instructions = 8;

  state.r[4] = 0;
  state.psr.set_nzvc_sub(state.r[6], 0, state.r[6]);
  state.pc = (pc + 18u) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_memory_countdown_loop(c33::Cpu &cpu, c33::Bus &bus,
                                    MemoryCountdownSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  if (bus.fetch16(pc) != 0xc000u || bus.fetch16(pc + 2u) != 0xd9dcu ||
      bus.fetch16(pc + 4u) != 0x30f4u || bus.fetch16(pc + 6u) != 0x6414u ||
      bus.fetch16(pc + 8u) != 0xc000u || bus.fetch16(pc + 10u) != 0xd9dcu ||
      bus.fetch16(pc + 12u) != 0x3cf4u || bus.fetch16(pc + 14u) != 0xc000u ||
      bus.fetch16(pc + 16u) != 0xd9dcu || bus.fetch16(pc + 18u) != 0x30f4u ||
      bus.fetch16(pc + 20u) != 0x6804u) {
    return false;
  }
  const auto branch = bus.fetch16(pc + 22u);
  if (branch != 0x1af5u && branch != 0x1bf5u) {
    return false;
  }
  const bool delayed_branch = branch == 0x1bf5u;

  const auto address = (state.r[15] + 0x000019dcu) & 0x0fffffffu;
  const auto count = bus.read32(address);
  if (count == 0 || count > 0x01000000u) {
    return false;
  }

  skip_result.pc = pc;
  skip_result.address = address;
  skip_result.count = count;
  skip_result.instructions = static_cast<std::uint64_t>(count) * (delayed_branch ? 13u : 12u);

  bus.write32(address, 0);
  state.r[4] = 0;
  if (delayed_branch) {
    state.r[1] = 0;
  }
  state.psr.set_nzvc_sub(0, 0, 0);
  state.pc = (pc + (delayed_branch ? 26u : 24u)) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_memory_increment_loop(c33::Cpu &cpu, c33::Bus &bus,
                                    MemoryIncrementSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 18> kPattern{
      0xc000u, 0xd9dcu, 0x30f4u, 0x2a54u, 0x100eu, 0x0000u,
      0xc000u, 0xd9dcu, 0x30f4u, 0x6014u, 0xc000u, 0xd9dcu,
      0x3cf4u, 0xc000u, 0xd9dcu, 0x30f4u, 0x2a64u, 0x16f4u,
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  const auto address = (state.r[15] + 0x000019dcu) & 0x0fffffffu;
  const auto initial = bus.read32(address);
  const auto limit = state.r[5];
  if (state.r[6] != limit || limit == 0xffffffffu || initial > limit || (limit - initial) > 0x01000000u) {
    return false;
  }

  const auto final = limit + 1u;
  const auto iterations = static_cast<std::uint64_t>(limit - initial) + 1u;
  skip_result.pc = pc;
  skip_result.address = address;
  skip_result.initial = initial;
  skip_result.limit = limit;
  skip_result.iterations = iterations;
  skip_result.instructions = iterations * 18u;

  bus.write32(address, final);
  state.r[4] = final;
  state.psr.set_nzvc_sub(final, limit, static_cast<std::uint64_t>(final) - limit);
  state.pc = (pc + 36u) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_register_increment_loop(c33::Cpu &cpu, c33::Bus &bus,
                                      RegisterIncrementSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  if (bus.fetch16(pc) != 0x2a45u || bus.fetch16(pc + 2u) != 0x15ffu ||
      bus.fetch16(pc + 4u) != 0x6015u) {
    return false;
  }

  const auto initial = state.r[5];
  const auto limit = state.r[4];
  if (initial > limit || (limit - initial) > 0x01000000u) {
    return false;
  }

  const auto iterations = static_cast<std::uint64_t>(limit - initial) + 1u;
  const auto final = limit + 1u;
  skip_result.pc = pc;
  skip_result.initial = initial;
  skip_result.limit = limit;
  skip_result.iterations = iterations;
  skip_result.instructions = iterations * 3u;

  state.r[5] = final;
  state.psr.set_nzvc_add(limit, 1, static_cast<std::uint64_t>(limit) + 1u);
  state.pc = (pc + 6u) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_register_decrement_delay_loop(c33::Cpu &cpu, c33::Bus &bus,
                                            RegisterDecrementDelaySkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;

  const auto finish = [&](std::uint32_t origin_pc, std::uint64_t instructions,
                          std::uint32_t next_pc) {
    skip_result.pc = origin_pc;
    skip_result.initial = state.r[4];
    skip_result.iterations = static_cast<std::uint64_t>(state.r[4]) + 1u;
    skip_result.instructions = instructions;

    state.r[4] = 0xffffffffu;
    state.psr.set_nzvc_sub(0, 1, static_cast<std::uint64_t>(0) - 1u);
    state.pc = next_pc & 0x0ffffffeu;
    state.cycles += instructions;
    state.ext.clear();
    state.delay.clear();
    return true;
  };

  if (state.delay.pending) {
    if (pc < 4u || bus.fetch16(pc) != 0x6414u || bus.fetch16(pc - 2u) != 0x09ffu ||
        bus.fetch16(pc - 4u) != 0x6804u || state.delay.target != ((pc - 4u) & 0x0ffffffeu)) {
      return false;
    }
    const auto initial = state.r[4];
    if (initial == 0 || initial > 0x01000000u) {
      return false;
    }
    return finish(pc, 1u + static_cast<std::uint64_t>(initial) * 3u, pc + 2u);
  }

  if (bus.fetch16(pc) == 0x6804u && bus.fetch16(pc + 2u) == 0x09ffu &&
      bus.fetch16(pc + 4u) == 0x6414u) {
    const auto initial = state.r[4];
    if (initial > 0x01000000u) {
      return false;
    }
    return finish(pc, (static_cast<std::uint64_t>(initial) + 1u) * 3u, pc + 6u);
  }

  if (pc >= 2u && bus.fetch16(pc) == 0x09ffu && bus.fetch16(pc + 2u) == 0x6414u &&
      bus.fetch16(pc - 2u) == 0x6804u) {
    const auto initial = state.r[4];
    if (initial > 0x01000000u) {
      return false;
    }
    return finish(pc, 2u + static_cast<std::uint64_t>(initial) * 3u, pc + 4u);
  }

  return false;
}

bool try_skip_word_copy_loop(c33::Cpu &cpu, c33::Bus &bus, WordCopySkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 8> kPattern{
      0x2a78u, // cmp %r8,%r7
      0x0c02u, // jrlt +4
      0x1e05u, // skip to the return when the range is already copied
      0x316au, // ld.w %r10,[%r6]+
      0x3d8au, // ld.w [%r8]+,%r10
      0x2a78u, // cmp %r8,%r7
      0x0cfdu, // jrlt -6
      0x0640u, // ret
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  const auto source = state.r[6];
  const auto destination = state.r[8];
  const auto end = state.r[7];
  if (destination >= end || ((source | destination | end) & 0x03u) != 0) {
    return false;
  }

  const auto bytes = end - destination;
  if (bytes == 0 || bytes > 16u * 1024u * 1024u) {
    return false;
  }

  const auto words = bytes / 4u;
  if (words == 0 || words * 4u != bytes) {
    return false;
  }

  std::uint32_t read_address = source;
  std::uint32_t write_address = destination;
  std::uint32_t last = 0;
  for (std::uint32_t i = 0; i < words; ++i) {
    last = bus.read32(read_address);
    bus.write32(write_address, last);
    read_address += 4u;
    write_address += 4u;
  }

  skip_result.pc = pc;
  skip_result.source = source;
  skip_result.destination = destination;
  skip_result.end = end;
  skip_result.final_source = read_address;
  skip_result.bytes = bytes;
  skip_result.instructions = 2u + static_cast<std::uint64_t>(words) * 4u;

  state.r[6] = read_address;
  state.r[8] = write_address;
  state.r[10] = last;
  state.psr.set_nzvc_sub(state.r[8], state.r[7], static_cast<std::uint64_t>(state.r[8]) - state.r[7]);
  state.pc = (pc + 14u) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_byte_copy_loop(c33::Cpu &cpu, c33::Bus &bus, ByteCopySkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 4> kPattern{
      0x217au, // ld.b %r10,[%r7]+
      0x356au, // ld.b [%r6]+,%r10
      0x6418u, // sub %r8,1
      0x08fdu, // jrgt -6
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  const auto bytes = state.r[8];
  if (bytes == 0 || bytes > 16u * 1024u * 1024u) {
    return false;
  }

  auto source = state.r[7] & 0x0fffffffu;
  auto destination = state.r[6] & 0x0fffffffu;
  skip_result.pc = pc;
  skip_result.source = source;
  skip_result.destination = destination;
  skip_result.bytes = bytes;
  skip_result.instructions = static_cast<std::uint64_t>(bytes) * 4u;

  for (std::uint32_t i = 0; i < bytes; ++i) {
    const auto value = bus.read8(source);
    bus.write8(destination, value);
    source = (source + 1u) & 0x0fffffffu;
    destination = (destination + 1u) & 0x0fffffffu;
  }

  skip_result.final_source = source;
  skip_result.final_destination = destination;
  state.r[6] = destination;
  state.r[7] = source;
  state.r[8] = 0;
  state.psr.set_nzvc_sub(1, 1, 0);
  state.pc = (pc + 8u) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_nul_terminated_byte_copy_loop(c33::Cpu &cpu, c33::Bus &bus,
                                            ByteCopySkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 4> kPattern{
      0x257au, // ld.ub %r10,[%r7]+
      0x356au, // ld.b [%r6]+,%r10
      0x680au, // cmp %r10,0
      0x1afdu, // jrne -6
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  static constexpr std::uint64_t kMaxBytes = 16u * 1024u * 1024u;
  const auto source = state.r[7] & 0x0fffffffu;
  const auto destination = state.r[6] & 0x0fffffffu;
  std::uint64_t bytes = 0;
  for (; bytes < kMaxBytes; ++bytes) {
    const auto address = source + static_cast<std::uint32_t>(bytes);
    if (address < source || !is_plain_memory_read_range(bus, address, 1u)) {
      return false;
    }
    if (bus.read8(address) == 0) {
      ++bytes;
      break;
    }
  }
  if (bytes == 0 || bytes > kMaxBytes || !is_plain_memory_write_range(bus, destination, bytes)) {
    return false;
  }

  auto read_address = source;
  auto write_address = destination;
  for (std::uint64_t i = 0; i < bytes; ++i) {
    const auto value = bus.read8(read_address);
    bus.write8(write_address, value);
    read_address += 1u;
    write_address += 1u;
  }

  skip_result.pc = pc;
  skip_result.source = source;
  skip_result.destination = destination;
  skip_result.final_source = read_address;
  skip_result.final_destination = write_address;
  skip_result.bytes = bytes;
  skip_result.instructions = bytes * kPattern.size();

  state.r[6] = write_address;
  state.r[7] = read_address;
  state.r[10] = 0;
  state.psr.set_nz(0);
  state.pc = (pc + static_cast<std::uint32_t>(kPattern.size() * 2u)) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_fixed_destination_byte_copy_loop(c33::Cpu &cpu, c33::Bus &bus,
                                               ByteCopySkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 4> kPattern{
      0x2574u, // ld.ub %r4,[%r7]+
      0x3464u, // ld.b [%r6],%r4
      0x6415u, // sub %r5,1
      0x1afdu, // jrne -6
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  const auto bytes = state.r[5];
  if (bytes == 0 || bytes > 16u * 1024u * 1024u) {
    return false;
  }

  auto source = state.r[7] & 0x0fffffffu;
  const auto destination = state.r[6] & 0x0fffffffu;
  skip_result.pc = pc;
  skip_result.source = source;
  skip_result.destination = destination;
  skip_result.bytes = bytes;
  skip_result.instructions = static_cast<std::uint64_t>(bytes) * 4u;

  std::uint8_t last = static_cast<std::uint8_t>(state.r[4] & 0xffu);
  for (std::uint32_t i = 0; i < bytes; ++i) {
    last = bus.read8(source);
    bus.write8(destination, last);
    source = (source + 1u) & 0x0fffffffu;
  }

  skip_result.final_source = source;
  skip_result.final_destination = destination;
  state.r[4] = last;
  state.r[5] = 0;
  state.r[7] = source;
  state.psr.set_nzvc_sub(1, 1, 0);
  state.pc = (pc + 8u) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_byte_fill_loop(c33::Cpu &cpu, c33::Bus &bus, ByteFillSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 3> kRegisterCountPattern{
      0x3564u, // ld.b [%r6]+,%r4
      0x6417u, // sub %r7,1
      0x1afeu, // jrne -4
  };
  bool register_count_pattern = true;
  for (std::size_t i = 0; i < kRegisterCountPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kRegisterCountPattern[i]) {
      register_count_pattern = false;
      break;
    }
  }
  if (register_count_pattern) {
    const auto bytes = state.r[7];
    if (bytes == 0 || bytes > 16u * 1024u * 1024u) {
      return false;
    }

    auto destination = state.r[6] & 0x0fffffffu;
    if (!is_plain_memory_write_range(bus, destination, bytes)) {
      return false;
    }
    const auto value = static_cast<std::uint8_t>(state.r[4] & 0xffu);
    skip_result.pc = pc;
    skip_result.destination = destination;
    skip_result.value = value;
    skip_result.bytes = bytes;
    skip_result.instructions = static_cast<std::uint64_t>(bytes) * 3u;

    for (std::uint32_t i = 0; i < bytes; ++i) {
      bus.write8(destination, value);
      destination = (destination + 1u) & 0x0fffffffu;
    }

    skip_result.final_destination = destination;
    state.r[6] = destination;
    state.r[7] = 0;
    state.psr.set_nzvc_sub(1, 1, 0);
    state.pc = (pc + 6u) & 0x0ffffffeu;
    state.cycles += skip_result.instructions;
    state.ext.clear();
    state.delay.clear();
    return true;
  }

  static constexpr std::array<std::uint16_t, 6> kIndexedPattern{
      0x2254u, // add %r4,%r5
      0x344au, // ld.b [%r4],%r10
      0x6015u, // add %r5,1
      0x2a75u, // cmp %r5,%r7
      0x0dfcu, // jrlt.d -8
      0x2e64u, // ld.w %r4,%r6
  };
  bool indexed_pattern = true;
  for (std::size_t i = 0; i < kIndexedPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kIndexedPattern[i]) {
      indexed_pattern = false;
      break;
    }
  }
  if (indexed_pattern) {
    const auto index = state.r[5];
    const auto limit = state.r[7];
    if ((state.r[4] & 0x0fffffffu) != (state.r[6] & 0x0fffffffu) || index >= limit) {
      return false;
    }

    const auto bytes = limit - index;
    if (bytes > 16u * 1024u * 1024u) {
      return false;
    }

    const auto base = state.r[6] & 0x0fffffffu;
    auto destination = (base + index) & 0x0fffffffu;
    const auto value = static_cast<std::uint8_t>(state.r[10] & 0xffu);
    skip_result.pc = pc;
    skip_result.destination = destination;
    skip_result.value = value;
    skip_result.bytes = bytes;
    skip_result.instructions = static_cast<std::uint64_t>(bytes) * 6u;

    for (std::uint32_t i = 0; i < bytes; ++i) {
      bus.write8(destination, value);
      destination = (destination + 1u) & 0x0fffffffu;
    }

    skip_result.final_destination = destination;
    state.r[4] = state.r[6];
    state.r[5] = limit;
    state.psr.set_nzvc_sub(limit, limit, 0);
    state.pc = (pc + 12u) & 0x0ffffffeu;
    state.cycles += skip_result.instructions;
    state.ext.clear();
    state.delay.clear();
    return true;
  }

  static constexpr std::array<std::uint16_t, 6> kPattern{
      0x6808u, // cmp %r8,0
      0x1804u, // jreq +8
      0x3567u, // ld.b [%r6]+,%r7
      0x6418u, // sub %r8,1
      0x1efcu, // jp -8
      0x0640u, // ret
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  const auto bytes = state.r[8];
  if (bytes == 0 || bytes > 16u * 1024u * 1024u) {
    return false;
  }

  auto destination = state.r[6] & 0x0fffffffu;
  const auto value = static_cast<std::uint8_t>(state.r[7] & 0xffu);
  skip_result.pc = pc;
  skip_result.destination = destination;
  skip_result.value = value;
  skip_result.bytes = bytes;
  skip_result.instructions = static_cast<std::uint64_t>(bytes) * 5u + 2u;

  for (std::uint32_t i = 0; i < bytes; ++i) {
    bus.write8(destination, value);
    destination = (destination + 1u) & 0x0fffffffu;
  }

  skip_result.final_destination = destination;
  state.r[6] = destination;
  state.r[8] = 0;
  state.psr.set_nzvc_sub(0, 0, 0);
  state.pc = (pc + 10u) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_word_fill_loop(c33::Cpu &cpu, c33::Bus &bus, WordFillSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 3> kPattern{
      0x3d65u, // ld.w [%r6]+,%r5
      0x6414u, // sub %r4,1
      0x1afeu, // jrne -4
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  const auto words = state.r[4];
  if (words == 0 || words > 4u * 1024u * 1024u) {
    return false;
  }
  const auto bytes = static_cast<std::uint64_t>(words) * 4u;
  const auto destination = state.r[6] & 0x0fffffffu;
  if (!is_plain_memory_write_range(bus, destination, bytes)) {
    return false;
  }

  const auto value = state.r[5];
  auto write_address = destination;
  for (std::uint32_t i = 0; i < words; ++i) {
    bus.write32(write_address, value);
    write_address += 4u;
  }

  skip_result.pc = pc;
  skip_result.destination = destination;
  skip_result.final_destination = write_address;
  skip_result.value = value;
  skip_result.words = words;
  skip_result.bytes = bytes;
  skip_result.instructions = static_cast<std::uint64_t>(words) * 3u;

  state.r[4] = 0;
  state.r[6] = write_address;
  state.psr.set_nzvc_sub(1, 1, 0);
  state.pc = (pc + 6u) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_halfword_table_copy_loop(c33::Cpu &cpu, c33::Bus &bus,
                                       HalfwordCopySkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 11> kPattern{
      0x8c15u, // sll %r5,1
      0x2e56u, // ld.w %r6,%r5
      0x2216u, // add %r6,%r1
      0x3094u, // ld.w %r4,[%r9]
      0x2245u, // add %r5,%r4
      0x2c54u, // ld.uh %r4,[%r5]
      0x3864u, // ld.h [%r6],%r4
      0x6017u, // add %r7,1
      0x2aa7u, // cmp %r7,%r10
      0x0ff7u, // jrle.d back to loop
      0x2e75u, // ld.w %r5,%r7 (delay slot)
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  const auto index = state.r[7];
  const auto limit = state.r[10];
  if (state.r[5] != index || index > limit) {
    return false;
  }

  const auto iterations = static_cast<std::uint64_t>(limit) - index + 1u;
  const auto bytes = iterations * 2u;
  if (bytes == 0 || bytes > 16u * 1024u * 1024u) {
    return false;
  }

  const auto source_base = bus.read32(state.r[9]) & 0x0fffffffu;
  const auto destination_base = state.r[1] & 0x0fffffffu;
  skip_result.pc = pc;
  skip_result.source = (source_base + index * 2u) & 0x0fffffffu;
  skip_result.destination = (destination_base + index * 2u) & 0x0fffffffu;
  skip_result.limit = limit;
  skip_result.bytes = bytes;
  skip_result.instructions = iterations * kPattern.size();

  std::uint16_t last = 0;
  for (std::uint64_t offset = 0; offset < iterations; ++offset) {
    const auto current_index = index + static_cast<std::uint32_t>(offset);
    const auto source = (source_base + current_index * 2u) & 0x0fffffffu;
    const auto destination = (destination_base + current_index * 2u) & 0x0fffffffu;
    last = bus.read16(source);
    bus.write16(destination, last);
  }

  const auto final_index = limit + 1u;
  const auto last_index = limit;
  skip_result.final_index = final_index;
  skip_result.last = last;
  state.r[4] = last;
  state.r[5] = final_index;
  state.r[6] = (destination_base + last_index * 2u) & 0x0fffffffu;
  state.r[7] = final_index;
  state.psr.set_nzvc_sub(final_index, limit, static_cast<std::uint64_t>(final_index) - limit);
  state.psr.set_nz(final_index);
  state.pc = (pc + static_cast<std::uint32_t>(kPattern.size() * 2u)) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_linear_halfword_copy_loop(c33::Cpu &cpu, c33::Bus &bus,
                                        HalfwordCopySkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 4> kPattern{
      0x2d7au, // ld.uh %r10,[%r7]+
      0x396au, // ld.h [%r6]+,%r10
      0x6428u, // sub %r8,2
      0x08fdu, // jrgt back to loop
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  const auto remaining = state.r[8];
  if (remaining == 0 || remaining > 16u * 1024u * 1024u) {
    return false;
  }

  const auto iterations = (static_cast<std::uint64_t>(remaining) + 1u) / 2u;
  const auto bytes = iterations * 2u;
  const auto source = state.r[7] & 0x0fffffffu;
  const auto destination = state.r[6] & 0x0fffffffu;
  if (((source | destination) & 1u) != 0 || !is_plain_memory_read_range(bus, source, bytes) ||
      !is_plain_memory_write_range(bus, destination, bytes)) {
    return false;
  }

  std::uint16_t last = 0;
  auto read_address = source;
  auto write_address = destination;
  for (std::uint64_t i = 0; i < iterations; ++i) {
    last = bus.read16(read_address);
    bus.write16(write_address, last);
    read_address += 2u;
    write_address += 2u;
  }

  const auto before_final_sub = static_cast<std::uint32_t>(remaining - static_cast<std::uint32_t>((iterations - 1u) * 2u));
  const auto final_remaining = static_cast<std::uint32_t>(before_final_sub - 2u);

  skip_result.pc = pc;
  skip_result.source = source;
  skip_result.destination = destination;
  skip_result.final_source = read_address;
  skip_result.final_destination = write_address;
  skip_result.limit = remaining;
  skip_result.final_index = final_remaining;
  skip_result.last = last;
  skip_result.bytes = bytes;
  skip_result.instructions = iterations * kPattern.size();

  state.r[6] = write_address;
  state.r[7] = read_address;
  state.r[8] = final_remaining;
  state.r[10] = last;
  state.psr.set_nzvc_sub(before_final_sub, 2u, static_cast<std::uint64_t>(before_final_sub) - 2u);
  state.pc = (pc + static_cast<std::uint32_t>(kPattern.size() * 2u)) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_eight_slot_table_lookup_loop(c33::Cpu &cpu, c33::Bus &bus,
                                           TableLookupSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 14> kPattern{
      0x8c24u, // sll %r4,2
      0x2254u, // add %r4,%r5
      0x2e46u, // ld.w %r6,%r4
      0x8c26u, // sll %r6,2
      0x2e64u, // ld.w %r4,%r6
      0x2274u, // add %r4,%r7
      0x3044u, // ld.w %r4,[%r4]
      0x2a14u, // cmp %r4,%r1
      0xc000u, // ext 0
      0x198au, // xjreq.d found
      0x6015u, // add %r5,1 (delay slot)
      0x6875u, // cmp %r5,7
      0x17f4u, // jrule.d loop
      0x2e54u, // ld.w %r4,%r5 (delay slot)
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  const auto start_index = state.r[5];
  if (start_index > 7u) {
    return false;
  }

  static constexpr std::uint32_t kFoundPcDelta = 0x126u;
  const auto key = state.r[1];
  const auto table = state.r[7] & 0x0fffffffu;
  std::uint32_t selected_index = start_index;
  std::uint32_t selected_value = 0;
  bool found = false;
  std::uint64_t probes = 0;
  for (std::uint32_t index = start_index; index <= 7u; ++index) {
    ++probes;
    const auto entry_offset = index * 20u;
    const auto value = bus.read32((table + entry_offset) & 0x0fffffffu);
    selected_index = index;
    selected_value = value;
    if (value == key) {
      found = true;
      break;
    }
  }

  skip_result.pc = pc;
  skip_result.table = table;
  skip_result.key = key;
  skip_result.index = selected_index;
  skip_result.value = selected_value;
  skip_result.found = found;
  skip_result.probes = probes;
  skip_result.instructions = probes * kPattern.size();

  const auto scaled_index = selected_index * 20u;
  state.r[4] = found ? selected_value : 8u;
  state.r[5] = found ? (selected_index + 1u) : 8u;
  state.r[6] = scaled_index;
  if (found) {
    state.psr.set_nzvc_add(selected_index, 1, static_cast<std::uint64_t>(selected_index) + 1u);
    state.pc = (pc + kFoundPcDelta) & 0x0ffffffeu;
  } else {
    state.psr.set_nzvc_sub(8, 7, 1);
    state.psr.set_nz(state.r[4]);
    state.pc = (pc + static_cast<std::uint32_t>(kPattern.size() * 2u)) & 0x0ffffffeu;
  }
  skip_result.next_pc = state.pc;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool lookup_resource_fat_cache_hit(c33::Bus &bus, std::uint32_t index,
                                   ResourceFatCacheHit &hit) {
  static constexpr std::uint32_t kFatKeyBaseAddress = 0x0229e024u;
  static constexpr std::uint32_t kCacheTableAddress = 0x0229e098u;
  static constexpr std::uint32_t kCacheEntrySize = 20u;

  hit = {};
  const auto key = (bus.read32(kFatKeyBaseAddress) + ((index & 0xffffu) >> 8u)) & 0x0fffffffu;
  const auto low_index = index & 0xffu;
  for (std::uint32_t slot = 0; slot < 8u; ++slot) {
    const auto entry = kCacheTableAddress + slot * kCacheEntrySize;
    if (bus.read32(entry) != key) {
      continue;
    }

    const auto cache_data = bus.read32(entry + 4u) & 0x0fffffffu;
    if (cache_data < c33::Bus::kExternalSdramBase || cache_data > 0x02ffff00u) {
      return false;
    }

    hit.entry = entry;
    hit.key = key;
    hit.slot = slot;
    hit.cache_data = cache_data;
    hit.result = static_cast<std::uint32_t>(bus.read16((cache_data + low_index * 2u) & 0x0fffffffu));
    return true;
  }

  return false;
}

void bump_resource_fat_cache_use(c33::Bus &bus, const ResourceFatCacheHit &hit) {
  const auto use_count = bus.read32(hit.entry + 8u);
  bus.write32(hit.entry + 8u, use_count + 1u);
}

bool try_skip_resource_fat_cache_hit_function(c33::Cpu &cpu, c33::Bus &bus,
                                              ResourceFatLookupSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  if (pc != 0x02152da4u) {
    return false;
  }
  static constexpr std::array<std::uint16_t, 13> kPattern{
      0x0203u, // pushn %r3
      0x8404u, // sub %sp,0x10
      0xa966u, // ld.h %r6,%r6
      0x5c06u, // ld.w [%sp+0x0],%r6
      0xad77u, // ld.uh %r7,%r7
      0x5c17u, // ld.w [%sp+0x4],%r7
      0xd14fu, // ext 0x114f
      0xc038u, // ext 0x38
      0x2cf4u, // ld.uh %r4,[0x0229e038]
      0x6024u, // add %r4,2
      0x2a47u, // cmp %r7,%r4
      0xc002u, // ext 0x2
      0x0b4eu, // jrge.d invalid
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  static constexpr std::uint32_t kFatLimitAddress = 0x0229e038u;
  static constexpr std::uint32_t kFatModeAddress = 0x0229e03cu;
  static constexpr std::uint32_t kCacheTableAddress = 0x0229e098u;
  static constexpr std::uint32_t kCacheEntrySize = 20u;

  if (bus.read8(kFatModeAddress) == 1u) {
    return false;
  }

  const auto index = state.r[7] & 0xffffu;
  const auto limit = static_cast<std::uint32_t>(bus.read16(kFatLimitAddress)) + 2u;
  if (index <= 1u || index >= limit) {
    return false;
  }

  ResourceFatCacheHit hit;
  if (!lookup_resource_fat_cache_hit(bus, index, hit)) {
    return false;
  }
  bump_resource_fat_cache_use(bus, hit);

  skip_result.pc = pc;
  skip_result.table = kCacheTableAddress;
  skip_result.key = hit.key;
  skip_result.index = index;
  skip_result.slot = hit.slot;
  skip_result.cache_data = hit.cache_data;
  skip_result.result = hit.result;
  skip_result.instructions = 70u;

  state.r[4] = hit.result;
  state.r[5] = hit.cache_data;
  state.r[6] = hit.slot * kCacheEntrySize;
  state.r[7] = kCacheTableAddress;
  state.psr.set_nz(hit.result);
  skip_result.return_pc = pop_return_address(state, bus);
  state.pc = skip_result.return_pc;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_resource_fat_scan_cache_hits_loop(c33::Cpu &cpu, c33::Bus &bus,
                                                ResourceFatScanSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  if (pc != 0x02152c9cu) {
    return false;
  }
  static constexpr std::array<std::uint16_t, 14> kPattern{
      0xd14fu, // ext 0x114f
      0xc04cu, // ext 0x4c
      0x2cf4u, // ld.uh %r4,[0x0229e04c]
      0x6014u, // add %r4,1
      0xd14fu, // ext 0x114f
      0xc04cu, // ext 0x4c
      0x38f4u, // ld.h [0x0229e04c],%r4
      0xad44u, // ld.uh %r4,%r4
      0x2a24u, // cmp %r4,%r2
      0x1505u, // jrult.d no-wrap
      0x6c24u, // ld.w %r4,2
      0xd14fu, // ext 0x114f
      0xc04cu, // ext 0x4c
      0x38f4u, // ld.h [0x0229e04c],%r4
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  static constexpr std::uint32_t kFatLimitAddress = 0x0229e038u;
  static constexpr std::uint32_t kFatModeAddress = 0x0229e03cu;
  static constexpr std::uint32_t kFatCursorAddress = 0x0229e04cu;
  static constexpr std::uint32_t kLoopHeadPc = 0x02152c9cu;
  static constexpr std::uint32_t kAfterIncrementPc = 0x02152cbau;
  static constexpr std::uint32_t kFoundZeroPc = 0x02152cdau;
  static constexpr std::uint32_t kMaxBatch = 4096u;

  if (bus.read8(kFatModeAddress) == 1u) {
    return false;
  }

  const auto scan_limit = static_cast<std::uint32_t>(bus.read16(kFatLimitAddress));
  const auto wrap_limit = scan_limit + 2u;
  if ((state.r[2] & 0xffffu) != wrap_limit || scan_limit == 0) {
    return false;
  }

  auto scan_count = state.r[1] & 0xffffu;
  auto cursor = static_cast<std::uint32_t>(bus.read16(kFatCursorAddress));
  const auto start_count = scan_count;
  const auto start_cursor = cursor;
  std::uint32_t last_result = state.r[4];
  bool zero_found = false;
  bool needs_firmware_lookup = false;
  bool scan_finished = false;
  std::uint64_t iterations = 0;

  while (iterations < kMaxBatch) {
    cursor = (cursor + 1u) & 0xffffu;
    if (cursor >= wrap_limit) {
      cursor = 2u;
    }
    scan_count = (scan_count + 1u) & 0xffffu;
    iterations += 1u;

    if (scan_count >= scan_limit) {
      scan_finished = true;
      break;
    }

    ResourceFatCacheHit hit;
    if (!lookup_resource_fat_cache_hit(bus, cursor, hit)) {
      needs_firmware_lookup = true;
      break;
    }

    bump_resource_fat_cache_use(bus, hit);
    last_result = hit.result;
    if (hit.result == 0u) {
      zero_found = true;
      break;
    }
  }

  if (iterations == 0) {
    return false;
  }

  bus.write16(kFatCursorAddress, static_cast<std::uint16_t>(cursor & 0xffffu));
  skip_result.pc = pc;
  skip_result.start_cursor = start_cursor;
  skip_result.final_cursor = cursor;
  skip_result.start_count = start_count;
  skip_result.final_count = scan_count;
  skip_result.result = last_result;
  skip_result.iterations = iterations;
  skip_result.zero_found = zero_found;
  skip_result.instructions = iterations * 90u;

  state.r[1] = scan_count;
  state.r[2] = wrap_limit;
  state.r[4] = last_result;
  state.psr.set_nzvc_sub(last_result, 0, last_result);
  if (zero_found) {
    state.pc = kFoundZeroPc;
  } else if (needs_firmware_lookup || scan_finished) {
    state.pc = kAfterIncrementPc;
  } else {
    state.pc = kLoopHeadPc;
  }
  skip_result.next_pc = state.pc;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_resource_fat_count_cache_hits_loop(c33::Cpu &cpu, c33::Bus &bus,
                                                 ResourceFatCountSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  if (pc != 0x0214e2c8u) {
    return false;
  }
  static constexpr std::array<std::uint16_t, 17> kPattern{
      0xc000u, // ext 0x0
      0xc025u, // ext 0x25
      0x1d6cu, // call.d 0x02152da4
      0x2e07u, // ld.w %r7,%r0
      0xad44u, // ld.uh %r4,%r4
      0x6804u, // cmp %r4,0
      0x1b06u, // jrne.d nonzero
      0x2e04u, // ld.w %r4,%r0
      0x2e24u, // ld.w %r4,%r2
      0x6014u, // add %r4,1
      0xad42u, // ld.uh %r2,%r4
      0x2e04u, // ld.w %r4,%r0
      0x6014u, // add %r4,1
      0xad40u, // ld.uh %r0,%r4
      0x2a10u, // cmp %r0,%r1
      0x15f1u, // jrult.d loop
      0x6c06u, // ld.w %r6,0
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  static constexpr std::uint32_t kFatLimitAddress = 0x0229e038u;
  static constexpr std::uint32_t kFatModeAddress = 0x0229e03cu;
  static constexpr std::uint32_t kCacheTableAddress = 0x0229e098u;
  static constexpr std::uint32_t kAfterLoopPc = 0x0214e2eau;
  static constexpr std::uint64_t kInstructionsPerIteration = 90u;
  static constexpr std::uint32_t kMaxBatch = 65536u;

  if (bus.read8(kFatModeAddress) == 1u) {
    return false;
  }

  const auto expected_limit = (static_cast<std::uint32_t>(bus.read16(kFatLimitAddress)) + 2u) & 0xffffu;
  auto index = state.r[0] & 0xffffu;
  const auto limit = state.r[1] & 0xffffu;
  if (limit != expected_limit || index >= limit || limit < 2u) {
    return false;
  }

  const auto start_index = index;
  auto zero_count = state.r[2] & 0xffffu;
  const auto start_zero_count = zero_count;
  ResourceFatCacheHit last_hit;
  std::uint32_t last_result = state.r[4] & 0xffffu;
  std::uint64_t iterations = 0;

  while (iterations < kMaxBatch && index < limit) {
    ResourceFatCacheHit hit;
    if (!lookup_resource_fat_cache_hit(bus, index, hit)) {
      break;
    }

    bump_resource_fat_cache_use(bus, hit);
    last_hit = hit;
    last_result = hit.result & 0xffffu;
    if (last_result == 0u) {
      zero_count = (zero_count + 1u) & 0xffffu;
    }

    index = (index + 1u) & 0xffffu;
    ++iterations;
  }

  if (iterations == 0) {
    return false;
  }

  skip_result.pc = pc;
  skip_result.start_index = start_index;
  skip_result.final_index = index;
  skip_result.limit = limit;
  skip_result.start_zero_count = start_zero_count;
  skip_result.final_zero_count = zero_count;
  skip_result.last_result = last_result;
  skip_result.iterations = iterations;
  skip_result.instructions = iterations * kInstructionsPerIteration;

  state.r[0] = index;
  state.r[2] = zero_count;
  state.r[4] = index;
  state.r[5] = last_hit.cache_data;
  state.r[6] = 0;
  state.r[7] = kCacheTableAddress;
  state.psr.set_nzvc_sub(index, limit, static_cast<std::uint64_t>(index) - limit);
  state.pc = index < limit ? pc : kAfterLoopPc;
  skip_result.next_pc = state.pc;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_resource_fat_threshold_scan_loop(c33::Cpu &cpu, c33::Bus &bus,
                                               ResourceFatThresholdScanSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  if (pc != 0x021551cau) {
    return false;
  }
  static constexpr std::array<std::uint16_t, 22> kPattern{
      0xd14fu, // ext 0x114f
      0xc16cu, // ext 0x16c
      0x30f4u, // ld.w %r4,[0x0229e16c]
      0x2a41u, // cmp %r1,%r4
      0x1512u, // jrult.d done
      0x2e15u, // ld.w %r5,%r1
      0xd279u, // ext 0x1279
      0xda28u, // ext 0x1a28
      0x30f4u, // ld.w %r4,[0x024f3a28]
      0x8c15u, // sll %r5,1
      0x2245u, // add %r5,%r4
      0x2c54u, // ld.uh %r4,[%r5]
      0xc3ffu, // ext 0x3ff
      0x6ad4u, // cmp %r4,0xffed
      0x11f2u, // jrugt.d loop
      0x6411u, // sub %r1,1
      0x6011u, // add %r1,1
      0x2e14u, // ld.w %r4,%r1
      0x6014u, // add %r4,1
      0xd14fu, // ext 0x114f
      0xc17cu, // ext 0x17c
      0x38f4u, // ld.h [0x0229e17c],%r4
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  static constexpr std::uint32_t kLowerBoundAddress = 0x0229e16cu;
  static constexpr std::uint32_t kTablePointerAddress = 0x024f3a28u;
  static constexpr std::uint32_t kFoundNextAddress = 0x0229e17cu;
  static constexpr std::uint32_t kNextPc = 0x021551f6u;
  static constexpr std::uint32_t kThreshold = 0xffedu;
  static constexpr std::uint32_t kMaxIterations = 65536u;
  static constexpr std::uint64_t kInstructionsPerIteration = 16u;

  const auto lower_bound = bus.read32(kLowerBoundAddress);
  const auto table = bus.read32(kTablePointerAddress) & 0x0fffffffu;
  auto index = state.r[1];
  if (index >= kMaxIterations || lower_bound >= kMaxIterations) {
    return false;
  }

  const auto start_index = index;
  auto value = state.r[4] & 0xffffu;
  std::uint64_t iterations = 0;
  bool found = false;
  bool below_lower_bound = false;
  std::uint32_t last_entry_address = table + (index << 1u);

  while (iterations < kMaxIterations) {
    if (index < lower_bound) {
      below_lower_bound = true;
      break;
    }
    const auto entry_address = table + (index << 1u);
    if (!is_plain_memory_read_range(bus, entry_address, 2u)) {
      return false;
    }
    value = bus.read16(entry_address);
    last_entry_address = entry_address;
    ++iterations;
    if (value <= kThreshold) {
      found = true;
      break;
    }
    if (index == 0u) {
      return false;
    }
    index -= 1u;
  }

  if (iterations == 0 && !below_lower_bound) {
    return false;
  }

  skip_result.pc = pc;
  skip_result.start_index = start_index;
  skip_result.final_index = index;
  skip_result.lower_bound = lower_bound;
  skip_result.table = table;
  skip_result.value = value;
  skip_result.iterations = iterations;
  skip_result.instructions = iterations * kInstructionsPerIteration;
  skip_result.found = found;
  skip_result.next_pc = kNextPc;

  state.r[1] = index;
  if (below_lower_bound) {
    state.r[4] = lower_bound;
    state.r[5] = index;
    state.psr.set_nzvc_sub(index, lower_bound, static_cast<std::uint64_t>(index) - lower_bound);
  } else {
    bus.write16(kFoundNextAddress, static_cast<std::uint16_t>((index + 1u) & 0xffffu));
    state.r[4] = (index + 1u) & 0xffffffffu;
    state.r[5] = last_entry_address & 0x0fffffffu;
    state.psr.set_nz(state.r[4]);
  }
  state.pc = kNextPc;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_heap_alloc_scan_miss_loop(c33::Cpu &cpu, c33::Bus &bus,
                                        HeapScanSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  if (pc != 0x02179a3au) {
    return false;
  }
  static constexpr std::array<std::uint16_t, 12> kPattern{
      0xc004u, // ext 0x4
      0x3015u, // ld.w %r5,[%r1+4]
      0x2e54u, // ld.w %r4,%r5
      0x7014u, // and %r4,1
      0x1b2eu, // jrne.d miss tail
      0x2e64u, // ld.w %r4,%r6
      0x6034u, // add %r4,3
      0x2e40u, // ld.w %r0,%r4
      0x73c0u, // xand %r0,~3
      0x2a05u, // cmp %r5,%r0
      0x1528u, // jrult.d miss tail
      0x2e53u, // ld.w %r3,%r5
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  static constexpr std::uint32_t kHeapCountAddress = 0x022ad22cu;
  static constexpr std::uint32_t kLoopPc = 0x02179a3au;
  static constexpr std::uint32_t kEndPc = 0x02179aacu;
  static constexpr std::uint32_t kMaxBatch = 4096u;

  const auto request = (state.r[6] + 3u) & ~3u;
  if (request == 0 || request < state.r[6]) {
    return false;
  }

  const auto limit = bus.read32(kHeapCountAddress);
  auto index = state.r[8];
  auto descriptor = state.r[1] & 0x0fffffffu;
  if (index >= limit || limit > 1024u * 1024u) {
    return false;
  }

  const auto start_index = index;
  const auto start_descriptor = descriptor;
  bool found = false;
  std::uint64_t iterations = 0;
  while (iterations < kMaxBatch && index < limit) {
    const auto size_flags = bus.read32((descriptor + 4u) & 0x0fffffffu);
    if ((size_flags & 1u) == 0 && size_flags >= request) {
      found = true;
      break;
    }
    ++index;
    descriptor = (descriptor - 8u) & 0x0fffffffu;
    ++iterations;
  }

  if (iterations == 0) {
    return false;
  }

  skip_result.pc = pc;
  skip_result.start_index = start_index;
  skip_result.final_index = index;
  skip_result.limit = limit;
  skip_result.start_descriptor = start_descriptor;
  skip_result.final_descriptor = descriptor;
  skip_result.key = request;
  skip_result.iterations = iterations;
  skip_result.found = found;
  skip_result.instructions = iterations * 20u;

  state.r[1] = descriptor;
  state.r[7] = limit;
  state.r[8] = index;
  state.psr.set_nzvc_sub((descriptor + 8u) & 0x0fffffffu, 8u, descriptor);
  state.pc = (found || index < limit) ? kLoopPc : kEndPc;
  skip_result.next_pc = state.pc;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_heap_free_scan_miss_loop(c33::Cpu &cpu, c33::Bus &bus,
                                       HeapScanSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  if (pc != 0x02179c7eu) {
    return false;
  }
  static constexpr std::array<std::uint16_t, 18> kPattern{
      0x3004u, // ld.w %r4,[%r0]
      0x2a46u, // cmp %r6,%r4
      0xc000u, // ext 0x0
      0x1b87u, // xjrne.d miss tail
      0x2e58u, // ld.w %r8,%r5
      0xc004u, // ext 0x4
      0x3004u, // ld.w %r4,[%r0+4]
      0x2e41u, // ld.w %r1,%r4
      0x73e1u, // xand %r1,~1
      0xc004u, // ext 0x4
      0x3c01u, // ld.w [%r0+4],%r1
      0x2e84u, // ld.w %r4,%r8
      0x6414u, // sub %r4,1
      0x2a42u, // cmp %r2,%r4
      0x1b31u, // jrne.d
      0x6802u, // cmp %r2,0
      0xd156u, // ext 0x1156
      0xd22cu, // ext 0x122c
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }
  static constexpr std::array<std::uint16_t, 8> kMissTailPattern{
      0x6012u, // add %r2,1
      0xd156u, // ext 0x1156
      0xd22cu, // ext 0x122c
      0x30f5u, // ld.w %r5,[0x022ad22c]
      0x2a52u, // cmp %r2,%r5
      0xdfffu, // ext 0x1fff
      0x1570u, // xjrult.d loop
      0x6480u, // sub %r0,8
  };
  for (std::size_t i = 0; i < kMissTailPattern.size(); ++i) {
    if (bus.fetch16(0x02179d92u + static_cast<std::uint32_t>(i * 2u)) != kMissTailPattern[i]) {
      return false;
    }
  }

  static constexpr std::uint32_t kHeapCountAddress = 0x022ad22cu;
  static constexpr std::uint32_t kLoopPc = 0x02179c7eu;
  static constexpr std::uint32_t kEndPc = 0x02179da2u;
  static constexpr std::uint32_t kMaxBatch = 4096u;

  const auto limit = bus.read32(kHeapCountAddress);
  auto index = state.r[2];
  auto descriptor = state.r[0] & 0x0fffffffu;
  const auto target = state.r[6];
  if (index >= limit || limit > 1024u * 1024u) {
    return false;
  }

  const auto start_index = index;
  const auto start_descriptor = descriptor;
  bool found = false;
  std::uint64_t iterations = 0;
  while (iterations < kMaxBatch && index < limit) {
    if (bus.read32(descriptor) == target) {
      found = true;
      break;
    }
    ++index;
    descriptor = (descriptor - 8u) & 0x0fffffffu;
    ++iterations;
  }

  if (iterations == 0) {
    return false;
  }

  skip_result.pc = pc;
  skip_result.start_index = start_index;
  skip_result.final_index = index;
  skip_result.limit = limit;
  skip_result.start_descriptor = start_descriptor;
  skip_result.final_descriptor = descriptor;
  skip_result.key = target;
  skip_result.iterations = iterations;
  skip_result.found = found;
  skip_result.instructions = iterations * 16u;

  state.r[0] = descriptor;
  state.r[2] = index;
  state.r[5] = limit;
  state.r[8] = limit;
  state.psr.set_nzvc_sub((descriptor + 8u) & 0x0fffffffu, 8u, descriptor);
  state.pc = (found || index < limit) ? kLoopPc : kEndPc;
  skip_result.next_pc = state.pc;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_counted_byte_copy_function(c33::Cpu &cpu, c33::Bus &bus,
                                         ByteCopySkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 7> kPattern{
      0x6808u, // cmp %r8,0
      0x1805u, // jreq to ret
      0x257au, // ld.ub %r10,[%r7]+
      0x356au, // ld.b [%r6]+,%r10
      0x6418u, // sub %r8,1
      0x1efbu, // jp back to cmp
      0x0640u, // ret
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  const auto bytes = state.r[8];
  if (bytes > 16u * 1024u * 1024u) {
    return false;
  }

  auto source = state.r[7] & 0x0fffffffu;
  auto destination = state.r[6] & 0x0fffffffu;
  skip_result.pc = pc;
  skip_result.source = source;
  skip_result.destination = destination;
  skip_result.bytes = bytes;
  skip_result.instructions = static_cast<std::uint64_t>(bytes) * 6u + 3u;

  std::uint8_t last = static_cast<std::uint8_t>(state.r[10] & 0xffu);
  for (std::uint32_t i = 0; i < bytes; ++i) {
    last = bus.read8(source);
    bus.write8(destination, last);
    source = (source + 1u) & 0x0fffffffu;
    destination = (destination + 1u) & 0x0fffffffu;
  }

  skip_result.final_source = source;
  skip_result.final_destination = destination;
  state.r[6] = destination;
  state.r[7] = source;
  state.r[8] = 0;
  if (bytes != 0) {
    state.r[10] = last;
  }
  state.psr.set_nzvc_sub(0, 0, 0);
  state.pc = pop_return_address(state, bus);
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_byte_zero_bit_count_function(c33::Cpu &cpu, c33::Bus &bus,
                                           BitCountSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 15> kPattern{
      0xa566u, // ld.ub %r6,%r6
      0x6c07u, // ld.w %r7,0
      0x6c15u, // ld.w %r5,1
      0x2e64u, // ld.w %r4,%r6
      0x3254u, // and %r4,%r5
      0x1b03u, // jrne.d over the zero-bit increment
      0x2e54u, // ld.w %r4,%r5
      0x6017u, // add %r7,1
      0x8c14u, // sll %r4,1
      0xa545u, // ld.ub %r5,%r4
      0x6805u, // cmp %r5,0
      0x1bf9u, // jrne.d back to bit test
      0x2e64u, // ld.w %r4,%r6
      0x2e74u, // ld.w %r4,%r7
      0x0640u, // ret
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  const auto input = state.r[6] & 0xffu;
  const auto zero_bits = count_zero_bits8(input);

  skip_result.pc = pc;
  skip_result.input = input;
  skip_result.result = zero_bits;
  skip_result.instructions = 70u + zero_bits;
  state.r[4] = zero_bits;
  state.r[5] = 0;
  state.r[6] = input;
  state.r[7] = zero_bits;
  state.psr.set_c(false);
  state.psr.set_v(false);
  state.psr.set_nz(zero_bits);
  skip_result.return_pc = pop_return_address(state, bus);
  state.pc = skip_result.return_pc;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_bit_parity16_function(c33::Cpu &cpu, c33::Bus &bus,
                                    BitParity16SkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 17> kPattern{
      0xad66u, // ld.uh %r6,%r6
      0xc200u, // ext 0x200
      0x6c05u, // xld.w %r5,0x8000
      0x6c07u, // ld.w %r7,0
      0x2e64u, // ld.w %r4,%r6
      0x3254u, // and %r4,%r5
      0x1802u, // jreq over the one-bit increment
      0x6017u, // add %r7,1
      0x8815u, // srl %r5,1
      0x1bfcu, // jrne.d back to bit test
      0x2e64u, // ld.w %r4,%r6
      0x2e75u, // ld.w %r5,%r7
      0x7015u, // and %r5,1
      0x1b03u, // jrne.d to ret for odd parity
      0x6ff4u, // xld.w %r4,-1
      0x2e54u, // ld.w %r4,%r5
      0x0640u, // ret
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  const auto input = state.r[6] & 0xffffu;
  const auto one_bits = count_one_bits16(input);
  const auto result = (one_bits & 1u) != 0 ? 0xffffffffu : 0u;

  skip_result.pc = pc;
  skip_result.input = input;
  skip_result.one_bits = one_bits;
  skip_result.result = result;
  skip_result.instructions = 72u;
  state.r[4] = result;
  state.r[5] = one_bits & 1u;
  state.r[6] = input;
  state.r[7] = one_bits;
  state.psr.set_nz(result);
  skip_result.return_pc = pop_return_address(state, bus);
  state.pc = skip_result.return_pc;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_nand_ready_poll_function(c33::Cpu &cpu, c33::Bus &bus,
                                       ReadyPollFunctionSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 18> kPattern{
      0xc000u, 0xd00bu, 0x6d97u, // xld.w %r7,0x402d9
      0xc001u, 0x6c05u,          // xld.w %r5,0x40
      0x6416u,                   // sub %r6,1
      0x6806u,                   // cmp %r6,0
      0x1806u,                   // jreq timeout tail
      0x2474u,                   // ld.ub %r4,[%r7]
      0x3254u,                   // and %r4,%r5
      0x19fcu,                   // jreq.d keep polling
      0x6416u,                   // sub %r6,1 (delay slot)
      0x6016u,                   // add %r6,1
      0x6806u,                   // cmp %r6,0
      0x1b03u,                   // jrne.d success
      0x6c04u,                   // ld.w %r4,0 (delay slot)
      0x6ff4u,                   // xld.w %r4,-1
      0x0640u,                   // ret
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  const auto initial_count = state.r[6];
  if (initial_count <= 1u || initial_count > 0x01000000u) {
    return false;
  }

  static constexpr std::uint32_t kReadyAddress = 0x000402d9u;
  static constexpr std::uint32_t kReadyMask = 0x40u;
  skip_result.pc = pc;
  skip_result.address = kReadyAddress;
  skip_result.mask = kReadyMask;
  skip_result.initial_count = initial_count;
  skip_result.final_count = initial_count - 1u;
  skip_result.instructions = 18u;

  state.r[4] = 0;
  state.r[5] = kReadyMask;
  state.r[6] = skip_result.final_count;
  state.r[7] = kReadyAddress;
  state.psr.set_c(false);
  state.psr.set_v(false);
  state.psr.set_nz(0);
  skip_result.return_pc = pop_return_address(state, bus);
  state.pc = skip_result.return_pc;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_nand_spare16_read_function(c33::Cpu &cpu, c33::Bus &bus,
                                         NandSpare16ReadSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 66> kPattern{
      0x0201u, 0x2e71u, 0xc006u, 0xc000u, 0x6e20u, 0xac01u, 0xc000u, 0xd00bu,
      0x6d95u, 0xb054u, 0xc080u, 0xc000u, 0x6c07u, 0x6c04u, 0x3474u, 0xac54u,
      0xb055u, 0x2e64u, 0x7034u, 0x8c44u, 0x3474u, 0x6c84u, 0x3474u, 0x2e64u,
      0x8824u, 0x3474u, 0x2e64u, 0x8884u, 0x8824u, 0x3474u, 0x8886u, 0x8886u,
      0x8826u, 0x3476u, 0xac55u, 0xb054u, 0xc000u, 0x6f04u, 0x3474u, 0xac54u,
      0xc009u, 0x6d86u, 0x0000u, 0x0000u, 0x0000u, 0x2e45u, 0x6bf5u, 0x1a04u,
      0xb001u, 0x1f0fu, 0x2e54u, 0x6d05u, 0xc080u, 0xc000u, 0x6c06u, 0x2464u,
      0x3514u, 0x6415u, 0x1afdu, 0xc006u, 0xc000u, 0x6e25u, 0xb051u, 0x6c04u,
      0x0241u, 0x0640u,
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (i >= 42u && i <= 44u) {
      continue;
    }
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }
  const auto call_ext0 = bus.fetch16(pc + 84u);
  const auto call_ext1 = bus.fetch16(pc + 86u);
  const auto call_op = bus.fetch16(pc + 88u);
  if (call_ext0 != 0xdff8u || (call_ext1 != 0xdffdu && call_ext1 != 0xdffeu) ||
      (call_op & 0xf800u) != 0x1800u) {
    return false;
  }

  static constexpr std::uint32_t kPort2Data = 0x000402d9u;
  static constexpr std::uint32_t kP51Data = 0x00300022u;
  static constexpr std::uint32_t kNandData = 0x04000000u;

  const auto page = state.r[6];
  auto destination = state.r[7] & 0x0fffffffu;
  const auto first_column = static_cast<std::uint8_t>((page & 0x03u) << 4u);
  const auto row0 = static_cast<std::uint8_t>((page >> 2u) & 0xffu);
  const auto row1 = static_cast<std::uint8_t>((page >> 10u) & 0xffu);
  const auto row2 = static_cast<std::uint8_t>((page >> 18u) & 0xffu);

  bus.write8(kP51Data, static_cast<std::uint8_t>(bus.read8(kP51Data) & ~0x02u));
  bus.write8(kPort2Data, static_cast<std::uint8_t>(bus.read8(kPort2Data) | 0x10u));
  bus.write8(kNandData, 0x00u);
  bus.write8(kPort2Data, static_cast<std::uint8_t>((bus.read8(kPort2Data) & ~0x10u) | 0x20u));
  bus.write8(kNandData, first_column);
  bus.write8(kNandData, 0x08u);
  bus.write8(kNandData, row0);
  bus.write8(kNandData, row1);
  bus.write8(kNandData, row2);
  bus.write8(kPort2Data, static_cast<std::uint8_t>((bus.read8(kPort2Data) & ~0x20u) | 0x10u));
  bus.write8(kNandData, 0x30u);
  bus.write8(kPort2Data, static_cast<std::uint8_t>(bus.read8(kPort2Data) & ~0x10u));

  std::uint8_t last = 0;
  for (std::uint32_t i = 0; i < 16u; ++i) {
    last = bus.read8(kNandData);
    bus.write8(destination, last);
    destination = (destination + 1u) & 0x0fffffffu;
  }
  bus.write8(kP51Data, static_cast<std::uint8_t>(bus.read8(kP51Data) | 0x02u));

  skip_result.pc = pc;
  skip_result.page = page;
  skip_result.destination = state.r[7] & 0x0fffffffu;
  skip_result.final_destination = destination;
  skip_result.last = last;
  skip_result.bytes = 16u;
  skip_result.instructions = 66u;

  state.r[4] = 0;
  state.r[5] = kP51Data;
  state.r[6] = kNandData;
  state.r[7] = kNandData;
  state.psr.set_nzvc_sub(0, 0, 0);
  skip_result.return_pc = pop_return_address(state, bus);
  state.pc = skip_result.return_pc;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_nand_dma_page_read_function(c33::Cpu &cpu, c33::Bus &bus,
                                          NandDmaPageReadSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  if (pc != 0x026086aau) {
    return false;
  }
  static constexpr std::array<std::uint16_t, 20> kPrefix{
      0x0200u, 0xc006u, 0xc000u, 0x6e20u, 0xac01u, 0xc000u, 0xd00bu,
      0x6d95u, 0xb054u, 0xc080u, 0xc000u, 0x6c08u, 0x6c09u, 0x3489u,
      0xac54u, 0xb055u, 0x3489u, 0x2e64u, 0x7034u, 0x8c14u,
  };
  for (std::size_t i = 0; i < kPrefix.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPrefix[i]) {
      return false;
    }
  }
  if (bus.fetch16(0x02608738u) != 0x1cc8u || bus.fetch16(0x0260874au) != 0x6c15u ||
      bus.fetch16(0x02608756u) != 0x6cc5u || bus.fetch16(0x026087b4u) != 0x0640u) {
    return false;
  }

  static constexpr std::uint32_t kPort2Data = 0x000402d9u;
  static constexpr std::uint32_t kP51Data = 0x00300022u;
  static constexpr std::uint32_t kNandEccReady = 0x00300101u;
  static constexpr std::uint32_t kNandEccEnable = 0x00300102u;
  static constexpr std::uint32_t kNandData = 0x04000000u;
  static constexpr std::uint32_t kHsdmaCh2Base = 0x00048240u;
  static constexpr std::uint32_t kHsdmaSoftwareTrigger = 0x0004029au;
  static constexpr std::uint64_t kTransferBytes = 0x400u;

  const auto page = state.r[6];
  const auto destination = state.r[7] & 0x0fffffffu;
  if (!is_plain_memory_write_range(bus, destination, kTransferBytes)) {
    return false;
  }

  clear_io_bit(bus, kP51Data, 1u);
  set_io_bit(bus, kPort2Data, 4u);
  bus.write8(kNandData, 0x00u);
  clear_io_bit(bus, kPort2Data, 4u);
  set_io_bit(bus, kPort2Data, 5u);
  bus.write8(kNandData, 0x00u);
  bus.write8(kNandData, static_cast<std::uint8_t>(((page & 0x03u) << 1u) & 0xffu));
  bus.write8(kNandData, static_cast<std::uint8_t>((page >> 2u) & 0xffu));
  bus.write8(kNandData, static_cast<std::uint8_t>((page >> 10u) & 0xffu));
  bus.write8(kNandData, static_cast<std::uint8_t>((page >> 18u) & 0xffu));
  clear_io_bit(bus, kPort2Data, 5u);
  set_io_bit(bus, kPort2Data, 4u);
  bus.write8(kNandData, 0x30u);
  clear_io_bit(bus, kPort2Data, 4u);

  bus.write32(kHsdmaCh2Base, 0);
  bus.write16(kHsdmaCh2Base, 0x0200u);
  bus.write8(kHsdmaCh2Base + 3u, 0x80u);
  bus.write32(kHsdmaCh2Base + 4u, kNandData);
  bus.write8(kHsdmaCh2Base + 7u, static_cast<std::uint8_t>((bus.read8(kHsdmaCh2Base + 7u) & 0x0fu) | 0x70u));
  bus.write32(kHsdmaCh2Base + 8u, destination);
  bus.write8(kHsdmaCh2Base + 0x0bu,
             static_cast<std::uint8_t>((bus.read8(kHsdmaCh2Base + 0x0bu) & 0x0fu) | 0x70u));

  set_io_bit(bus, kNandEccReady, 0u);
  set_io_bit(bus, kNandEccEnable, 0u);
  set_io_bit(bus, kHsdmaCh2Base + 0x0cu, 0u);
  set_io_bit(bus, kHsdmaSoftwareTrigger, 2u);
  clear_io_bit(bus, kNandEccEnable, 0u);
  set_io_bit(bus, kP51Data, 1u);

  const auto result = (bus.read8(kNandEccReady) & 0x01u) != 0 ? 0u : 0xffffffffu;
  skip_result.pc = pc;
  skip_result.page = page;
  skip_result.destination = destination;
  skip_result.result = result;
  skip_result.bytes = kTransferBytes;
  skip_result.instructions = 133u;

  state.r[4] = result;
  state.r[5] = result == 0 ? 0x0000752eu : 0x00000000u;
  state.r[6] = kNandEccReady;
  state.r[7] = destination;
  state.r[8] = kNandData;
  state.r[9] = 0;
  state.psr.set_nz(result);
  skip_result.return_pc = pop_return_address(state, bus);
  state.pc = skip_result.return_pc;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_nand_marker_check_function(c33::Cpu &cpu, c33::Bus &bus,
                                         NandMarkerCheckSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 117> kPattern{
      0x0201u, 0x2e61u, 0xc006u, 0xc000u, 0x6e20u, 0xac01u, 0xc000u, 0xd00bu,
      0x6d95u, 0xb054u, 0xc080u, 0xc000u, 0x6c06u, 0x6c07u, 0x3467u, 0xac54u,
      0xb055u, 0x3467u, 0x6c84u, 0x3464u, 0x2e14u, 0x8c64u, 0x3464u, 0x2e14u,
      0x8824u, 0x3464u, 0x2e14u, 0x8884u, 0x8824u, 0x3464u, 0xac55u, 0xb054u,
      0xc000u, 0x6f04u, 0x3464u, 0xac54u, 0xc009u, 0x6d86u, 0x0000u, 0x0000u,
      0x0000u, 0x2e45u, 0x6bf5u, 0x1a04u, 0xb001u, 0x1f46u, 0x6ff4u, 0xc080u,
      0xc000u, 0x6c04u, 0x2446u, 0x0000u, 0x0000u, 0x0000u, 0xa566u, 0x6814u,
      0x1036u, 0xc000u, 0xd00bu, 0x6d95u, 0xb054u, 0xc080u, 0xc000u, 0x6c00u,
      0x6c06u, 0x3406u, 0xac54u, 0xb055u, 0x3406u, 0x6c84u, 0x3404u, 0x2e14u,
      0x8c64u, 0x7414u, 0x3404u, 0x2e14u, 0x8824u, 0x3404u, 0x2e14u, 0x8884u,
      0x8824u, 0x3404u, 0xac55u, 0xb054u, 0xc000u, 0x6f04u, 0x3404u, 0xac54u,
      0xc009u, 0x6d86u, 0x0000u, 0x0000u, 0x0000u, 0x6bf4u, 0x1810u, 0x2406u,
      0xc006u, 0xc000u, 0x6e25u, 0xb051u, 0x0000u, 0x0000u, 0x0000u, 0xa566u,
      0x2e45u, 0x6815u, 0x1109u, 0x6ff4u, 0x1f07u, 0x6c04u, 0xc006u, 0xc000u,
      0x6e25u, 0xb051u, 0x6ff4u, 0x0241u, 0x0640u,
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if ((i >= 38u && i <= 40u) || (i >= 51u && i <= 53u) || (i >= 90u && i <= 92u) ||
        (i >= 100u && i <= 102u)) {
      continue;
    }
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }
  const auto call_like = [&](std::size_t index) {
    const auto ext0 = bus.fetch16(pc + static_cast<std::uint32_t>(index * 2u));
    const auto ext1 = bus.fetch16(pc + static_cast<std::uint32_t>((index + 1u) * 2u));
    const auto op = bus.fetch16(pc + static_cast<std::uint32_t>((index + 2u) * 2u));
    return ext0 == 0xdff8u && ext1 >= 0xdff8u && ext1 <= 0xdfffu && (op & 0xf800u) == 0x1800u;
  };
  if (!call_like(38u) || !call_like(51u) || !call_like(90u) || !call_like(100u)) {
    return false;
  }

  static constexpr std::uint32_t kPort2Data = 0x000402d9u;
  static constexpr std::uint32_t kP51Data = 0x00300022u;
  static constexpr std::uint32_t kNandData = 0x04000000u;

  const auto page = state.r[6];
  const auto issue_read = [&](std::uint8_t row_low_adjust) {
    bus.write8(kP51Data, static_cast<std::uint8_t>(bus.read8(kP51Data) & ~0x02u));
    bus.write8(kPort2Data, static_cast<std::uint8_t>(bus.read8(kPort2Data) | 0x10u));
    bus.write8(kNandData, 0x00u);
    bus.write8(kPort2Data, static_cast<std::uint8_t>((bus.read8(kPort2Data) & ~0x10u) | 0x20u));
    bus.write8(kNandData, 0x00u);
    bus.write8(kNandData, 0x08u);
    bus.write8(kNandData, static_cast<std::uint8_t>(((page << 6u) | row_low_adjust) & 0xffu));
    bus.write8(kNandData, static_cast<std::uint8_t>((page >> 2u) & 0xffu));
    bus.write8(kNandData, static_cast<std::uint8_t>((page >> 10u) & 0xffu));
    bus.write8(kPort2Data, static_cast<std::uint8_t>((bus.read8(kPort2Data) & ~0x20u) | 0x10u));
    bus.write8(kNandData, 0x30u);
    bus.write8(kPort2Data, static_cast<std::uint8_t>(bus.read8(kPort2Data) & ~0x10u));
    return bus.read8(kNandData);
  };

  const auto first = issue_read(0u);
  const auto first_zero_bits = count_zero_bits8(first);
  std::uint8_t second = 0xffu;
  std::uint32_t second_zero_bits = 8u;
  std::uint32_t result = 0xffffffffu;
  if (first_zero_bits <= 1u) {
    second = issue_read(1u);
    bus.write8(kP51Data, static_cast<std::uint8_t>(bus.read8(kP51Data) | 0x02u));
    second_zero_bits = count_zero_bits8(second);
    result = second_zero_bits <= 1u ? 0u : 0xffffffffu;
  } else {
    bus.write8(kP51Data, static_cast<std::uint8_t>(bus.read8(kP51Data) | 0x02u));
  }

  skip_result.pc = pc;
  skip_result.page = page;
  skip_result.first = first;
  skip_result.second = second;
  skip_result.first_zero_bits = first_zero_bits;
  skip_result.second_zero_bits = second_zero_bits;
  skip_result.result = result;
  skip_result.bytes = first_zero_bits <= 1u ? 2u : 1u;
  skip_result.instructions = first_zero_bits <= 1u ? 118u : 70u;

  state.r[4] = result;
  state.r[5] = first_zero_bits <= 1u ? second_zero_bits : kP51Data;
  state.r[6] = first_zero_bits <= 1u ? second : first;
  state.r[7] = first_zero_bits <= 1u ? second_zero_bits : first_zero_bits;
  state.psr.set_nzvc_sub(state.r[5], 1u, static_cast<std::uint64_t>(state.r[5]) - 1u);
  skip_result.return_pc = pop_return_address(state, bus);
  state.pc = skip_result.return_pc;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_ecc_block_check_function(c33::Cpu &cpu, c33::Bus &bus,
                                       EccBlockCheckSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 27> kPattern{
      0x0203u, // pushn %r3
      0x2e72u, // ld.w %r2,%r7
      0x2e80u, // ld.w %r0,%r8
      0x6800u, // cmp %r0,0
      0x1b04u, // jrne.d into loop
      0x2e91u, // ld.w %r1,%r9
      0x1f13u, // jp.d to return when count is zero
      0x2e04u, // ld.w %r4,%r0
      0x6800u, // cmp %r0,0
      0x190fu, // jreq.d to result
      0x6c03u, // ld.w %r3,0
      0x2e26u, // ld.w %r6,%r2
      0xdff8u, // ext
      0xdfffu, // ext
      0x1d52u, // call.d 0x026076fc
      0x2e17u, // ld.w %r7,%r1
      0x6bf4u, // cmp %r4,-1
      0x1a02u, // jrne
      0x2e43u, // ld.w %r3,%r4
      0xc008u, // ext
      0x6001u, // xadd %r1,0x200
      0x6410u, // sub %r0,1
      0x1bf5u, // jrne.d loop
      0x6012u, // add %r2,1
      0x2e34u, // ld.w %r4,%r3
      0x0243u, // popn %r3
      0x0640u, // ret
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  const auto blocks = state.r[8];
  if (blocks > 0x10000u) {
    return false;
  }

  skip_result.pc = pc;
  skip_result.page = state.r[7];
  skip_result.data = state.r[9];
  skip_result.blocks = blocks;
  skip_result.bytes = static_cast<std::uint64_t>(blocks) * 0x200u;
  skip_result.instructions = blocks == 0 ? 10u : static_cast<std::uint64_t>(blocks) * 32u + 10u;

  state.r[4] = 0;
  if (blocks != 0) {
    state.r[6] = skip_result.page + blocks - 1u;
    state.r[7] = skip_result.data + (blocks - 1u) * 0x200u;
  }
  state.psr.set_nzvc_sub(1, 1, 0);
  state.psr.set_nz(0);
  skip_result.return_pc = pop_return_address(state, bus);
  state.pc = skip_result.return_pc;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_absolute_byte_copy_loop(c33::Cpu &cpu, c33::Bus &bus, ByteCopySkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 16> kPattern{
      0xc000u, 0xd348u, // xld.w %r5, [0x1348]
      0x30f5u, 0x2464u, // ld.ub %r4,[%r6]
      0x3554u,          // ld.b [%r5]+,%r4
      0xc000u, 0xd348u, // xld.w [0x1348], %r5
      0x3cf5u, 0xc000u, // xld.w %r4, [0x1344]
      0xd344u, 0x30f4u, // ...
      0x6414u,          // sub %r4,1
      0xc000u, 0xd344u, // xld.w [0x1344], %r4
      0x3cf4u, 0x1af1u, // jrne back to loop start
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  static constexpr std::uint32_t kCountAddress = 0x00001344u;
  static constexpr std::uint32_t kDestinationAddress = 0x00001348u;
  const auto bytes = bus.read32(kCountAddress);
  if (bytes == 0 || bytes > 16u * 1024u * 1024u) {
    return false;
  }

  const auto source = state.r[6] & 0x0fffffffu;
  auto destination = bus.read32(kDestinationAddress) & 0x0fffffffu;
  skip_result.pc = pc;
  skip_result.source = source;
  skip_result.destination = destination;
  skip_result.bytes = bytes;
  skip_result.instructions = static_cast<std::uint64_t>(bytes) * kPattern.size();

  std::uint8_t last = 0;
  for (std::uint32_t i = 0; i < bytes; ++i) {
    last = bus.read8(source);
    bus.write8(destination, last);
    destination = (destination + 1u) & 0x0fffffffu;
  }

  bus.write32(kCountAddress, 0);
  bus.write32(kDestinationAddress, destination);
  skip_result.final_source = source;
  skip_result.final_destination = destination;
  state.r[4] = 0;
  state.r[5] = destination;
  state.psr.set_nzvc_sub(1, 1, 0);
  state.pc = (pc + static_cast<std::uint32_t>(kPattern.size() * 2u)) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_indexed_byte_copy_loop(c33::Cpu &cpu, c33::Bus &bus, ByteCopySkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 18> kPattern{
      0xc000u, 0xd9f0u, // xld.w %r5, [0x19f0]
      0x30f5u, 0xc000u, // xld.w %r4, [0x19fc]
      0xd9fcu, 0x30f4u, // ...
      0x2245u, 0x2494u, // add %r5,%r4; ld.ub %r4,[%r9]
      0x3454u,          // ld.b [%r5],%r4
      0xc000u, 0xd9fcu, // xld.w %r4, [0x19fc]
      0x30f4u, 0x6014u, // add %r4,1
      0xc000u, 0xd9fcu, // xld.w [0x19fc], %r4
      0x3cf4u, 0x2a64u, // cmp %r4,%r6
      0x16efu,          // jrule back to loop start
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  static constexpr std::uint32_t kBaseAddress = 0x000019f0u;
  static constexpr std::uint32_t kIndexAddress = 0x000019fcu;
  const auto base = bus.read32(kBaseAddress) & 0x0fffffffu;
  const auto index = bus.read32(kIndexAddress);
  const auto limit = state.r[6];
  if (index > limit) {
    return false;
  }

  const auto bytes = limit - index + 1u;
  if (bytes == 0 || bytes > 16u * 1024u * 1024u) {
    return false;
  }

  const auto source = state.r[9] & 0x0fffffffu;
  auto destination = (base + index) & 0x0fffffffu;
  skip_result.pc = pc;
  skip_result.source = source;
  skip_result.destination = destination;
  skip_result.bytes = bytes;
  skip_result.instructions = static_cast<std::uint64_t>(bytes) * kPattern.size();

  std::uint8_t last = 0;
  for (std::uint32_t i = 0; i < bytes; ++i) {
    last = bus.read8(source);
    bus.write8(destination, last);
    destination = (destination + 1u) & 0x0fffffffu;
  }

  const auto final_index = limit + 1u;
  bus.write32(kIndexAddress, final_index);
  skip_result.final_source = source;
  skip_result.final_destination = destination;
  state.r[4] = final_index;
  state.r[5] = (base + limit) & 0x0fffffffu;
  state.psr.set_nzvc_sub(final_index, limit, static_cast<std::uint64_t>(final_index) - limit);
  state.pc = (pc + static_cast<std::uint32_t>(kPattern.size() * 2u)) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_fixed_source_byte_copy_loop(c33::Cpu &cpu, c33::Bus &bus,
                                          ByteCopySkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  if (bus.fetch16(pc) != 0x2464u || bus.fetch16(pc + 2u) != 0x3514u ||
      bus.fetch16(pc + 4u) != 0x6415u || bus.fetch16(pc + 6u) != 0x1afdu) {
    return false;
  }

  const auto bytes = state.r[5];
  if (bytes == 0 || bytes > 16u * 1024u * 1024u) {
    return false;
  }

  const auto source = state.r[6] & 0x0fffffffu;
  auto destination = state.r[1] & 0x0fffffffu;
  skip_result.pc = pc;
  skip_result.source = source;
  skip_result.destination = destination;
  skip_result.bytes = bytes;
  skip_result.instructions = static_cast<std::uint64_t>(bytes) * 4u;

  std::uint8_t last = 0;
  for (std::uint32_t i = 0; i < bytes; ++i) {
    last = bus.read8(source);
    bus.write8(destination, last);
    destination = (destination + 1u) & 0x0fffffffu;
  }

  skip_result.final_source = source;
  skip_result.final_destination = destination;
  state.r[1] = destination;
  state.r[4] = last;
  state.r[5] = 0;
  state.psr.set_nzvc_sub(1, 1, 0);
  state.pc = (pc + 8u) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_byte_sum_loop(c33::Cpu &cpu, c33::Bus &bus, ByteSumSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 7> kPattern{
      0x2e04u, // ld.w %r4,%r0
      0x2254u, // add %r4,%r5
      0x2444u, // ld.ub %r4,[%r4]
      0x6015u, // add %r5,1
      0x2a65u, // cmp %r5,%r6
      0x17fbu, // jrule.d back to loop start
      0x2241u, // add %r1,%r4 (delay slot)
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  const auto source = state.r[0] & 0x0fffffffu;
  const auto initial_index = state.r[5];
  const auto limit = state.r[6];
  if (initial_index > limit) {
    return false;
  }

  const auto bytes = static_cast<std::uint64_t>(limit) - initial_index + 1u;
  if (bytes == 0 || bytes > 16u * 1024u * 1024u) {
    return false;
  }

  auto sum = state.r[1];
  std::uint8_t last = 0;
  for (std::uint64_t i = 0; i < bytes; ++i) {
    const auto address = (source + static_cast<std::uint32_t>(initial_index + i)) & 0x0fffffffu;
    last = bus.read8(address);
    sum += last;
  }

  const auto before_last_add = sum - last;
  skip_result.pc = pc;
  skip_result.source = source;
  skip_result.initial_index = initial_index;
  skip_result.limit = limit;
  skip_result.final_index = limit + 1u;
  skip_result.initial_sum = state.r[1];
  skip_result.final_sum = sum;
  skip_result.last = last;
  skip_result.bytes = bytes;
  skip_result.instructions = bytes * kPattern.size();

  state.r[1] = sum;
  state.r[4] = last;
  state.r[5] = skip_result.final_index;
  state.psr.set_nzvc_add(before_last_add, last, static_cast<std::uint64_t>(before_last_add) + last);
  state.pc = (pc + static_cast<std::uint32_t>(kPattern.size() * 2u)) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_nested_delay_function(c33::Cpu &cpu, c33::Bus &bus, DelayLoopSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 19> kPattern{
      0xad66u, 0x6c05u, 0x2a65u, 0x130fu, 0x6c04u, 0xc03eu, 0x6df7u,
      0x0000u, 0x6014u, 0xad44u, 0x2a74u, 0x16fcu, 0x2e54u, 0x6014u,
      0xad45u, 0x2a65u, 0x15f7u, 0x6c04u, 0x0640u,
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  const auto outer = state.r[6] & 0xffffu;
  if (outer > 0x010000u) {
    return false;
  }

  skip_result.pc = pc;
  skip_result.initial = 0;
  skip_result.limit = outer;
  skip_result.iterations = outer;
  skip_result.instructions = outer == 0 ? 4u : static_cast<std::uint64_t>(outer) * 20006u + 4u;

  state.r[4] = 0;
  state.r[5] = outer;
  state.r[6] = outer;
  state.r[7] = 0x00000f9fu;
  state.psr.set_nz(0);
  state.pc = (pc + 36u) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

void log_delay_wait_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                         const c33::CpuState &state, const DelayLoopSkipResult &skip) {
  debug_output << "[wait-skip kind=delay step=" << std::dec << executed_steps << " cycles=" << state.cycles
               << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " iterations=" << std::dec << skip.iterations << " completed=" << (skip.completed ? 1 : 0)
               << " initial=";
  format_hex32(debug_output, skip.initial);
  debug_output << " limit=";
  format_hex32(debug_output, skip.limit);
  debug_output << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_poll_wait_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                        const c33::CpuState &state, const PollWaitSkipResult &skip) {
  debug_output << "[wait-skip kind=poll step=" << std::dec << executed_steps << " cycles=" << state.cycles
               << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " address=";
  format_hex32(debug_output, skip.address);
  debug_output << " mask=0x" << std::hex << std::setw(2) << std::setfill('0') << skip.mask << " value=0x"
               << std::setw(2) << skip.value << " count=";
  format_hex32(debug_output, skip.count);
  debug_output << " action=force-ready next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_memory_countdown_wait_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                                    const c33::CpuState &state,
                                    const MemoryCountdownSkipResult &skip) {
  debug_output << "[wait-skip kind=mem-countdown step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " address=";
  format_hex32(debug_output, skip.address);
  debug_output << " count=";
  format_hex32(debug_output, skip.count);
  debug_output << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_memory_increment_wait_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                                    const c33::CpuState &state,
                                    const MemoryIncrementSkipResult &skip) {
  debug_output << "[wait-skip kind=mem-increment step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " address=";
  format_hex32(debug_output, skip.address);
  debug_output << " initial=";
  format_hex32(debug_output, skip.initial);
  debug_output << " limit=";
  format_hex32(debug_output, skip.limit);
  debug_output << " iterations=" << std::dec << skip.iterations << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_register_increment_wait_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                                      const c33::CpuState &state,
                                      const RegisterIncrementSkipResult &skip) {
  debug_output << "[wait-skip kind=reg-increment step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " initial=";
  format_hex32(debug_output, skip.initial);
  debug_output << " limit=";
  format_hex32(debug_output, skip.limit);
  debug_output << " iterations=" << std::dec << skip.iterations << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_register_decrement_delay_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                                       const c33::CpuState &state,
                                       const RegisterDecrementDelaySkipResult &skip) {
  debug_output << "[wait-skip kind=reg-decrement-delay step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " initial=";
  format_hex32(debug_output, skip.initial);
  debug_output << " iterations=" << std::dec << skip.iterations << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_word_copy_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                        const c33::CpuState &state, const WordCopySkipResult &skip) {
  debug_output << "[wait-skip kind=word-copy step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " source=";
  format_hex32(debug_output, skip.source);
  debug_output << " destination=";
  format_hex32(debug_output, skip.destination);
  debug_output << " end=";
  format_hex32(debug_output, skip.end);
  debug_output << " final_source=";
  format_hex32(debug_output, skip.final_source);
  debug_output << " bytes=" << std::dec << skip.bytes << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_byte_copy_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                        const c33::CpuState &state, const ByteCopySkipResult &skip) {
  debug_output << "[wait-skip kind=byte-copy step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " source=";
  format_hex32(debug_output, skip.source);
  debug_output << " destination=";
  format_hex32(debug_output, skip.destination);
  debug_output << " final_source=";
  format_hex32(debug_output, skip.final_source);
  debug_output << " final_destination=";
  format_hex32(debug_output, skip.final_destination);
  debug_output << " bytes=" << std::dec << skip.bytes << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_fixed_destination_byte_copy_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                                          const c33::CpuState &state,
                                          const ByteCopySkipResult &skip) {
  debug_output << "[wait-skip kind=fixed-destination-byte-copy step=" << std::dec
               << executed_steps << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " source=";
  format_hex32(debug_output, skip.source);
  debug_output << " destination=";
  format_hex32(debug_output, skip.destination);
  debug_output << " final_source=";
  format_hex32(debug_output, skip.final_source);
  debug_output << " bytes=" << std::dec << skip.bytes << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_byte_fill_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                        const c33::CpuState &state, const ByteFillSkipResult &skip) {
  debug_output << "[wait-skip kind=byte-fill step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " destination=";
  format_hex32(debug_output, skip.destination);
  debug_output << " final_destination=";
  format_hex32(debug_output, skip.final_destination);
  debug_output << " value=0x" << std::hex << std::setw(2) << std::setfill('0')
               << static_cast<unsigned>(skip.value);
  debug_output << " bytes=" << std::dec << skip.bytes << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_word_fill_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                        const c33::CpuState &state, const WordFillSkipResult &skip) {
  debug_output << "[wait-skip kind=word-fill step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " destination=";
  format_hex32(debug_output, skip.destination);
  debug_output << " final_destination=";
  format_hex32(debug_output, skip.final_destination);
  debug_output << " value=";
  format_hex32(debug_output, skip.value);
  debug_output << " words=" << std::dec << skip.words << " bytes=" << skip.bytes << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_halfword_copy_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                            const c33::CpuState &state, const HalfwordCopySkipResult &skip) {
  debug_output << "[wait-skip kind=halfword-table-copy step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " source=";
  format_hex32(debug_output, skip.source);
  debug_output << " destination=";
  format_hex32(debug_output, skip.destination);
  debug_output << " final_index=";
  format_hex32(debug_output, skip.final_index);
  debug_output << " limit=";
  format_hex32(debug_output, skip.limit);
  debug_output << " last=0x" << std::hex << std::setw(4) << std::setfill('0') << skip.last
               << std::setfill(' ');
  debug_output << " bytes=" << std::dec << skip.bytes << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_halfword_linear_copy_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                                   const c33::CpuState &state, const HalfwordCopySkipResult &skip) {
  debug_output << "[wait-skip kind=halfword-linear-copy step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " source=";
  format_hex32(debug_output, skip.source);
  debug_output << " destination=";
  format_hex32(debug_output, skip.destination);
  debug_output << " final_source=";
  format_hex32(debug_output, skip.final_source);
  debug_output << " final_destination=";
  format_hex32(debug_output, skip.final_destination);
  debug_output << " final_r8=";
  format_hex32(debug_output, skip.final_index);
  debug_output << " last=0x" << std::hex << std::setw(4) << std::setfill('0') << skip.last
               << std::setfill(' ');
  debug_output << " bytes=" << std::dec << skip.bytes << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_byte_sum_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                       const c33::CpuState &state, const ByteSumSkipResult &skip) {
  debug_output << "[wait-skip kind=byte-sum step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " source=";
  format_hex32(debug_output, skip.source);
  debug_output << " initial_index=";
  format_hex32(debug_output, skip.initial_index);
  debug_output << " limit=";
  format_hex32(debug_output, skip.limit);
  debug_output << " final_index=";
  format_hex32(debug_output, skip.final_index);
  debug_output << " initial_sum=";
  format_hex32(debug_output, skip.initial_sum);
  debug_output << " final_sum=";
  format_hex32(debug_output, skip.final_sum);
  debug_output << " last=0x" << std::hex << std::setw(2) << std::setfill('0')
               << static_cast<unsigned>(skip.last) << std::setfill(' ');
  debug_output << " bytes=" << std::dec << skip.bytes << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_bit_count_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                        const c33::CpuState &state, const BitCountSkipResult &skip) {
  debug_output << "[wait-skip kind=bit-zero-count step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " input=0x" << std::hex << std::setw(2) << std::setfill('0') << skip.input
               << std::setfill(' ') << " result=" << std::dec << skip.result
               << " return_pc=";
  format_hex32(debug_output, skip.return_pc);
  debug_output << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_bit_parity16_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                           const c33::CpuState &state, const BitParity16SkipResult &skip) {
  debug_output << "[wait-skip kind=bit-parity16 step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " input=0x" << std::hex << std::setw(4) << std::setfill('0') << skip.input
               << std::setfill(' ') << " one_bits=" << std::dec << skip.one_bits
               << " result=";
  format_hex32(debug_output, skip.result);
  debug_output << " return_pc=";
  format_hex32(debug_output, skip.return_pc);
  debug_output << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_ready_poll_function_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                                  const c33::CpuState &state,
                                  const ReadyPollFunctionSkipResult &skip) {
  debug_output << "[wait-skip kind=nand-ready-poll step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " address=";
  format_hex32(debug_output, skip.address);
  debug_output << " mask=0x" << std::hex << std::setw(2) << std::setfill('0') << skip.mask
               << std::setfill(' ') << " initial_count=";
  format_hex32(debug_output, skip.initial_count);
  debug_output << " final_count=";
  format_hex32(debug_output, skip.final_count);
  debug_output << " return_pc=";
  format_hex32(debug_output, skip.return_pc);
  debug_output << " action=force-ready next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_nand_spare16_read_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                                const c33::CpuState &state,
                                const NandSpare16ReadSkipResult &skip) {
  debug_output << "[wait-skip kind=nand-spare16-read step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " page=";
  format_hex32(debug_output, skip.page);
  debug_output << " destination=";
  format_hex32(debug_output, skip.destination);
  debug_output << " final_destination=";
  format_hex32(debug_output, skip.final_destination);
  debug_output << " last=0x" << std::hex << std::setw(2) << std::setfill('0')
               << static_cast<unsigned>(skip.last) << std::setfill(' ') << " bytes=" << std::dec
               << skip.bytes << " return_pc=";
  format_hex32(debug_output, skip.return_pc);
  debug_output << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_nand_dma_page_read_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                                 const c33::CpuState &state,
                                 const NandDmaPageReadSkipResult &skip) {
  debug_output << "[wait-skip kind=nand-dma-page-read step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " page=";
  format_hex32(debug_output, skip.page);
  debug_output << " destination=";
  format_hex32(debug_output, skip.destination);
  debug_output << " result=";
  format_hex32(debug_output, skip.result);
  debug_output << " bytes=" << std::dec << skip.bytes << " return_pc=";
  format_hex32(debug_output, skip.return_pc);
  debug_output << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_nand_marker_check_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                                const c33::CpuState &state,
                                const NandMarkerCheckSkipResult &skip) {
  debug_output << "[wait-skip kind=nand-marker-check step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " page=";
  format_hex32(debug_output, skip.page);
  debug_output << " first=0x" << std::hex << std::setw(2) << std::setfill('0')
               << static_cast<unsigned>(skip.first) << " first_zero_bits=" << std::dec
               << skip.first_zero_bits << " second=0x" << std::hex << std::setw(2)
               << std::setfill('0') << static_cast<unsigned>(skip.second) << std::setfill(' ')
               << " second_zero_bits=" << std::dec << skip.second_zero_bits << " result=";
  format_hex32(debug_output, skip.result);
  debug_output << " bytes=" << std::dec << skip.bytes << " return_pc=";
  format_hex32(debug_output, skip.return_pc);
  debug_output << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_ecc_block_check_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                              const c33::CpuState &state,
                              const EccBlockCheckSkipResult &skip) {
  debug_output << "[wait-skip kind=ecc-block-check step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " page=";
  format_hex32(debug_output, skip.page);
  debug_output << " data=";
  format_hex32(debug_output, skip.data);
  debug_output << " blocks=" << std::dec << skip.blocks << " bytes=" << skip.bytes
               << " return_pc=";
  format_hex32(debug_output, skip.return_pc);
  debug_output << " action=assume-clean next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_table_lookup_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                           const c33::CpuState &state, const TableLookupSkipResult &skip) {
  debug_output << "[wait-skip kind=table-lookup8 step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " table=";
  format_hex32(debug_output, skip.table);
  debug_output << " key=";
  format_hex32(debug_output, skip.key);
  debug_output << " index=" << std::dec << skip.index << " probes=" << skip.probes
               << " found=" << (skip.found ? 1 : 0) << " value=";
  format_hex32(debug_output, skip.value);
  debug_output << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_resource_fat_lookup_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                                  const c33::CpuState &state,
                                  const ResourceFatLookupSkipResult &skip) {
  debug_output << "[wait-skip kind=resource-fat-hit step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " table=";
  format_hex32(debug_output, skip.table);
  debug_output << " key=";
  format_hex32(debug_output, skip.key);
  debug_output << " index=";
  format_hex32(debug_output, skip.index);
  debug_output << " slot=" << std::dec << skip.slot << " cache_data=";
  format_hex32(debug_output, skip.cache_data);
  debug_output << " result=";
  format_hex32(debug_output, skip.result);
  debug_output << " return_pc=";
  format_hex32(debug_output, skip.return_pc);
  debug_output << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_resource_fat_scan_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                                const c33::CpuState &state,
                                const ResourceFatScanSkipResult &skip) {
  debug_output << "[wait-skip kind=resource-fat-scan step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " start_cursor=";
  format_hex32(debug_output, skip.start_cursor);
  debug_output << " final_cursor=";
  format_hex32(debug_output, skip.final_cursor);
  debug_output << " start_count=";
  format_hex32(debug_output, skip.start_count);
  debug_output << " final_count=";
  format_hex32(debug_output, skip.final_count);
  debug_output << " iterations=" << std::dec << skip.iterations
               << " zero_found=" << (skip.zero_found ? 1 : 0) << " result=";
  format_hex32(debug_output, skip.result);
  debug_output << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_resource_fat_count_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                                 const c33::CpuState &state,
                                 const ResourceFatCountSkipResult &skip) {
  debug_output << "[wait-skip kind=resource-fat-count step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " start_index=";
  format_hex32(debug_output, skip.start_index);
  debug_output << " final_index=";
  format_hex32(debug_output, skip.final_index);
  debug_output << " limit=";
  format_hex32(debug_output, skip.limit);
  debug_output << " start_zero_count=";
  format_hex32(debug_output, skip.start_zero_count);
  debug_output << " final_zero_count=";
  format_hex32(debug_output, skip.final_zero_count);
  debug_output << " iterations=" << std::dec << skip.iterations << " last_result=";
  format_hex32(debug_output, skip.last_result);
  debug_output << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_resource_fat_threshold_scan_skip(std::ostream &debug_output,
                                          std::uint64_t executed_steps,
                                          const c33::CpuState &state,
                                          const ResourceFatThresholdScanSkipResult &skip) {
  debug_output << "[wait-skip kind=resource-fat-threshold-scan step=" << std::dec
               << executed_steps << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " start_index=";
  format_hex32(debug_output, skip.start_index);
  debug_output << " final_index=";
  format_hex32(debug_output, skip.final_index);
  debug_output << " lower_bound=";
  format_hex32(debug_output, skip.lower_bound);
  debug_output << " table=";
  format_hex32(debug_output, skip.table);
  debug_output << " value=";
  format_hex32(debug_output, skip.value);
  debug_output << " iterations=" << std::dec << skip.iterations
               << " found=" << (skip.found ? 1 : 0) << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_heap_scan_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                        const c33::CpuState &state, const char *kind,
                        const HeapScanSkipResult &skip) {
  debug_output << "[wait-skip kind=" << kind << " step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " start_index=";
  format_hex32(debug_output, skip.start_index);
  debug_output << " final_index=";
  format_hex32(debug_output, skip.final_index);
  debug_output << " limit=";
  format_hex32(debug_output, skip.limit);
  debug_output << " start_descriptor=";
  format_hex32(debug_output, skip.start_descriptor);
  debug_output << " final_descriptor=";
  format_hex32(debug_output, skip.final_descriptor);
  debug_output << " key=";
  format_hex32(debug_output, skip.key);
  debug_output << " iterations=" << std::dec << skip.iterations
               << " found=" << (skip.found ? 1 : 0) << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_sleep_wait_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                         const c33::CpuState &state, std::uint32_t wake_reason) {
  debug_output << "[wait-skip kind=sleep step=" << std::dec << executed_steps << " cycles=" << state.cycles
               << " pc=";
  format_hex32(debug_output, state.pc);
  debug_output << " mode=" << (state.halt_mode == c33::HaltMode::Sleep ? "sleep" : "halt")
               << " wake_reason=" << wake_reason << " action=set-wake-reason]\n";
  debug_output.flush();
}

bool readable_byte_address(const c33::Bus &bus, std::uint32_t address) {
  if (address >= c33::Bus::kRamBase && address < c33::Bus::kRamBase + bus.ram().size()) {
    return true;
  }
  if (address >= c33::Bus::kInternalVramBase &&
      address < c33::Bus::kInternalVramBase + bus.vram().size()) {
    return true;
  }
  if (address >= c33::Bus::kExternalSdramBase &&
      address < c33::Bus::kExternalSdramBase + bus.sdram().size()) {
    return true;
  }
  if (address >= c33::Bus::kRomBase && address < c33::Bus::kRomBase + bus.rom().size()) {
    return true;
  }
  return false;
}

bool should_log_wait_skip(std::map<std::uint64_t, std::uint64_t> &counts, std::uint32_t kind,
                          std::uint32_t pc) {
  const auto key = (static_cast<std::uint64_t>(kind) << 32u) | pc;
  auto &count = counts[key];
  ++count;
  return count == 1 || (count % 1024u) == 0;
}

void record_wait_skip_stat(std::map<std::pair<std::string, std::uint32_t>, WaitSkipStats> &stats,
                           const std::string &kind, std::uint32_t pc, std::uint64_t bytes,
                           std::uint64_t instructions, std::uint32_t source, std::uint32_t destination) {
  auto &entry = stats[{kind, pc}];
  entry.count += 1;
  entry.bytes += bytes;
  entry.instructions += instructions;
  entry.last_source = source;
  entry.last_destination = destination;
}

void dump_wait_skip_stats(std::ostream &debug_output,
                          const std::map<std::pair<std::string, std::uint32_t>, WaitSkipStats> &stats) {
  if (stats.empty()) {
    return;
  }
  debug_output << "[wait-skip-summary begin]\n";
  for (const auto &[key, value] : stats) {
    debug_output << "[wait-skip-summary kind=" << key.first << " pc=";
    format_hex32(debug_output, key.second);
    debug_output << " count=" << std::dec << value.count << " bytes=" << value.bytes
                 << " instructions=" << value.instructions << " last_source=";
    format_hex32(debug_output, value.last_source);
    debug_output << " last_destination=";
    format_hex32(debug_output, value.last_destination);
    debug_output << "]\n";
  }
  debug_output << "[wait-skip-summary end]\n";
  debug_output.flush();
}

void record_pc_sample(std::map<std::uint32_t, PcSampleStats> &stats, std::uint32_t pc,
                      std::uint16_t opcode) {
  auto &entry = stats[pc & 0x0ffffffeu];
  entry.samples += 1;
  entry.last_opcode = opcode;
}

void dump_pc_sample_stats(std::ostream &debug_output, const std::map<std::uint32_t, PcSampleStats> &stats,
                          std::uint32_t interval) {
  if (stats.empty()) {
    return;
  }

  std::vector<std::pair<std::uint32_t, PcSampleStats>> ordered(stats.begin(), stats.end());
  std::sort(ordered.begin(), ordered.end(), [](const auto &lhs, const auto &rhs) {
    if (lhs.second.samples != rhs.second.samples) {
      return lhs.second.samples > rhs.second.samples;
    }
    return lhs.first < rhs.first;
  });

  const auto limit = std::min<std::size_t>(ordered.size(), 64u);
  debug_output << "[pc-sample-summary begin interval=" << std::dec << interval
               << " unique=" << stats.size() << " top=" << limit << "]\n";
  for (std::size_t index = 0; index < limit; ++index) {
    const auto &[pc, value] = ordered[index];
    debug_output << "[pc-sample pc=";
    format_hex32(debug_output, pc);
    debug_output << " samples=" << std::dec << value.samples
                 << " approx_steps=" << (value.samples * static_cast<std::uint64_t>(interval))
                 << " opcode=0x" << std::hex << std::setw(4) << std::setfill('0') << value.last_opcode
                 << std::setfill(' ') << " disasm=\""
                 << c33::disassemble_basic(value.last_opcode) << "\"]\n";
  }
  debug_output << "[pc-sample-summary end]\n";
  debug_output.flush();
}

std::uint64_t charged_wait_skip_steps(const Options &options, std::uint64_t instructions) {
  if (options.compress_wait_skip_steps) {
    return 1;
  }
  return instructions;
}

std::string read_c_string(c33::Bus &bus, std::uint32_t address, std::size_t limit = 4096) {
  std::string text;
  for (std::size_t i = 0; i < limit; ++i) {
    const auto current = static_cast<std::uint32_t>(address + i);
    if (!readable_byte_address(bus, current)) {
      if (text.empty()) {
        return "<unmapped>";
      }
      text += "<unmapped>";
      return text;
    }
    const auto value = bus.read8(current);
    if (value == 0) {
      return text;
    }
    text.push_back(static_cast<char>(value));
  }
  text += "<truncated>";
  return text;
}

std::string escape_debug_text(const std::string &text) {
  std::ostringstream out;
  for (const unsigned char ch : text) {
    switch (ch) {
    case '\\':
      out << "\\\\";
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
      if (ch >= 0x20 && ch < 0x7f) {
        out << static_cast<char>(ch);
      } else {
        out << "\\x" << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(ch);
      }
      break;
    }
  }
  return out.str();
}

void format_hex32(std::ostream &out, std::uint32_t value) {
  out << "0x" << std::hex << std::setw(8) << std::setfill('0') << value;
}

std::vector<std::uint8_t> sample_memory_watch(c33::Bus &bus, const MemoryDumpRequest &watch) {
  std::vector<std::uint8_t> bytes;
  bytes.reserve(watch.length);
  for (std::uint32_t i = 0; i < watch.length; ++i) {
    bytes.push_back(bus.read8(watch.address + i));
  }
  return bytes;
}

void log_memory_watch_changes(c33::Bus &bus, const std::vector<MemoryDumpRequest> &watches,
                              std::vector<std::vector<std::uint8_t>> &snapshots, std::ostream &debug_output,
                              std::uint64_t executed_steps, std::uint32_t pc, std::uint16_t opcode,
                              const char *phase, const c33::CpuState &state) {
  for (std::size_t watch_index = 0; watch_index < watches.size(); ++watch_index) {
    const auto &watch = watches[watch_index];
    auto current = sample_memory_watch(bus, watch);
    if (watch_index >= snapshots.size()) {
      snapshots.push_back(current);
      continue;
    }
    auto &previous = snapshots[watch_index];
    const auto count = std::min(previous.size(), current.size());
    for (std::size_t i = 0; i < count; ++i) {
      if (previous[i] == current[i]) {
        continue;
      }
      debug_output << "[watch-mem phase=" << phase << " step=" << std::dec << executed_steps << " cycles="
                   << state.cycles << " pc=";
      format_hex32(debug_output, pc);
      debug_output << " op=0x" << std::hex << std::setw(4) << std::setfill('0') << opcode << " addr=";
      format_hex32(debug_output, watch.address + static_cast<std::uint32_t>(i));
      debug_output << " old=0x" << std::setw(2) << static_cast<unsigned>(previous[i]) << " new=0x" << std::setw(2)
                   << static_cast<unsigned>(current[i]) << "\n";
    }
    previous = std::move(current);
  }
  if (!watches.empty()) {
    debug_output.flush();
  }
}

bool handle_printf_hook(c33::Cpu &cpu, c33::Bus &bus, std::ostream &debug_output,
                        std::uint64_t executed_steps) {
  auto &state = cpu.state();
  const auto pc = state.pc;
  const auto return_pc = bus.read32(state.sp);
  const auto format_address = state.r[8];
  const auto text = read_c_string(bus, format_address);

  debug_output << "[printf-hook step=" << std::dec << executed_steps << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, pc);
  debug_output << " ret=";
  format_hex32(debug_output, return_pc);
  debug_output << " sp=";
  format_hex32(debug_output, state.sp);
  debug_output << " r6=";
  format_hex32(debug_output, state.r[6]);
  debug_output << " r7=";
  format_hex32(debug_output, state.r[7]);
  debug_output << " r8=";
  format_hex32(debug_output, state.r[8]);
  debug_output << "] " << escape_debug_text(text) << "\n";
  debug_output.flush();

  state.sp += 4;
  state.pc = return_pc & 0x0ffffffeu;
  state.r[4] = static_cast<std::uint32_t>(text.size());
  state.ext.clear();
  state.delay.clear();
  state.cycles += 2;
  return true;
}

bool request_peripheral_interrupts(c33::Cpu &cpu, const c33::Bus &bus) {
  bool requested = false;
  for (const auto &request : bus.interrupt_requests()) {
    requested = cpu.request_external_interrupt(request.index, request.level) || requested;
  }
  return requested;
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
                          const LiveStatusRequest &request, std::string &error,
                          const char *run_status = nullptr) {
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
  const char *status = run_status != nullptr ? run_status : (state.faulted ? "faulted" : (state.halted ? "halted" : "running"));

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
                            "    invert: %s,\n"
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
                            (mode1 & 0x0200u) != 0 ? "true" : "false",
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
  bool lcdc_invert = false;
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
    lcdc_invert = (mode1 & 0x0200u) != 0;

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
    std::fill(rgb.begin(), rgb.end(), lcdc_invert ? 0xffu : 0x00u);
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
  for (const auto &key : options.matrix_keys) {
    bus.set_key_matrix(key.row, key.column, true);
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

  std::ofstream debug_output_file;
  std::ostream *debug_output = &std::cerr;
  if (!options.debug_output_path.empty()) {
    debug_output_file.open(options.debug_output_path, std::ios::out | std::ios::binary);
    if (!debug_output_file) {
      std::cerr << "failed to open debug output: " << options.debug_output_path << "\n";
      return 1;
    }
    debug_output = &debug_output_file;
  }

  c33::Cpu cpu(bus);
  if (options.has_entry) {
    cpu.state().clear();
    cpu.state().pc = options.entry & 0x0ffffffeu;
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
  bool pc_inside_armed = !options.has_pc_inside_after_hit;
  std::uint64_t executed_steps = 0;
  bool key1_wake_active = false;
  bool key1_wake_ever_injected = false;
  const bool key1_wake_uses_implicit_matrix_key = options.matrix_keys.empty();
  bool matrix_keys_active = !options.matrix_keys.empty();
  std::uint64_t key1_wake_release_step = 0;
  std::uint64_t peripheral_cycle_accum = 0;
  if (options.trace_tail != 0) {
    trace_tail.reserve(options.trace_tail);
  }
  if (!options.live_status.path.empty() && !write_live_status_js(cpu.state(), bus, executed_steps, options.live_status, error)) {
    std::cerr << error << "\n";
    return 1;
  }
  std::vector<std::vector<std::uint8_t>> memory_watch_snapshots;
  memory_watch_snapshots.reserve(options.memory_watches.size());
  for (const auto &watch : options.memory_watches) {
    memory_watch_snapshots.push_back(sample_memory_watch(bus, watch));
  }
  std::map<std::uint64_t, std::uint64_t> wait_skip_log_counts;
  std::map<std::pair<std::string, std::uint32_t>, WaitSkipStats> wait_skip_stats;
  std::map<std::uint32_t, PcSampleStats> pc_sample_stats;
  std::uint64_t next_pc_sample_step = 0;
  while (executed_steps < options.steps && !cpu.state().faulted) {
    if (matrix_keys_active && options.matrix_key_release_steps != 0 &&
        executed_steps >= options.matrix_key_release_steps) {
      for (const auto &key : options.matrix_keys) {
        bus.set_key_matrix(key.row, key.column, false);
      }
      matrix_keys_active = false;
    }
    if (options.wake_key1_on_halt && key1_wake_active &&
        options.wake_key1_release_steps != 0 && executed_steps >= key1_wake_release_step) {
      bus.set_key_input(0x1fu, 0xffu);
      if (key1_wake_uses_implicit_matrix_key) {
        bus.set_key_matrix(0, 0, false);
      }
      key1_wake_active = false;
    }

    if (cpu.state().halted) {
      if (!options.run_peripherals) {
        break;
      }
      if (options.wake_key1_on_halt && !key1_wake_active &&
          (options.wake_key1_repeat || !key1_wake_ever_injected)) {
        bus.set_key_input(0x1fu, 0xfeu);
        if (key1_wake_uses_implicit_matrix_key) {
          bus.set_key_matrix(0, 0, true);
        }
        key1_wake_active = true;
        key1_wake_ever_injected = true;
        key1_wake_release_step = executed_steps + options.wake_key1_release_steps;
      }
      if (cpu.state().halt_mode == c33::HaltMode::Sleep) {
        bus.advance_sleep_wakeup(peripheral_cycle_accum + 65536u);
      } else {
        bus.advance_peripherals(peripheral_cycle_accum + 65536u);
      }
      peripheral_cycle_accum = 0;
      log_memory_watch_changes(bus, options.memory_watches, memory_watch_snapshots, *debug_output, executed_steps,
                               cpu.state().pc, bus.fetch16(cpu.state().pc), "halt-peripherals", cpu.state());
      if (!request_peripheral_interrupts(cpu, bus)) {
        bool injected_sleep_wakeup = false;
        if (options.skip_wait_loops && cpu.state().halt_mode == c33::HaltMode::Sleep &&
            cpu.state().pc == 0x000022b2u && bus.ttbr() == 0x00001800u) {
          static constexpr std::uint32_t kWakeReasonPower = 1u;
          bus.write32(0x000019e0u, kWakeReasonPower);
          if (should_log_wait_skip(wait_skip_log_counts, 5u, cpu.state().pc)) {
            log_sleep_wait_skip(*debug_output, executed_steps, cpu.state(), kWakeReasonPower);
          }
          cpu.state().halted = false;
          cpu.state().halt_mode = c33::HaltMode::None;
          injected_sleep_wakeup = true;
        }
        if (!injected_sleep_wakeup) {
          continue;
        }
      }
    } else if (options.run_peripherals && options.peripheral_quantum == 1) {
      request_peripheral_interrupts(cpu, bus);
    }

    const auto pc = cpu.state().pc;
    if (options.has_pc_outside_after_hit && pc == options.pc_outside_after_hit) {
      pc_outside_armed = true;
    }
    if (options.has_pc_inside_after_hit && pc == options.pc_inside_after_hit) {
      pc_inside_armed = true;
    }
    if (should_stop_on_pc(pc, options.stop_pcs)) {
      break;
    }
    if (options.has_pc_outside_range && pc_outside_armed && !pc_in_range(pc, options.pc_outside_range)) {
      break;
    }
    if (options.has_pc_inside_range && pc_inside_armed && pc_in_range(pc, options.pc_inside_range) &&
        (!options.has_pc_inside_after_hit || pc != options.pc_inside_after_hit)) {
      break;
    }
    if (should_stop_on_pc(pc, options.printf_hook_pcs)) {
      const auto op = bus.fetch16(pc);
      if (options.trace || options.trace_tail != 0) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, op);
        }
        if (options.trace) {
          std::cout << std::hex << std::setfill('0') << std::setw(8) << pc << "  " << std::setw(4) << op
                    << "  " << c33::disassemble_basic(op) << "  ; printf hook\n";
        }
      }
      handle_printf_hook(cpu, bus, *debug_output, executed_steps);
      executed_steps += 1;
      log_memory_watch_changes(bus, options.memory_watches, memory_watch_snapshots, *debug_output, executed_steps,
                               pc, op, "printf-hook", cpu.state());
      continue;
    }
    if (options.skip_wait_loops && !options.trace && !options.coverage) {
      const auto cycles_before = cpu.state().cycles;
      WordCopySkipResult copy_skip;
      if (try_skip_word_copy_loop(cpu, bus, copy_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, copy_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "word-copy", copy_skip.pc, copy_skip.bytes,
                              copy_skip.instructions, copy_skip.source, copy_skip.destination);
        if (should_log_wait_skip(wait_skip_log_counts, 6u, copy_skip.pc)) {
          log_word_copy_skip(*debug_output, executed_steps, cpu.state(), copy_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      ByteFillSkipResult byte_fill_skip;
      if (try_skip_byte_fill_loop(cpu, bus, byte_fill_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, byte_fill_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "byte-fill", byte_fill_skip.pc, byte_fill_skip.bytes,
                              byte_fill_skip.instructions, 0, byte_fill_skip.destination);
        if (should_log_wait_skip(wait_skip_log_counts, 12u, byte_fill_skip.pc)) {
          log_byte_fill_skip(*debug_output, executed_steps, cpu.state(), byte_fill_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      WordFillSkipResult word_fill_skip;
      if (try_skip_word_fill_loop(cpu, bus, word_fill_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, word_fill_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "word-fill", word_fill_skip.pc, word_fill_skip.bytes,
                              word_fill_skip.instructions, 0, word_fill_skip.destination);
        if (should_log_wait_skip(wait_skip_log_counts, 12u, word_fill_skip.pc)) {
          log_word_fill_skip(*debug_output, executed_steps, cpu.state(), word_fill_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      HalfwordCopySkipResult halfword_copy_skip;
      if (try_skip_halfword_table_copy_loop(cpu, bus, halfword_copy_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, halfword_copy_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "halfword-table-copy", halfword_copy_skip.pc,
                              halfword_copy_skip.bytes, halfword_copy_skip.instructions,
                              halfword_copy_skip.source, halfword_copy_skip.destination);
        if (should_log_wait_skip(wait_skip_log_counts, 18u, halfword_copy_skip.pc)) {
          log_halfword_copy_skip(*debug_output, executed_steps, cpu.state(), halfword_copy_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      if (try_skip_linear_halfword_copy_loop(cpu, bus, halfword_copy_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, halfword_copy_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "halfword-linear-copy", halfword_copy_skip.pc,
                              halfword_copy_skip.bytes, halfword_copy_skip.instructions,
                              halfword_copy_skip.source, halfword_copy_skip.destination);
        if (should_log_wait_skip(wait_skip_log_counts, 18u, halfword_copy_skip.pc)) {
          log_halfword_linear_copy_skip(*debug_output, executed_steps, cpu.state(), halfword_copy_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      HeapScanSkipResult heap_scan_skip;
      if (try_skip_heap_alloc_scan_miss_loop(cpu, bus, heap_scan_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, heap_scan_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "heap-alloc-scan", heap_scan_skip.pc,
                              heap_scan_skip.iterations, heap_scan_skip.instructions,
                              heap_scan_skip.start_index, heap_scan_skip.final_index);
        if (should_log_wait_skip(wait_skip_log_counts, 18u, heap_scan_skip.pc)) {
          log_heap_scan_skip(*debug_output, executed_steps, cpu.state(), "heap-alloc-scan",
                             heap_scan_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      if (try_skip_heap_free_scan_miss_loop(cpu, bus, heap_scan_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, heap_scan_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "heap-free-scan", heap_scan_skip.pc,
                              heap_scan_skip.iterations, heap_scan_skip.instructions,
                              heap_scan_skip.start_index, heap_scan_skip.final_index);
        if (should_log_wait_skip(wait_skip_log_counts, 18u, heap_scan_skip.pc)) {
          log_heap_scan_skip(*debug_output, executed_steps, cpu.state(), "heap-free-scan",
                             heap_scan_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      ResourceFatCountSkipResult resource_count_skip;
      if (try_skip_resource_fat_count_cache_hits_loop(cpu, bus, resource_count_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, resource_count_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "resource-fat-count", resource_count_skip.pc,
                              resource_count_skip.iterations, resource_count_skip.instructions,
                              resource_count_skip.start_index, resource_count_skip.final_index);
        if (should_log_wait_skip(wait_skip_log_counts, 24u, resource_count_skip.pc)) {
          log_resource_fat_count_skip(*debug_output, executed_steps, cpu.state(),
                                      resource_count_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      ResourceFatScanSkipResult resource_scan_skip;
      if (try_skip_resource_fat_scan_cache_hits_loop(cpu, bus, resource_scan_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, resource_scan_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "resource-fat-scan", resource_scan_skip.pc,
                              resource_scan_skip.iterations, resource_scan_skip.instructions,
                              resource_scan_skip.start_cursor, resource_scan_skip.final_cursor);
        if (should_log_wait_skip(wait_skip_log_counts, 23u, resource_scan_skip.pc)) {
          log_resource_fat_scan_skip(*debug_output, executed_steps, cpu.state(), resource_scan_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      ResourceFatLookupSkipResult resource_fat_skip;
      if (try_skip_resource_fat_cache_hit_function(cpu, bus, resource_fat_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, resource_fat_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "resource-fat-hit", resource_fat_skip.pc, 2,
                              resource_fat_skip.instructions, resource_fat_skip.cache_data,
                              resource_fat_skip.index);
        if (should_log_wait_skip(wait_skip_log_counts, 22u, resource_fat_skip.pc)) {
          log_resource_fat_lookup_skip(*debug_output, executed_steps, cpu.state(), resource_fat_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      ResourceFatThresholdScanSkipResult resource_threshold_scan_skip;
      if (try_skip_resource_fat_threshold_scan_loop(cpu, bus, resource_threshold_scan_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, resource_threshold_scan_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "resource-fat-threshold-scan",
                              resource_threshold_scan_skip.pc,
                              resource_threshold_scan_skip.iterations,
                              resource_threshold_scan_skip.instructions,
                              resource_threshold_scan_skip.start_index,
                              resource_threshold_scan_skip.final_index);
        if (should_log_wait_skip(wait_skip_log_counts, 22u, resource_threshold_scan_skip.pc)) {
          log_resource_fat_threshold_scan_skip(*debug_output, executed_steps, cpu.state(),
                                               resource_threshold_scan_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      TableLookupSkipResult table_lookup_skip;
      if (try_skip_eight_slot_table_lookup_loop(cpu, bus, table_lookup_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, table_lookup_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "table-lookup8", table_lookup_skip.pc, table_lookup_skip.probes,
                              table_lookup_skip.instructions, table_lookup_skip.table, table_lookup_skip.key);
        if (should_log_wait_skip(wait_skip_log_counts, 20u, table_lookup_skip.pc)) {
          log_table_lookup_skip(*debug_output, executed_steps, cpu.state(), table_lookup_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      BitCountSkipResult bit_count_skip;
      if (try_skip_byte_zero_bit_count_function(cpu, bus, bit_count_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, bit_count_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "bit-zero-count", bit_count_skip.pc, 1,
                              bit_count_skip.instructions, bit_count_skip.input, bit_count_skip.result);
        if (should_log_wait_skip(wait_skip_log_counts, 16u, bit_count_skip.pc)) {
          log_bit_count_skip(*debug_output, executed_steps, cpu.state(), bit_count_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      BitParity16SkipResult bit_parity16_skip;
      if (try_skip_bit_parity16_function(cpu, bus, bit_parity16_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, bit_parity16_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "bit-parity16", bit_parity16_skip.pc, 1,
                              bit_parity16_skip.instructions, bit_parity16_skip.input,
                              bit_parity16_skip.result);
        if (should_log_wait_skip(wait_skip_log_counts, 16u, bit_parity16_skip.pc)) {
          log_bit_parity16_skip(*debug_output, executed_steps, cpu.state(), bit_parity16_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      NandMarkerCheckSkipResult nand_marker_skip;
      if (try_skip_nand_marker_check_function(cpu, bus, nand_marker_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, nand_marker_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "nand-marker-check", nand_marker_skip.pc,
                              nand_marker_skip.bytes, nand_marker_skip.instructions,
                              nand_marker_skip.page, nand_marker_skip.result);
        if (should_log_wait_skip(wait_skip_log_counts, 22u, nand_marker_skip.pc)) {
          log_nand_marker_check_skip(*debug_output, executed_steps, cpu.state(), nand_marker_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      NandSpare16ReadSkipResult nand_spare16_skip;
      if (try_skip_nand_spare16_read_function(cpu, bus, nand_spare16_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, nand_spare16_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "nand-spare16-read", nand_spare16_skip.pc,
                              nand_spare16_skip.bytes, nand_spare16_skip.instructions,
                              nand_spare16_skip.page, nand_spare16_skip.destination);
        if (should_log_wait_skip(wait_skip_log_counts, 21u, nand_spare16_skip.pc)) {
          log_nand_spare16_read_skip(*debug_output, executed_steps, cpu.state(), nand_spare16_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      NandDmaPageReadSkipResult nand_dma_page_skip;
      if (try_skip_nand_dma_page_read_function(cpu, bus, nand_dma_page_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, nand_dma_page_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "nand-dma-page-read", nand_dma_page_skip.pc,
                              nand_dma_page_skip.bytes, nand_dma_page_skip.instructions,
                              nand_dma_page_skip.page, nand_dma_page_skip.destination);
        if (should_log_wait_skip(wait_skip_log_counts, 18u, nand_dma_page_skip.pc)) {
          log_nand_dma_page_read_skip(*debug_output, executed_steps, cpu.state(), nand_dma_page_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      ReadyPollFunctionSkipResult ready_poll_skip;
      if (try_skip_nand_ready_poll_function(cpu, bus, ready_poll_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, ready_poll_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "nand-ready-poll", ready_poll_skip.pc, 0,
                              ready_poll_skip.instructions, ready_poll_skip.address, ready_poll_skip.mask);
        if (should_log_wait_skip(wait_skip_log_counts, 17u, ready_poll_skip.pc)) {
          log_ready_poll_function_skip(*debug_output, executed_steps, cpu.state(), ready_poll_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      EccBlockCheckSkipResult ecc_check_skip;
      if (try_skip_ecc_block_check_function(cpu, bus, ecc_check_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, ecc_check_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "ecc-block-check", ecc_check_skip.pc, ecc_check_skip.bytes,
                              ecc_check_skip.instructions, ecc_check_skip.data, ecc_check_skip.page);
        if (should_log_wait_skip(wait_skip_log_counts, 19u, ecc_check_skip.pc)) {
          log_ecc_block_check_skip(*debug_output, executed_steps, cpu.state(), ecc_check_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      ByteCopySkipResult byte_copy_skip;
      if (try_skip_nul_terminated_byte_copy_loop(cpu, bus, byte_copy_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, byte_copy_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "nul-byte-copy", byte_copy_skip.pc, byte_copy_skip.bytes,
                              byte_copy_skip.instructions, byte_copy_skip.source, byte_copy_skip.destination);
        if (should_log_wait_skip(wait_skip_log_counts, 16u, byte_copy_skip.pc)) {
          log_byte_copy_skip(*debug_output, executed_steps, cpu.state(), byte_copy_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      if (try_skip_counted_byte_copy_function(cpu, bus, byte_copy_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, byte_copy_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "byte-copy-func", byte_copy_skip.pc, byte_copy_skip.bytes,
                              byte_copy_skip.instructions, byte_copy_skip.source, byte_copy_skip.destination);
        if (should_log_wait_skip(wait_skip_log_counts, 15u, byte_copy_skip.pc)) {
          log_byte_copy_skip(*debug_output, executed_steps, cpu.state(), byte_copy_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      if (try_skip_absolute_byte_copy_loop(cpu, bus, byte_copy_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, byte_copy_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "byte-copy", byte_copy_skip.pc, byte_copy_skip.bytes,
                              byte_copy_skip.instructions, byte_copy_skip.source, byte_copy_skip.destination);
        if (should_log_wait_skip(wait_skip_log_counts, 10u, byte_copy_skip.pc)) {
          log_byte_copy_skip(*debug_output, executed_steps, cpu.state(), byte_copy_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      if (try_skip_indexed_byte_copy_loop(cpu, bus, byte_copy_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, byte_copy_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "byte-copy", byte_copy_skip.pc, byte_copy_skip.bytes,
                              byte_copy_skip.instructions, byte_copy_skip.source, byte_copy_skip.destination);
        if (should_log_wait_skip(wait_skip_log_counts, 11u, byte_copy_skip.pc)) {
          log_byte_copy_skip(*debug_output, executed_steps, cpu.state(), byte_copy_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      if (try_skip_fixed_destination_byte_copy_loop(cpu, bus, byte_copy_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, byte_copy_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "fixed-destination-byte-copy", byte_copy_skip.pc,
                              byte_copy_skip.bytes, byte_copy_skip.instructions, byte_copy_skip.source,
                              byte_copy_skip.destination);
        if (should_log_wait_skip(wait_skip_log_counts, 13u, byte_copy_skip.pc)) {
          log_fixed_destination_byte_copy_skip(*debug_output, executed_steps, cpu.state(), byte_copy_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      if (try_skip_fixed_source_byte_copy_loop(cpu, bus, byte_copy_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, byte_copy_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "byte-copy", byte_copy_skip.pc, byte_copy_skip.bytes,
                              byte_copy_skip.instructions, byte_copy_skip.source, byte_copy_skip.destination);
        if (should_log_wait_skip(wait_skip_log_counts, 13u, byte_copy_skip.pc)) {
          log_byte_copy_skip(*debug_output, executed_steps, cpu.state(), byte_copy_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      if (try_skip_byte_copy_loop(cpu, bus, byte_copy_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, byte_copy_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "byte-copy", byte_copy_skip.pc, byte_copy_skip.bytes,
                              byte_copy_skip.instructions, byte_copy_skip.source, byte_copy_skip.destination);
        if (should_log_wait_skip(wait_skip_log_counts, 9u, byte_copy_skip.pc)) {
          log_byte_copy_skip(*debug_output, executed_steps, cpu.state(), byte_copy_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      ByteSumSkipResult byte_sum_skip;
      if (try_skip_byte_sum_loop(cpu, bus, byte_sum_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, byte_sum_skip.instructions);
        record_wait_skip_stat(wait_skip_stats, "byte-sum", byte_sum_skip.pc, byte_sum_skip.bytes,
                              byte_sum_skip.instructions, byte_sum_skip.source, 0);
        if (should_log_wait_skip(wait_skip_log_counts, 14u, byte_sum_skip.pc)) {
          log_byte_sum_skip(*debug_output, executed_steps, cpu.state(), byte_sum_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      PollWaitSkipResult skip;
      if (try_skip_poll_wait_loop(cpu, bus, skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, skip.instructions);
        log_poll_wait_skip(*debug_output, executed_steps, cpu.state(), skip);
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      MemoryCountdownSkipResult countdown_skip;
      if (try_skip_memory_countdown_loop(cpu, bus, countdown_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, countdown_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 1u, countdown_skip.pc)) {
          log_memory_countdown_wait_skip(*debug_output, executed_steps, cpu.state(), countdown_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      MemoryIncrementSkipResult increment_memory_skip;
      if (try_skip_memory_increment_loop(cpu, bus, increment_memory_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, increment_memory_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 7u, increment_memory_skip.pc)) {
          log_memory_increment_wait_skip(*debug_output, executed_steps, cpu.state(), increment_memory_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      RegisterIncrementSkipResult increment_skip;
      if (try_skip_register_increment_loop(cpu, bus, increment_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, increment_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 2u, increment_skip.pc)) {
          log_register_increment_wait_skip(*debug_output, executed_steps, cpu.state(), increment_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      RegisterDecrementDelaySkipResult decrement_skip;
      if (try_skip_register_decrement_delay_loop(cpu, bus, decrement_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, decrement_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 8u, decrement_skip.pc)) {
          log_register_decrement_delay_skip(*debug_output, executed_steps, cpu.state(), decrement_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      DelayLoopSkipResult delay_skip;
      if (try_skip_nested_delay_function(cpu, bus, delay_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, delay_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 4u, delay_skip.pc)) {
          log_delay_wait_skip(*debug_output, executed_steps, cpu.state(), delay_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
      if (try_fast_forward_delay_loop(cpu, bus, 0x100000u, &delay_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, delay_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 3u, delay_skip.pc)) {
          log_delay_wait_skip(*debug_output, executed_steps, cpu.state(), delay_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
    }
    if (options.fast_forward_delay_loops && !options.trace && !options.coverage) {
      const auto cycles_before = cpu.state().cycles;
      DelayLoopSkipResult skip;
      if (try_fast_forward_delay_loop(cpu, bus, 64u, &skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, skip.instructions);
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          if (peripheral_cycle_accum >= options.peripheral_quantum) {
            bus.advance_peripherals(peripheral_cycle_accum);
            peripheral_cycle_accum = 0;
            request_peripheral_interrupts(cpu, bus);
          }
        }
        continue;
      }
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
    if (options.pc_sample_interval != 0 && executed_steps >= next_pc_sample_step) {
      const auto op = bus.fetch16(pc);
      record_pc_sample(pc_sample_stats, pc, op);
      do {
        next_pc_sample_step += options.pc_sample_interval;
      } while (next_pc_sample_step <= executed_steps);
    }
    const auto unknown_before = unknown_total();
    const auto cycles_before = cpu.state().cycles;
    const auto result = cpu.step();
    executed_steps += 1;
    if (options.run_peripherals && result.ok) {
      const auto cycles_after = cpu.state().cycles;
      peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
      if (peripheral_cycle_accum >= options.peripheral_quantum) {
        bus.advance_peripherals(peripheral_cycle_accum);
        peripheral_cycle_accum = 0;
        request_peripheral_interrupts(cpu, bus);
      }
    }
    log_memory_watch_changes(bus, options.memory_watches, memory_watch_snapshots, *debug_output, executed_steps,
                             result.pc, result.opcode, "step", cpu.state());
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

  dump_wait_skip_stats(*debug_output, wait_skip_stats);
  dump_pc_sample_stats(*debug_output, pc_sample_stats, options.pc_sample_interval);

  for (const auto &dump : options.vram_image_dumps) {
    if (!write_vram_image(bus, dump, error)) {
      std::cerr << error << "\n";
      return 1;
    }
  }
  if (!options.live_status.path.empty() &&
      !write_live_status_js(cpu.state(), bus, executed_steps, options.live_status, error, "complete")) {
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
