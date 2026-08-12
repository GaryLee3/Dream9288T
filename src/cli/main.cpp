#include "elf_loader.hpp"

#include "c33/bus.hpp"
#include "c33/cpu.hpp"
#include "c33/disasm.hpp"

#include <algorithm>
#include <atomic>
#include <array>
#include <bit>
#include <chrono>
#include <cctype>
#include <cstring>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace {

struct MemoryDumpRequest {
  std::uint32_t address = 0;
  std::uint32_t length = 0;
};

struct BinaryMemoryDumpRequest {
  MemoryDumpRequest memory;
  std::string path;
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
  std::uint32_t source_width = 0;
  std::uint32_t live_interval = 0;
  bool bmp = false;
  bool lcdc = false;
  bool raw_rgb_stdout = false;
  bool raw_2bpp_stdout = false;
};

struct LiveStatusRequest {
  std::string path;
  std::uint32_t interval = 0;
};

struct LiveInputRequest {
  std::string path;
  std::uint32_t interval = 0;
};

namespace WaitSkipKind {
constexpr std::size_t kKindCount = 19u;
constexpr std::size_t kLcdBitbangIndex = 0u;
constexpr std::size_t kWordCopyIndex = 1u;
constexpr std::size_t kByteFillIndex = 2u;
constexpr std::size_t kHalfwordFillIndex = 3u;
constexpr std::size_t kHalfwordTableCopyIndex = 4u;
constexpr std::size_t kDiv1Index = 5u;
constexpr std::size_t kOddWordTableScanIndex = 6u;
constexpr std::size_t kFixedSourceByteCopyIndex = 7u;
constexpr std::size_t kByteCopyIndex = 8u;
constexpr std::size_t kFramedPortByteCopyIndex = 9u;
constexpr std::size_t kPollIndex = 10u;
constexpr std::size_t kMemoryCountdownIndex = 11u;
constexpr std::size_t kDelayedMemoryCountdownIndex = 12u;
constexpr std::size_t kMemoryIncrementIndex = 13u;
constexpr std::size_t kRegisterIncrementIndex = 14u;
constexpr std::size_t kKeyboardInterruptDelayIndex = 15u;
constexpr std::size_t kRegisterDecrementDelayIndex = 16u;
constexpr std::size_t kNestedDelayIndex = 17u;
constexpr std::size_t kFastDelayIndex = 18u;
constexpr std::uint64_t kLcdBitbang = 1ull << 0u;
constexpr std::uint64_t kWordCopy = 1ull << 1u;
constexpr std::uint64_t kByteFill = 1ull << 2u;
constexpr std::uint64_t kHalfwordFill = 1ull << 3u;
constexpr std::uint64_t kHalfwordTableCopy = 1ull << 4u;
constexpr std::uint64_t kDiv1 = 1ull << 5u;
constexpr std::uint64_t kOddWordTableScan = 1ull << 6u;
constexpr std::uint64_t kFixedSourceByteCopy = 1ull << 7u;
constexpr std::uint64_t kByteCopy = 1ull << 8u;
constexpr std::uint64_t kFramedPortByteCopy = 1ull << 9u;
constexpr std::uint64_t kPoll = 1ull << 10u;
constexpr std::uint64_t kMemoryCountdown = 1ull << 11u;
constexpr std::uint64_t kDelayedMemoryCountdown = 1ull << 12u;
constexpr std::uint64_t kMemoryIncrement = 1ull << 13u;
constexpr std::uint64_t kRegisterIncrement = 1ull << 14u;
constexpr std::uint64_t kKeyboardInterruptDelay = 1ull << 15u;
constexpr std::uint64_t kRegisterDecrementDelay = 1ull << 16u;
constexpr std::uint64_t kNestedDelay = 1ull << 17u;
constexpr std::uint64_t kFastDelay = 1ull << 18u;
constexpr std::uint64_t kAll = (1ull << kKindCount) - 1ull;
constexpr std::array<const char *, kKindCount> kNames{
    "lcd-bitbang",
    "word-copy",
    "byte-fill",
    "halfword-fill",
    "halfword-table-copy",
    "div1",
    "odd-word-table-scan",
    "fixed-source-byte-copy",
    "byte-copy",
    "framed-port-byte-copy",
    "poll",
    "memory-countdown",
    "delayed-memory-countdown",
    "memory-increment",
    "register-increment",
    "keyboard-interrupt-delay",
    "register-decrement-delay",
    "nested-delay",
    "fast-delay",
};
} // namespace WaitSkipKind

struct LiveRuntimeMetrics {
  std::string preview_mode = "standalone";
  std::uint32_t live_input_interval_steps = 0;
  std::uint32_t live_status_interval_steps = 0;
  double steps_per_sec = 0.0;
  double cycles_per_sec = 0.0;
  double peripheral_cycles_per_sec = 0.0;
  double sleep_wakeup_cycles_per_sec = 0.0;
  double peripheral_time_scale = 0.0;
  double lcdc_frames_per_sec = 0.0;
  double bus_accesses_per_sec = 0.0;
  double bus_fetches_per_sec = 0.0;
  double bus_reads_per_sec = 0.0;
  double bus_writes_per_sec = 0.0;
  double bus_ram_accesses_per_sec = 0.0;
  double bus_vram_accesses_per_sec = 0.0;
  double bus_sdram_accesses_per_sec = 0.0;
  double bus_external_low_accesses_per_sec = 0.0;
  double bus_rom_accesses_per_sec = 0.0;
  double bus_io_accesses_per_sec = 0.0;
  double bus_unknown_region_accesses_per_sec = 0.0;
  double key_scan_writes_per_sec = 0.0;
  double key_sample_reads_per_sec = 0.0;
  double key_sample_changes_per_sec = 0.0;
  double last_active_key_scan_writes_per_sec = 0.0;
  double last_active_key_sample_reads_per_sec = 0.0;
  double last_active_key_sample_changes_per_sec = 0.0;
  double max_key_scan_writes_per_sec = 0.0;
  double max_key_sample_reads_per_sec = 0.0;
  double max_key_sample_changes_per_sec = 0.0;
  std::uint64_t bmp_write_count = 0;
  std::uint64_t lcdc_bmp_write_count = 0;
  std::uint64_t vram_bmp_write_count = 0;
  std::uint64_t last_bmp_write_us = 0;
  std::uint64_t max_bmp_write_us = 0;
  std::uint64_t raw_frame_write_count = 0;
  std::uint64_t last_raw_frame_write_us = 0;
  std::uint64_t max_raw_frame_write_us = 0;
  std::uint64_t vs1003_audio_write_count = 0;
  std::uint64_t vs1003_audio_bytes = 0;
  std::uint64_t last_vs1003_audio_chunk_bytes = 0;
  std::uint64_t max_vs1003_audio_chunk_bytes = 0;
  std::uint64_t status_write_count = 0;
  std::uint64_t last_status_write_us = 0;
  std::uint64_t max_status_write_us = 0;
  bool live_input_stdin_enabled = false;
  std::uint32_t live_input_stdin_poll_interval_steps = 0;
  std::uint64_t stdin_input_event_count = 0;
  std::uint64_t last_input_queue_us = 0;
  std::uint64_t max_input_queue_us = 0;
  std::uint64_t input_stamp_count = 0;
  std::uint64_t last_input_stamp_id = 0;
  std::uint64_t last_input_browser_to_matrix_us = 0;
  std::uint64_t max_input_browser_to_matrix_us = 0;
  std::uint64_t last_input_server_to_matrix_us = 0;
  std::uint64_t max_input_server_to_matrix_us = 0;
  bool live_output_wall_pacing_enabled = false;
  std::uint32_t live_output_min_interval_ms = 0;
  std::uint64_t live_output_skip_count = 0;
  bool jit_supported = false;
  bool jit_enabled = false;
  std::uint64_t jit_lookups = 0;
  std::uint64_t jit_hits = 0;
  std::uint64_t jit_compile_count = 0;
  std::uint64_t jit_fallback_count = 0;
  std::uint64_t jit_code_bytes = 0;
  std::uint64_t jit_block_runs = 0;
  std::uint64_t jit_block_instructions = 0;
  std::uint64_t jit_block_compile_count = 0;
  std::uint64_t wait_skip_count = 0;
  std::uint64_t wait_skip_instruction_count = 0;
  std::uint64_t wait_skip_charged_steps = 0;
  std::uint64_t wait_skip_compressed_steps = 0;
  std::array<std::uint64_t, WaitSkipKind::kKindCount> wait_skip_kind_counts{};
  std::array<std::uint64_t, WaitSkipKind::kKindCount> wait_skip_kind_instructions{};
  std::array<std::uint64_t, WaitSkipKind::kKindCount> wait_skip_kind_max_instructions{};
  std::uint64_t idle_boost_count = 0;
  std::uint64_t idle_boost_cycles = 0;
  std::uint64_t cpu_step_count = 0;
  std::uint64_t total_cpu_step_us = 0;
  std::uint64_t last_cpu_step_us = 0;
  std::uint64_t max_cpu_step_us = 0;
  std::uint64_t peripheral_advance_count = 0;
  std::uint64_t total_peripheral_advance_us = 0;
  std::uint64_t last_peripheral_advance_us = 0;
  std::uint64_t max_peripheral_advance_us = 0;
  std::uint64_t sleep_wakeup_advance_count = 0;
  std::uint64_t total_sleep_wakeup_advance_us = 0;
  std::uint64_t last_sleep_wakeup_advance_us = 0;
  std::uint64_t max_sleep_wakeup_advance_us = 0;
  std::uint64_t live_input_apply_count = 0;
  std::uint64_t total_live_input_apply_us = 0;
  std::uint64_t last_live_input_apply_us = 0;
  std::uint64_t max_live_input_apply_us = 0;
  std::uint64_t nand_persistence_flush_count = 0;
  std::uint64_t nand_persistence_range_count = 0;
  std::uint64_t nand_persistence_bytes = 0;
  std::uint64_t last_nand_persistence_flush_us = 0;
  std::uint64_t max_nand_persistence_flush_us = 0;
  bool peripheral_realtime_enabled = false;
  std::uint64_t peripheral_realtime_throttle_count = 0;
  std::uint64_t peripheral_realtime_clamped_cycles = 0;
  std::uint64_t pc_sample_count = 0;
  std::string pc_hotspots;
};

LiveRuntimeMetrics g_live_metrics;

struct MatrixKeyRequest {
  std::uint8_t row = 0;
  std::uint8_t column = 0;
};

class ScopedBusIoDiagnostics {
public:
  ScopedBusIoDiagnostics(c33::Bus &bus, bool enabled)
      : bus_(bus),
        previous_diagnostics_(bus.io_diagnostics_enabled()),
        previous_observation_(bus.io_observation_enabled()),
        previous_bus_access_observation_(bus.bus_access_observation_enabled()) {
    bus_.set_io_diagnostics_enabled(enabled);
    bus_.set_io_observation_enabled(enabled);
    bus_.set_bus_access_observation_enabled(enabled);
  }

  ScopedBusIoDiagnostics(const ScopedBusIoDiagnostics &) = delete;
  ScopedBusIoDiagnostics &operator=(const ScopedBusIoDiagnostics &) = delete;

  ~ScopedBusIoDiagnostics() {
    bus_.set_io_diagnostics_enabled(previous_diagnostics_);
    bus_.set_io_observation_enabled(previous_observation_);
    bus_.set_bus_access_observation_enabled(previous_bus_access_observation_);
  }

private:
  c33::Bus &bus_;
  bool previous_diagnostics_;
  bool previous_observation_;
  bool previous_bus_access_observation_;
};

struct StopPcHitRequest {
  std::uint32_t pc = 0;
  std::uint64_t count = 1;
};

struct StopRegisterValueRequest {
  std::uint8_t reg = 0xffu;
  std::uint32_t value = 0;
};

constexpr std::array<std::uint8_t, 64> kDream9288TKeyCodes = {
    0x71, 0x73, 0x39, 0x00, 0x3f, 0x24, 0x09, 0x3b,
    0x02, 0x10, 0x00, 0x00, 0x6f, 0x25, 0x0a, 0x74,
    0x03, 0x11, 0x1e, 0x78, 0x70, 0x26, 0x0b, 0x75,
    0x04, 0x12, 0x1f, 0x2c, 0x57, 0x68, 0x40, 0x76,
    0x05, 0x13, 0x20, 0x2d, 0x01, 0x31, 0x17, 0x79,
    0x06, 0x14, 0x21, 0x2e, 0x1c, 0x32, 0x18, 0x00,
    0x07, 0x15, 0x22, 0x2f, 0x69, 0x72, 0x19, 0x00,
    0x08, 0x16, 0x23, 0x30, 0x6c, 0x6d, 0x67, 0x6a,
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
  std::uint32_t ttbr = 0;
  std::uint32_t ram_size = c33::Bus::kRamSize;
  std::uint32_t sdram_size = 0;
  std::uint32_t nand_dump_base_offset = 0;
  std::uint32_t nand_dump_base_start = 0;
  std::uint32_t nand_dump_base_end = 0;
  std::uint32_t max_unknown_accesses = 0;
  std::uint32_t trace_tail = 0;
  std::uint32_t peripheral_quantum = 1;
  std::uint32_t wake_key1_release_steps = 0;
  std::uint32_t matrix_key_release_steps = 0;
  std::uint32_t pc_outside_after_hit = 0;
  std::uint32_t pc_inside_after_hit = 0;
  std::uint32_t force_lcdc_screen_start = 0;
  std::uint64_t steps = 1000;
  LiveStatusRequest live_status;
  LiveInputRequest live_input;
  bool has_entry = false;
  bool has_ttbr = false;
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
  std::uint64_t wait_skip_kind_mask = WaitSkipKind::kAll;
  bool force_gui_timer = false;
  bool force_gui_paint = false;
  bool inject_9288t_vram_demo = false;
  bool inject_9288t_firmware_gui_demo = false;
  bool force_lcdc_240x160_2bpp = false;
  bool force_lcdc_160x240_2bpp = false;
  bool force_lcdc_320x240_2bpp = false;
  bool has_force_lcdc_screen_start = false;
  bool bootloader_lcdc_240x160_2bpp = false;
  bool emulate_loader_poweridle = false;
  bool force_dt2_tp_calibration_ok = false;
  bool force_d300_tp_calibration_ok = false;
  bool force_9288t_tp_calibration_ok = false;
  bool suppress_9288t_boot_dialogs = false;
  bool jit = false;
  bool uart_log_pc = false;
  bool disable_power_on_music = false;
  bool nand_read_only = false;
  bool live_input_stdin = false;
  bool live_vs1003_audio_stdout = false;
  bool live_cpu_telemetry_stdout = false;
  bool observe_bus_accesses = false;
  std::vector<MemoryDumpRequest> memory_dumps;
  std::vector<BinaryMemoryDumpRequest> binary_memory_dumps;
  std::vector<MemoryDumpRequest> memory_watches;
  std::vector<MatrixKeyRequest> matrix_keys;
  std::vector<std::uint32_t> stop_pcs;
  std::vector<StopPcHitRequest> stop_pc_hits;
  std::vector<StopRegisterValueRequest> stop_register_values;
  std::vector<std::uint32_t> printf_hook_pcs;
  std::string debug_output_path;
  std::string uart_log_path;
  std::string nand_trace_path;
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

bool is_sdram_executable_return(c33::Bus &bus, std::uint32_t pc) {
  pc &= 0x0ffffffeu;
  if (pc < 0x020f0000u || pc >= c33::Bus::kExternalSdramBase + bus.sdram().size()) {
    return false;
  }
  return bus.fetch16(pc) != 0x0000u;
}

bool is_plausible_execute_pc(const c33::Bus &bus, std::uint32_t pc) {
  pc &= 0x0ffffffeu;
  if (pc < c33::Bus::kRamBase + bus.ram().size()) {
    return true;
  }
  if (pc >= c33::Bus::kRomBase && pc < c33::Bus::kRomBase + bus.rom().size()) {
    return true;
  }
  return pc >= c33::Bus::kExternalSdramBase && pc < c33::Bus::kExternalSdramBase + bus.sdram().size();
}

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

struct Div1LoopSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t divisor = 0;
  std::uint32_t iterations = 0;
  std::uint64_t div1_steps = 0;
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
  std::uint32_t sp = 0;
  bool stack_overlap = false;
  bool skipped = true;
};

struct ByteFillSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t destination = 0;
  std::uint32_t final_destination = 0;
  std::uint8_t value = 0;
  std::uint64_t bytes = 0;
  std::uint64_t instructions = 0;
};

struct HalfwordFillSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t destination = 0;
  std::uint32_t final_destination = 0;
  std::uint16_t value = 0;
  std::uint64_t halfwords = 0;
  std::uint64_t instructions = 0;
};

struct HalfwordTableCopySkipResult {
  std::uint32_t pc = 0;
  std::uint32_t source = 0;
  std::uint32_t destination = 0;
  std::uint16_t value = 0;
  std::uint64_t halfwords = 0;
  std::uint64_t instructions = 0;
};

constexpr std::uint64_t kMaxUnchunkedMemorySkipInstructions = 64u * 1024u;
constexpr std::uint32_t kRuntimeLowMemoryProtectedEnd = 0x00001000u;
constexpr std::uint32_t kRuntimeKernelPcBase = 0x020f0000u;
constexpr bool kEnable9288TDictionaryVoiceIndexAlias = true;
constexpr bool kEnable9288TDictionaryOpenResultPatches = false;

bool range_overlaps(std::uint32_t start, std::uint64_t bytes,
                    std::uint32_t protected_start, std::uint32_t protected_end) {
  if (bytes == 0 || protected_start >= protected_end) {
    return false;
  }
  const auto end = static_cast<std::uint64_t>(start) + bytes;
  return static_cast<std::uint64_t>(start) < protected_end && end > protected_start;
}

bool preview_jit_block_stop_before(void *, std::uint32_t pc) {
  if (pc < c33::Bus::kExternalSdramBase || pc >= 0x04000000u) {
    return true;
  }
  // Software floating-point entry points are replaced by Cpu helpers and may
  // not be crossed as ordinary sequential code.
  if (pc >= 0x02085000u && pc < 0x02085c00u) {
    return true;
  }
  if ((pc >= 0x020f4928u && pc <= 0x020f4950u) ||
      (pc >= 0x020f7200u && pc < 0x020f73e8u) ||
      (pc >= 0x02120900u && pc <= 0x021209b8u) ||
      (pc >= 0x02152da4u && pc <= 0x02153262u)) {
    return true;
  }
  switch (pc) {
  case 0x02008cc8u:
  case 0x02019554u:
  case 0x0201d422u:
  case 0x02032db2u:
  case 0x020344e8u:
  case 0x02034596u:
  case 0x020345b4u:
  case 0x0204a1c8u:
  case 0x0204ab04u:
  case 0x0204ab50u:
  case 0x0204ac54u:
  case 0x0204ac58u:
  case 0x020f5feeu:
  case 0x020f6028u:
  case 0x020f602eu:
  case 0x020fb406u:
  case 0x020feba6u:
  case 0x020fecc0u:
  case 0x020fecc8u:
  case 0x020fecd0u:
  case 0x0211f942u:
  case 0x02120c78u:
  case 0x021333e8u:
  case 0x021367beu:
  case 0x021367e2u:
  case 0x0213994cu:
  case 0x0213a170u:
  case 0x0213a172u:
  case 0x0214cf62u:
  case 0x0214d068u:
  case 0x0214d088u:
  case 0x0214d0a8u:
  case 0x0214d0bau:
  case 0x0214d1b6u:
  case 0x0214e3c2u:
  case 0x0214e548u:
  case 0x0214e56au:
  case 0x0214e57au:
  case 0x0214e6d8u:
  case 0x0214e7d2u:
  case 0x0214e830u:
  case 0x0214e834u:
  case 0x0214eb9eu:
  case 0x0214ecd0u:
  case 0x0214ed00u:
  case 0x0214ed02u:
  case 0x0214ef98u:
  case 0x0214fb80u:
  case 0x02151440u:
  case 0x02151a78u:
  case 0x02151b4au:
  case 0x021524f4u:
  case 0x02152d86u:
  case 0x02152da4u:
  case 0x0215405cu:
  case 0x02154498u:
  case 0x02154ad6u:
  case 0x021772fcu:
  case 0x021776d0u:
  case 0x02178ba6u:
  case 0x02178baeu:
  case 0x02178bb0u:
  case 0x02179a3au:
  case 0x0217b836u:
    return true;
  default:
    return false;
  }
}

bool runtime_low_memory_write_is_protected(std::uint32_t pc, std::uint32_t destination,
                                           std::uint64_t bytes) {
  return pc >= kRuntimeKernelPcBase &&
         range_overlaps(destination, bytes, c33::Bus::kRamBase, kRuntimeLowMemoryProtectedEnd);
}

bool is_runtime_low_poweridle_recovery_pc(std::uint32_t pc, bool runtime_guard_armed) {
  pc &= 0x0ffffffeu;
  return pc < 0x00000400u || (runtime_guard_armed && pc < kRuntimeLowMemoryProtectedEnd);
}

struct LcdBitbangSkipResult {
  std::uint32_t pc = 0;
  std::uint32_t return_pc = 0;
  std::uint8_t command = 0;
  std::uint64_t instructions = 0;
};

void usage() {
  std::cerr << "usage: c33emu [--steps N] [--trace] [--trace-tail N] [--coverage] [--state-json]\n"
               "              [--dump-mem ADDR:LEN] [--dump-bin ADDR:LEN FILE]\n"
               "              [--ram-size N] [--sdram-size N] [--max-unknown-accesses N]\n"
               "              [--stop-on-unknown-access] [--stop-on-pc ADDR] [--stop-on-pc-hit ADDR COUNT]\n"
               "              [--stop-on-reg-value REG VALUE] (REG 0-15, or -1 for any GPR)\n"
               "              [--stop-on-pc-outside ADDR:LEN] [--stop-on-pc-outside-after ADDR]\n"
               "              [--stop-on-pc-inside ADDR:LEN] [--stop-on-pc-inside-after ADDR]\n"
               "              [--watch-mem ADDR:LEN]\n"
               "              [--entry ADDR] [--ttbr ADDR]\n"
               "              [--load-elf FILE]\n"
               "              [--load-ram-slice ADDR FILE OFFSET LENGTH]\n"
               "              [--load-nand-boot-page ADDR FILE PAGE]\n"
               "              [--dump-vram-bmp FILE WIDTH HEIGHT BPP OFFSET]\n"
               "              [--dump-vram-ppm FILE WIDTH HEIGHT BPP OFFSET]\n"
               "              [--live-vram-bmp FILE WIDTH HEIGHT BPP OFFSET INTERVAL_STEPS [SOURCE_WIDTH]]\n"
               "              [--dump-lcdc-bmp FILE WIDTH HEIGHT] (use 0 0 for LCDC size)\n"
               "              [--live-lcdc-bmp FILE WIDTH HEIGHT INTERVAL_STEPS] (use 0 0 for LCDC size)\n"
               "              [--live-lcdc-rgb-stdout INTERVAL_STEPS]\n"
               "              [--live-lcdc-2bpp-stdout INTERVAL_STEPS]\n"
               "              [--live-vs1003-audio-stdout]\n"
               "              [--live-cpu-telemetry-stdout]\n"
               "              [--live-status-js FILE INTERVAL_STEPS]\n"
              "              [--live-input-file FILE INTERVAL_STEPS]\n"
              "              [--live-input-stdin]\n"
              "              [--observe-bus-accesses]\n"
              "              [--force-gui-timer] [--force-gui-paint]\n"
              "              [--inject-9288t-vram-demo] [--inject-9288t-firmware-gui-demo]\n"
               "              [--run-peripherals] [--peripheral-quantum CYCLES] [--wake-key1-on-halt]\n"
              "              [--wake-key1-release-steps STEPS] [--wake-key1-repeat]\n"
              "              [--fast-forward-delay-loops] [--skip-wait-loops] [--wait-skip-kinds LIST]\n"
              "              [--compress-wait-skip-steps]\n"
              "              [--jit] [--no-jit]\n"
              "              [--force-lcdc-240x160-2bpp] [--force-lcdc-160x240-2bpp]\n"
              "              [--force-lcdc-320x240-2bpp]\n"
              "              [--force-lcdc-screen-start VALUE]\n"
              "              [--bootloader-lcdc-240x160-2bpp]\n"
              "              [--disable-power-on-music]\n"
              "              [--emulate-loader-poweridle]\n"
              "              [--force-9288t-tp-calibration-ok]\n"
              "              [--suppress-9288t-boot-dialogs]\n"
              "              [--matrix-key ROW:COL] [--matrix-key-code CODE] [--matrix-key-release-steps STEPS]\n"
              "              [--hook-printf ADDR] [--debug-output FILE] [--uart-log FILE] [--uart-log-pc]\n"
              "              [--nand-trace-log FILE] [--nand-dump-base-offset OFFSET]\n"
              "              [--nand-dump-base-start OFFSET] [--nand-dump-base-end OFFSET]\n"
              "              [--nand-read-only]\n"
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

std::string normalized_token(std::string token) {
  std::string out;
  out.reserve(token.size());
  for (char ch : token) {
    if (ch == '_') {
      ch = '-';
    }
    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
  }
  return out;
}

bool add_wait_skip_kind_token(const std::string &token, std::uint64_t &mask) {
  const auto name = normalized_token(token);
  if (name.empty()) {
    return true;
  }
  if (name == "all") {
    mask |= WaitSkipKind::kAll;
    return true;
  }
  if (name == "none") {
    mask = 0;
    return true;
  }
  if (name == "copy" || name == "copies") {
    mask |= WaitSkipKind::kWordCopy | WaitSkipKind::kByteFill | WaitSkipKind::kHalfwordFill |
            WaitSkipKind::kHalfwordTableCopy | WaitSkipKind::kFixedSourceByteCopy |
            WaitSkipKind::kByteCopy | WaitSkipKind::kFramedPortByteCopy;
    return true;
  }
  if (name == "wait" || name == "waits") {
    mask |= WaitSkipKind::kPoll | WaitSkipKind::kMemoryCountdown | WaitSkipKind::kDelayedMemoryCountdown |
            WaitSkipKind::kMemoryIncrement | WaitSkipKind::kRegisterIncrement |
            WaitSkipKind::kRegisterDecrementDelay | WaitSkipKind::kNestedDelay | WaitSkipKind::kFastDelay;
    return true;
  }
  if (name == "delay" || name == "delays") {
    mask |= WaitSkipKind::kKeyboardInterruptDelay | WaitSkipKind::kRegisterDecrementDelay |
            WaitSkipKind::kNestedDelay | WaitSkipKind::kFastDelay;
    return true;
  }
  if (name == "lcd-bitbang") {
    mask |= WaitSkipKind::kLcdBitbang;
  } else if (name == "word-copy") {
    mask |= WaitSkipKind::kWordCopy;
  } else if (name == "byte-fill") {
    mask |= WaitSkipKind::kByteFill;
  } else if (name == "halfword-fill") {
    mask |= WaitSkipKind::kHalfwordFill;
  } else if (name == "halfword-table-copy") {
    mask |= WaitSkipKind::kHalfwordTableCopy;
  } else if (name == "div1") {
    mask |= WaitSkipKind::kDiv1;
  } else if (name == "odd-word-table-scan") {
    mask |= WaitSkipKind::kOddWordTableScan;
  } else if (name == "fixed-source-byte-copy") {
    mask |= WaitSkipKind::kFixedSourceByteCopy;
  } else if (name == "byte-copy") {
    mask |= WaitSkipKind::kByteCopy;
  } else if (name == "framed-port-byte-copy") {
    mask |= WaitSkipKind::kFramedPortByteCopy;
  } else if (name == "poll") {
    mask |= WaitSkipKind::kPoll;
  } else if (name == "memory-countdown") {
    mask |= WaitSkipKind::kMemoryCountdown;
  } else if (name == "delayed-memory-countdown") {
    mask |= WaitSkipKind::kDelayedMemoryCountdown;
  } else if (name == "memory-increment") {
    mask |= WaitSkipKind::kMemoryIncrement;
  } else if (name == "register-increment") {
    mask |= WaitSkipKind::kRegisterIncrement;
  } else if (name == "keyboard-interrupt-delay") {
    mask |= WaitSkipKind::kKeyboardInterruptDelay;
  } else if (name == "register-decrement-delay") {
    mask |= WaitSkipKind::kRegisterDecrementDelay;
  } else if (name == "nested-delay") {
    mask |= WaitSkipKind::kNestedDelay;
  } else if (name == "fast-delay") {
    mask |= WaitSkipKind::kFastDelay;
  } else {
    return false;
  }
  return true;
}

bool parse_wait_skip_kinds(const std::string &text, std::uint64_t &mask) {
  mask = 0;
  std::string token;
  for (char ch : text) {
    if (ch == ',' || ch == '+' || ch == ';' || std::isspace(static_cast<unsigned char>(ch)) != 0) {
      if (!add_wait_skip_kind_token(token, mask)) {
        return false;
      }
      token.clear();
    } else {
      token.push_back(ch);
    }
  }
  return add_wait_skip_kind_token(token, mask);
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
    } else if (arg == "--force-gui-timer") {
      options.force_gui_timer = true;
    } else if (arg == "--force-gui-paint") {
      options.force_gui_paint = true;
    } else if (arg == "--inject-9288t-vram-demo") {
      options.inject_9288t_vram_demo = true;
    } else if (arg == "--inject-9288t-firmware-gui-demo") {
      options.inject_9288t_firmware_gui_demo = true;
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
    } else if (arg == "--wait-skip-kinds") {
      if (++i >= argc || !parse_wait_skip_kinds(argv[i], options.wait_skip_kind_mask)) {
        return false;
      }
      options.skip_wait_loops = options.wait_skip_kind_mask != 0;
    } else if (arg == "--compress-wait-skip-steps") {
      options.compress_wait_skip_steps = true;
    } else if (arg == "--force-lcdc-240x160-2bpp") {
      options.force_lcdc_240x160_2bpp = true;
    } else if (arg == "--force-lcdc-160x240-2bpp") {
      options.force_lcdc_160x240_2bpp = true;
    } else if (arg == "--force-lcdc-320x240-2bpp") {
      options.force_lcdc_320x240_2bpp = true;
    } else if (arg == "--force-lcdc-screen-start") {
      if (++i >= argc || !parse_u32(argv[i], options.force_lcdc_screen_start) ||
          options.force_lcdc_screen_start > 0xffffu) {
        return false;
      }
      options.has_force_lcdc_screen_start = true;
    } else if (arg == "--bootloader-lcdc-240x160-2bpp") {
      options.bootloader_lcdc_240x160_2bpp = true;
      options.force_lcdc_240x160_2bpp = true;
    } else if (arg == "--disable-power-on-music") {
      options.disable_power_on_music = true;
    } else if (arg == "--emulate-loader-poweridle") {
      options.emulate_loader_poweridle = true;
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
    } else if (arg == "--stop-on-pc-hit") {
      StopPcHitRequest request;
      if (++i >= argc || !parse_u32(argv[i], request.pc)) {
        return false;
      }
      if (++i >= argc || !parse_u64(argv[i], request.count) || request.count == 0) {
        return false;
      }
      request.pc &= 0x0ffffffeu;
      options.stop_pc_hits.push_back(request);
    } else if (arg == "--stop-on-reg-value") {
      StopRegisterValueRequest request;
      std::uint32_t reg = 0;
      if (++i >= argc || !parse_u32(argv[i], reg) || (reg != 0xffffffffu && reg >= 16u)) {
        return false;
      }
      if (++i >= argc || !parse_u32(argv[i], request.value)) {
        return false;
      }
      request.reg = reg == 0xffffffffu ? 0xffu : static_cast<std::uint8_t>(reg);
      options.stop_register_values.push_back(request);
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
    } else if (arg == "--uart-log") {
      if (++i >= argc) {
        return false;
      }
      options.uart_log_path = argv[i];
    } else if (arg == "--uart-log-pc") {
      options.uart_log_pc = true;
    } else if (arg == "--nand-trace-log") {
      if (++i >= argc) {
        return false;
      }
      options.nand_trace_path = argv[i];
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
    } else if (arg == "--dump-bin") {
      if (i + 2 >= argc) {
        return false;
      }
      BinaryMemoryDumpRequest dump;
      if (!parse_memory_dump(argv[++i], dump.memory)) {
        return false;
      }
      dump.path = argv[++i];
      options.binary_memory_dumps.push_back(std::move(dump));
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
    } else if (arg == "--ttbr") {
      if (++i >= argc || !parse_u32(argv[i], options.ttbr)) {
        return false;
      }
      options.has_ttbr = true;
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
    } else if (arg == "--nand-dump-base-offset") {
      if (++i >= argc || !parse_u32(argv[i], options.nand_dump_base_offset)) {
        return false;
      }
    } else if (arg == "--nand-dump-base-start") {
      if (++i >= argc || !parse_u32(argv[i], options.nand_dump_base_start)) {
        return false;
      }
    } else if (arg == "--nand-dump-base-end") {
      if (++i >= argc || !parse_u32(argv[i], options.nand_dump_base_end)) {
        return false;
      }
    } else if (arg == "--nand-read-only") {
      options.nand_read_only = true;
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
    } else if (arg == "--live-vram-bmp") {
      if (i + 6 >= argc) {
        return false;
      }
      VramImageDumpRequest dump;
      dump.bmp = true;
      dump.path = argv[++i];
      if (!parse_u32(argv[++i], dump.width) || !parse_u32(argv[++i], dump.height) ||
          !parse_u32(argv[++i], dump.bpp) || !parse_u32(argv[++i], dump.offset) ||
          !parse_u32(argv[++i], dump.live_interval) || dump.live_interval == 0) {
        return false;
      }
      if (i + 1 < argc && argv[i + 1][0] != '-') {
        if (!parse_u32(argv[++i], dump.source_width) || dump.source_width < dump.width) {
          return false;
        }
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
    } else if (arg == "--live-lcdc-rgb-stdout") {
      if (i + 1 >= argc) {
        return false;
      }
      VramImageDumpRequest dump;
      dump.lcdc = true;
      dump.raw_rgb_stdout = true;
      dump.path = "<stdout>";
      if (!parse_u32(argv[++i], dump.live_interval) || dump.live_interval == 0) {
        return false;
      }
      options.vram_image_dumps.push_back(std::move(dump));
    } else if (arg == "--live-lcdc-2bpp-stdout") {
      if (i + 1 >= argc) {
        return false;
      }
      VramImageDumpRequest dump;
      dump.lcdc = true;
      dump.raw_2bpp_stdout = true;
      dump.path = "<stdout>";
      if (!parse_u32(argv[++i], dump.live_interval) || dump.live_interval == 0) {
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
    } else if (arg == "--live-input-file") {
      if (i + 2 >= argc) {
        return false;
      }
      options.live_input.path = argv[++i];
      if (!parse_u32(argv[++i], options.live_input.interval) || options.live_input.interval == 0) {
        return false;
      }
    } else if (arg == "--live-input-stdin") {
      options.live_input_stdin = true;
    } else if (arg == "--live-vs1003-audio-stdout") {
      options.live_vs1003_audio_stdout = true;
    } else if (arg == "--live-cpu-telemetry-stdout") {
      options.live_cpu_telemetry_stdout = true;
    } else if (arg == "--observe-bus-accesses") {
      options.observe_bus_accesses = true;
    } else if (arg == "--force-dt2-tp-calibration-ok") {
      options.force_dt2_tp_calibration_ok = true;
    } else if (arg == "--force-d300-tp-calibration-ok") {
      options.force_d300_tp_calibration_ok = true;
    } else if (arg == "--force-9288t-tp-calibration-ok") {
      options.force_9288t_tp_calibration_ok = true;
    } else if (arg == "--suppress-9288t-boot-dialogs") {
      options.suppress_9288t_boot_dialogs = true;
    } else if (arg == "--jit") {
      options.jit = true;
    } else if (arg == "--no-jit") {
      options.jit = false;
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
         !options.vram_image_dumps.empty() || !options.live_status.path.empty() ||
         !options.live_input.path.empty() || options.live_input_stdin;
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

bool should_stop_on_pc_hit(std::uint32_t pc, const std::vector<StopPcHitRequest> &stop_pc_hits,
                           std::map<std::uint32_t, std::uint64_t> &hit_counts) {
  bool matched = false;
  std::uint64_t target = 0;
  for (const auto &request : stop_pc_hits) {
    if (request.pc != pc) {
      continue;
    }
    matched = true;
    target = target == 0 ? request.count : std::min(target, request.count);
  }
  if (!matched) {
    return false;
  }
  const auto hits = ++hit_counts[pc];
  return hits >= target;
}

void format_hex32(std::ostream &out, std::uint32_t value);

void log_memory_ascii_probe(std::ostream &out, c33::Bus &bus, const char *label, std::uint32_t address,
                            std::uint32_t length) {
  out << " " << label << "=";
  format_hex32(out, address);
  out << ":";
  for (std::uint32_t i = 0; i < length; ++i) {
    if (i != 0) {
      out << (i % 16 == 0 ? "|" : " ");
    }
    out << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(bus.read8(address + i));
  }
  out << ":\"";
  for (std::uint32_t i = 0; i < length; ++i) {
    const auto ch = bus.read8(address + i);
    out << (std::isprint(static_cast<unsigned char>(ch)) ? static_cast<char>(ch) : '.');
  }
  out << "\"";
}

void log_9288t_fat_open_failure(std::ostream &out, c33::Bus &bus, const c33::CpuState &state,
                                std::uint64_t executed_steps, std::uint32_t pc) {
  out << "[9288t-fat-open-fail step=" << std::dec << executed_steps << " cycles=" << state.cycles << " pc=";
  format_hex32(out, pc);
  out << " sp=";
  format_hex32(out, state.sp);
  out << " r0=";
  format_hex32(out, state.r[0]);
  out << " r1=";
  format_hex32(out, state.r[1]);
  out << " r2=";
  format_hex32(out, state.r[2]);
  out << " r3=";
  format_hex32(out, state.r[3]);
  out << " r4=";
  format_hex32(out, state.r[4]);
  out << " r5=";
  format_hex32(out, state.r[5]);
  out << " r6=";
  format_hex32(out, state.r[6]);
  out << " r7=";
  format_hex32(out, state.r[7]);
  out << " r8=";
  format_hex32(out, state.r[8]);
  out << " r9=";
  format_hex32(out, state.r[9]);

  const auto obj = bus.read32(state.r[6]);
  out << " obj=";
  format_hex32(out, obj);
  out << " local40=";
  format_hex32(out, bus.read32(state.sp + 0x40u));
  out << " local44=";
  format_hex32(out, bus.read32(state.sp + 0x44u));
  out << " local48=";
  format_hex32(out, bus.read32(state.sp + 0x48u));
  out << " local4c=";
  format_hex32(out, bus.read32(state.sp + 0x4cu));
  out << " local50=";
  format_hex32(out, bus.read32(state.sp + 0x50u));

  log_memory_ascii_probe(out, bus, "r6mem", state.r[6], 64);
  if (obj >= 0x02000000u && obj < 0x04000000u) {
    log_memory_ascii_probe(out, bus, "objmem", obj, 96);
  }
  const auto local50 = bus.read32(state.sp + 0x50u);
  if (local50 >= 0x02000000u && local50 < 0x04000000u) {
    log_memory_ascii_probe(out, bus, "local50mem", local50, 96);
  }

  out << " callers=";
  int caller_count = 0;
  for (std::uint32_t address = state.sp & 0x0ffffffcu; address < (state.sp + 0x300u); address += 4u) {
    const auto value = bus.read32(address) & 0x0ffffffeu;
    if (value >= 0x02000000u && value < 0x02200000u) {
      if (caller_count > 0) {
        out << ",";
      }
      format_hex32(out, value);
      ++caller_count;
      if (caller_count >= 16) {
        break;
      }
    }
  }
  out << "]\n";
}

bool patch_9288t_fat_cluster_limit(c33::Bus &bus, std::uint64_t executed_steps, std::ostream *debug_output,
                                   bool *logged) {
  static constexpr std::uint32_t kLimitTable = 0x02199e40u;
  static constexpr std::uint32_t kEntryCount = 16u;
  // The current 9288T NAND has a FAT16 boot sector at logical 0x4000:
  // total sectors 503776, first data sector 768, 32 sectors/cluster.
  // Valid cluster ids are therefore below 15721.  The firmware table can
  // stay at an early 524-cluster limit after boot, which hides dictionary
  // data and voice files stored later in the volume.
  static constexpr std::uint16_t k9288tFatClusterLimit = 15721u;

  bool changed = false;
  std::array<std::uint16_t, kEntryCount> before{};
  for (std::uint32_t index = 0; index < kEntryCount; ++index) {
    const auto address = kLimitTable + index * 2u;
    const auto value = bus.read16(address);
    before[index] = value;
    if (value != 0u && value < k9288tFatClusterLimit) {
      bus.write16(address, k9288tFatClusterLimit);
      changed = true;
    }
  }

  if (changed && debug_output != nullptr && logged != nullptr && !*logged) {
    *debug_output << "[9288t-fat-cluster-limit-patched step=" << std::dec << executed_steps
                  << " limit=" << k9288tFatClusterLimit << " table=[";
    for (std::uint32_t index = 0; index < kEntryCount; ++index) {
      if (index != 0) {
        *debug_output << ",";
      }
      format_hex32(*debug_output, before[index]);
    }
    *debug_output << "] activeIndex=";
    format_hex32(*debug_output, bus.read8(0x0229e03cu));
    *debug_output << "]\n";
    debug_output->flush();
    *logged = true;
  }

  return changed;
}

struct LiveInputTapLatch {
  std::uint64_t last_id = 0;
  std::uint64_t press_step = 0;
  std::uint64_t release_step = 0;
  std::uint16_t x = 0;
  std::uint16_t y = 0;
  std::uint16_t width = 160;
  std::uint16_t height = 240;
  bool active = false;
};

struct LiveInputKeyLatch {
  std::uint64_t last_id = 0;
  std::uint64_t release_us = 0;
  std::uint64_t force_release_us = 0;
  std::uint64_t sample_reads_at_press = 0;
  std::uint64_t scan_writes_at_press = 0;
  std::uint64_t cpu_sample_reads_at_press = 0;
  bool scan_seen = false;
  std::uint8_t row = 0;
  std::uint8_t column = 0;
  bool active = false;
};

struct LiveInputKey6Latch {
  std::uint64_t last_id = 0;
  std::uint64_t release_us = 0;
  std::uint64_t force_release_us = 0;
  std::uint8_t bit = 0;
  bool active = false;
};

struct LiveInputState {
  LiveInputTapLatch tap_latch;
  LiveInputKeyLatch key_latch;
  LiveInputKey6Latch key6_latch;
  std::array<std::array<std::uint64_t, 8>, 8> matrix_min_release_us{};
  std::array<std::uint64_t, 8> key6_min_release_us{};
  std::array<std::uint8_t, 8> applied_matrix_rows{0xffu, 0xffu, 0xffu, 0xffu,
                                                  0xffu, 0xffu, 0xffu, 0xffu};
  std::uint8_t applied_key6_pressed_mask = 0;
  std::string current_body;
};

struct LiveInputStdinEvent {
  std::string body;
  std::uint64_t queued_us = 0;
};

struct LiveInputStdinQueue {
  std::mutex mutex;
  std::deque<LiveInputStdinEvent> events;
  std::atomic_bool pending{false};
  std::atomic_bool shutdown_requested{false};
  std::atomic_bool live_status_enabled{true};
};

LiveInputStdinQueue &live_input_stdin_queue() {
  static auto *queue = new LiveInputStdinQueue();
  return *queue;
}

std::uint64_t steady_now_us() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

std::uint64_t system_now_us() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count());
}

void record_live_input_stamp_token(const std::string &token) {
  const auto first = token.find(':', 6);
  const auto second = first == std::string::npos ? std::string::npos : token.find(':', first + 1);
  const auto third = second == std::string::npos ? std::string::npos : token.find(':', second + 1);
  if (first == std::string::npos || second == std::string::npos || third != std::string::npos) {
    return;
  }

  std::uint64_t id = 0;
  std::uint64_t client_us = 0;
  std::uint64_t server_us = 0;
  if (!parse_u64(token.substr(6, first - 6), id) ||
      !parse_u64(token.substr(first + 1, second - first - 1), client_us) ||
      !parse_u64(token.substr(second + 1), server_us) ||
      id == 0 || id == g_live_metrics.last_input_stamp_id) {
    return;
  }

  const auto now_us = system_now_us();
  g_live_metrics.last_input_stamp_id = id;
  ++g_live_metrics.input_stamp_count;
  constexpr std::uint64_t kMaxReasonableLatencyUs = 60ull * 1000ull * 1000ull;
  if (client_us != 0 && now_us >= client_us && now_us - client_us < kMaxReasonableLatencyUs) {
    g_live_metrics.last_input_browser_to_matrix_us = now_us - client_us;
    g_live_metrics.max_input_browser_to_matrix_us =
        std::max(g_live_metrics.max_input_browser_to_matrix_us, g_live_metrics.last_input_browser_to_matrix_us);
  }
  if (server_us != 0 && now_us >= server_us && now_us - server_us < kMaxReasonableLatencyUs) {
    g_live_metrics.last_input_server_to_matrix_us = now_us - server_us;
    g_live_metrics.max_input_server_to_matrix_us =
        std::max(g_live_metrics.max_input_server_to_matrix_us, g_live_metrics.last_input_server_to_matrix_us);
  }
}

std::array<std::uint8_t, 8> released_live_matrix_rows() {
  return {0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu};
}

void apply_live_input_matrix_target(c33::Bus &bus, LiveInputState &state,
                                    const std::array<std::uint8_t, 8> &target_rows) {
  for (std::uint8_t row = 0; row < target_rows.size(); ++row) {
    const auto changed = static_cast<std::uint8_t>(state.applied_matrix_rows[row] ^ target_rows[row]);
    if (changed == 0) {
      continue;
    }
    for (std::uint8_t column = 0; column < 8u; ++column) {
      const auto mask = static_cast<std::uint8_t>(1u << column);
      if ((changed & mask) != 0) {
        bus.set_key_matrix(row, column, (target_rows[row] & mask) == 0);
      }
    }
  }
  state.applied_matrix_rows = target_rows;
}

void apply_live_input_key6_target(c33::Bus &bus, LiveInputState &state, std::uint8_t target_pressed_mask) {
  const auto changed = static_cast<std::uint8_t>(state.applied_key6_pressed_mask ^ target_pressed_mask);
  if (changed == 0) {
    return;
  }
  for (std::uint8_t bit = 0; bit < 8u; ++bit) {
    const auto mask = static_cast<std::uint8_t>(1u << bit);
    if ((changed & mask) != 0) {
      bus.set_key6_input_bit(bit, (target_pressed_mask & mask) != 0);
    }
  }
  state.applied_key6_pressed_mask = target_pressed_mask;
}

bool key_scan_selects_matrix_row(std::uint8_t scan, std::uint8_t row) {
  return row < 8u && (scan & static_cast<std::uint8_t>(1u << row)) == 0;
}

void merge_live_input_latches(c33::Bus &bus, LiveInputState &state, std::uint64_t executed_steps, bool saw_pen,
                              std::array<std::uint8_t, 8> &target_rows,
                              std::uint8_t &target_key6_pressed_mask) {
  const auto now_us = steady_now_us();
  if (state.key_latch.active) {
    if (!state.key_latch.scan_seen &&
        bus.key_matrix_cpu_sample_read_count() != state.key_latch.cpu_sample_reads_at_press &&
        key_scan_selects_matrix_row(bus.last_key_matrix_cpu_sample_scan(), state.key_latch.row)) {
      state.key_latch.scan_seen = true;
    }
    state.key_latch.active =
        now_us < state.key_latch.release_us ||
        (!state.key_latch.scan_seen && now_us < state.key_latch.force_release_us);
    if (state.key_latch.active) {
      target_rows[state.key_latch.row] =
          static_cast<std::uint8_t>(target_rows[state.key_latch.row] & ~(1u << state.key_latch.column));
    }
  }
  if (state.key6_latch.active) {
    state.key6_latch.active = now_us < state.key6_latch.release_us ||
                              now_us < state.key6_latch.force_release_us;
    if (state.key6_latch.active) {
      target_key6_pressed_mask = static_cast<std::uint8_t>(target_key6_pressed_mask | (1u << state.key6_latch.bit));
    }
  }

  if (state.tap_latch.active && !saw_pen) {
    const auto down = executed_steps >= state.tap_latch.press_step && executed_steps < state.tap_latch.release_step;
    bus.set_pen_input(down, state.tap_latch.x, state.tap_latch.y, state.tap_latch.width, state.tap_latch.height);
    state.tap_latch.active = executed_steps < state.tap_latch.release_step;
  }
}

void apply_live_input_min_hold(LiveInputState &state, std::array<std::uint8_t, 8> &target_rows,
                               std::uint8_t &target_key6_pressed_mask) {
  constexpr std::uint64_t kMatrixMinHoldUs = 90000ull;
  const auto now_us = steady_now_us();

  for (std::uint8_t row = 0; row < target_rows.size(); ++row) {
    for (std::uint8_t column = 0; column < 8u; ++column) {
      const auto mask = static_cast<std::uint8_t>(1u << column);
      auto &hold_until = state.matrix_min_release_us[row][column];
      if ((target_rows[row] & mask) == 0) {
        if (hold_until == 0) {
          hold_until = now_us + kMatrixMinHoldUs;
        }
        continue;
      }
      if (hold_until != 0 && now_us < hold_until) {
        target_rows[row] = static_cast<std::uint8_t>(target_rows[row] & ~mask);
      } else {
        hold_until = 0;
      }
    }
  }

  for (std::uint8_t bit = 0; bit < 8u; ++bit) {
    const auto mask = static_cast<std::uint8_t>(1u << bit);
    auto &hold_until = state.key6_min_release_us[bit];
    if ((target_key6_pressed_mask & mask) != 0) {
      if (hold_until == 0) {
        hold_until = now_us + kMatrixMinHoldUs;
      }
      continue;
    }
    if (hold_until != 0 && now_us < hold_until) {
      target_key6_pressed_mask = static_cast<std::uint8_t>(target_key6_pressed_mask | mask);
    } else {
      hold_until = 0;
    }
  }
}

void apply_live_input_body(c33::Bus &bus, LiveInputState &state, const std::string &body,
                           std::uint64_t executed_steps, bool remember_body) {
  if (remember_body) {
    state.current_body = body;
  }
  constexpr std::uint64_t kTapSettleSteps = 250000ull;
  constexpr std::uint64_t kTapHoldSteps = 2500000ull;
  // A scan-confirmed browser pulse only needs to bridge one matrix scan.  The
  // previous 100 ms floor crossed the dictionary firmware's repeat window
  // while the emulated CPU ran ahead, so a single click could type twice.
  // The force-release path below still extends an unobserved pulse to 700 ms.
  constexpr std::uint64_t kKeyMinHoldUs = 35000ull;
  constexpr std::uint64_t kKeyMaxHoldUs = 4000000ull;

  auto target_rows = released_live_matrix_rows();
  std::uint8_t target_key6_pressed_mask = 0;

  std::istringstream file(body);
  std::string token;
  bool saw_pen = false;
  bool explicit_pen_down = false;
  while (file >> token) {
    if (token.rfind("stamp:", 0) == 0) {
      record_live_input_stamp_token(token);
      continue;
    }

    if (token.rfind("tap:", 0) == 0) {
      const auto first = token.find(':', 4);
      const auto second = first == std::string::npos ? std::string::npos : token.find(':', first + 1);
      const auto third = second == std::string::npos ? std::string::npos : token.find(':', second + 1);
      if (first == std::string::npos || second == std::string::npos) {
        continue;
      }
      std::uint64_t id = 0;
      std::uint32_t x = 0;
      std::uint32_t y = 0;
      std::uint32_t width = 160;
      std::uint32_t height = 240;
      if (!parse_u64(token.substr(4, first - 4), id) ||
          !parse_u32(token.substr(first + 1, second - first - 1), x)) {
        continue;
      }
      if (third == std::string::npos) {
        if (!parse_u32(token.substr(second + 1), y)) {
          continue;
        }
      } else {
        const auto fourth = token.find(':', third + 1);
        if (!parse_u32(token.substr(second + 1, third - second - 1), y)) {
          continue;
        }
        if (fourth == std::string::npos) {
          if (!parse_u32(token.substr(third + 1), width)) {
            continue;
          }
        } else if (!parse_u32(token.substr(third + 1, fourth - third - 1), width) ||
                   !parse_u32(token.substr(fourth + 1), height)) {
          continue;
        }
      }
      if (id != 0 && id != state.tap_latch.last_id) {
        state.tap_latch.last_id = id;
        state.tap_latch.active = true;
        state.tap_latch.press_step = executed_steps + kTapSettleSteps;
        state.tap_latch.release_step = state.tap_latch.press_step + kTapHoldSteps;
        state.tap_latch.x = static_cast<std::uint16_t>(std::min<std::uint32_t>(x, 0xffffu));
        state.tap_latch.y = static_cast<std::uint16_t>(std::min<std::uint32_t>(y, 0xffffu));
        state.tap_latch.width =
            static_cast<std::uint16_t>(std::min<std::uint32_t>(std::max<std::uint32_t>(width, 1u), 0xffffu));
        state.tap_latch.height =
            static_cast<std::uint16_t>(std::min<std::uint32_t>(std::max<std::uint32_t>(height, 1u), 0xffffu));
      }
      continue;
    }

    if (token.rfind("key:", 0) == 0) {
      const auto first = token.find(':', 4);
      const auto second = first == std::string::npos ? std::string::npos : token.find(':', first + 1);
      const auto third = second == std::string::npos ? std::string::npos : token.find(':', second + 1);
      if (first == std::string::npos || second == std::string::npos || third == std::string::npos) {
        continue;
      }
      std::uint64_t id = 0;
      std::uint32_t row = 0;
      std::uint32_t column = 0;
      std::uint32_t hold_ms = 0;
      if (!parse_u64(token.substr(4, first - 4), id) ||
          !parse_u32(token.substr(first + 1, second - first - 1), row) ||
          !parse_u32(token.substr(second + 1, third - second - 1), column) ||
          !parse_u32(token.substr(third + 1), hold_ms)) {
        continue;
      }
      if (id != 0 && id != state.key_latch.last_id && row < 8u && column < 8u) {
        const auto hold_us =
            std::min<std::uint64_t>(kKeyMaxHoldUs,
                                    std::max<std::uint64_t>(kKeyMinHoldUs,
                                                            static_cast<std::uint64_t>(hold_ms) * 1000ull));
        const auto now_us = steady_now_us();
        state.key_latch.last_id = id;
        state.key_latch.active = true;
        state.key_latch.release_us = now_us + hold_us;
        state.key_latch.force_release_us = now_us + std::max<std::uint64_t>(hold_us, 700000ull);
        state.key_latch.sample_reads_at_press = bus.key_matrix_sample_read_count();
        state.key_latch.scan_writes_at_press = bus.key_scan_write_count();
        state.key_latch.cpu_sample_reads_at_press = bus.key_matrix_cpu_sample_read_count();
        state.key_latch.scan_seen = false;
        state.key_latch.row = static_cast<std::uint8_t>(row);
        state.key_latch.column = static_cast<std::uint8_t>(column);
      }
      continue;
    }

    if (token.rfind("key6:", 0) == 0) {
      const auto first = token.find(':', 5);
      const auto second = first == std::string::npos ? std::string::npos : token.find(':', first + 1);
      if (first == std::string::npos) {
        std::uint32_t bit = 0;
        if (parse_u32(token.substr(5), bit) && bit < 8u) {
          target_key6_pressed_mask = static_cast<std::uint8_t>(target_key6_pressed_mask | (1u << bit));
        }
        continue;
      }
      if (second == std::string::npos) {
        continue;
      }
      std::uint64_t id = 0;
      std::uint32_t bit = 0;
      std::uint32_t hold_ms = 0;
      if (!parse_u64(token.substr(5, first - 5), id) ||
          !parse_u32(token.substr(first + 1, second - first - 1), bit) ||
          !parse_u32(token.substr(second + 1), hold_ms)) {
        continue;
      }
      if (id != 0 && id != state.key6_latch.last_id && bit < 8u) {
        const auto hold_us =
            std::min<std::uint64_t>(kKeyMaxHoldUs,
                                    std::max<std::uint64_t>(kKeyMinHoldUs,
                                                            static_cast<std::uint64_t>(hold_ms) * 1000ull));
        const auto now_us = steady_now_us();
        state.key6_latch.last_id = id;
        state.key6_latch.active = true;
        state.key6_latch.release_us = now_us + hold_us;
        state.key6_latch.force_release_us = now_us + std::max<std::uint64_t>(hold_us, 650000ull);
        state.key6_latch.bit = static_cast<std::uint8_t>(bit);
      }
      continue;
    }

    if (token.rfind("pen:", 0) == 0) {
      const auto first = token.find(':', 4);
      const auto second = first == std::string::npos ? std::string::npos : token.find(':', first + 1);
      const auto third = second == std::string::npos ? std::string::npos : token.find(':', second + 1);
      if (first == std::string::npos || second == std::string::npos) {
        continue;
      }
      std::uint32_t x = 0;
      std::uint32_t y = 0;
      std::uint32_t width = 160;
      std::uint32_t height = 240;
      const auto down_text = token.substr(4, first - 4);
      if (!parse_u32(token.substr(first + 1, second - first - 1), x)) {
        continue;
      }
      if (third == std::string::npos) {
        if (!parse_u32(token.substr(second + 1), y)) {
          continue;
        }
      } else {
        const auto fourth = token.find(':', third + 1);
        if (!parse_u32(token.substr(second + 1, third - second - 1), y)) {
          continue;
        }
        if (fourth == std::string::npos) {
          if (!parse_u32(token.substr(third + 1), width)) {
            continue;
          }
        } else {
          if (!parse_u32(token.substr(third + 1, fourth - third - 1), width) ||
              !parse_u32(token.substr(fourth + 1), height)) {
            continue;
          }
        }
      }
      width = std::max<std::uint32_t>(width, 1u);
      height = std::max<std::uint32_t>(height, 1u);
      saw_pen = true;
      explicit_pen_down = down_text == "down" || down_text == "1";
      state.tap_latch.active = false;
      bus.set_pen_input(explicit_pen_down,
                        static_cast<std::uint16_t>(std::min<std::uint32_t>(x, 0xffffu)),
                        static_cast<std::uint16_t>(std::min<std::uint32_t>(y, 0xffffu)),
                        static_cast<std::uint16_t>(std::min<std::uint32_t>(width, 0xffffu)),
                        static_cast<std::uint16_t>(std::min<std::uint32_t>(height, 0xffffu)));
      continue;
    }

    const auto colon = token.find(':');
    if (colon == std::string::npos) {
      continue;
    }
    std::uint32_t row = 0;
    std::uint32_t column = 0;
    if (!parse_u32(token.substr(0, colon), row) || !parse_u32(token.substr(colon + 1), column)) {
      continue;
    }
    if (row < 8u && column < 8u) {
      target_rows[row] = static_cast<std::uint8_t>(target_rows[row] & ~(1u << column));
    }
  }

  merge_live_input_latches(bus, state, executed_steps, saw_pen, target_rows, target_key6_pressed_mask);
  apply_live_input_min_hold(state, target_rows, target_key6_pressed_mask);
  apply_live_input_matrix_target(bus, state, target_rows);
  apply_live_input_key6_target(bus, state, target_key6_pressed_mask);
}

void refresh_live_input_state(c33::Bus &bus, LiveInputState &state, std::uint64_t executed_steps) {
  apply_live_input_body(bus, state, state.current_body, executed_steps, false);
}

void apply_live_input_file(c33::Bus &bus, LiveInputState &state, const LiveInputRequest &request,
                           std::uint64_t executed_steps) {
  if (request.path.empty()) {
    refresh_live_input_state(bus, state, executed_steps);
    return;
  }

  std::ifstream file(request.path, std::ios::in | std::ios::binary);
  if (!file) {
    refresh_live_input_state(bus, state, executed_steps);
    return;
  }

  std::ostringstream body;
  body << file.rdbuf();
  apply_live_input_body(bus, state, body.str(), executed_steps, true);
}

void start_live_input_stdin_reader() {
  auto &input_queue = live_input_stdin_queue();
  input_queue.shutdown_requested.store(false, std::memory_order_release);
  const char *on_demand = std::getenv("C33_LIVE_STATUS_ON_DEMAND");
  input_queue.live_status_enabled.store(
      on_demand == nullptr || on_demand[0] == '\0' || on_demand[0] == '0',
      std::memory_order_release);
  std::thread([] {
    std::string line;
    auto &queue = live_input_stdin_queue();
    while (std::getline(std::cin, line)) {
      if (!line.empty() && line.back() == '\r') {
        line.pop_back();
      }
      if (line == "host:shutdown") {
        queue.shutdown_requested.store(true, std::memory_order_release);
        queue.pending.store(true, std::memory_order_release);
        continue;
      }
      if (line == "host:status:on" || line == "host:status:off") {
        queue.live_status_enabled.store(line == "host:status:on", std::memory_order_release);
        continue;
      }
      std::lock_guard<std::mutex> lock(queue.mutex);
      if (queue.events.size() >= 512u) {
        queue.events.pop_front();
      }
      queue.events.push_back({line, steady_now_us()});
      queue.pending.store(true, std::memory_order_release);
    }
  }).detach();
}

std::size_t drain_live_input_stdin(c33::Bus &bus, LiveInputState &state, std::uint64_t executed_steps) {
  std::deque<LiveInputStdinEvent> events;
  auto &queue = live_input_stdin_queue();
  {
    std::lock_guard<std::mutex> lock(queue.mutex);
    events.swap(queue.events);
    queue.pending.store(false, std::memory_order_release);
  }
  if (events.empty()) {
    refresh_live_input_state(bus, state, executed_steps);
    return 0;
  }

  const auto now_us = steady_now_us();
  for (const auto &event : events) {
    ++g_live_metrics.stdin_input_event_count;
    if (event.queued_us != 0 && now_us >= event.queued_us) {
      g_live_metrics.last_input_queue_us = now_us - event.queued_us;
      g_live_metrics.max_input_queue_us =
          std::max(g_live_metrics.max_input_queue_us, g_live_metrics.last_input_queue_us);
    }
    apply_live_input_body(bus, state, event.body, executed_steps, true);
  }
  return events.size();
}

std::uint32_t float_bits(float value) {
  std::uint32_t bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  return bits;
}

void seed_d300_tp_calibration(c33::Bus &bus) {
  static constexpr std::uint32_t kGCalibratePoint = 0x0001e174u;
  static constexpr std::uint32_t kGfStepX = 0x0001e178u;
  static constexpr std::uint32_t kGfStepY = 0x0001e17cu;
  static constexpr std::uint32_t kTpCtl = 0x0006c3f8u;
  static constexpr std::uint16_t kCenterAdcX = 0x0fe8u;
  static constexpr std::uint16_t kCenterAdcY = 0x1018u;
  static constexpr float kStepX = 56.0f;
  static constexpr float kStepY = 34.5f;

  bus.write16(kGCalibratePoint, kCenterAdcX);
  bus.write16(kGCalibratePoint + 2u, kCenterAdcY);
  bus.write32(kGfStepX, float_bits(kStepX));
  bus.write32(kGfStepY, float_bits(kStepY));

  bus.write8(kTpCtl, 0x02u);
  bus.write8(kTpCtl + 1u, 0x00u);
  bus.write16(kTpCtl + 2u, kCenterAdcX);
  bus.write16(kTpCtl + 4u, kCenterAdcY);
  bus.write16(kTpCtl + 6u, 80u);
  bus.write16(kTpCtl + 8u, 120u);
  bus.write32(kTpCtl + 12u, float_bits(kStepX));
  bus.write32(kTpCtl + 16u, float_bits(kStepY));
  bus.write16(kTpCtl + 20u, 0x0338u);
  bus.write16(kTpCtl + 22u, 0x0308u);
  bus.write16(kTpCtl + 24u, 0x1f43u);
  bus.write16(kTpCtl + 26u, 0x1cf0u);
}

void seed_9288t_tp_calibration(c33::Bus &bus) {
  static constexpr std::uint32_t kTpCtl = 0x0229230cu;
  static constexpr std::uint16_t kCenterAdcX = 0x0fe8u;
  static constexpr std::uint16_t kCenterAdcY = 0x1018u;
  static constexpr float kStepX = 56.0f;
  static constexpr float kStepY = 34.5f;

  bus.write8(kTpCtl, 0x02u);
  bus.write8(kTpCtl + 1u, 0x00u);
  bus.write16(kTpCtl + 2u, kCenterAdcX);
  bus.write16(kTpCtl + 4u, kCenterAdcY);
  bus.write16(kTpCtl + 6u, 80u);
  bus.write16(kTpCtl + 8u, 120u);
  bus.write32(kTpCtl + 12u, float_bits(kStepX));
  bus.write32(kTpCtl + 16u, float_bits(kStepY));
  bus.write16(kTpCtl + 20u, 0x0338u);
  bus.write16(kTpCtl + 22u, 0x0308u);
  bus.write16(kTpCtl + 24u, 0x1f43u);
  bus.write16(kTpCtl + 26u, 0x1cf0u);
}

bool has_pending_external_interrupt(const c33::CpuState &state) {
  for (bool pending : state.external_interrupt.pending) {
    if (pending) {
      return true;
    }
  }
  return false;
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
      bus.fetch16(pc + 20u) != 0x6804u || bus.fetch16(pc + 22u) != 0x1af5u) {
    return false;
  }

  const auto address = (state.r[15] + 0x000019dcu) & 0x0fffffffu;
  const auto count = bus.read32(address);
  if (count == 0 || count > 0x01000000u) {
    return false;
  }

  skip_result.pc = pc;
  skip_result.address = address;
  skip_result.count = count;
  skip_result.instructions = static_cast<std::uint64_t>(count) * 12u;
  if (runtime_low_memory_write_is_protected(pc, address, 4u)) {
    return false;
  }

  bus.write32(address, 0);
  state.r[4] = 0;
  state.psr.set_nzvc_sub(0, 0, 0);
  state.pc = (pc + 24u) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_delayed_memory_countdown_loop(c33::Cpu &cpu, c33::Bus &bus,
                                            MemoryCountdownSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  const std::uint32_t candidates[] = {
      pc,
      pc >= 6u ? pc - 6u : 0xffffffffu,
      pc >= 8u ? pc - 8u : 0xffffffffu,
      pc >= 14u ? pc - 14u : 0xffffffffu,
      pc >= 20u ? pc - 20u : 0xffffffffu,
  };

  std::uint32_t start_pc = 0xffffffffu;
  for (const auto candidate : candidates) {
    if (candidate == 0xffffffffu) {
      continue;
    }
    static constexpr std::array<std::uint16_t, 13> kPattern{
        0xc000u, 0xd9dcu, 0x30f4u, 0x6414u, 0xc000u, 0xd9dcu, 0x3cf4u,
        0xc000u, 0xd9dcu, 0x30f4u, 0x6804u, 0x1bf5u, 0x6c01u,
    };
    bool matched = true;
    for (std::size_t i = 0; i < kPattern.size(); ++i) {
      matched = matched && bus.fetch16(candidate + static_cast<std::uint32_t>(i * 2u)) == kPattern[i];
    }
    if (matched) {
      start_pc = candidate;
      break;
    }
  }
  if (start_pc == 0xffffffffu) {
    return false;
  }

  const auto address = (state.r[15] + 0x000019dcu) & 0x0fffffffu;
  const auto count = bus.read32(address);
  if (count == 0 || count > 0x01000000u) {
    return false;
  }

  skip_result.pc = start_pc;
  skip_result.address = address;
  skip_result.count = count;
  skip_result.instructions = static_cast<std::uint64_t>(count) * 13u;
  if (runtime_low_memory_write_is_protected(start_pc, address, 4u)) {
    return false;
  }

  bus.write32(address, 0);
  state.r[1] = 0;
  state.r[4] = 0;
  state.psr.set_nzvc_sub(0, 0, 0);
  state.pc = (start_pc + 26u) & 0x0ffffffeu;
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
  if (runtime_low_memory_write_is_protected(pc, address, 4u)) {
    return false;
  }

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

  if (bus.fetch16(pc) == 0x6807u && bus.fetch16(pc + 2u) == 0x1bffu &&
      bus.fetch16(pc + 4u) == 0x6417u) {
    const auto initial = state.r[7];
    if (initial > 0x01000000u) {
      return false;
    }

    skip_result.pc = pc;
    skip_result.initial = initial;
    skip_result.iterations = static_cast<std::uint64_t>(initial) + 1u;
    skip_result.instructions = skip_result.iterations * 3u;

    state.r[7] = 0xffffffffu;
    state.psr.set_nzvc_sub(0, 1, static_cast<std::uint64_t>(0) - 1u);
    state.pc = (pc + 6u) & 0x0ffffffeu;
    state.cycles += skip_result.instructions;
    state.ext.clear();
    state.delay.clear();
    return true;
  }

  if (bus.fetch16(pc) == 0x6806u && bus.fetch16(pc + 2u) == 0x09ffu &&
      bus.fetch16(pc + 4u) == 0x6416u) {
    const auto initial = state.r[6];
    if (initial > 0x01000000u) {
      return false;
    }

    skip_result.pc = pc;
    skip_result.initial = initial;
    skip_result.iterations = static_cast<std::uint64_t>(initial) + 1u;
    skip_result.instructions = skip_result.iterations * 3u;

    state.r[6] = 0xffffffffu;
    state.psr.set_nzvc_sub(0, 1, static_cast<std::uint64_t>(0) - 1u);
    state.pc = (pc + 6u) & 0x0ffffffeu;
    state.cycles += skip_result.instructions;
    state.ext.clear();
    state.delay.clear();
    return true;
  }

  return false;
}

bool try_skip_keyboard_interrupt_delay_loop(c33::Cpu &cpu, c33::Bus &bus,
                                            RegisterDecrementDelaySkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.repeat.active) {
    return false;
  }

  const auto pc = state.pc;
  if (pc != 0x0213994cu || bus.fetch16(pc) != 0x6804u || bus.fetch16(pc + 2u) != 0x09ffu ||
      bus.fetch16(pc + 4u) != 0x6414u) {
    return false;
  }

  const auto initial = state.r[4];
  if (initial > 0x01000000u) {
    return false;
  }

  skip_result.pc = pc;
  skip_result.initial = initial;
  skip_result.iterations = static_cast<std::uint64_t>(initial) + 1u;
  skip_result.instructions = skip_result.iterations * 3u;

  state.r[4] = 0xffffffffu;
  state.psr.set_nzvc_sub(0, 1, static_cast<std::uint64_t>(0) - 1u);
  state.pc = (pc + 6u) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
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

  const auto instructions = 2u + static_cast<std::uint64_t>(words) * 4u;
  if (instructions > kMaxUnchunkedMemorySkipInstructions) {
    return false;
  }
  if (runtime_low_memory_write_is_protected(pc, destination, bytes)) {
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
  skip_result.instructions = instructions;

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
  if (bus.fetch16(pc) == 0x6808u && bus.fetch16(pc + 2u) == 0x1805u &&
      bus.fetch16(pc + 4u) == 0x257au && bus.fetch16(pc + 6u) == 0x356au &&
      bus.fetch16(pc + 8u) == 0x6418u && bus.fetch16(pc + 10u) == 0x1efbu) {
    const auto bytes = state.r[8];
    if (bytes > 16u * 1024u * 1024u) {
      return false;
    }

    auto source = state.r[7] & 0x0fffffffu;
    auto destination = state.r[6] & 0x0fffffffu;
    const auto copy_end = static_cast<std::uint64_t>(destination) + bytes;
    const auto stack_start = static_cast<std::uint64_t>(state.sp & 0x0fffffffu);
    const auto stack_end = stack_start + 0x40u;
    if (static_cast<std::uint64_t>(destination) < stack_end && copy_end > stack_start) {
      return false;
    }
    skip_result.pc = pc;
    skip_result.source = source;
    skip_result.destination = destination;
    skip_result.bytes = bytes;
    skip_result.instructions = 2u + static_cast<std::uint64_t>(bytes) * 4u;
    if (skip_result.instructions > kMaxUnchunkedMemorySkipInstructions) {
      return false;
    }
    if (runtime_low_memory_write_is_protected(pc, destination, bytes)) {
      return false;
    }
    skip_result.sp = state.sp;
    skip_result.stack_overlap = static_cast<std::uint64_t>(destination) < stack_end && copy_end > stack_start;

    for (std::uint32_t i = 0; i < bytes; ++i) {
      const auto value = bus.read8(source);
      bus.write8(destination, value);
      state.r[10] = value;
      source = (source + 1u) & 0x0fffffffu;
      destination = (destination + 1u) & 0x0fffffffu;
    }

    skip_result.final_source = source;
    skip_result.final_destination = destination;
    state.r[6] = destination;
    state.r[7] = source;
    state.r[8] = 0;
    state.psr.set_nzvc_sub(0, 0, 0);
    state.pc = (pc + 12u) & 0x0ffffffeu;
    state.cycles += skip_result.instructions;
    state.ext.clear();
    state.delay.clear();
    return true;
  }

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
  const auto copy_end = static_cast<std::uint64_t>(destination) + bytes;
  const auto stack_start = static_cast<std::uint64_t>(state.sp & 0x0fffffffu);
  const auto stack_end = stack_start + 0x40u;
  if (static_cast<std::uint64_t>(destination) < stack_end && copy_end > stack_start) {
    return false;
  }
  skip_result.pc = pc;
  skip_result.source = source;
  skip_result.destination = destination;
  skip_result.bytes = bytes;
  skip_result.instructions = static_cast<std::uint64_t>(bytes) * 4u;
  skip_result.sp = state.sp;
  skip_result.stack_overlap = static_cast<std::uint64_t>(destination) < stack_end && copy_end > stack_start;

  if (skip_result.instructions > kMaxUnchunkedMemorySkipInstructions) {
    return false;
  }
  if (runtime_low_memory_write_is_protected(pc, destination, bytes)) {
    return false;
  }

  if (pc == 0x021367beu && destination >= 0x00001400u && destination < 0x00004500u &&
      bytes <= 0x4000u) {
    skip_result.skipped = false;
    return false;
  }

  std::uint8_t last_value = 0;
  for (std::uint32_t i = 0; i < bytes; ++i) {
    const auto value = bus.read8(source);
    last_value = value;
    bus.write8(destination, value);
    source = (source + 1u) & 0x0fffffffu;
    destination = (destination + 1u) & 0x0fffffffu;
  }

  skip_result.final_source = source;
  skip_result.final_destination = destination;
  state.r[6] = destination;
  state.r[7] = source;
  state.r[8] = 0;
  state.r[10] = last_value;
  state.psr.set_nzvc_sub(1, 1, 0);
  state.pc = (pc + 8u) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_fixed_source_byte_copy_loop(c33::Cpu &cpu, c33::Bus &bus, ByteCopySkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  std::uint32_t start_pc = 0xffffffffu;
  for (const auto candidate : {pc, pc >= 2u ? pc - 2u : 0xffffffffu, pc >= 4u ? pc - 4u : 0xffffffffu,
                               pc >= 6u ? pc - 6u : 0xffffffffu}) {
    if (candidate == 0xffffffffu) {
      continue;
    }
    if (candidate == 0x026030b2u) {
      start_pc = candidate;
      break;
    }
  }
  if (start_pc != 0x026030b2u || bus.fetch16(start_pc) != 0x2464u || bus.fetch16(start_pc + 2u) != 0x3514u ||
      bus.fetch16(start_pc + 4u) != 0x6415u || bus.fetch16(start_pc + 6u) != 0x1afdu) {
    return false;
  }

  auto bytes = state.r[5];
  if (bytes == 0 || bytes > 16u * 1024u * 1024u) {
    return false;
  }

  const auto source = state.r[6] & 0x0fffffffu;
  auto destination = state.r[1] & 0x0fffffffu;
  skip_result.pc = start_pc;
  skip_result.source = source;
  skip_result.destination = destination;
  skip_result.bytes = bytes;
  skip_result.instructions = static_cast<std::uint64_t>(bytes) * 4u;
  if (skip_result.instructions > kMaxUnchunkedMemorySkipInstructions) {
    return false;
  }
  if (runtime_low_memory_write_is_protected(start_pc, destination, bytes)) {
    return false;
  }

  if (pc == start_pc + 2u) {
    bus.write8(destination, static_cast<std::uint8_t>(state.r[4] & 0xffu));
    destination = (destination + 1u) & 0x0fffffffu;
    bytes -= 1u;
  }

  for (std::uint32_t i = 0; i < bytes; ++i) {
    const auto value = bus.read8(source);
    bus.write8(destination, value);
    destination = (destination + 1u) & 0x0fffffffu;
  }

  skip_result.final_source = source;
  skip_result.final_destination = destination;
  state.r[1] = destination;
  state.r[5] = 0;
  state.psr.set_nzvc_sub(0, 0, 0);
  state.pc = (start_pc + 8u) & 0x0ffffffeu;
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
  std::uint32_t start_pc = 0xffffffffu;
  for (const auto candidate : {pc, pc >= 2u ? pc - 2u : 0xffffffffu, pc >= 4u ? pc - 4u : 0xffffffffu,
                               pc >= 6u ? pc - 6u : 0xffffffffu, pc >= 8u ? pc - 8u : 0xffffffffu}) {
    if (candidate == 0xffffffffu) {
      continue;
    }
    if (bus.fetch16(candidate) == 0x6808u && bus.fetch16(candidate + 2u) == 0x1804u &&
        bus.fetch16(candidate + 4u) == 0x3567u && bus.fetch16(candidate + 6u) == 0x6418u &&
        bus.fetch16(candidate + 8u) == 0x1efcu) {
      start_pc = candidate;
      break;
    }
  }
  if (start_pc == 0xffffffffu) {
    return false;
  }

  auto bytes = state.r[8];
  if (pc == start_pc + 6u && bytes != 0) {
    bytes -= 1u;
  }
  if (bytes > 16u * 1024u * 1024u) {
    return false;
  }

  auto destination = state.r[6] & 0x0fffffffu;
  const auto value = static_cast<std::uint8_t>(state.r[7] & 0xffu);
  skip_result.pc = start_pc;
  skip_result.destination = destination;
  skip_result.value = value;
  skip_result.bytes = bytes;
  skip_result.instructions = static_cast<std::uint64_t>(bytes) * 5u;
  if (skip_result.instructions > kMaxUnchunkedMemorySkipInstructions) {
    return false;
  }
  if (runtime_low_memory_write_is_protected(start_pc, destination, bytes)) {
    return false;
  }

  for (std::uint32_t i = 0; i < bytes; ++i) {
    bus.write8(destination, value);
    destination = (destination + 1u) & 0x0fffffffu;
  }

  skip_result.final_destination = destination;
  state.r[6] = destination;
  state.r[8] = 0;
  state.psr.set_nzvc_sub(0, 0, 0);
  state.pc = (start_pc + 10u) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_9288t_halfword_fill_loop(c33::Cpu &cpu, c33::Bus &bus,
                                       HalfwordFillSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  if (pc != 0x0214d1b6u || bus.fetch16(pc) != 0x3927u || bus.fetch16(pc + 2u) != 0x6411u ||
      bus.fetch16(pc + 4u) != 0x1af9u) {
    return false;
  }

  const auto halfwords = state.r[1];
  if (halfwords == 0 || halfwords > 4u * 1024u * 1024u) {
    return false;
  }

  auto destination = state.r[2] & 0x0ffffffeu;
  const auto value = static_cast<std::uint16_t>(state.r[7] & 0xffffu);
  const auto instructions = static_cast<std::uint64_t>(halfwords) * 6u;
  if (instructions > kMaxUnchunkedMemorySkipInstructions) {
    return false;
  }
  if (runtime_low_memory_write_is_protected(pc, destination, static_cast<std::uint64_t>(halfwords) * 2u)) {
    return false;
  }

  skip_result.pc = pc;
  skip_result.destination = destination;
  skip_result.value = value;
  skip_result.halfwords = halfwords;
  skip_result.instructions = instructions;

  for (std::uint32_t i = 0; i < halfwords; ++i) {
    bus.write16(destination, value);
    destination = (destination + 2u) & 0x0ffffffeu;
  }

  skip_result.final_destination = destination;
  state.r[1] = 0;
  state.r[2] = destination;
  state.psr.set_nzvc_sub(0, 1, static_cast<std::uint64_t>(0) - 1u);
  state.pc = (pc + 6u) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_9288t_halfword_table_copy_loop(c33::Cpu &cpu, c33::Bus &bus,
                                             HalfwordTableCopySkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 8> kPattern{
      0x3094u, // ld.w %r4,[%r9]
      0x2245u, // add %r5,%r4
      0x2c54u, // ld.uh %r4,[%r5]
      0x3864u, // ld.h [%r6],%r4
      0x6017u, // add %r7,1
      0x2aa7u, // cmp %r7,%r10
      0x0ff7u, // jrle -0x12
      0x2e75u, // ld.w %r5,%r7 (delay slot)
  };
  if (pc != 0x0214fb80u) {
    return false;
  }
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  const auto initial_index = state.r[7];
  const auto final_index = state.r[10];
  if (initial_index > final_index) {
    return false;
  }
  const auto halfwords = static_cast<std::uint64_t>(final_index - initial_index) + 1u;
  if (halfwords == 0 || halfwords > 4u * 1024u * 1024u) {
    return false;
  }
  const auto instructions = halfwords * 8u;
  if (instructions > kMaxUnchunkedMemorySkipInstructions) {
    return false;
  }

  const auto source_base = bus.read32(state.r[9] & 0x0ffffffcu) & 0x0fffffffu;
  const auto source = (source_base + final_index * 2u) & 0x0ffffffeu;
  const auto destination = state.r[6] & 0x0ffffffeu;
  if (runtime_low_memory_write_is_protected(pc, destination, 2u)) {
    return false;
  }
  const auto value = bus.read16(source);
  bus.write16(destination, value);

  const auto next_index = final_index + 1u;
  skip_result.pc = pc;
  skip_result.source = source;
  skip_result.destination = destination;
  skip_result.value = value;
  skip_result.halfwords = halfwords;
  skip_result.instructions = instructions;

  state.r[4] = value;
  state.r[5] = next_index;
  state.r[7] = next_index;
  state.psr.set_nzvc_sub(state.r[7], state.r[10], static_cast<std::uint64_t>(state.r[7]) - state.r[10]);
  state.pc = 0x0214fb90u;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_9288t_div1_loop(c33::Cpu &cpu, c33::Bus &bus, Div1LoopSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 10> kPattern{
      0x9370u, 0x9370u, 0x9370u, 0x9370u, 0x9370u,
      0x9370u, 0x9370u, 0x9370u, 0x6418u, 0x1af7u,
  };
  if (pc != 0x0217b836u) {
    return false;
  }
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  const auto iterations = state.r[8];
  if (iterations == 0 || iterations > 0x01000000u) {
    return false;
  }

  const auto divisor = state.r[7];
  const auto div1_steps = static_cast<std::uint64_t>(iterations) * 8u;
  skip_result.pc = pc;
  skip_result.divisor = divisor;
  skip_result.iterations = iterations;
  skip_result.div1_steps = div1_steps;
  skip_result.instructions = static_cast<std::uint64_t>(iterations) * 10u;

  for (std::uint64_t i = 0; i < div1_steps; ++i) {
    state.ahr = (state.ahr << 1) | (state.alr >> 31);
    state.alr <<= 1;

    const auto ahr = state.ahr;
    std::uint32_t tmp = 0;
    bool quotient_bit = false;
    if (!state.psr.ds()) {
      if (!state.psr.n()) {
        tmp = ahr - divisor;
        quotient_bit = tmp <= ahr;
      } else {
        tmp = ahr + divisor;
        quotient_bit = tmp < ahr;
      }
    } else {
      if (!state.psr.n()) {
        tmp = ahr + divisor;
        quotient_bit = tmp >= ahr;
      } else {
        tmp = ahr - divisor;
        quotient_bit = tmp > ahr;
      }
    }
    if (quotient_bit) {
      state.ahr = tmp;
      state.alr |= 1u;
    }
  }

  state.r[8] = 0;
  state.psr.set_nzvc_sub(1u, 1u, 0u);
  state.pc = (pc + 20u) & 0x0ffffffeu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_9288t_odd_word_table_scan_loop(c33::Cpu &cpu, c33::Bus &bus,
                                             RegisterIncrementSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  if (pc != 0x02179a3au || bus.fetch16(pc) != 0xc004u || bus.fetch16(pc + 2u) != 0x3015u ||
      bus.fetch16(pc + 4u) != 0x2e54u || bus.fetch16(pc + 6u) != 0x7014u ||
      bus.fetch16(pc + 8u) != 0x1b2eu || bus.fetch16(pc + 10u) != 0x2e64u ||
      bus.fetch16(0x02179a9eu) != 0x6018u || bus.fetch16(0x02179aa4u) != 0x30f7u ||
      bus.fetch16(0x02179aa6u) != 0x2a78u || bus.fetch16(0x02179aa8u) != 0x15c9u ||
      bus.fetch16(0x02179aaau) != 0x6481u) {
    return false;
  }

  const auto limit = state.r[7];
  auto index = state.r[8];
  auto address = state.r[1] & 0x0ffffffcu;
  std::uint32_t last_value = state.r[5];
  std::uint64_t iterations = 0;
  while (index < limit && iterations < 0x100000u) {
    const auto value = bus.read32(address);
    if ((value & 1u) == 0) {
      break;
    }
    last_value = value;
    index += 1u;
    address = (address - 8u) & 0x0ffffffcu;
    ++iterations;
  }
  if (iterations == 0 || index != limit) {
    return false;
  }

  skip_result.pc = pc;
  skip_result.initial = state.r[8];
  skip_result.limit = limit;
  skip_result.iterations = iterations;
  skip_result.instructions = iterations * 13u;

  state.r[1] = address;
  state.r[4] = state.r[6];
  state.r[5] = last_value;
  state.r[7] = limit;
  state.r[8] = index;
  state.psr.set_nzvc_sub(state.r[8], state.r[7], static_cast<std::uint64_t>(state.r[8]) - state.r[7]);
  state.pc = 0x02179aacu;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_9288t_lcd_bitbang_command(c33::Cpu &cpu, c33::Bus &bus, LcdBitbangSkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  if (pc != 0x021333e8u) {
    return false;
  }
  if (bus.fetch16(pc) != 0x0203u || bus.fetch16(pc + 2u) != 0xa563u ||
      bus.fetch16(pc + 4u) != 0xc002u || bus.fetch16(pc + 6u) != 0x6c02u ||
      bus.fetch16(pc + 8u) != 0xc006u || bus.fetch16(pc + 10u) != 0xc03du) {
    return false;
  }
  const auto return_pc = bus.read32(state.sp) & 0x0ffffffeu;
  if (!is_sdram_executable_return(bus, return_pc)) {
    return false;
  }

  skip_result.pc = pc;
  skip_result.return_pc = return_pc;
  skip_result.command = static_cast<std::uint8_t>(state.r[6] & 0xffu);
  skip_result.instructions = 96u;

  state.sp += 4u;
  state.pc = return_pc;
  state.cycles += skip_result.instructions;
  state.ext.clear();
  state.delay.clear();
  return true;
}

bool try_skip_framed_port_byte_copy_loop(c33::Cpu &cpu, c33::Bus &bus, ByteCopySkipResult &skip_result) {
  auto &state = cpu.state();
  skip_result = {};
  if (state.halted || state.faulted || state.ext.pending || state.delay.pending || state.repeat.active ||
      has_pending_external_interrupt(state)) {
    return false;
  }

  const auto pc = state.pc;
  static constexpr std::array<std::uint16_t, 16> kPattern{
      0xc000u, 0xd348u, 0x30f5u, 0x2464u, 0x3554u, 0xc000u, 0xd348u, 0x3cf5u,
      0xc000u, 0xd344u, 0x30f4u, 0x6414u, 0xc000u, 0xd344u, 0x3cf4u, 0x1af1u,
  };
  for (std::size_t i = 0; i < kPattern.size(); ++i) {
    if (bus.fetch16(pc + static_cast<std::uint32_t>(i * 2u)) != kPattern[i]) {
      return false;
    }
  }

  const auto destination_slot = (state.r[15] + 0x00001348u) & 0x0fffffffu;
  const auto count_slot = (state.r[15] + 0x00001344u) & 0x0fffffffu;
  const auto bytes = bus.read32(count_slot);
  if (bytes == 0 || bytes > 16u * 1024u * 1024u) {
    return false;
  }

  const auto source = state.r[6] & 0x0fffffffu;
  auto destination = bus.read32(destination_slot) & 0x0fffffffu;
  const auto instructions = static_cast<std::uint64_t>(bytes) * kPattern.size();
  if (instructions > kMaxUnchunkedMemorySkipInstructions) {
    return false;
  }
  if (runtime_low_memory_write_is_protected(pc, destination, bytes)) {
    return false;
  }

  skip_result.pc = pc;
  skip_result.source = source;
  skip_result.destination = destination;
  skip_result.bytes = bytes;
  skip_result.instructions = instructions;

  for (std::uint32_t i = 0; i < bytes; ++i) {
    const auto value = bus.read8(source);
    bus.write8(destination, value);
    destination = (destination + 1u) & 0x0fffffffu;
  }

  skip_result.final_source = source;
  skip_result.final_destination = destination;
  bus.write32(destination_slot, destination);
  bus.write32(count_slot, 0);
  state.r[4] = 0;
  state.r[5] = destination;
  state.psr.set_nzvc_sub(0, 0, 0);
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

void log_byte_fill_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                        const c33::CpuState &state, const ByteFillSkipResult &skip) {
  debug_output << "[wait-skip kind=byte-fill step=" << std::dec << executed_steps << " cycles=" << state.cycles
               << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " destination=";
  format_hex32(debug_output, skip.destination);
  debug_output << " final_destination=";
  format_hex32(debug_output, skip.final_destination);
  debug_output << " value=0x" << std::hex << std::setw(2) << std::setfill('0')
               << static_cast<unsigned>(skip.value) << " bytes=" << std::dec << skip.bytes << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_halfword_fill_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                            const c33::CpuState &state, const HalfwordFillSkipResult &skip) {
  debug_output << "[wait-skip kind=halfword-fill step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " destination=";
  format_hex32(debug_output, skip.destination);
  debug_output << " final_destination=";
  format_hex32(debug_output, skip.final_destination);
  debug_output << " value=0x" << std::hex << std::setw(4) << std::setfill('0')
               << static_cast<unsigned>(skip.value) << " halfwords=" << std::dec << skip.halfwords
               << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_halfword_table_copy_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                                  const c33::CpuState &state, const HalfwordTableCopySkipResult &skip) {
  debug_output << "[wait-skip kind=halfword-table-copy step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " source=";
  format_hex32(debug_output, skip.source);
  debug_output << " destination=";
  format_hex32(debug_output, skip.destination);
  debug_output << " value=0x" << std::hex << std::setw(4) << std::setfill('0')
               << static_cast<unsigned>(skip.value) << " halfwords=" << std::dec << skip.halfwords
               << " next_pc=";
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

void log_div1_loop_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                        const c33::CpuState &state, const Div1LoopSkipResult &skip) {
  debug_output << "[wait-skip kind=div1-loop step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " divisor=";
  format_hex32(debug_output, skip.divisor);
  debug_output << " iterations=" << std::dec << skip.iterations << " div1_steps=" << skip.div1_steps
               << " next_pc=";
  format_hex32(debug_output, state.pc);
  debug_output << "]\n";
  debug_output.flush();
}

void log_lcd_bitbang_skip(std::ostream &debug_output, std::uint64_t executed_steps,
                          const c33::CpuState &state, const LcdBitbangSkipResult &skip) {
  debug_output << "[wait-skip kind=9288t-lcd-bitbang step=" << std::dec << executed_steps
               << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, skip.pc);
  debug_output << " command=0x" << std::hex << std::setw(2) << std::setfill('0')
               << static_cast<unsigned>(skip.command) << " return=";
  format_hex32(debug_output, skip.return_pc);
  debug_output << " next_pc=";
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
  debug_output << " sp=";
  format_hex32(debug_output, skip.sp);
  if (skip.stack_overlap) {
    debug_output << " stack_overlap=1";
  }
  debug_output << "]\n";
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

bool find_9288t_cached_resource_index_page(c33::Bus &bus, std::uint32_t page_key,
                                           std::uint32_t *page_address) {
  static constexpr std::uint32_t kCacheKeyBase = 0x0229e098u;
  static constexpr std::uint32_t kCacheBufferBase = 0x0229e09cu;
  static constexpr std::uint32_t kCacheSlotStride = 20u;
  static constexpr std::uint32_t kCacheSlots = 8u;

  for (std::uint32_t slot = 0; slot < kCacheSlots; ++slot) {
    const auto slot_offset = slot * kCacheSlotStride;
    if (bus.read32(kCacheKeyBase + slot_offset) != page_key) {
      continue;
    }
    const auto candidate = bus.read32(kCacheBufferBase + slot_offset);
    if (!readable_byte_address(bus, candidate) || !readable_byte_address(bus, candidate + 511u)) {
      return false;
    }
    *page_address = candidate;
    return true;
  }
  return false;
}

bool read_9288t_cached_resource_index_byte(c33::Bus &bus, std::uint32_t base_page,
                                           std::uint32_t byte_offset, std::uint8_t *value) {
  static constexpr std::uint32_t kPageSize = 512u;
  std::uint32_t page_address = 0;
  const auto page_key = base_page + (byte_offset / kPageSize);
  if (!find_9288t_cached_resource_index_page(bus, page_key, &page_address)) {
    return false;
  }
  *value = bus.read8(page_address + (byte_offset % kPageSize));
  return true;
}

bool try_fast_9288t_resource_index_lookup(c33::Bus &bus, std::uint16_t resource_id,
                                          std::uint16_t *result) {
  static constexpr std::uint32_t kResourceBase = 0x0229e024u;
  static constexpr std::uint32_t kResourceCount = 0x0229e038u;
  static constexpr std::uint32_t kResourceReady = 0x0229e03cu;
  static constexpr std::uint32_t kResourceFallback = 0x0229e050u;

  const auto fallback = bus.read16(kResourceFallback);
  const auto count = bus.read16(kResourceCount);
  if (resource_id >= static_cast<std::uint16_t>(count + 2u) || resource_id <= 1u ||
      bus.read8(kResourceReady) != 1u) {
    (void)fallback;
    return false;
  }

  const auto base_page = bus.read32(kResourceBase);
  const auto byte_offset = (static_cast<std::uint32_t>(resource_id) * 3u) >> 1u;
  std::uint8_t first = 0;
  std::uint8_t second = 0;
  if (!read_9288t_cached_resource_index_byte(bus, base_page, byte_offset, &first) ||
      !read_9288t_cached_resource_index_byte(bus, base_page, byte_offset + 1u, &second)) {
    return false;
  }

  const auto value = (resource_id & 1u) != 0u
                         ? static_cast<std::uint16_t>(((first >> 4u) & 0x0fu) |
                                                      (static_cast<std::uint16_t>(second) << 4u))
                         : static_cast<std::uint16_t>(first | ((second & 0x0fu) << 8u));
  *result = static_cast<std::uint16_t>(value & 0x0fffu);
  return true;
}

bool should_log_wait_skip(std::map<std::uint64_t, std::uint64_t> &counts, std::uint32_t kind,
                          std::uint32_t pc) {
  const auto key = (static_cast<std::uint64_t>(kind) << 32u) | pc;
  auto &count = counts[key];
  ++count;
  if (kind == 9u && pc == 0x020f4928u) {
    return count == 1;
  }
  return count == 1 || (count % 1024u) == 0;
}

std::uint64_t charged_wait_skip_steps(const Options &options, std::size_t kind_index,
                                      std::uint64_t instructions) {
  const auto charged_steps = options.compress_wait_skip_steps ? std::uint64_t{1} : instructions;
  ++g_live_metrics.wait_skip_count;
  g_live_metrics.wait_skip_instruction_count += instructions;
  g_live_metrics.wait_skip_charged_steps += charged_steps;
  g_live_metrics.wait_skip_compressed_steps += instructions >= charged_steps ? instructions - charged_steps : 0;
  if (kind_index < g_live_metrics.wait_skip_kind_counts.size()) {
    ++g_live_metrics.wait_skip_kind_counts[kind_index];
    g_live_metrics.wait_skip_kind_instructions[kind_index] += instructions;
    g_live_metrics.wait_skip_kind_max_instructions[kind_index] =
        std::max(g_live_metrics.wait_skip_kind_max_instructions[kind_index], instructions);
  }
  return charged_steps;
}

bool wait_skip_kind_enabled(const Options &options, std::uint64_t kind) {
  return (options.wait_skip_kind_mask & kind) != 0;
}

std::string wait_skip_kind_csv(const std::array<std::uint64_t, WaitSkipKind::kKindCount> &values) {
  std::ostringstream out;
  for (std::size_t i = 0; i < values.size(); ++i) {
    if (i != 0) {
      out << ",";
    }
    out << WaitSkipKind::kNames[i] << "=" << values[i];
  }
  return out.str();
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

std::uint8_t fold_ascii_upper(std::uint8_t value) {
  if (value >= static_cast<std::uint8_t>('a') && value <= static_cast<std::uint8_t>('z')) {
    return static_cast<std::uint8_t>(value - ('a' - 'A'));
  }
  return value;
}

std::uint32_t match_fat83_path_component(c33::Bus &bus, std::uint32_t dir_entry,
                                         std::uint32_t dest_address) {
  if (!readable_byte_address(bus, dir_entry) || !readable_byte_address(bus, dest_address)) {
    return 0;
  }
  while (readable_byte_address(bus, dest_address)) {
    const auto value = bus.read8(dest_address);
    if (value != static_cast<std::uint8_t>('\\') && value != static_cast<std::uint8_t>('/')) {
      break;
    }
    ++dest_address;
  }
  if (!readable_byte_address(bus, dest_address)) {
    return 0;
  }

  std::string source_base;
  for (std::uint32_t i = 0; i < 8u; ++i) {
    const auto source = bus.read8(dir_entry + i);
    if (source == static_cast<std::uint8_t>(' ')) {
      break;
    }
    source_base.push_back(static_cast<char>(source));
  }
  std::string source_ext;
  for (std::uint32_t i = 0; i < 3u; ++i) {
    const auto source = bus.read8(dir_entry + 8u + i);
    if (source == static_cast<std::uint8_t>(' ')) {
      break;
    }
    source_ext.push_back(static_cast<char>(source));
  }
  const auto tilde = source_base.find('~');
  if (tilde != std::string::npos && tilde != 0u) {
    std::string dest_base;
    auto path = dest_address;
    while (readable_byte_address(bus, path)) {
      const auto dest = bus.read8(path);
      if (dest == 0 || dest == static_cast<std::uint8_t>('.') ||
          dest == static_cast<std::uint8_t>('\\') || dest == static_cast<std::uint8_t>('/')) {
        break;
      }
      dest_base.push_back(static_cast<char>(dest));
      ++path;
    }
    bool prefix_match = dest_base.size() >= tilde;
    for (std::size_t i = 0; prefix_match && i < tilde; ++i) {
      if (fold_ascii_upper(static_cast<std::uint8_t>(source_base[i])) !=
          fold_ascii_upper(static_cast<std::uint8_t>(dest_base[i]))) {
        prefix_match = false;
      }
    }
    bool ext_match = source_ext.empty();
    if (!source_ext.empty() && readable_byte_address(bus, path) && bus.read8(path) == static_cast<std::uint8_t>('.')) {
      ++path;
      ext_match = true;
      for (std::size_t i = 0; i < source_ext.size(); ++i) {
        if (!readable_byte_address(bus, path)) {
          ext_match = false;
          break;
        }
        const auto dest = bus.read8(path);
        if (dest == 0 || dest == static_cast<std::uint8_t>('\\') || dest == static_cast<std::uint8_t>('/')) {
          ext_match = false;
          break;
        }
        if (fold_ascii_upper(static_cast<std::uint8_t>(source_ext[i])) != fold_ascii_upper(dest)) {
          ext_match = false;
          break;
        }
        ++path;
      }
    }
    if (prefix_match && ext_match && readable_byte_address(bus, path)) {
      const auto end = bus.read8(path);
      if (end == static_cast<std::uint8_t>('\\') || end == static_cast<std::uint8_t>('/')) {
        return path + 1u;
      }
      if (end == 0) {
        return path;
      }
    }
  }

  auto path = dest_address;
  for (std::uint32_t i = 0; i < 8u; ++i) {
    const auto source = bus.read8(dir_entry + i);
    if (source == static_cast<std::uint8_t>(' ')) {
      break;
    }
    if (!readable_byte_address(bus, path)) {
      return 0;
    }
    const auto dest = bus.read8(path);
    if (dest == 0 || dest == static_cast<std::uint8_t>('.') ||
        dest == static_cast<std::uint8_t>('\\') || dest == static_cast<std::uint8_t>('/')) {
      return 0;
    }
    if (fold_ascii_upper(source) != fold_ascii_upper(dest)) {
      return 0;
    }
    ++path;
  }

  if (!readable_byte_address(bus, path)) {
    return 0;
  }
  if (bus.read8(path) == static_cast<std::uint8_t>('.')) {
    ++path;
  }
  for (std::uint32_t i = 0; i < 3u; ++i) {
    const auto source = bus.read8(dir_entry + 8u + i);
    if (source == static_cast<std::uint8_t>(' ')) {
      break;
    }
    if (!readable_byte_address(bus, path)) {
      return 0;
    }
    const auto dest = bus.read8(path);
    if (dest == 0 || dest == static_cast<std::uint8_t>('\\') || dest == static_cast<std::uint8_t>('/')) {
      return 0;
    }
    if (fold_ascii_upper(source) != fold_ascii_upper(dest)) {
      return 0;
    }
    ++path;
  }

  if (!readable_byte_address(bus, path)) {
    return 0;
  }
  const auto end = bus.read8(path);
  if (end == static_cast<std::uint8_t>('\\') || end == static_cast<std::uint8_t>('/')) {
    return path + 1u;
  }
  return end == 0 ? path : 0u;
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

bool string_starts_with_drive_path(const std::string &text) {
  return text.size() >= 3 && (text[0] == 'A' || text[0] == 'a') && text[1] == ':' &&
         (text[2] == '\\' || text[2] == '/');
}

bool string_looks_like_file_mode(const std::string &text) {
  return text == "r" || text == "rb" || text == "rb+" || text == "r+b" || text == "w" || text == "wb" ||
         text == "wb+" || text == "w+b" || text == "a" || text == "ab" || text == "ab+" || text == "a+b";
}

bool string_contains_gbk_bytes(const std::string &text, const char *bytes, std::size_t size) {
  return text.find(std::string(bytes, size)) != std::string::npos;
}

bool string_contains_bytes(const std::string &text, std::initializer_list<std::uint8_t> bytes) {
  std::string pattern;
  pattern.reserve(bytes.size());
  for (const auto byte : bytes) {
    pattern.push_back(static_cast<char>(byte));
  }
  return text.find(pattern) != std::string::npos;
}

std::string bytes_string(std::initializer_list<std::uint8_t> bytes) {
  std::string out;
  out.reserve(bytes.size());
  for (const auto byte : bytes) {
    out.push_back(static_cast<char>(byte));
  }
  return out;
}

bool write_c_string(c33::Bus &bus, std::uint32_t address, const std::string &text) {
  for (std::size_t i = 0; i <= text.size(); ++i) {
    const auto dest = address + static_cast<std::uint32_t>(i);
    if (!readable_byte_address(bus, dest)) {
      return false;
    }
    bus.write8(dest, i < text.size() ? static_cast<std::uint8_t>(text[i]) : 0u);
  }
  return true;
}

bool string_looks_like_9288t_program_path(const std::string &text) {
  return text.find(".exe") != std::string::npos || text.find(".EXE") != std::string::npos ||
         string_contains_bytes(text, {0xb3, 0xcc, 0xd0, 0xf2}) ||
         string_contains_bytes(text, {0xca, 0xb1, 0xbc, 0xe4});
}

bool string_looks_like_9288t_time_program_path(const std::string &text) {
  const bool is_exe = text.find(".exe") != std::string::npos || text.find(".EXE") != std::string::npos;
  return is_exe && string_contains_bytes(text, {0xca, 0xb1, 0xbc, 0xe4});
}

bool string_looks_like_9288t_program_file_path(const std::string &text) {
  return text.find(".exe") != std::string::npos || text.find(".EXE") != std::string::npos;
}

std::string ascii_lower_copy(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) {
    return static_cast<char>(std::tolower(ch));
  });
  return text;
}

bool string_looks_like_9288t_config_data_path(const std::string &text) {
  const auto lower = ascii_lower_copy(text);
  return lower.find("startconfig.inf") != std::string::npos || lower.find("alarm.db") != std::string::npos;
}

bool string_looks_like_9288t_file_read_mode(const std::string &text) {
  return !text.empty() && (text[0] == 'r' || text[0] == 'R');
}

bool string_looks_like_9288t_file_write_mode(const std::string &text) {
  return !text.empty() && (text[0] == 'w' || text[0] == 'W');
}

bool string_looks_like_9288t_data_path(const std::string &text) {
  return string_starts_with_drive_path(text) || string_looks_like_9288t_config_data_path(text) ||
         text.find(".bin") != std::string::npos ||
         text.find(".BIN") != std::string::npos ||
         string_contains_bytes(text, {0xca, 0xfd, 0xbe, 0xdd}) ||
         string_contains_bytes(text, {0xc0, 0xca, 0xce, 0xc4}) ||
         string_contains_bytes(text, {0xb4, 0xca, 0xb5, 0xe4}) ||
         string_contains_bytes(text, {0xcb, 0xf7, 0xd2, 0xfd});
}

bool string_looks_like_9288t_dictionary_bin_path(const std::string &text) {
  const auto lower = ascii_lower_copy(text);
  return lower.find(".bin") != std::string::npos &&
         (string_contains_bytes(text, {0xb4, 0xca, 0xb5, 0xe4}) ||
          string_contains_bytes(text, {0xc0, 0xca, 0xce, 0xc4}) ||
          string_contains_bytes(text, {0xcb, 0xf7, 0xd2, 0xfd}));
}

bool string_looks_like_9288t_dictionary_us_voice_index_path(const std::string &text) {
  return string_contains_bytes(text, {0xb4, 0xca, 0xb5, 0xe4, 0xc3, 0xc0, 0xd3, 0xef,
                                      0xd2, 0xf4, 0xcb, 0xf7, 0xd2, 0xfd, 0x2e, 0x62, 0x69, 0x6e});
}

std::string aliased_9288t_dictionary_voice_index_path(const std::string &path) {
  const auto needle = bytes_string({0xb4, 0xca, 0xb5, 0xe4, 0xc3, 0xc0, 0xd3, 0xef,
                                    0xd2, 0xf4, 0xcb, 0xf7, 0xd2, 0xfd, 0x2e, 0x62, 0x69, 0x6e});
  const auto replacement = bytes_string({0xb4, 0xca, 0xb5, 0xe4, 0xd3, 0xef, 0xd2, 0xf4,
                                         0xcb, 0xf7, 0xd2, 0xfd, 0x2e, 0x62, 0x69, 0x6e});
  auto alias = path;
  const auto pos = alias.find(needle);
  if (pos != std::string::npos) {
    alias.replace(pos, needle.size(), replacement);
  }
  return alias;
}

bool string_looks_like_existing_9288t_dictionary_data_path(const std::string &text) {
  const auto lower = ascii_lower_copy(text);
  if (lower.find(".bin") == std::string::npos) {
    return false;
  }

  return string_looks_like_9288t_dictionary_us_voice_index_path(text) ||
         string_contains_bytes(text, {0xb4, 0xca, 0xb5, 0xe4, 0xd3, 0xef, 0xd2, 0xf4,
                                      0xcb, 0xf7, 0xd2, 0xfd, 0x2e, 0x62, 0x69, 0x6e}) ||
         string_contains_bytes(text, {0xb4, 0xca, 0xb5, 0xe4, 0xd2, 0xf4, 0xbf, 0xe2,
                                      0x2e, 0x62, 0x69, 0x6e}) ||
         string_contains_bytes(text, {0xc0, 0xca, 0xce, 0xc4, 0xcb, 0xab, 0xbd, 0xe2,
                                      0x2e, 0x62, 0x69, 0x6e});
}

void log_9288t_dictionary_open_detail(std::ostream &out, c33::Bus &bus, const c33::CpuState &state,
                                      std::uint64_t executed_steps, std::uint32_t pc,
                                      const std::string &stage, const std::string &mode,
                                      const std::string &path) {
  out << "[9288t-dict-open-" << stage << " step=" << std::dec << executed_steps
      << " cycles=" << state.cycles << " pc=";
  format_hex32(out, pc);
  out << " mode=\"" << escape_debug_text(mode) << "\" path=\"" << escape_debug_text(path) << "\"";
  out << " regs=[";
  for (unsigned i = 0; i < state.r.size(); ++i) {
    if (i != 0) {
      out << ",";
    }
    format_hex32(out, state.r[i]);
  }
  out << "] errno=";
  format_hex32(out, bus.read32(0x0229e044u));
  out << " fatLimitTable=[";
  for (std::uint32_t i = 0; i < 16u; ++i) {
    if (i != 0) {
      out << ",";
    }
    format_hex32(out, bus.read16(0x02199e40u + i * 2u));
  }
  out << "] fileGlobals=[";
  for (std::uint32_t i = 0; i < 12u; ++i) {
    if (i != 0) {
      out << ",";
    }
    format_hex32(out, bus.read32(0x0229ff44u + i * 4u));
  }
  out << "]";
  log_memory_ascii_probe(out, bus, "r0mem", state.r[0], 96);
  log_memory_ascii_probe(out, bus, "r1mem", state.r[1], 96);
  if (readable_byte_address(bus, state.r[0]) && readable_byte_address(bus, state.r[0] + 95u)) {
    log_memory_ascii_probe(out, bus, "handle", state.r[0], 96);
  }
  out << "]\n";
  out.flush();
}

std::string find_9288t_program_path_argument(c33::Bus &bus, const c33::CpuState &state,
                                             std::uint32_t *path_address) {
  if (path_address != nullptr) {
    *path_address = 0;
  }
  for (unsigned reg = 0; reg < state.r.size(); ++reg) {
    if (!readable_byte_address(bus, state.r[reg])) {
      continue;
    }
    const auto candidate = read_c_string(bus, state.r[reg], 160);
    if (string_looks_like_9288t_program_path(candidate)) {
      if (path_address != nullptr) {
        *path_address = state.r[reg];
      }
      return candidate;
    }
  }
  for (std::uint32_t offset = 0; offset < 0x60u; offset += 4u) {
    if (!readable_byte_address(bus, state.sp + offset) ||
        !readable_byte_address(bus, state.sp + offset + 3u)) {
      continue;
    }
    const auto candidate_address = bus.read32(state.sp + offset);
    if (!readable_byte_address(bus, candidate_address)) {
      continue;
    }
    const auto candidate = read_c_string(bus, candidate_address, 160);
    if (string_looks_like_9288t_program_path(candidate)) {
      if (path_address != nullptr) {
        *path_address = candidate_address;
      }
      return candidate;
    }
  }
  return {};
}

bool string_contains_9288t_date_time_prompt(const std::string &text) {
  return string_contains_bytes(text, {0xcf, 0xb5, 0xcd, 0xb3, 0xcc, 0xe1, 0xca, 0xbe, 0xa3, 0xa1}) ||
         string_contains_bytes(text, {0xc8, 0xd5, 0xc6, 0xda, 0xa3, 0xac, 0xca, 0xb1,
                                      0xbc, 0xe4, 0xb1, 0xe4, 0xbb, 0xaf, 0xa3, 0xac,
                                      0xc7, 0xeb, 0xd6, 0xd8, 0xd0, 0xc2, 0xc9, 0xe8,
                                      0xd6, 0xc3, 0xa3, 0xa1});
}

bool stack_contains_9288t_date_time_prompt(c33::Bus &bus, const c33::CpuState &state) {
  for (std::uint32_t offset = 0; offset < 0x100u; offset += 4u) {
    if (!readable_byte_address(bus, state.sp + offset) ||
        !readable_byte_address(bus, state.sp + offset + 3u)) {
      continue;
    }
    const auto candidate_address = bus.read32(state.sp + offset);
    if (!readable_byte_address(bus, candidate_address)) {
      continue;
    }
    const auto candidate = read_c_string(bus, candidate_address, 160);
    if (string_contains_9288t_date_time_prompt(candidate)) {
      return true;
    }
  }
  return false;
}

bool registers_contain_9288t_date_time_prompt(c33::Bus &bus, const c33::CpuState &state) {
  for (const auto address : state.r) {
    if (!readable_byte_address(bus, address)) {
      continue;
    }
    if (string_contains_9288t_date_time_prompt(read_c_string(bus, address, 160))) {
      return true;
    }
  }
  return false;
}

bool log_9288t_path_register_probe(std::ostream &out, c33::Bus &bus, const c33::CpuState &state,
                                   std::uint64_t executed_steps, std::map<std::string, bool> &seen) {
  std::vector<std::pair<unsigned, std::string>> path_regs;
  std::vector<std::pair<unsigned, std::string>> mode_regs;
  for (unsigned reg = 0; reg < state.r.size(); ++reg) {
    const auto address = state.r[reg];
    if (!readable_byte_address(bus, address)) {
      continue;
    }
    const auto first = bus.read8(address);
    if (first == 'A' || first == 'a') {
      const auto text = read_c_string(bus, address, 160);
      if (string_starts_with_drive_path(text)) {
        path_regs.push_back({reg, text});
      }
    } else if (first == 'r' || first == 'w' || first == 'a') {
      const auto text = read_c_string(bus, address, 8);
      if (string_looks_like_file_mode(text)) {
        mode_regs.push_back({reg, text});
      }
    }
  }
  if (path_regs.empty()) {
    return false;
  }

  bool logged = false;
  for (const auto &[reg, path] : path_regs) {
    std::ostringstream key;
    key << path;
    if (seen[key.str()]) {
      continue;
    }
    seen[key.str()] = true;
    out << "[9288t-path-probe step=" << std::dec << executed_steps << " cycles=" << state.cycles << " pc=";
    format_hex32(out, state.pc);
    out << " sp=";
    format_hex32(out, state.sp);
    out << " r" << reg << "=";
    format_hex32(out, state.r[reg]);
    out << " path=\"" << escape_debug_text(path) << "\"";
    for (const auto &[mode_reg, mode] : mode_regs) {
      out << " mode_r" << mode_reg << "=\"";
      out << escape_debug_text(mode) << "\"";
    }
    out << " regs=[";
    for (unsigned i = 0; i < state.r.size(); ++i) {
      if (i != 0) {
        out << ",";
      }
      format_hex32(out, state.r[i]);
    }
    out << "] callers=";
    int caller_count = 0;
    for (std::uint32_t address = state.sp & 0x0ffffffcu; address < (state.sp + 0x200u); address += 4u) {
      const auto value = bus.read32(address) & 0x0ffffffeu;
      if (value >= 0x02000000u && value < 0x02280000u) {
        if (caller_count > 0) {
          out << ",";
        }
        format_hex32(out, value);
        ++caller_count;
        if (caller_count >= 12) {
          break;
        }
      }
    }
    out << "]\n";
    logged = true;
  }
  return logged;
}

void format_hex32(std::ostream &out, std::uint32_t value) {
  out << "0x" << std::hex << std::setw(8) << std::setfill('0') << value;
}

void log_pc_outside_fault(std::ostream &out, const c33::CpuState &state, c33::Bus &bus,
                          std::uint64_t executed_steps, const std::vector<TraceTailEntry> &trace_tail,
                          std::size_t trace_tail_next) {
  out << "[pc-outside-fault step=" << std::dec << executed_steps << " cycles=" << state.cycles << " pc=";
  format_hex32(out, state.pc);
  out << " sp=";
  format_hex32(out, state.sp);
  out << " psr=";
  format_hex32(out, state.psr.value());
  out << " regs=[";
  for (std::size_t i = 0; i < state.r.size(); ++i) {
    if (i != 0) {
      out << ",";
    }
    format_hex32(out, state.r[i]);
  }
  out << "] stack=[";
  for (std::uint32_t offset = 0; offset < 0x20u; offset += 4u) {
    if (offset != 0) {
      out << ",";
    }
    format_hex32(out, bus.read32((state.sp + offset) & 0x0ffffffcu));
  }
  out << "] unknown=[";
  const auto &unknown = bus.unknown_accesses();
  const auto unknown_start = unknown.size() > 8u ? unknown.size() - 8u : 0u;
  for (std::size_t i = unknown_start; i < unknown.size(); ++i) {
    if (i != unknown_start) {
      out << ",";
    }
    out << unknown_kind(unknown[i].kind) << ":";
    format_hex32(out, unknown[i].address);
  }
  out << "]]\n";
  for (std::size_t i = 0; i < trace_tail.size(); ++i) {
    const auto index = trace_tail.empty() ? 0 : (trace_tail_next + i) % trace_tail.size();
    out << "[pc-outside-trace pc=";
    format_hex32(out, trace_tail[index].pc);
    out << " op=0x" << std::hex << std::setw(4) << std::setfill('0') << trace_tail[index].opcode
        << " disasm=\"";
    for (const char ch : trace_tail[index].disasm) {
      if (ch == '"' || ch == '\\') {
        out << '\\';
      }
      out << ch;
    }
    out << "\"]\n";
  }
  out.flush();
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
                   << static_cast<unsigned>(current[i]) << " sp=";
      format_hex32(debug_output, state.sp);
      debug_output << " r4=";
      format_hex32(debug_output, state.r[4]);
      debug_output << " r5=";
      format_hex32(debug_output, state.r[5]);
      debug_output << " r6=";
      format_hex32(debug_output, state.r[6]);
      debug_output << " r7=";
      format_hex32(debug_output, state.r[7]);
      debug_output << " r8=";
      format_hex32(debug_output, state.r[8]);
      debug_output << " r9=";
      format_hex32(debug_output, state.r[9]);
      debug_output << "\n";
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

void log_d300_gui_probe(const c33::CpuState &state, c33::Bus &bus, std::ostream &debug_output,
                        std::uint64_t executed_steps) {
  static constexpr std::uint32_t kFnIhlReadMouse = 0x0201d422u;
  static constexpr std::uint32_t kFnEvtGetLwEvent = 0x02032db2u;
  static constexpr std::uint32_t kFnGuiPostMessage = 0x020344e8u;
  static constexpr std::uint32_t kFnGuiSendMessage = 0x02034596u;
  static constexpr std::uint32_t kFnGuiSendNotifyMessage = 0x020345b4u;
  static constexpr std::uint32_t kFnBtnCtrlProc = 0x0204a1c8u;
  static constexpr std::uint32_t kBtnReleaseGetCapture = 0x0204ab04u;
  static constexpr std::uint32_t kBtnReleaseAfterHitTest = 0x0204ab50u;
  static constexpr std::uint32_t kBtnReleaseNotify = 0x0204ac54u;
  static constexpr std::uint32_t kBtnReleaseReturn = 0x0204ac58u;
  static constexpr std::uint32_t kIsPenDown = 0x000a5cb4u;
  static constexpr std::uint32_t kGNLandscape = 0x000a6048u;
  static constexpr std::uint32_t kMouseX = 0x000a5ca4u;
  static constexpr std::uint32_t kMouseY = 0x000a5ca6u;
  static constexpr std::uint32_t kMouseButtons = 0x000a5cacu;

  const auto pc = state.pc;
  if (pc != kFnIhlReadMouse && pc != kFnEvtGetLwEvent && pc != kFnGuiPostMessage &&
      pc != kFnGuiSendMessage && pc != kFnGuiSendNotifyMessage && pc != kFnBtnCtrlProc &&
      pc != kBtnReleaseGetCapture && pc != kBtnReleaseAfterHitTest && pc != kBtnReleaseNotify &&
      pc != kBtnReleaseReturn) {
    return;
  }
  const bool button_internal_pc = pc == kBtnReleaseGetCapture || pc == kBtnReleaseAfterHitTest ||
                                  pc == kBtnReleaseNotify || pc == kBtnReleaseReturn;

  const auto message = state.r[7];
  const bool interesting_message =
      message == 0x0001u || message == 0x0002u || message == 0x0004u || message == 0x000bu ||
      message == 0x0050u || message == 0x0120u;
  if ((pc == kFnGuiPostMessage || pc == kFnGuiSendMessage || pc == kFnGuiSendNotifyMessage ||
       pc == kFnBtnCtrlProc) &&
      !button_internal_pc &&
      !interesting_message) {
    return;
  }

  debug_output << "[d300-gui step=" << std::dec << executed_steps << " cycles=" << state.cycles << " pc=";
  format_hex32(debug_output, pc);
  debug_output << " r4=";
  format_hex32(debug_output, state.r[4]);
  debug_output << " r5=";
  format_hex32(debug_output, state.r[5]);
  debug_output << " r6=";
  format_hex32(debug_output, state.r[6]);
  debug_output << " r7=";
  format_hex32(debug_output, state.r[7]);
  debug_output << " r8=";
  format_hex32(debug_output, state.r[8]);
  debug_output << " r9=";
  format_hex32(debug_output, state.r[9]);
  debug_output << " mouse=(" << std::dec << bus.read16(kMouseX) << "," << bus.read16(kMouseY) << ") buttons=";
  format_hex32(debug_output, bus.read16(kMouseButtons));
  debug_output << " pendown=" << static_cast<unsigned>(bus.read8(kIsPenDown))
               << " landscape=" << bus.read32(kGNLandscape) << "]\n";
  debug_output.flush();
}

bool request_peripheral_interrupts(c33::Cpu &cpu, c33::Bus &bus) {
  bool requested = false;
  for (const auto &request : bus.interrupt_requests()) {
    requested = cpu.request_external_interrupt(request.index, request.level) || requested;
  }
  const auto &state = cpu.state();
  const auto pc = state.pc & 0x0ffffffeu;
  const bool idle_spin_at_nop = bus.fetch16(pc) == 0x0000u && bus.fetch16(pc + 2u) == 0x1effu;
  const bool idle_spin_at_jump = pc >= 2u && bus.fetch16(pc - 2u) == 0x0000u && bus.fetch16(pc) == 0x1effu;
  if (requested && !state.psr.ie() && (idle_spin_at_nop || idle_spin_at_jump)) {
    cpu.state().psr.set_ie(true);
  }
  return requested;
}

void dump_state_json(const c33::CpuState &state, c33::Bus &bus, const std::vector<MemoryDumpRequest> &memory_dumps,
                     const CoverageStats *coverage, const std::vector<TraceTailEntry> *trace_tail,
                     std::size_t trace_tail_next) {
  ScopedBusIoDiagnostics scoped_io_diag(bus, false);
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
  std::cout << ",\n  \"usp\": ";
  dump_hex32_json(std::cout, state.usp);
  std::cout << ",\n  \"ssp\": ";
  dump_hex32_json(std::cout, state.ssp);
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

bool even_parity16(std::uint16_t value) {
  return (std::popcount(value) & 1) == 0;
}

bool read_samsung_ftl_logical_sector(const std::vector<std::uint8_t> &raw, std::uint32_t logical_sector,
                                     std::vector<std::uint8_t> &out) {
  static constexpr std::uint32_t kPageData = 2048u;
  static constexpr std::uint32_t kPageSpare = 64u;
  static constexpr std::uint32_t kPageSize = kPageData + kPageSpare;
  static constexpr std::uint32_t kSectorsPerPage = 4u;
  static constexpr std::uint32_t kSectorSize = 512u;
  static constexpr std::uint32_t kSectorsPerFtlBlock = 256u;
  static constexpr std::uint32_t kRowsPerFtlBlock = kSectorsPerFtlBlock / kSectorsPerPage;
  if (raw.size() < kPageSize * kRowsPerFtlBlock) {
    return false;
  }

  const auto total_blocks = static_cast<std::uint32_t>(raw.size() / (kPageSize * kRowsPerFtlBlock));
  std::vector<std::uint16_t> block_map(total_blocks, 0);
  for (std::uint32_t physical_block = 1; physical_block < total_blocks; ++physical_block) {
    const auto spare_offset =
        static_cast<std::uint64_t>(physical_block) * kRowsPerFtlBlock * kPageSize + kPageData;
    if (spare_offset + 8u > raw.size()) {
      break;
    }
    const auto status =
        static_cast<std::uint16_t>(raw[static_cast<std::size_t>(spare_offset + 6u)] |
                                   (static_cast<std::uint16_t>(raw[static_cast<std::size_t>(spare_offset + 7u)])
                                    << 8u));
    if (status == 0xffffu || !even_parity16(status)) {
      continue;
    }
    const auto logical_block = static_cast<std::uint32_t>(status >> 1u);
    if (logical_block >= block_map.size()) {
      continue;
    }
    bool current_valid = true;
    if (block_map[logical_block] != 0) {
      for (std::uint32_t sector = 0; sector < kSectorsPerFtlBlock; ++sector) {
        const auto row = physical_block * kRowsPerFtlBlock + sector / kSectorsPerPage;
        const auto spare_column = (sector % kSectorsPerPage) * (kPageSpare / kSectorsPerPage);
        const auto flag_offset =
            static_cast<std::uint64_t>(row) * kPageSize + kPageData + spare_column + 1u;
        if (flag_offset >= raw.size()) {
          current_valid = false;
          break;
        }
        const auto flag = raw[static_cast<std::size_t>(flag_offset)];
        if (flag != 0xffu && flag != 0x00u) {
          current_valid = false;
          break;
        }
      }
    }
    if (current_valid) {
      block_map[logical_block] = static_cast<std::uint16_t>(physical_block);
    }
  }

  const auto logical_block = logical_sector / kSectorsPerFtlBlock;
  const auto sector_in_block = logical_sector % kSectorsPerFtlBlock;
  if (logical_block >= block_map.size() || block_map[logical_block] == 0) {
    return false;
  }
  const auto physical_sector =
      static_cast<std::uint64_t>(block_map[logical_block]) * kSectorsPerFtlBlock + sector_in_block;
  const auto physical_offset =
      (physical_sector / kSectorsPerPage) * kPageSize + (physical_sector % kSectorsPerPage) * kSectorSize;
  if (physical_offset + kSectorSize > raw.size()) {
    return false;
  }
  out.assign(raw.begin() + static_cast<std::ptrdiff_t>(physical_offset),
             raw.begin() + static_cast<std::ptrdiff_t>(physical_offset + kSectorSize));
  return true;
}

bool copy_bytes_to_ram(c33::Bus &bus, std::uint32_t address, const std::vector<std::uint8_t> &bytes, std::string &error) {
  std::size_t copied = 0;
  while (copied < bytes.size()) {
    const auto current = static_cast<std::uint32_t>(address + copied);
    auto copy_into = [&](std::vector<std::uint8_t> &target, std::uint32_t base, const char *name) -> bool {
      const auto relative = static_cast<unsigned long long>(current - base);
      if (relative > target.size()) {
        error = std::string("RAM load does not fit in configured ") + name;
        return false;
      }
      const auto available = target.size() - static_cast<std::size_t>(relative);
      const auto count = std::min<std::size_t>(available, bytes.size() - copied);
      if (count == 0) {
        error = std::string("RAM load does not fit in configured ") + name;
        return false;
      }
      std::copy(bytes.begin() + static_cast<std::ptrdiff_t>(copied),
                bytes.begin() + static_cast<std::ptrdiff_t>(copied + count),
                target.begin() + static_cast<std::ptrdiff_t>(relative));
      copied += count;
      return true;
    };

    if (current >= c33::Bus::kExternalSdramBase) {
      if (!copy_into(bus.sdram(), c33::Bus::kExternalSdramBase, "SDRAM")) {
        return false;
      }
    } else if (current >= c33::Bus::kExternalLowBase && !bus.external_low().empty()) {
      if (!copy_into(bus.external_low(), c33::Bus::kExternalLowBase, "external low RAM")) {
        return false;
      }
    } else if (current < c33::Bus::kRamBase + bus.ram().size()) {
      if (!copy_into(bus.ram(), c33::Bus::kRamBase, "RAM")) {
        return false;
      }
    } else {
      std::ostringstream message;
      message << "RAM load address is not mapped: 0x" << std::hex << std::setw(8) << std::setfill('0') << current;
      error = message.str();
      return false;
    }
  }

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

template <std::size_t Size>
std::string hex_word_array_json(const std::array<std::uint32_t, Size> &values) {
  std::ostringstream out;
  out << "[";
  for (std::size_t i = 0; i < values.size(); ++i) {
    if (i != 0) {
      out << ", ";
    }
    out << "\"" << hex_string(values[i], 8) << "\"";
  }
  out << "]";
  return out.str();
}

std::string recent_unknown_accesses_json(const c33::Bus &bus, std::size_t limit) {
  const auto &unknown = bus.unknown_accesses();
  const auto start = unknown.size() > limit ? unknown.size() - limit : 0u;
  std::ostringstream out;
  out << "[";
  for (std::size_t i = start; i < unknown.size(); ++i) {
    if (i != start) {
      out << ", ";
    }
    out << "{kind:\"";
    out << unknown_kind(unknown[i].kind);
    out << "\", address:\"";
    out << hex_string(unknown[i].address, 8);
    out << "\", value:\"";
    out << hex_string(unknown[i].value, 8);
    out << "\"}";
  }
  out << "]";
  return out.str();
}

void force_lcdc_2bpp(c33::Bus &bus, std::uint16_t width, std::uint16_t height) {
  static constexpr std::uint32_t kLcdcFrameInterruptHigh = 0x00380011u;
  static constexpr std::uint32_t kLcdcHorizontalPanelSize = 0x00380042u;
  static constexpr std::uint32_t kLcdcVerticalPanelSize = 0x0038004cu;
  static constexpr std::uint32_t kLcdcMode0 = 0x00380200u;
  static constexpr std::uint32_t kLcdcMode1 = 0x00380202u;

  bus.write8(kLcdcFrameInterruptHigh, static_cast<std::uint8_t>(bus.read8(kLcdcFrameInterruptHigh) | 0x80u));
  bus.write16(kLcdcHorizontalPanelSize, static_cast<std::uint16_t>((width / 8u) - 1u));
  bus.write16(kLcdcVerticalPanelSize, static_cast<std::uint16_t>(height - 1u));
  const auto mode0 = bus.read16(kLcdcMode0);
  // Keep the firmware-selected LUT mode. 9288T programs use a four-entry
  // grayscale palette and changing LUTPASS while an application is active
  // makes its image data mean something different from the real LCDC.
  bus.write16(kLcdcMode0, static_cast<std::uint16_t>((mode0 & ~0x0007u) | 0x0001u));
  bus.write16(kLcdcMode1, static_cast<std::uint16_t>(bus.read16(kLcdcMode1) & ~0x0100u)); // display not blanked.
}

void refresh_configured_lcdc_geometry(c33::Bus &bus, const Options &options) {
  // Keep the physical panel geometry stable without overwriting MODE0/MODE1.
  // Applications legitimately switch pixel depth at runtime (for example,
  // the 9288T rock-paper-scissors game changes from 2bpp to 4bpp).
  static constexpr std::uint32_t kLcdcFrameInterruptHigh = 0x00380011u;
  static constexpr std::uint32_t kLcdcHorizontalPanelSize = 0x00380042u;
  static constexpr std::uint32_t kLcdcVerticalPanelSize = 0x0038004cu;
  static constexpr std::uint32_t kLcdcScreenStart = 0x00380210u;

  std::uint16_t width = 0;
  std::uint16_t height = 0;
  if (options.force_lcdc_160x240_2bpp) {
    width = 160u;
    height = 240u;
  } else if (options.force_lcdc_320x240_2bpp) {
    width = 320u;
    height = 240u;
  } else if (options.force_lcdc_240x160_2bpp) {
    width = 240u;
    height = 160u;
  }

  if (width != 0u && height != 0u) {
    bus.write8(kLcdcFrameInterruptHigh,
               static_cast<std::uint8_t>(bus.read8(kLcdcFrameInterruptHigh) | 0x80u));
    bus.write16(kLcdcHorizontalPanelSize, static_cast<std::uint16_t>((width / 8u) - 1u));
    bus.write16(kLcdcVerticalPanelSize, static_cast<std::uint16_t>(height - 1u));
  }
  if (options.has_force_lcdc_screen_start) {
    bus.write16(kLcdcScreenStart, static_cast<std::uint16_t>(options.force_lcdc_screen_start));
  }
}

void force_configured_lcdc(c33::Bus &bus, const Options &options) {
  static constexpr std::uint32_t kLcdcScreenStart = 0x00380210u;

  if (options.force_lcdc_160x240_2bpp) {
    force_lcdc_2bpp(bus, 160u, 240u);
  } else if (options.force_lcdc_320x240_2bpp) {
    force_lcdc_2bpp(bus, 320u, 240u);
  } else if (options.force_lcdc_240x160_2bpp) {
    force_lcdc_2bpp(bus, 240u, 160u);
  }
  if (options.has_force_lcdc_screen_start) {
    bus.write16(kLcdcScreenStart, static_cast<std::uint16_t>(options.force_lcdc_screen_start));
  }
}

std::uint64_t elapsed_us(std::chrono::steady_clock::time_point start) {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count());
}

void record_profile_duration(std::uint64_t elapsed_microseconds, std::uint64_t &count,
                             std::uint64_t &total, std::uint64_t &last, std::uint64_t &max_value) {
  ++count;
  total += elapsed_microseconds;
  last = elapsed_microseconds;
  max_value = std::max(max_value, elapsed_microseconds);
}

double average_us(std::uint64_t total, std::uint64_t count) {
  return count == 0 ? 0.0 : static_cast<double>(total) / static_cast<double>(count);
}

void record_live_image_write(const VramImageDumpRequest &dump, std::uint64_t elapsed_microseconds) {
  if (dump.raw_rgb_stdout || dump.raw_2bpp_stdout) {
    ++g_live_metrics.raw_frame_write_count;
    g_live_metrics.last_raw_frame_write_us = elapsed_microseconds;
    g_live_metrics.max_raw_frame_write_us =
        std::max(g_live_metrics.max_raw_frame_write_us, elapsed_microseconds);
    return;
  }
  ++g_live_metrics.bmp_write_count;
  if (dump.lcdc) {
    ++g_live_metrics.lcdc_bmp_write_count;
  } else {
    ++g_live_metrics.vram_bmp_write_count;
  }
  g_live_metrics.last_bmp_write_us = elapsed_microseconds;
  g_live_metrics.max_bmp_write_us = std::max(g_live_metrics.max_bmp_write_us, elapsed_microseconds);
}

bool set_stdout_binary_mode() {
#ifdef _WIN32
  return _setmode(_fileno(stdout), _O_BINARY) != -1;
#else
  return true;
#endif
}

template <std::size_t Size>
void put_le16(std::array<std::uint8_t, Size> &out, std::size_t offset, std::uint16_t value) {
  out[offset] = static_cast<std::uint8_t>(value & 0xffu);
  out[offset + 1u] = static_cast<std::uint8_t>((value >> 8u) & 0xffu);
}

template <std::size_t Size>
void put_le32(std::array<std::uint8_t, Size> &out, std::size_t offset, std::uint32_t value) {
  out[offset] = static_cast<std::uint8_t>(value & 0xffu);
  out[offset + 1u] = static_cast<std::uint8_t>((value >> 8u) & 0xffu);
  out[offset + 2u] = static_cast<std::uint8_t>((value >> 16u) & 0xffu);
  out[offset + 3u] = static_cast<std::uint8_t>((value >> 24u) & 0xffu);
}

template <std::size_t Size>
void put_le64(std::array<std::uint8_t, Size> &out, std::size_t offset, std::uint64_t value) {
  for (std::size_t i = 0; i < 8u; ++i) {
    out[offset + i] = static_cast<std::uint8_t>((value >> (i * 8u)) & 0xffu);
  }
}

bool write_rgb_stdout_frame(std::uint32_t width, std::uint32_t height, std::uint64_t frame_count,
                            const std::vector<std::uint8_t> &rgb, std::string &error) {
  if (width > 0xffffu || height > 0xffffu || rgb.size() > 0xffffffffull) {
    error = "raw RGB frame dimensions exceed protocol limits";
    return false;
  }

  std::array<std::uint8_t, 20> header{};
  header[0] = 'C';
  header[1] = '3';
  header[2] = 'R';
  header[3] = 'F';
  put_le16(header, 4u, static_cast<std::uint16_t>(width));
  put_le16(header, 6u, static_cast<std::uint16_t>(height));
  put_le64(header, 8u, frame_count);
  put_le32(header, 16u, static_cast<std::uint32_t>(rgb.size()));

  if (std::fwrite(header.data(), 1, header.size(), stdout) != header.size() ||
      std::fwrite(rgb.data(), 1, rgb.size(), stdout) != rgb.size() ||
      std::fflush(stdout) != 0) {
    error = "failed to write raw RGB frame to stdout";
    return false;
  }
  return true;
}

bool write_2bpp_stdout_frame(std::uint32_t width, std::uint32_t height, std::uint64_t frame_count,
                             const std::vector<std::uint8_t> &packed, std::string &error) {
  if (width > 0xffffu || height > 0xffffu || packed.size() > 0xffffffffull) {
    error = "packed 2bpp frame dimensions exceed protocol limits";
    return false;
  }

  std::array<std::uint8_t, 20> header{};
  header[0] = 'C';
  header[1] = '3';
  header[2] = 'P';
  header[3] = '2';
  put_le16(header, 4u, static_cast<std::uint16_t>(width));
  put_le16(header, 6u, static_cast<std::uint16_t>(height));
  put_le64(header, 8u, frame_count);
  put_le32(header, 16u, static_cast<std::uint32_t>(packed.size()));

  if (std::fwrite(header.data(), 1, header.size(), stdout) != header.size() ||
      std::fwrite(packed.data(), 1, packed.size(), stdout) != packed.size() ||
      std::fflush(stdout) != 0) {
    error = "failed to write packed 2bpp frame to stdout";
    return false;
  }
  return true;
}

bool flush_nand_backing_file(c33::Bus &bus, std::fstream &file, const std::string &path, std::string &error) {
  auto dirty_ranges = bus.take_nand_dirty_ranges();
  if (dirty_ranges.empty()) {
    return true;
  }
  const auto started = std::chrono::steady_clock::now();
  const auto &dump = bus.nand_dump();
  std::uint64_t bytes_written = 0;
  file.clear();
  for (const auto &range : dirty_ranges) {
    if (range.size == 0 || range.offset > dump.size() || range.size > dump.size() - range.offset) {
      error = "invalid dirty NAND range while saving: " + path;
      return false;
    }
    file.seekp(static_cast<std::streamoff>(range.offset), std::ios::beg);
    if (!file) {
      error = "failed to seek writable NAND dump: " + path;
      return false;
    }
    file.write(reinterpret_cast<const char *>(dump.data() + static_cast<std::size_t>(range.offset)),
               static_cast<std::streamsize>(range.size));
    if (!file) {
      error = "failed to persist writable NAND dump: " + path;
      return false;
    }
    bytes_written += range.size;
  }
  file.flush();
  if (!file) {
    error = "failed to flush writable NAND dump: " + path;
    return false;
  }
  const auto elapsed = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                                      std::chrono::steady_clock::now() - started)
                                                      .count());
  ++g_live_metrics.nand_persistence_flush_count;
  g_live_metrics.nand_persistence_range_count += dirty_ranges.size();
  g_live_metrics.nand_persistence_bytes += bytes_written;
  g_live_metrics.last_nand_persistence_flush_us = elapsed;
  g_live_metrics.max_nand_persistence_flush_us =
      std::max(g_live_metrics.max_nand_persistence_flush_us, elapsed);
  return true;
}

bool write_vs1003_audio_stdout_chunk(std::uint64_t generation, c33::vs1003::StreamKind stream_kind,
                                     const std::vector<std::uint8_t> &bytes, std::string &error) {
  if (bytes.empty()) {
    return true;
  }
  if (bytes.size() > 0xffffffffull) {
    error = "VS1003 audio chunk exceeds protocol limits";
    return false;
  }

  std::array<std::uint8_t, 20> header{};
  header[0] = 'C';
  header[1] = '3';
  header[2] = 'A';
  header[3] = 'U';
  put_le64(header, 4u, generation);
  put_le32(header, 12u, static_cast<std::uint32_t>(stream_kind));
  put_le32(header, 16u, static_cast<std::uint32_t>(bytes.size()));

  if (std::fwrite(header.data(), 1, header.size(), stdout) != header.size() ||
      std::fwrite(bytes.data(), 1, bytes.size(), stdout) != bytes.size() ||
      std::fflush(stdout) != 0) {
    error = "failed to write VS1003 audio stream to stdout";
    return false;
  }

  ++g_live_metrics.vs1003_audio_write_count;
  g_live_metrics.vs1003_audio_bytes += bytes.size();
  g_live_metrics.last_vs1003_audio_chunk_bytes = bytes.size();
  g_live_metrics.max_vs1003_audio_chunk_bytes =
      std::max<std::uint64_t>(g_live_metrics.max_vs1003_audio_chunk_bytes, bytes.size());
  return true;
}

std::uint32_t telemetry_rate(std::uint64_t current, std::uint64_t previous, double seconds) {
  if (seconds <= 0.0 || current < previous) {
    return 0;
  }
  const auto rate = static_cast<double>(current - previous) / seconds;
  return static_cast<std::uint32_t>(std::clamp(
      rate, 0.0, static_cast<double>(std::numeric_limits<std::uint32_t>::max())));
}

bool write_cpu_telemetry_stdout(const c33::CpuState &state, c33::Bus &bus,
                                std::uint64_t executed_steps, std::uint64_t sequence,
                                std::string &error) {
  static auto previous_time = std::chrono::steady_clock::time_point::min();
  static std::uint64_t previous_steps = 0;
  static std::uint64_t previous_cycles = 0;
  static std::uint64_t previous_bus_accesses = 0;
  static std::uint64_t previous_frames = 0;
  static std::array<std::uint32_t, 8> previous_regs{};
  static bool have_previous_regs = false;

  const auto now = std::chrono::steady_clock::now();
  const auto seconds = previous_time == std::chrono::steady_clock::time_point::min()
      ? 0.0 : std::chrono::duration<double>(now - previous_time).count();
  const auto bus_accesses = bus.bus_access_count();
  const auto frames = bus.lcdc_frame_count();
  const auto steps_per_second = telemetry_rate(executed_steps, previous_steps, seconds);
  const auto cycles_per_second = telemetry_rate(state.cycles, previous_cycles, seconds);
  const auto bus_per_second = telemetry_rate(bus_accesses, previous_bus_accesses, seconds);
  const auto frame_millihz = static_cast<std::uint32_t>(std::min<double>(
      static_cast<double>(std::numeric_limits<std::uint32_t>::max()),
      static_cast<double>(telemetry_rate(frames, previous_frames, seconds)) * 1000.0));

  ScopedBusIoDiagnostics scoped_io_diag(bus, false);
  const auto opcode = bus.read16(state.pc & 0x0ffffffeu);
  const auto disasm = c33::disassemble_basic(opcode);

  std::uint16_t flags = 0;
  if (state.halted) flags |= 0x0001u;
  if (state.faulted) flags |= 0x0002u;
  for (std::size_t index = 0; index < previous_regs.size(); ++index) {
    if (have_previous_regs && state.r[index] != previous_regs[index]) {
      flags |= static_cast<std::uint16_t>(1u << (index + 8u));
    }
    previous_regs[index] = state.r[index];
  }
  have_previous_regs = true;

  // Fixed-size payload keeps the reader cheap and resynchronizable. All fields
  // describe the running core; the UI does not synthesize instruction data.
  std::array<std::uint8_t, 148> payload{};
  put_le32(payload, 0u, state.pc);
  put_le32(payload, 4u, state.psr.value());
  put_le32(payload, 8u, state.sp);
  put_le16(payload, 12u, opcode);
  put_le16(payload, 14u, flags);
  put_le64(payload, 16u, executed_steps);
  put_le64(payload, 24u, state.cycles);
  put_le64(payload, 32u, frames);
  put_le32(payload, 40u, steps_per_second);
  put_le32(payload, 44u, cycles_per_second);
  put_le32(payload, 48u, bus_per_second);
  put_le32(payload, 52u, frame_millihz);
  put_le32(payload, 56u, static_cast<std::uint32_t>(std::min<std::uint64_t>(
      g_live_metrics.stdin_input_event_count, 0xffffffffull)));
  put_le64(payload, 60u, g_live_metrics.vs1003_audio_bytes);
  for (std::size_t index = 0; index < 8u; ++index) {
    put_le32(payload, 68u + index * 4u, state.r[index]);
  }
  std::memcpy(payload.data() + 100u, disasm.data(), std::min<std::size_t>(47u, disasm.size()));

  std::array<std::uint8_t, 20> header{};
  header[0] = 'C';
  header[1] = '3';
  header[2] = 'T';
  header[3] = 'M';
  put_le16(header, 4u, 1u);
  put_le16(header, 6u, 0u);
  put_le64(header, 8u, sequence);
  put_le32(header, 16u, static_cast<std::uint32_t>(payload.size()));
  if (std::fwrite(header.data(), 1, header.size(), stdout) != header.size() ||
      std::fwrite(payload.data(), 1, payload.size(), stdout) != payload.size() ||
      std::fflush(stdout) != 0) {
    error = "failed to write CPU telemetry stream to stdout";
    return false;
  }

  previous_time = now;
  previous_steps = executed_steps;
  previous_cycles = state.cycles;
  previous_bus_accesses = bus_accesses;
  previous_frames = frames;
  return true;
}

bool write_vram_image_timed(c33::Bus &bus, const VramImageDumpRequest &dump, std::string &error);

bool write_live_status_js(const c33::CpuState &state, c33::Bus &bus, std::uint64_t executed_steps,
                          const LiveStatusRequest &request, std::string &error) {
  const auto status_write_start = std::chrono::steady_clock::now();
  ScopedBusIoDiagnostics scoped_io_diag(bus, false);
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
  const auto int_flags0 = bus.read16(0x00040280u);
  const auto int_flags1 = bus.read16(0x00040282u);
  const auto int_flags2 = bus.read16(0x00040284u);
  const auto int_flags3 = bus.read16(0x00040286u);
  const auto int_flags4 = bus.read16(0x00040288u);
  const auto int_flags5 = bus.read16(0x000402a8u);
  const auto int_en0 = bus.read16(0x00040270u);
  const auto int_en1 = bus.read16(0x00040272u);
  const auto int_en3 = bus.read16(0x00040276u);
  const auto int_en5 = bus.read16(0x000402a6u);
  const auto int_prio_lcdc0 = bus.read8(0x000402a2u);
  const auto int_prio_lcdc1 = bus.read8(0x000402a3u);
  const auto idma_req5 = bus.read16(0x000402acu);
  const auto idma_en5 = bus.read16(0x000402aeu);
  const auto int_prio70 = bus.read8(0x0004026du);
  const auto port_input_select_low = bus.read8(0x000402c6u);
  const auto port_input_select_high = bus.read8(0x000402c7u);
  const auto key_input_select = bus.read8(0x000402cau);
  const auto key_input_compare0 = bus.read8(0x000402ccu);
  const auto key_input_compare1 = bus.read8(0x000402cdu);
  const auto key_input_mask0 = bus.read8(0x000402ceu);
  const auto key_input_mask1 = bus.read8(0x000402cfu);
  const auto key5_data = bus.read8(0x000402c1u);
  const auto key6_data = bus.read8(0x000402c4u);
  const auto port_input_polarity = bus.read8(0x000402c8u);
  const auto port_input_edge = bus.read8(0x000402c9u);
  const auto port0_data = bus.read8(0x000402d1u);
  const auto port0_control = bus.read8(0x000402d2u);
  const auto pen_port_data = bus.read8(0x00300020u);
  const auto lcdc_irq_high = bus.read8(0x00380011u);
  const auto lcdc_status_high = bus.read8(0x00380015u);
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
  static bool has_speed_sample = false;
  static auto last_speed_time = std::chrono::steady_clock::now();
  static std::uint64_t last_speed_steps = 0;
  static std::uint64_t last_speed_cycles = 0;
  static std::uint64_t last_speed_frames = 0;
  static std::uint64_t last_speed_peripheral_cycles = 0;
  static std::uint64_t last_speed_sleep_wakeup_cycles = 0;
  static std::uint64_t last_speed_bus_accesses = 0;
  static std::uint64_t last_speed_bus_fetches = 0;
  static std::uint64_t last_speed_bus_reads = 0;
  static std::uint64_t last_speed_bus_writes = 0;
  static std::uint64_t last_speed_bus_ram_accesses = 0;
  static std::uint64_t last_speed_bus_vram_accesses = 0;
  static std::uint64_t last_speed_bus_sdram_accesses = 0;
  static std::uint64_t last_speed_bus_external_low_accesses = 0;
  static std::uint64_t last_speed_bus_rom_accesses = 0;
  static std::uint64_t last_speed_bus_io_accesses = 0;
  static std::uint64_t last_speed_bus_unknown_region_accesses = 0;
  static std::uint64_t last_speed_key_scan_writes = 0;
  static std::uint64_t last_speed_key_sample_reads = 0;
  static std::uint64_t last_speed_key_sample_changes = 0;
  const auto speed_time = std::chrono::steady_clock::now();
  if (has_speed_sample) {
    const auto elapsed_seconds = std::chrono::duration<double>(speed_time - last_speed_time).count();
    static constexpr double kLiveSpeedSampleMinSeconds = 0.25;
    if (elapsed_seconds >= kLiveSpeedSampleMinSeconds) {
      static constexpr double kNominalPeripheralHz = 48000000.0;
      g_live_metrics.steps_per_sec =
          static_cast<double>(executed_steps - last_speed_steps) / elapsed_seconds;
      g_live_metrics.cycles_per_sec =
          static_cast<double>(state.cycles - last_speed_cycles) / elapsed_seconds;
      g_live_metrics.peripheral_cycles_per_sec =
          static_cast<double>(bus.peripheral_advanced_cycles() - last_speed_peripheral_cycles) / elapsed_seconds;
      g_live_metrics.sleep_wakeup_cycles_per_sec =
          static_cast<double>(bus.sleep_wakeup_advanced_cycles() - last_speed_sleep_wakeup_cycles) / elapsed_seconds;
      g_live_metrics.peripheral_time_scale = g_live_metrics.peripheral_cycles_per_sec / kNominalPeripheralHz;
      g_live_metrics.lcdc_frames_per_sec =
          static_cast<double>(bus.lcdc_frame_count() - last_speed_frames) / elapsed_seconds;
      g_live_metrics.bus_accesses_per_sec =
          static_cast<double>(bus.bus_access_count() - last_speed_bus_accesses) / elapsed_seconds;
      g_live_metrics.bus_fetches_per_sec =
          static_cast<double>(bus.bus_fetch16_count() - last_speed_bus_fetches) / elapsed_seconds;
      g_live_metrics.bus_reads_per_sec =
          static_cast<double>(bus.bus_read_count() - last_speed_bus_reads) / elapsed_seconds;
      g_live_metrics.bus_writes_per_sec =
          static_cast<double>(bus.bus_write_count() - last_speed_bus_writes) / elapsed_seconds;
      g_live_metrics.bus_ram_accesses_per_sec =
          static_cast<double>(bus.bus_ram_access_count() - last_speed_bus_ram_accesses) / elapsed_seconds;
      g_live_metrics.bus_vram_accesses_per_sec =
          static_cast<double>(bus.bus_vram_access_count() - last_speed_bus_vram_accesses) / elapsed_seconds;
      g_live_metrics.bus_sdram_accesses_per_sec =
          static_cast<double>(bus.bus_sdram_access_count() - last_speed_bus_sdram_accesses) / elapsed_seconds;
      g_live_metrics.bus_external_low_accesses_per_sec =
          static_cast<double>(bus.bus_external_low_access_count() - last_speed_bus_external_low_accesses) /
          elapsed_seconds;
      g_live_metrics.bus_rom_accesses_per_sec =
          static_cast<double>(bus.bus_rom_access_count() - last_speed_bus_rom_accesses) / elapsed_seconds;
      g_live_metrics.bus_io_accesses_per_sec =
          static_cast<double>(bus.bus_io_access_count() - last_speed_bus_io_accesses) / elapsed_seconds;
      g_live_metrics.bus_unknown_region_accesses_per_sec =
          static_cast<double>(bus.bus_unknown_region_access_count() - last_speed_bus_unknown_region_accesses) /
          elapsed_seconds;
      g_live_metrics.key_scan_writes_per_sec =
          static_cast<double>(bus.key_scan_write_count() - last_speed_key_scan_writes) / elapsed_seconds;
      g_live_metrics.key_sample_reads_per_sec =
          static_cast<double>(bus.key_matrix_sample_read_count() - last_speed_key_sample_reads) / elapsed_seconds;
      g_live_metrics.key_sample_changes_per_sec =
          static_cast<double>(bus.key_matrix_sample_change_count() - last_speed_key_sample_changes) /
          elapsed_seconds;
      if (g_live_metrics.key_scan_writes_per_sec > 0.0) {
        g_live_metrics.last_active_key_scan_writes_per_sec = g_live_metrics.key_scan_writes_per_sec;
        g_live_metrics.max_key_scan_writes_per_sec =
            std::max(g_live_metrics.max_key_scan_writes_per_sec, g_live_metrics.key_scan_writes_per_sec);
      }
      if (g_live_metrics.key_sample_reads_per_sec > 0.0) {
        g_live_metrics.last_active_key_sample_reads_per_sec = g_live_metrics.key_sample_reads_per_sec;
        g_live_metrics.max_key_sample_reads_per_sec =
            std::max(g_live_metrics.max_key_sample_reads_per_sec, g_live_metrics.key_sample_reads_per_sec);
      }
      if (g_live_metrics.key_sample_changes_per_sec > 0.0) {
        g_live_metrics.last_active_key_sample_changes_per_sec = g_live_metrics.key_sample_changes_per_sec;
        g_live_metrics.max_key_sample_changes_per_sec =
            std::max(g_live_metrics.max_key_sample_changes_per_sec, g_live_metrics.key_sample_changes_per_sec);
      }
      last_speed_time = speed_time;
      last_speed_steps = executed_steps;
      last_speed_cycles = state.cycles;
      last_speed_frames = bus.lcdc_frame_count();
      last_speed_peripheral_cycles = bus.peripheral_advanced_cycles();
      last_speed_sleep_wakeup_cycles = bus.sleep_wakeup_advanced_cycles();
      last_speed_bus_accesses = bus.bus_access_count();
      last_speed_bus_fetches = bus.bus_fetch16_count();
      last_speed_bus_reads = bus.bus_read_count();
      last_speed_bus_writes = bus.bus_write_count();
      last_speed_bus_ram_accesses = bus.bus_ram_access_count();
      last_speed_bus_vram_accesses = bus.bus_vram_access_count();
      last_speed_bus_sdram_accesses = bus.bus_sdram_access_count();
      last_speed_bus_external_low_accesses = bus.bus_external_low_access_count();
      last_speed_bus_rom_accesses = bus.bus_rom_access_count();
      last_speed_bus_io_accesses = bus.bus_io_access_count();
      last_speed_bus_unknown_region_accesses = bus.bus_unknown_region_access_count();
      last_speed_key_scan_writes = bus.key_scan_write_count();
      last_speed_key_sample_reads = bus.key_matrix_sample_read_count();
      last_speed_key_sample_changes = bus.key_matrix_sample_change_count();
    }
  } else {
    has_speed_sample = true;
    last_speed_time = speed_time;
    last_speed_steps = executed_steps;
    last_speed_cycles = state.cycles;
    last_speed_frames = bus.lcdc_frame_count();
    last_speed_peripheral_cycles = bus.peripheral_advanced_cycles();
    last_speed_sleep_wakeup_cycles = bus.sleep_wakeup_advanced_cycles();
    last_speed_bus_accesses = bus.bus_access_count();
    last_speed_bus_fetches = bus.bus_fetch16_count();
    last_speed_bus_reads = bus.bus_read_count();
    last_speed_bus_writes = bus.bus_write_count();
    last_speed_bus_ram_accesses = bus.bus_ram_access_count();
    last_speed_bus_vram_accesses = bus.bus_vram_access_count();
    last_speed_bus_sdram_accesses = bus.bus_sdram_access_count();
    last_speed_bus_external_low_accesses = bus.bus_external_low_access_count();
    last_speed_bus_rom_accesses = bus.bus_rom_access_count();
    last_speed_bus_io_accesses = bus.bus_io_access_count();
    last_speed_bus_unknown_region_accesses = bus.bus_unknown_region_access_count();
    last_speed_key_scan_writes = bus.key_scan_write_count();
    last_speed_key_sample_reads = bus.key_matrix_sample_read_count();
    last_speed_key_sample_changes = bus.key_matrix_sample_change_count();
  }
  const auto input_poll_steps = g_live_metrics.live_input_stdin_enabled
                                    ? g_live_metrics.live_input_stdin_poll_interval_steps
                                    : g_live_metrics.live_input_interval_steps;
  const auto input_worst_case_ms =
      g_live_metrics.steps_per_sec > 0.0
          ? (static_cast<double>(input_poll_steps) * 1000.0 / g_live_metrics.steps_per_sec)
          : 0.0;
  const auto wait_skip_compression_ratio =
      g_live_metrics.wait_skip_charged_steps != 0
          ? static_cast<double>(g_live_metrics.wait_skip_instruction_count) /
                static_cast<double>(g_live_metrics.wait_skip_charged_steps)
          : 0.0;
  const auto wait_skip_kind_counts_csv = wait_skip_kind_csv(g_live_metrics.wait_skip_kind_counts);
  const auto wait_skip_kind_instructions_csv = wait_skip_kind_csv(g_live_metrics.wait_skip_kind_instructions);
  const auto wait_skip_kind_max_instructions_csv =
      wait_skip_kind_csv(g_live_metrics.wait_skip_kind_max_instructions);
  const bool external_vram = (screen_start & 0x8000u) != 0;
  const auto saddr = static_cast<std::uint32_t>(screen_start & 0x7fffu);
  const auto source_offset = external_vram ? saddr * 32u : saddr * 2u;
  const char *status = state.faulted ? "faulted" : (state.halted ? "halted" : "running");
  static constexpr std::uint32_t kD300TpCtl = 0x0006c3f8u;
  const auto tp_stage = bus.read8(kD300TpCtl);
  const auto tp_status = bus.read8(kD300TpCtl + 1u);
  const auto tp_adc_x = bus.read16(kD300TpCtl + 2u);
  const auto tp_adc_y = bus.read16(kD300TpCtl + 4u);
  const auto tp_log_x = bus.read16(kD300TpCtl + 6u);
  const auto tp_log_y = bus.read16(kD300TpCtl + 8u);
  const auto tp_ul_x = bus.read16(kD300TpCtl + 20u);
  const auto tp_ul_y = bus.read16(kD300TpCtl + 22u);
  const auto tp_br_x = bus.read16(kD300TpCtl + 24u);
  const auto tp_br_y = bus.read16(kD300TpCtl + 26u);
  const auto tp_step_x = bus.read32(0x0001e178u);
  const auto tp_step_y = bus.read32(0x0001e17cu);
  const auto tp9288_stage = bus.read8(0x0229230cu);
  const auto tp9288_status = bus.read8(0x0229230du);
  const auto tp9288_cal_x = bus.read16(0x0229230eu);
  const auto tp9288_cal_y = bus.read16(0x02292310u);
  const auto tp9288_adc_x = bus.read16(0x02292312u);
  const auto tp9288_adc_y = bus.read16(0x02292314u);
  std::array<std::uint8_t, 32> tp9288_raw{};
  for (std::uint32_t i = 0; i < tp9288_raw.size(); ++i) {
    tp9288_raw[i] = bus.read8(0x02292308u + i);
  }
  const auto tp_timer3_psc = bus.read8(0x0004014au);
  const auto tp_timer3_cmpa = bus.read16(0x00048198u);
  const auto tp_timer3_cmpb = bus.read16(0x0004819au);
  const auto tp_timer3_count = bus.read16(0x0004819cu);
  const auto tp_timer3_ctl = bus.read8(0x0004819eu);
  const auto tp_timer3_flags = bus.read8(0x00040283u);
  const auto tp_timer3_enable = bus.read8(0x00040273u);
  const auto rtos_cur_tsk = bus.read32(0x000a3f30u);
  const auto rtos_cur_hndr = bus.read32(0x000a3f34u);
  const auto rtos_int_nest = bus.read8(0x000a3f38u);
  const auto rtos_sys_stat = bus.read8(0x000a3f39u);
  const auto rtos_delay = bus.read8(0x000a3f3au);
  const auto rtos_sys_sp = bus.read32(0x000a3f44u);
  const auto rtos_cur_tsk_sp = rtos_cur_tsk != 0 ? bus.read32(rtos_cur_tsk + 16u) : 0u;
  const auto rtos_cur_tsk_status = rtos_cur_tsk != 0 ? bus.read8(rtos_cur_tsk + 63u) : 0u;
  const auto rtos_cur_tsk_wait = rtos_cur_tsk != 0 ? bus.read16(rtos_cur_tsk + 64u) : 0u;
  const auto gui_sched_current = bus.read32(0x022ac880u);
  const auto gui_sched_running = bus.read32(0x022ac884u);
  const auto gui_sched_nest = bus.read8(0x022ac888u);
  const auto gui_sched_flags = bus.read8(0x022ac88au);
  const auto gui_sched_tick_hi = bus.read16(0x022ac88cu);
  const auto gui_sched_tick_lo = bus.read32(0x022ac890u);
  const auto gui_sched_stack = bus.read32(0x022ac894u);
  const auto gui_delay_head = bus.read32(0x022ac898u);
  std::array<std::uint32_t, 8> gui_object_words{};
  for (std::uint32_t i = 0; i < gui_object_words.size(); ++i) {
    gui_object_words[i] = bus.read32(0x0253a050u + i * 4u);
  }
  const auto gui_dict_sig0 = bus.read32(0x0253a3a0u);
  const auto gui_dict_sig1 = bus.read32(0x0253a3a4u);
  const auto sys_ready_038c = bus.read32(0x0240038cu);
  const auto sys_wait_1740 = bus.read32(0x02401740u);
  const auto sys_wait_1744 = bus.read32(0x02401744u);
  const auto sys_wait_1748 = bus.read32(0x02401748u);
  const auto sys_wait_174c = bus.read32(0x0240174cu);
  const auto sys_wait_1750 = bus.read32(0x02401750u);
  const auto gui_gate_ca70 = bus.read32(0x0228ca70u);
  const auto key_state_ca4c = bus.read32(0x0228ca4cu);
  const auto key_state_ca50 = bus.read32(0x0228ca50u);
  const auto key_state_ca70 = bus.read32(0x0228ca70u);
  const auto key_state_ca90 = bus.read8(0x0228ca90u);
  const auto resource_base = bus.read32(0x0229e024u);
  const auto resource_limit = bus.read32(0x0229e028u);
  const auto resource_016 = bus.read16(0x0229e016u);
  const auto resource_018 = bus.read16(0x0229e018u);
  const auto resource_count = bus.read16(0x0229e038u);
  const auto resource_ready = bus.read8(0x0229e03cu);
  const auto resource_state_040 = bus.read32(0x0229e040u);
  const auto resource_error_044 = bus.read32(0x0229e044u);
  const auto resource_fallback_050 = bus.read16(0x0229e050u);
  std::array<std::uint32_t, 16> resource_globals{};
  std::array<std::uint32_t, 16> resource_cache_words{};
  std::array<std::uint32_t, 16> resource_index_head_words{};
  std::array<std::uint32_t, 8> resource_index_13d_x4_words{};
  std::array<std::uint32_t, 8> resource_index_13d_x8_words{};
  std::array<std::uint32_t, 8> resource_index_13d_x16_words{};
  std::array<std::uint32_t, 8> resource_cache_keys{};
  std::array<std::uint32_t, 16> resource_buffer_words{};
  for (std::uint32_t i = 0; i < resource_globals.size(); ++i) {
    resource_globals[i] = bus.read32(0x0229e000u + i * 4u);
    resource_cache_words[i] = bus.read32(0x0229e080u + i * 4u);
  }
  for (std::uint32_t i = 0; i < resource_cache_keys.size(); ++i) {
    resource_cache_keys[i] = bus.read32(0x0229e098u + i * 4u);
  }
  for (std::uint32_t i = 0; i < resource_buffer_words.size(); ++i) {
    resource_buffer_words[i] = bus.read32(0x02532000u + i * 4u);
  }
  const auto resource_index_base = resource_cache_words[2];
  if (resource_index_base != 0) {
    for (std::uint32_t i = 0; i < resource_index_head_words.size(); ++i) {
      resource_index_head_words[i] = bus.read32(resource_index_base + i * 4u);
    }
    for (std::uint32_t i = 0; i < resource_index_13d_x4_words.size(); ++i) {
      resource_index_13d_x4_words[i] = bus.read32(resource_index_base + 0x13du * 4u + i * 4u);
      resource_index_13d_x8_words[i] = bus.read32(resource_index_base + 0x13du * 8u + i * 4u);
      resource_index_13d_x16_words[i] = bus.read32(resource_index_base + 0x13du * 16u + i * 4u);
    }
  }
  const auto resource_globals_json = hex_word_array_json(resource_globals);
  const auto resource_cache_words_json = hex_word_array_json(resource_cache_words);
  const auto resource_index_head_json = hex_word_array_json(resource_index_head_words);
  const auto resource_index_13d_x4_json = hex_word_array_json(resource_index_13d_x4_words);
  const auto resource_index_13d_x8_json = hex_word_array_json(resource_index_13d_x8_words);
  const auto resource_index_13d_x16_json = hex_word_array_json(resource_index_13d_x16_words);
  const auto resource_buffer_words_json = hex_word_array_json(resource_buffer_words);
  const auto ad_result = bus.read16(0x00040240u) & 0x03ffu;
  const auto ad_select = bus.read8(0x00040243u);
  const auto ad_enable = bus.read8(0x00040244u);
  const auto ad_complete = bus.read8(0x00040246u);
  std::array<std::uint16_t, 8> ad_channels{};
  for (std::uint32_t channel = 0; channel < ad_channels.size(); ++channel) {
    ad_channels[channel] = bus.read16(0x00040248u + channel * 2u) & 0x03ffu;
  }
  static constexpr std::uint32_t kSysDataAddress = 0x00003ff8u;
  const auto save_low_power_force = bus.read8(kSysDataAddress - 6u);
  const auto save_low_power_normal = bus.read8(kSysDataAddress - 5u);
  const auto save_low_power_voice = bus.read8(kSysDataAddress - 4u);
  const auto save_low_power_full = bus.read8(kSysDataAddress - 3u);
  const auto save_brightness_default = bus.read8(kSysDataAddress - 2u);
  const auto save_brightness_min = bus.read8(kSysDataAddress - 1u);
  const auto save_brightness_max = bus.read8(kSysDataAddress);
  const auto wakeup_flag = bus.read8(0x00003ffbu);
  const char *calibration_hint = "none";
  std::uint32_t calibration_target_x = 0;
  std::uint32_t calibration_target_y = 0;
  if (state.pc >= 0x02019554u && state.pc <= 0x02019d80u) {
    calibration_hint = "tap upper-left cross";
    calibration_target_x = 16;
    calibration_target_y = 24;
  }
  std::uint32_t vram_page_ff = 0;
  std::uint32_t vram_page_00 = 0;
  std::uint32_t vram_page_55 = 0;
  std::uint32_t vram_page_aa = 0;
  std::uint32_t vram_page_other = 0;
  const auto &status_vram = bus.vram();
  static constexpr std::size_t kStatusVramPageOffset = 0x2580u;
  const auto status_vram_bytes = std::min<std::size_t>(
      status_vram.size() > kStatusVramPageOffset ? status_vram.size() - kStatusVramPageOffset : 0u,
      240u * 160u / 4u);
  for (std::size_t i = 0; i < status_vram_bytes; ++i) {
    switch (status_vram[kStatusVramPageOffset + i]) {
    case 0xffu:
      ++vram_page_ff;
      break;
    case 0x00u:
      ++vram_page_00;
      break;
    case 0x55u:
      ++vram_page_55;
      break;
    case 0xaau:
      ++vram_page_aa;
      break;
    default:
      ++vram_page_other;
      break;
    }
  }
  std::array<std::uint32_t, 8> stack_words{};
  for (std::uint32_t i = 0; i < stack_words.size(); ++i) {
    stack_words[i] = bus.read32((state.sp + i * 4u) & 0x0ffffffcu);
  }
  const auto recent_unknown_json = recent_unknown_accesses_json(bus, 8u);
  const auto &last_nand_dma_bytes = bus.last_hsdma_nand_bytes();
  const auto current_opcode = bus.read16(state.pc & 0x0ffffffeu);
  const auto current_disasm = c33::disassemble_basic(current_opcode);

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
                            "  frame: {\n"
                            "    count: %llu,\n"
                            "    phaseCycles: %llu,\n"
                            "    frameCycles: %llu,\n"
                            "    nominalHz: 60\n"
                            "  },\n"
                            "  metrics: {\n"
                            "    mode: \"%s\",\n"
                            "    liveInputIntervalSteps: %u,\n"
                            "    liveStatusIntervalSteps: %u,\n"
                            "    stepsPerSec: %.3f,\n"
                            "    cyclesPerSec: %.3f,\n"
                            "    peripheralCyclesPerSec: %.3f,\n"
                            "    sleepWakeupCyclesPerSec: %.3f,\n"
                            "    peripheralTimeScale: %.6f,\n"
                            "    lcdcFramesPerSec: %.3f,\n"
                            "    busAccessesPerSec: %.3f,\n"
                            "    busFetchesPerSec: %.3f,\n"
                            "    busReadsPerSec: %.3f,\n"
                            "    busWritesPerSec: %.3f,\n"
                            "    busRamAccessesPerSec: %.3f,\n"
                            "    busVramAccessesPerSec: %.3f,\n"
                            "    busSdramAccessesPerSec: %.3f,\n"
                            "    busExternalLowAccessesPerSec: %.3f,\n"
                            "    busRomAccessesPerSec: %.3f,\n"
                            "    busIoAccessesPerSec: %.3f,\n"
                            "    busUnknownRegionAccessesPerSec: %.3f,\n"
                            "    keyScanWritesPerSec: %.3f,\n"
                            "    keySampleReadsPerSec: %.3f,\n"
                            "    keySampleChangesPerSec: %.3f,\n"
                            "    lastActiveKeyScanWritesPerSec: %.3f,\n"
                            "    lastActiveKeySampleReadsPerSec: %.3f,\n"
                            "    lastActiveKeySampleChangesPerSec: %.3f,\n"
                            "    maxKeyScanWritesPerSec: %.3f,\n"
                            "    maxKeySampleReadsPerSec: %.3f,\n"
                            "    maxKeySampleChangesPerSec: %.3f,\n"
                            "    inputPollWorstCaseMs: %.3f,\n"
                            "    bmpWriteCount: %llu,\n"
                            "    lcdcBmpWriteCount: %llu,\n"
                            "    vramBmpWriteCount: %llu,\n"
                            "    lastBmpWriteUs: %llu,\n"
                            "    maxBmpWriteUs: %llu,\n"
                            "    rawFrameWriteCount: %llu,\n"
                            "    lastRawFrameWriteUs: %llu,\n"
                            "    maxRawFrameWriteUs: %llu,\n"
                            "    vs1003AudioWriteCount: %llu,\n"
                            "    vs1003AudioBytes: %llu,\n"
                            "    lastVs1003AudioChunkBytes: %llu,\n"
                            "    maxVs1003AudioChunkBytes: %llu,\n"
                            "    vs1003SdiAccepted: %llu,\n"
                            "    vs1003SdiDropped: %llu,\n"
                            "    vs1003AudioPending: %llu,\n"
                            "    vs1003AudioGeneration: %llu,\n"
                            "    vs1003StreamKind: %u,\n"
                            "    vs1003SpiDataWrites: %llu,\n"
                            "    vs1003SpiDataReads: %llu,\n"
                            "    vs1003SpiStatusReads: %llu,\n"
                            "    vs1003SciWrites: %llu,\n"
                            "    vs1003SciReads: %llu,\n"
                            "    vs1003SdiWrites: %llu,\n"
                            "    vs1003DreqReads: %llu,\n"
                            "    vs1003PenPortWrites: %llu,\n"
                            "    lastVs1003AccessPc: \"0x%08x\",\n"
                            "    lastVs1003Port: \"0x%02x\",\n"
                            "    lastVs1003SpiByte: \"0x%02x\",\n"
                            "    lastVs1003SpiReadByte: \"0x%02x\",\n"
                            "    lastVs1003SciIndex: %u,\n"
                            "    lastVs1003SciValue: \"0x%04x\",\n"
                            "    lastVs1003SdiByte: \"0x%02x\",\n"
                            "    lastVs1003Dreq: %s,\n"
                            "    statusWriteCount: %llu,\n"
                            "    lastStatusWriteUs: %llu,\n"
                            "    maxStatusWriteUs: %llu,\n"
                            "    liveInputStdinEnabled: %s,\n"
                            "    liveInputStdinPollIntervalSteps: %u,\n"
                            "    stdinInputEventCount: %llu,\n"
                            "    lastInputQueueUs: %llu,\n"
                            "    maxInputQueueUs: %llu,\n"
                            "    inputStampCount: %llu,\n"
                            "    lastInputStampId: %llu,\n"
                            "    lastInputBrowserToMatrixUs: %llu,\n"
                            "    maxInputBrowserToMatrixUs: %llu,\n"
                            "    lastInputServerToMatrixUs: %llu,\n"
                            "    maxInputServerToMatrixUs: %llu,\n"
                            "    liveOutputWallPacingEnabled: %s,\n"
                            "    liveOutputMinIntervalMs: %u,\n"
                            "    liveOutputSkipCount: %llu,\n"
                            "    jitSupported: %s,\n"
                            "    jitEnabled: %s,\n"
                            "    jitLookups: %llu,\n"
                            "    jitHits: %llu,\n"
                            "    jitCompileCount: %llu,\n"
                            "    jitFallbackCount: %llu,\n"
                            "    jitCodeBytes: %llu,\n"
                            "    jitBlockRuns: %llu,\n"
                            "    jitBlockInstructions: %llu,\n"
                            "    jitBlockCompileCount: %llu,\n"
                            "    waitSkipCount: %llu,\n"
                            "    waitSkipInstructions: %llu,\n"
                            "    waitSkipChargedSteps: %llu,\n"
                            "    waitSkipCompressedSteps: %llu,\n"
                            "    waitSkipCompressionRatio: %.3f,\n"
                            "    waitSkipKindCounts: \"%s\",\n"
                            "    waitSkipKindInstructions: \"%s\",\n"
                            "    waitSkipKindMaxInstructions: \"%s\",\n"
                            "    idleBoostCount: %llu,\n"
                            "    idleBoostCycles: %llu,\n"
                            "    cpuStepCount: %llu,\n"
                            "    lastCpuStepUs: %llu,\n"
                            "    maxCpuStepUs: %llu,\n"
                            "    avgCpuStepUs: %.3f,\n"
                            "    peripheralAdvanceCount: %llu,\n"
                            "    lastPeripheralAdvanceUs: %llu,\n"
                            "    maxPeripheralAdvanceUs: %llu,\n"
                            "    avgPeripheralAdvanceUs: %.3f,\n"
                            "    sleepWakeupAdvanceCount: %llu,\n"
                            "    lastSleepWakeupAdvanceUs: %llu,\n"
                            "    maxSleepWakeupAdvanceUs: %llu,\n"
                            "    avgSleepWakeupAdvanceUs: %.3f,\n"
                            "    liveInputApplyCount: %llu,\n"
                            "    lastLiveInputApplyUs: %llu,\n"
                            "    maxLiveInputApplyUs: %llu,\n"
                            "    avgLiveInputApplyUs: %.3f,\n"
                            "    nandPersistenceFlushCount: %llu,\n"
                            "    nandPersistenceRangeCount: %llu,\n"
                            "    nandPersistenceBytes: %llu,\n"
                            "    lastNandPersistenceFlushUs: %llu,\n"
                            "    maxNandPersistenceFlushUs: %llu,\n"
                            "    peripheralRealtimeEnabled: %s,\n"
                            "    peripheralRealtimeThrottleCount: %llu,\n"
                            "    peripheralRealtimeClampedCycles: %llu,\n"
                            "    pcSampleCount: %llu,\n"
                            "    pcHotspots: \"%s\"\n"
                            "  },\n"
                            "  pc: \"%s\",\n"
                            "  psr: \"%s\",\n"
                            "  instruction: { opcode: \"%s\", disasm: \"%s\" },\n"
                            "  sp: \"%s\",\n"
                            "  halted: %s,\n"
                            "  faulted: %s,\n"
                            "  unknownAccesses: %llu,\n"
                            "  recentUnknownAccesses: %s,\n"
                            "  regs: [\"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\"],\n"
                            "  stack: {\n"
                            "    base: \"%s\",\n"
                            "    words: [\"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\"]\n"
                            "  },\n"
                            "  touch: {\n"
                            "    stage: %u,\n"
                            "    status: %u,\n"
                            "    adcX: %u,\n"
                            "    adcY: %u,\n"
                            "    logX: %u,\n"
                            "    logY: %u,\n"
                            "    ulX: %u,\n"
                            "    ulY: %u,\n"
                            "    brX: %u,\n"
                            "    brY: %u,\n"
                            "    stepX: \"%s\",\n"
                            "    stepY: \"%s\",\n"
                            "    calibrationHint: \"%s\",\n"
                            "    targetX: %u,\n"
                            "    targetY: %u\n"
                            "  },\n"
                            "  touchSerial: {\n"
                            "    penDown: %s,\n"
                            "    rawX: %u,\n"
                            "    rawY: %u,\n"
                            "    lastCommand: \"%s\",\n"
                            "    lastSample: %u,\n"
                            "    commandBits: %u,\n"
                            "    outputBits: %u,\n"
                            "    dout: %s\n"
                            "  },\n"
                            "  touch9288: {\n"
                            "    stage: %u,\n"
                            "    status: %u,\n"
                            "    calX: %u,\n"
                            "    calY: %u,\n"
                            "    adcX: %u,\n"
                            "    adcY: %u,\n"
                            "    rawBase: \"0x02292308\",\n"
                            "    raw: [%u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u],\n"
                            "    timer3: {\n"
                            "      psc: \"%s\",\n"
                            "      cmpA: %u,\n"
                            "      cmpB: %u,\n"
                            "      count: %u,\n"
                            "      ctl: \"%s\",\n"
                            "      flags: \"%s\",\n"
                            "      enable: \"%s\"\n"
                            "    }\n"
                            "  },\n"
                            "  rtos: {\n"
                            "    curTsk: \"%s\",\n"
                            "    curHndr: \"%s\",\n"
                            "    intNest: %u,\n"
                            "    sysStat: \"%s\",\n"
                            "    delay: %u,\n"
                            "    sysSp: \"%s\",\n"
                            "    curTskSp: \"%s\",\n"
                            "    curTskStatus: \"%s\",\n"
                            "    curTskWait: \"%s\"\n"
                            "  },\n"
                            "  keyState: {\n"
                            "    scan: \"%s\",\n"
                            "    sample: \"%s\",\n"
                            "    scanWrites: %llu,\n"
                            "    sampleReads: %llu,\n"
                            "    sampleChanges: %llu,\n"
                            "    lastScanWrite: \"%s\",\n"
                            "    lastSampleRead: \"%s\",\n"
                            "    rows: [\"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\"],\n"
                            "    stateCa4c: \"%s\",\n"
                            "    stateCa50: \"%s\",\n"
                            "    stateCa70: \"%s\",\n"
                            "    stateCa90: \"%s\",\n"
                            "    pressEdges: %llu,\n"
                            "    releaseEdges: %llu,\n"
                            "    lastEdgeRow: %u,\n"
                            "    lastEdgeColumn: %u,\n"
                            "    lastEdgePressed: %s\n"
                            "  },\n"
                            "  gui: {\n"
                            "    schedCurrent: \"%s\",\n"
                            "    schedRunning: \"%s\",\n"
                            "    schedNest: %u,\n"
                            "    schedFlags: \"%s\",\n"
                            "    schedTickHi: \"%s\",\n"
                            "    schedTickLo: \"%s\",\n"
                            "    schedStack: \"%s\",\n"
                            "    delayHead: \"%s\",\n"
                            "    objectBase: \"0x0253a050\",\n"
                            "    objectWords: [\"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\"],\n"
                            "    dictSig0: \"%s\",\n"
                            "    dictSig1: \"%s\"\n"
                            "  },\n"
                            "  sysWait: {\n"
                            "    ready038c: \"%s\",\n"
                            "    wait1740: \"%s\",\n"
                            "    wait1744: \"%s\",\n"
                            "    wait1748: \"%s\",\n"
                            "    wait174c: \"%s\",\n"
                            "    wait1750: \"%s\",\n"
                            "    guiGateCa70: \"%s\",\n"
                            "    resourceBase: \"%s\",\n"
                            "    resourceLimit: \"%s\",\n"
                            "    resource016: \"%s\",\n"
                            "    resource018: \"%s\",\n"
                            "    resourceCount: %u,\n"
                            "    resourceReady: %u,\n"
                            "    resourceState040: \"%s\",\n"
                            "    resourceError044: \"%s\",\n"
                            "    resourceFallback050: \"%s\",\n"
                            "    resourceGlobals: %s,\n"
                            "    resourceCacheWords: %s,\n"
                            "    resourceIndexHead: %s,\n"
                            "    resourceIndex13dX4: %s,\n"
                            "    resourceIndex13dX8: %s,\n"
                            "    resourceIndex13dX16: %s,\n"
                            "    resourceCacheKeys: [\"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\"],\n"
                            "    resourceBufferWords: %s\n"
                            "  },\n"
                            "  adc: {\n"
                            "    result: %u,\n"
                            "    select: \"%s\",\n"
                            "    enable: \"%s\",\n"
                            "    complete: \"%s\",\n"
                            "    channels: [%u, %u, %u, %u, %u, %u, %u, %u]\n"
                            "  },\n"
                            "  loader: {\n"
                            "    lowPowerForce: %u,\n"
                            "    lowPowerNormal: %u,\n"
                            "    lowPowerVoice: %u,\n"
                            "    lowPowerFull: %u,\n"
                            "    brightnessDefault: %u,\n"
                            "    brightnessMin: %u,\n"
                            "    brightnessMax: %u,\n"
                            "    wakeupFlag: \"%s\"\n"
                            "  },\n"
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
                            "  },\n"
                            "  vram: {\n"
                            "    writeBytes: %llu,\n"
                            "    nonFfWriteBytes: %llu,\n"
                            "    lastWritePc: \"%s\",\n"
                            "    lastWriteAddress: \"%s\",\n"
                            "    lastWriteValue: \"%s\",\n"
                            "    pageFfBytes: %u,\n"
                            "    page00Bytes: %u,\n"
                            "    page55Bytes: %u,\n"
                            "    pageAaBytes: %u,\n"
                            "    pageOtherBytes: %u\n"
                            "  },\n"
                            "  hsdma: {\n"
                            "    runCount: %llu,\n"
                            "    lastPc: \"%s\",\n"
                            "    lastSource: \"%s\",\n"
                            "    lastDest: \"%s\",\n"
                            "    lastBytes: %llu,\n"
                            "    nandRow: \"%s\",\n"
                            "    nandOffset: \"%s\",\n"
                            "    nandEffectiveOffset: \"%s\",\n"
                            "    nandRemapScore: %u,\n"
                            "    nandDmaOffsetStart: \"%s\",\n"
                            "    nandDmaOffsetEnd: \"%s\",\n"
                            "    nandDmaEffectiveStart: \"%s\",\n"
                            "    nandDmaEffectiveEnd: \"%s\",\n"
                            "    nandDmaBytes: [\"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\", \"%s\"]\n"
                            "  },\n"
                            "  irq: {\n"
                            "    flags0: \"%s\",\n"
                            "    flags1: \"%s\",\n"
                            "    flags2: \"%s\",\n"
                            "    flags3: \"%s\",\n"
                            "    flags4: \"%s\",\n"
                            "    flags5: \"%s\",\n"
                            "    enable0: \"%s\",\n"
                            "    enable1: \"%s\",\n"
                            "    enable3: \"%s\",\n"
                            "    enable5: \"%s\",\n"
                            "    prioLcdc0: \"%s\",\n"
                            "    prioLcdc1: \"%s\",\n"
                            "    idmaReq5: \"%s\",\n"
                            "    idmaEnable5: \"%s\",\n"
                            "    prio70: \"%s\",\n"
                            "    ttbr: \"%s\",\n"
                            "    keyInputSelect: \"%s\",\n"
                            "    keyInputCompare0: \"%s\",\n"
                            "    keyInputCompare1: \"%s\",\n"
                            "    keyInputMask0: \"%s\",\n"
                            "    keyInputMask1: \"%s\",\n"
                            "    key5Data: \"%s\",\n"
                            "    key6Data: \"%s\",\n"
                            "    portInputSelectLow: \"%s\",\n"
                            "    portInputSelectHigh: \"%s\",\n"
                            "    portInputPolarity: \"%s\",\n"
                            "    portInputEdge: \"%s\",\n"
                            "    port0Data: \"%s\",\n"
                            "    port0Control: \"%s\",\n"
                            "    penPortData: \"%s\",\n"
                            "    lcdcIrqHigh: \"%s\",\n"
                            "    lcdcStatusHigh: \"%s\"\n"
                            "  }\n"
                            "};\n",
                            status, static_cast<unsigned long long>(executed_steps),
                            static_cast<unsigned long long>(state.cycles),
                            static_cast<unsigned long long>(bus.lcdc_frame_count()),
                            static_cast<unsigned long long>(bus.lcdc_frame_phase_cycles()),
                            static_cast<unsigned long long>(c33::Bus::kLcdcFrameCycles),
                            g_live_metrics.preview_mode.c_str(), g_live_metrics.live_input_interval_steps,
                            g_live_metrics.live_status_interval_steps, g_live_metrics.steps_per_sec,
                            g_live_metrics.cycles_per_sec, g_live_metrics.peripheral_cycles_per_sec,
                            g_live_metrics.sleep_wakeup_cycles_per_sec, g_live_metrics.peripheral_time_scale,
                            g_live_metrics.lcdc_frames_per_sec,
                            g_live_metrics.bus_accesses_per_sec,
                            g_live_metrics.bus_fetches_per_sec,
                            g_live_metrics.bus_reads_per_sec,
                            g_live_metrics.bus_writes_per_sec,
                            g_live_metrics.bus_ram_accesses_per_sec,
                            g_live_metrics.bus_vram_accesses_per_sec,
                            g_live_metrics.bus_sdram_accesses_per_sec,
                            g_live_metrics.bus_external_low_accesses_per_sec,
                            g_live_metrics.bus_rom_accesses_per_sec,
                            g_live_metrics.bus_io_accesses_per_sec,
                            g_live_metrics.bus_unknown_region_accesses_per_sec,
                            g_live_metrics.key_scan_writes_per_sec,
                            g_live_metrics.key_sample_reads_per_sec,
                            g_live_metrics.key_sample_changes_per_sec,
                            g_live_metrics.last_active_key_scan_writes_per_sec,
                            g_live_metrics.last_active_key_sample_reads_per_sec,
                            g_live_metrics.last_active_key_sample_changes_per_sec,
                            g_live_metrics.max_key_scan_writes_per_sec,
                            g_live_metrics.max_key_sample_reads_per_sec,
                            g_live_metrics.max_key_sample_changes_per_sec,
                            input_worst_case_ms,
                            static_cast<unsigned long long>(g_live_metrics.bmp_write_count),
                            static_cast<unsigned long long>(g_live_metrics.lcdc_bmp_write_count),
                            static_cast<unsigned long long>(g_live_metrics.vram_bmp_write_count),
                            static_cast<unsigned long long>(g_live_metrics.last_bmp_write_us),
                            static_cast<unsigned long long>(g_live_metrics.max_bmp_write_us),
                            static_cast<unsigned long long>(g_live_metrics.raw_frame_write_count),
                            static_cast<unsigned long long>(g_live_metrics.last_raw_frame_write_us),
                            static_cast<unsigned long long>(g_live_metrics.max_raw_frame_write_us),
                            static_cast<unsigned long long>(g_live_metrics.vs1003_audio_write_count),
                            static_cast<unsigned long long>(g_live_metrics.vs1003_audio_bytes),
                            static_cast<unsigned long long>(g_live_metrics.last_vs1003_audio_chunk_bytes),
                            static_cast<unsigned long long>(g_live_metrics.max_vs1003_audio_chunk_bytes),
                            static_cast<unsigned long long>(bus.vs1003_sdi_bytes_accepted()),
                            static_cast<unsigned long long>(bus.vs1003_sdi_bytes_dropped()),
                            static_cast<unsigned long long>(bus.vs1003_audio_stream_bytes_pending()),
                            static_cast<unsigned long long>(bus.vs1003_audio_stream_generation()),
                            static_cast<unsigned>(bus.vs1003_stream_kind()),
                            static_cast<unsigned long long>(bus.vs1003_spi_data_write_count()),
                            static_cast<unsigned long long>(bus.vs1003_spi_data_read_count()),
                            static_cast<unsigned long long>(bus.vs1003_spi_status_read_count()),
                            static_cast<unsigned long long>(bus.vs1003_sci_write_count()),
                            static_cast<unsigned long long>(bus.vs1003_sci_read_count()),
                            static_cast<unsigned long long>(bus.vs1003_sdi_write_count()),
                            static_cast<unsigned long long>(bus.vs1003_dreq_read_count()),
                            static_cast<unsigned long long>(bus.vs1003_pen_port_write_count()),
                            bus.last_vs1003_access_pc(),
                            static_cast<unsigned>(bus.last_vs1003_port_value()),
                            static_cast<unsigned>(bus.last_vs1003_spi_byte()),
                            static_cast<unsigned>(bus.last_vs1003_spi_read_byte()),
                            static_cast<unsigned>(bus.last_vs1003_sci_index()),
                            static_cast<unsigned>(bus.last_vs1003_sci_value()),
                            static_cast<unsigned>(bus.last_vs1003_sdi_byte()),
                            bus.last_vs1003_dreq() ? "true" : "false",
                            static_cast<unsigned long long>(g_live_metrics.status_write_count),
                            static_cast<unsigned long long>(g_live_metrics.last_status_write_us),
                            static_cast<unsigned long long>(g_live_metrics.max_status_write_us),
                            g_live_metrics.live_input_stdin_enabled ? "true" : "false",
                            g_live_metrics.live_input_stdin_poll_interval_steps,
                            static_cast<unsigned long long>(g_live_metrics.stdin_input_event_count),
                            static_cast<unsigned long long>(g_live_metrics.last_input_queue_us),
                            static_cast<unsigned long long>(g_live_metrics.max_input_queue_us),
                            static_cast<unsigned long long>(g_live_metrics.input_stamp_count),
                            static_cast<unsigned long long>(g_live_metrics.last_input_stamp_id),
                            static_cast<unsigned long long>(g_live_metrics.last_input_browser_to_matrix_us),
                            static_cast<unsigned long long>(g_live_metrics.max_input_browser_to_matrix_us),
                            static_cast<unsigned long long>(g_live_metrics.last_input_server_to_matrix_us),
                            static_cast<unsigned long long>(g_live_metrics.max_input_server_to_matrix_us),
                            g_live_metrics.live_output_wall_pacing_enabled ? "true" : "false",
                            g_live_metrics.live_output_min_interval_ms,
                            static_cast<unsigned long long>(g_live_metrics.live_output_skip_count),
                            g_live_metrics.jit_supported ? "true" : "false",
                            g_live_metrics.jit_enabled ? "true" : "false",
                            static_cast<unsigned long long>(g_live_metrics.jit_lookups),
                            static_cast<unsigned long long>(g_live_metrics.jit_hits),
                            static_cast<unsigned long long>(g_live_metrics.jit_compile_count),
                            static_cast<unsigned long long>(g_live_metrics.jit_fallback_count),
                            static_cast<unsigned long long>(g_live_metrics.jit_code_bytes),
                            static_cast<unsigned long long>(g_live_metrics.jit_block_runs),
                            static_cast<unsigned long long>(g_live_metrics.jit_block_instructions),
                            static_cast<unsigned long long>(g_live_metrics.jit_block_compile_count),
                            static_cast<unsigned long long>(g_live_metrics.wait_skip_count),
                            static_cast<unsigned long long>(g_live_metrics.wait_skip_instruction_count),
                            static_cast<unsigned long long>(g_live_metrics.wait_skip_charged_steps),
                            static_cast<unsigned long long>(g_live_metrics.wait_skip_compressed_steps),
                            wait_skip_compression_ratio,
                            wait_skip_kind_counts_csv.c_str(),
                            wait_skip_kind_instructions_csv.c_str(),
                            wait_skip_kind_max_instructions_csv.c_str(),
                            static_cast<unsigned long long>(g_live_metrics.idle_boost_count),
                            static_cast<unsigned long long>(g_live_metrics.idle_boost_cycles),
                            static_cast<unsigned long long>(g_live_metrics.cpu_step_count),
                            static_cast<unsigned long long>(g_live_metrics.last_cpu_step_us),
                            static_cast<unsigned long long>(g_live_metrics.max_cpu_step_us),
                            average_us(g_live_metrics.total_cpu_step_us, g_live_metrics.cpu_step_count),
                            static_cast<unsigned long long>(g_live_metrics.peripheral_advance_count),
                            static_cast<unsigned long long>(g_live_metrics.last_peripheral_advance_us),
                            static_cast<unsigned long long>(g_live_metrics.max_peripheral_advance_us),
                            average_us(g_live_metrics.total_peripheral_advance_us,
                                       g_live_metrics.peripheral_advance_count),
                            static_cast<unsigned long long>(g_live_metrics.sleep_wakeup_advance_count),
                            static_cast<unsigned long long>(g_live_metrics.last_sleep_wakeup_advance_us),
                            static_cast<unsigned long long>(g_live_metrics.max_sleep_wakeup_advance_us),
                            average_us(g_live_metrics.total_sleep_wakeup_advance_us,
                                       g_live_metrics.sleep_wakeup_advance_count),
                            static_cast<unsigned long long>(g_live_metrics.live_input_apply_count),
                            static_cast<unsigned long long>(g_live_metrics.last_live_input_apply_us),
                            static_cast<unsigned long long>(g_live_metrics.max_live_input_apply_us),
                            average_us(g_live_metrics.total_live_input_apply_us,
                                       g_live_metrics.live_input_apply_count),
                            static_cast<unsigned long long>(g_live_metrics.nand_persistence_flush_count),
                            static_cast<unsigned long long>(g_live_metrics.nand_persistence_range_count),
                            static_cast<unsigned long long>(g_live_metrics.nand_persistence_bytes),
                            static_cast<unsigned long long>(g_live_metrics.last_nand_persistence_flush_us),
                            static_cast<unsigned long long>(g_live_metrics.max_nand_persistence_flush_us),
                            g_live_metrics.peripheral_realtime_enabled ? "true" : "false",
                            static_cast<unsigned long long>(g_live_metrics.peripheral_realtime_throttle_count),
                            static_cast<unsigned long long>(g_live_metrics.peripheral_realtime_clamped_cycles),
                            static_cast<unsigned long long>(g_live_metrics.pc_sample_count),
                            g_live_metrics.pc_hotspots.c_str(),
                            hex_string(state.pc, 8).c_str(),
                            hex_string(state.psr.value(), 8).c_str(),
                            hex_string(current_opcode, 4).c_str(), current_disasm.c_str(),
                            hex_string(state.sp, 8).c_str(),
                            state.halted ? "true" : "false", state.faulted ? "true" : "false",
                            static_cast<unsigned long long>(unknown_total), recent_unknown_json.c_str(),
                            hex_string(state.r[0], 8).c_str(), hex_string(state.r[1], 8).c_str(),
                            hex_string(state.r[2], 8).c_str(), hex_string(state.r[3], 8).c_str(),
                            hex_string(state.r[4], 8).c_str(), hex_string(state.r[5], 8).c_str(),
                            hex_string(state.r[6], 8).c_str(), hex_string(state.r[7], 8).c_str(),
                            hex_string(state.r[8], 8).c_str(), hex_string(state.r[9], 8).c_str(),
                            hex_string(state.r[10], 8).c_str(), hex_string(state.r[11], 8).c_str(),
                            hex_string(state.r[12], 8).c_str(), hex_string(state.r[13], 8).c_str(),
                            hex_string(state.r[14], 8).c_str(), hex_string(state.r[15], 8).c_str(),
                            hex_string(state.sp, 8).c_str(), hex_string(stack_words[0], 8).c_str(),
                            hex_string(stack_words[1], 8).c_str(), hex_string(stack_words[2], 8).c_str(),
                            hex_string(stack_words[3], 8).c_str(), hex_string(stack_words[4], 8).c_str(),
                            hex_string(stack_words[5], 8).c_str(), hex_string(stack_words[6], 8).c_str(),
                            hex_string(stack_words[7], 8).c_str(),
                            tp_stage, tp_status, tp_adc_x, tp_adc_y,
                            tp_log_x, tp_log_y, tp_ul_x, tp_ul_y, tp_br_x, tp_br_y,
                            hex_string(tp_step_x, 8).c_str(), hex_string(tp_step_y, 8).c_str(), calibration_hint,
                            calibration_target_x, calibration_target_y,
                            bus.pen_down() ? "true" : "false", bus.pen_raw_x(), bus.pen_raw_y(),
                            hex_string(bus.touch_last_command(), 2).c_str(), bus.touch_last_sample(),
                            bus.touch_command_bits(), bus.touch_output_bits(), bus.touch_dout() ? "true" : "false",
                            tp9288_stage, tp9288_status, tp9288_cal_x, tp9288_cal_y, tp9288_adc_x, tp9288_adc_y,
                            tp9288_raw[0], tp9288_raw[1], tp9288_raw[2], tp9288_raw[3], tp9288_raw[4],
                            tp9288_raw[5], tp9288_raw[6], tp9288_raw[7], tp9288_raw[8], tp9288_raw[9],
                            tp9288_raw[10], tp9288_raw[11], tp9288_raw[12], tp9288_raw[13], tp9288_raw[14],
                            tp9288_raw[15], tp9288_raw[16], tp9288_raw[17], tp9288_raw[18], tp9288_raw[19],
                            tp9288_raw[20], tp9288_raw[21], tp9288_raw[22], tp9288_raw[23], tp9288_raw[24],
                            tp9288_raw[25], tp9288_raw[26], tp9288_raw[27], tp9288_raw[28], tp9288_raw[29],
                            tp9288_raw[30], tp9288_raw[31], hex_string(tp_timer3_psc, 2).c_str(), tp_timer3_cmpa,
                            tp_timer3_cmpb, tp_timer3_count, hex_string(tp_timer3_ctl, 2).c_str(),
                            hex_string(tp_timer3_flags, 2).c_str(), hex_string(tp_timer3_enable, 2).c_str(),
                            hex_string(rtos_cur_tsk, 8).c_str(), hex_string(rtos_cur_hndr, 8).c_str(), rtos_int_nest,
                            hex_string(rtos_sys_stat, 2).c_str(), rtos_delay, hex_string(rtos_sys_sp, 8).c_str(),
                            hex_string(rtos_cur_tsk_sp, 8).c_str(), hex_string(rtos_cur_tsk_status, 2).c_str(),
                            hex_string(rtos_cur_tsk_wait, 4).c_str(),
                            hex_string(bus.key_scan_output(), 2).c_str(),
                            hex_string(bus.key_matrix_sample(), 2).c_str(),
                            static_cast<unsigned long long>(bus.key_scan_write_count()),
                            static_cast<unsigned long long>(bus.key_matrix_sample_read_count()),
                            static_cast<unsigned long long>(bus.key_matrix_sample_change_count()),
                            hex_string(bus.last_key_scan_write(), 2).c_str(),
                            hex_string(bus.last_key_matrix_sample_read(), 2).c_str(),
                            hex_string(bus.key_matrix_row(0), 2).c_str(), hex_string(bus.key_matrix_row(1), 2).c_str(),
                            hex_string(bus.key_matrix_row(2), 2).c_str(), hex_string(bus.key_matrix_row(3), 2).c_str(),
                            hex_string(bus.key_matrix_row(4), 2).c_str(), hex_string(bus.key_matrix_row(5), 2).c_str(),
                            hex_string(bus.key_matrix_row(6), 2).c_str(), hex_string(bus.key_matrix_row(7), 2).c_str(),
                            hex_string(key_state_ca4c, 8).c_str(), hex_string(key_state_ca50, 8).c_str(),
                            hex_string(key_state_ca70, 8).c_str(), hex_string(key_state_ca90, 2).c_str(),
                            static_cast<unsigned long long>(bus.key_matrix_press_edge_count()),
                            static_cast<unsigned long long>(bus.key_matrix_release_edge_count()),
                            static_cast<unsigned>(bus.last_key_matrix_edge_row()),
                            static_cast<unsigned>(bus.last_key_matrix_edge_column()),
                            bus.last_key_matrix_edge_pressed() ? "true" : "false",
                            hex_string(gui_sched_current, 8).c_str(), hex_string(gui_sched_running, 8).c_str(),
                            gui_sched_nest, hex_string(gui_sched_flags, 2).c_str(),
                            hex_string(gui_sched_tick_hi, 4).c_str(), hex_string(gui_sched_tick_lo, 8).c_str(),
                            hex_string(gui_sched_stack, 8).c_str(), hex_string(gui_delay_head, 8).c_str(),
                            hex_string(gui_object_words[0], 8).c_str(), hex_string(gui_object_words[1], 8).c_str(),
                            hex_string(gui_object_words[2], 8).c_str(), hex_string(gui_object_words[3], 8).c_str(),
                            hex_string(gui_object_words[4], 8).c_str(), hex_string(gui_object_words[5], 8).c_str(),
                            hex_string(gui_object_words[6], 8).c_str(), hex_string(gui_object_words[7], 8).c_str(),
                            hex_string(gui_dict_sig0, 8).c_str(), hex_string(gui_dict_sig1, 8).c_str(),
                            hex_string(sys_ready_038c, 8).c_str(), hex_string(sys_wait_1740, 8).c_str(),
                            hex_string(sys_wait_1744, 8).c_str(), hex_string(sys_wait_1748, 8).c_str(),
                            hex_string(sys_wait_174c, 8).c_str(), hex_string(sys_wait_1750, 8).c_str(),
                            hex_string(gui_gate_ca70, 8).c_str(), hex_string(resource_base, 8).c_str(),
                            hex_string(resource_limit, 8).c_str(), hex_string(resource_016, 4).c_str(),
                            hex_string(resource_018, 4).c_str(), resource_count, resource_ready,
                            hex_string(resource_state_040, 8).c_str(), hex_string(resource_error_044, 8).c_str(),
                            hex_string(resource_fallback_050, 4).c_str(),
                            resource_globals_json.c_str(), resource_cache_words_json.c_str(),
                            resource_index_head_json.c_str(), resource_index_13d_x4_json.c_str(),
                            resource_index_13d_x8_json.c_str(), resource_index_13d_x16_json.c_str(),
                            hex_string(resource_cache_keys[0], 8).c_str(),
                            hex_string(resource_cache_keys[1], 8).c_str(),
                            hex_string(resource_cache_keys[2], 8).c_str(),
                            hex_string(resource_cache_keys[3], 8).c_str(),
                            hex_string(resource_cache_keys[4], 8).c_str(),
                            hex_string(resource_cache_keys[5], 8).c_str(),
                            hex_string(resource_cache_keys[6], 8).c_str(),
                            hex_string(resource_cache_keys[7], 8).c_str(),
                            resource_buffer_words_json.c_str(),
                            ad_result, hex_string(ad_select, 2).c_str(),
                            hex_string(ad_enable, 2).c_str(), hex_string(ad_complete, 2).c_str(), ad_channels[0],
                            ad_channels[1], ad_channels[2], ad_channels[3], ad_channels[4], ad_channels[5],
                            ad_channels[6], ad_channels[7], save_low_power_force, save_low_power_normal,
                            save_low_power_voice, save_low_power_full, save_brightness_default, save_brightness_min,
                            save_brightness_max, hex_string(wakeup_flag, 2).c_str(), (hsize + 1u) * 8u, vsize + 1u, bpp,
                            hex_string(mode0, 4).c_str(), hex_string(mode1, 4).c_str(),
                            hex_string(screen_start, 4).c_str(), external_vram ? "external SDRAM" : "internal VRAM",
                            source_offset, (mode0 & 0x0010u) != 0 ? "true" : "false",
                            (mode1 & 0x0200u) != 0 ? "true" : "false",
                            (mode1 & 0x0100u) != 0 ? "true" : "false",
                            (mode1 & 0x4000u) != 0 ? "true" : "false",
                            static_cast<unsigned long long>(bus.vram_write_bytes()),
                            static_cast<unsigned long long>(bus.vram_non_ff_write_bytes()),
                            hex_string(bus.last_vram_write_pc(), 8).c_str(),
                            hex_string(bus.last_vram_write_address(), 8).c_str(),
                            hex_string(bus.last_vram_write_value(), 2).c_str(),
                            vram_page_ff, vram_page_00, vram_page_55, vram_page_aa, vram_page_other,
                            static_cast<unsigned long long>(bus.hsdma_run_count()),
                            hex_string(bus.last_hsdma_pc(), 8).c_str(), hex_string(bus.last_hsdma_source(), 8).c_str(),
                            hex_string(bus.last_hsdma_dest(), 8).c_str(),
                            static_cast<unsigned long long>(bus.last_hsdma_bytes()),
                            hex_string(bus.nand_current_row(), 8).c_str(),
                            hex_string(bus.nand_read_offset(), 8).c_str(),
                            hex_string(static_cast<std::uint32_t>(bus.nand_effective_offset() & 0xffffffffu), 8).c_str(),
                            bus.nand_remap_score(),
                            hex_string(bus.last_hsdma_nand_offset_start(), 8).c_str(),
                            hex_string(bus.last_hsdma_nand_offset_end(), 8).c_str(),
                            hex_string(static_cast<std::uint32_t>(bus.last_hsdma_nand_effective_start() & 0xffffffffu),
                                       8).c_str(),
                            hex_string(static_cast<std::uint32_t>(bus.last_hsdma_nand_effective_end() & 0xffffffffu),
                                       8).c_str(),
                            hex_string(last_nand_dma_bytes[0], 2).c_str(),
                            hex_string(last_nand_dma_bytes[1], 2).c_str(),
                            hex_string(last_nand_dma_bytes[2], 2).c_str(),
                            hex_string(last_nand_dma_bytes[3], 2).c_str(),
                            hex_string(last_nand_dma_bytes[4], 2).c_str(),
                            hex_string(last_nand_dma_bytes[5], 2).c_str(),
                            hex_string(last_nand_dma_bytes[6], 2).c_str(),
                            hex_string(last_nand_dma_bytes[7], 2).c_str(),
                            hex_string(int_flags0, 4).c_str(),
                            hex_string(int_flags1, 4).c_str(), hex_string(int_flags2, 4).c_str(),
                            hex_string(int_flags3, 4).c_str(), hex_string(int_flags4, 4).c_str(),
                            hex_string(int_flags5, 4).c_str(), hex_string(int_en0, 4).c_str(),
                            hex_string(int_en1, 4).c_str(), hex_string(int_en3, 4).c_str(),
                            hex_string(int_en5, 4).c_str(), hex_string(int_prio_lcdc0, 2).c_str(),
                            hex_string(int_prio_lcdc1, 2).c_str(), hex_string(idma_req5, 4).c_str(),
                            hex_string(idma_en5, 4).c_str(),
                            hex_string(int_prio70, 2).c_str(), hex_string(state.ttbr, 8).c_str(),
                            hex_string(key_input_select, 2).c_str(), hex_string(key_input_compare0, 2).c_str(),
                            hex_string(key_input_compare1, 2).c_str(), hex_string(key_input_mask0, 2).c_str(),
                            hex_string(key_input_mask1, 2).c_str(), hex_string(key5_data, 2).c_str(),
                            hex_string(key6_data, 2).c_str(),
                            hex_string(port_input_select_low, 2).c_str(),
                            hex_string(port_input_select_high, 2).c_str(), hex_string(port_input_polarity, 2).c_str(),
                            hex_string(port_input_edge, 2).c_str(), hex_string(port0_data, 2).c_str(),
                            hex_string(port0_control, 2).c_str(), hex_string(pen_port_data, 2).c_str(),
                            hex_string(lcdc_irq_high, 2).c_str(),
                            hex_string(lcdc_status_high, 2).c_str()) >= 0;
  const auto close_ok = std::fclose(file) == 0;
  const auto status_elapsed_us = elapsed_us(status_write_start);
  ++g_live_metrics.status_write_count;
  g_live_metrics.last_status_write_us = status_elapsed_us;
  g_live_metrics.max_status_write_us = std::max(g_live_metrics.max_status_write_us, status_elapsed_us);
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
  std::uint32_t source_width = dump.source_width != 0 ? dump.source_width : dump.width;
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

  if (dump.raw_2bpp_stdout) {
    if ((bpp != 1u && bpp != 2u && bpp != 4u && bpp != 8u) || lcdc_color) {
      error = "packed grayscale stdout requires a grayscale 1/2/4/8bpp LCDC mode";
      return false;
    }
    const auto packed_bytes = static_cast<std::size_t>((pixel_count + 3ull) / 4ull);
    std::vector<std::uint8_t> packed(packed_bytes, lcdc_blank && lcdc_invert ? 0xffu : 0x00u);
    if (!lcdc_blank) {
      const auto &pixels = *source;
      for (unsigned long long pixel = 0; pixel < pixel_count; ++pixel) {
        const auto source_pixel =
            (pixel / width) * static_cast<unsigned long long>(source_width) + (pixel % width);
        std::uint8_t index = 0;
        if (bpp == 8u) {
          index = pixels[static_cast<std::size_t>(source_offset + source_pixel)];
        } else if (bpp == 4u) {
          const auto source_byte = pixels[static_cast<std::size_t>(source_offset + source_pixel / 2ull)];
          index = static_cast<std::uint8_t>((source_pixel & 1ull) == 0 ? source_byte >> 4u
                                                                      : source_byte & 0x0fu);
        } else if (bpp == 2u) {
          const auto source_byte = pixels[static_cast<std::size_t>(source_offset + source_pixel / 4ull)];
          const auto source_shift = 6u - static_cast<unsigned>(source_pixel & 3ull) * 2u;
          index = static_cast<std::uint8_t>((source_byte >> source_shift) & 0x03u);
        } else {
          const auto source_byte = pixels[static_cast<std::size_t>(source_offset + source_pixel / 8ull)];
          const auto source_shift = 7u - static_cast<unsigned>(source_pixel & 7ull);
          index = static_cast<std::uint8_t>((source_byte >> source_shift) & 0x01u);
        }

        auto output = lcdc_lutpass
                          ? static_cast<std::uint8_t>(
                                (static_cast<unsigned>(index) * 3u + ((1u << bpp) - 2u) / 2u) /
                                ((1u << bpp) - 1u))
                          : static_cast<std::uint8_t>(
                                (static_cast<unsigned>(lcdc_palette[index * 3u + 1u]) * 3u + 127u) /
                                255u);
        const auto target_shift = 6u - static_cast<unsigned>(pixel & 3ull) * 2u;
        packed[static_cast<std::size_t>(pixel / 4ull)] = static_cast<std::uint8_t>(
            packed[static_cast<std::size_t>(pixel / 4ull)] | (output << target_shift));
      }
    }
    return write_2bpp_stdout_frame(width, height, bus.lcdc_frame_count(), packed, error);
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
        if (dump.lcdc) {
          index = static_cast<std::uint8_t>((source_pixel & 1ull) == 0 ? (byte >> 4) : byte & 0x0fu);
        } else {
          index = static_cast<std::uint8_t>((source_pixel & 1ull) == 0 ? byte & 0x0fu : (byte >> 4));
        }
      } else if (bpp == 2) {
        const auto byte = pixels[static_cast<std::size_t>(source_offset + source_pixel / 4ull)];
        const auto subpixel = static_cast<unsigned>(source_pixel & 3ull);
        const auto shift = 6u - subpixel * 2u;
        index = static_cast<std::uint8_t>((byte >> shift) & 0x03u);
      } else {
        const auto byte = pixels[static_cast<std::size_t>(source_offset + source_pixel / 8ull)];
        const auto subpixel = static_cast<unsigned>(source_pixel & 7ull);
        const auto bit = dump.lcdc ? (7u - subpixel) : subpixel;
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

  if (dump.raw_rgb_stdout) {
    return write_rgb_stdout_frame(width, height, bus.lcdc_frame_count(), rgb, error);
  }

  std::FILE *file = std::fopen(dump.path.c_str(), "wb");
  if (!file) {
    if (dump.live_interval != 0) {
      return true;
    }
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
    if (dump.live_interval != 0) {
      return true;
    }
    error = "failed to write VRAM image output: " + dump.path;
    return false;
  }

  return true;
}

bool write_vram_image_timed(c33::Bus &bus, const VramImageDumpRequest &dump, std::string &error) {
  const auto start = std::chrono::steady_clock::now();
  ScopedBusIoDiagnostics scoped_io_diag(bus, false);
  const bool ok = write_vram_image(bus, dump, error);
  record_live_image_write(dump, elapsed_us(start));
  return ok;
}

bool write_binary_memory_dump(c33::Bus &bus, const BinaryMemoryDumpRequest &dump, std::string &error) {
  ScopedBusIoDiagnostics scoped_io_diag(bus, false);
  std::ofstream out(dump.path, std::ios::binary);
  if (!out) {
    error = "failed to open binary memory dump output: " + dump.path;
    return false;
  }

  std::vector<char> chunk;
  chunk.reserve(4096);
  for (std::uint32_t i = 0; i < dump.memory.length; ++i) {
    chunk.push_back(static_cast<char>(bus.read8(dump.memory.address + i)));
    if (chunk.size() == 4096u) {
      out.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
      chunk.clear();
      if (!out) {
        error = "failed to write binary memory dump output: " + dump.path;
        return false;
      }
    }
  }

  if (!chunk.empty()) {
    out.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
  }
  if (!out) {
    error = "failed to write binary memory dump output: " + dump.path;
    return false;
  }
  return true;
}

void force_gui_timer(c33::Bus &bus) {
  bus.write8(0x00040149u, 0x0fu);
  bus.write8(0x00040267u, static_cast<std::uint8_t>((bus.read8(0x00040267u) & 0xf0u) | 0x03u));
  bus.write16(0x00048192u, static_cast<std::uint16_t>((48000u * 25u) / 4096u));
  bus.write8(0x00040283u, 0x04u);
  bus.write8(0x00040273u, static_cast<std::uint8_t>(bus.read8(0x00040273u) | 0x04u));
  bus.write8(0x00048196u, static_cast<std::uint8_t>(bus.read8(0x00048196u) | 0x01u));
}

void force_gui_paint(c33::Bus &bus) {
  static constexpr std::uint32_t kDesktopMsgQueue = 0x0253a3c8u;
  static constexpr std::uint32_t kQsPaint = 0x02000000u;
  bus.write32(kDesktopMsgQueue, bus.read32(kDesktopMsgQueue) | kQsPaint);
}

void inject_9288t_vram_demo(c33::Bus &bus) {
  static constexpr std::uint32_t kVramBase = c33::Bus::kInternalVramBase;
  static constexpr std::uint32_t kWidth = 240;
  static constexpr std::uint32_t kHeight = 160;
  static constexpr std::uint32_t kBytesPerRow = kWidth / 4;

  const auto pixel_byte = [](std::uint8_t c0, std::uint8_t c1, std::uint8_t c2,
                             std::uint8_t c3) -> std::uint8_t {
    return static_cast<std::uint8_t>(((c0 & 3u) << 6u) | ((c1 & 3u) << 4u) |
                                     ((c2 & 3u) << 2u) | (c3 & 3u));
  };
  const auto write_pixel = [&](std::uint32_t x, std::uint32_t y, std::uint8_t value) {
    if (x >= kWidth || y >= kHeight) {
      return;
    }
    const auto address = kVramBase + y * kBytesPerRow + x / 4u;
    auto byte = bus.read8(address);
    const auto shift = 6u - (x & 3u) * 2u;
    byte = static_cast<std::uint8_t>((byte & ~(0x03u << shift)) | ((value & 0x03u) << shift));
    bus.write8(address, byte);
  };
  const auto fill_rect = [&](std::uint32_t x0, std::uint32_t y0, std::uint32_t w, std::uint32_t h,
                             std::uint8_t value) {
    const auto x1 = std::min<std::uint32_t>(kWidth, x0 + w);
    const auto y1 = std::min<std::uint32_t>(kHeight, y0 + h);
    for (std::uint32_t y = y0; y < y1; ++y) {
      for (std::uint32_t x = x0; x < x1; ++x) {
        write_pixel(x, y, value);
      }
    }
  };

  for (std::uint32_t y = 0; y < kHeight; ++y) {
    for (std::uint32_t x = 0; x < kBytesPerRow; ++x) {
      std::uint8_t value = 0xffu;
      if (y >= 24u && y < 136u) {
        value = static_cast<std::uint8_t>((x / 5u) & 1u ? 0xaau : 0x55u);
      }
      bus.write8(kVramBase + y * kBytesPerRow + x, value);
    }
  }

  fill_rect(0, 0, kWidth, 18, 0);
  fill_rect(12, 32, 96, 34, 0);
  fill_rect(120, 32, 108, 34, 1);
  fill_rect(12, 78, 216, 16, 2);
  fill_rect(12, 106, 48, 34, 0);
  fill_rect(72, 106, 48, 34, 1);
  fill_rect(132, 106, 48, 34, 2);
  fill_rect(192, 106, 36, 34, 3);
  for (std::uint32_t x = 0; x < kWidth; ++x) {
    write_pixel(x, x * kHeight / kWidth, 0);
    write_pixel(x, kHeight - 1u - x * kHeight / kWidth, 0);
  }

  const std::uint8_t marker[8] = {
      pixel_byte(0, 3, 0, 3), pixel_byte(3, 0, 3, 0), pixel_byte(0, 0, 3, 3), pixel_byte(3, 3, 0, 0),
      pixel_byte(0, 1, 2, 3), pixel_byte(3, 2, 1, 0), pixel_byte(1, 1, 2, 2), pixel_byte(2, 2, 1, 1),
  };
  for (std::uint32_t row = 0; row < 8; ++row) {
    bus.write8(kVramBase + (150u + row) * kBytesPerRow + 2u, marker[row]);
  }
}

void inject_9288t_text_overlay(c33::Bus &bus) {
  static constexpr std::uint32_t kVramBase = c33::Bus::kInternalVramBase;
  static constexpr std::uint32_t kWidth = 240;
  static constexpr std::uint32_t kHeight = 160;
  static constexpr std::uint32_t kBytesPerRow = kWidth / 4;

  const auto write_pixel = [&](std::uint32_t x, std::uint32_t y, std::uint8_t value) {
    if (x >= kWidth || y >= kHeight) {
      return;
    }
    const auto address = kVramBase + y * kBytesPerRow + x / 4u;
    auto byte = bus.read8(address);
    const auto shift = 6u - (x & 3u) * 2u;
    byte = static_cast<std::uint8_t>((byte & ~(0x03u << shift)) | ((value & 0x03u) << shift));
    bus.write8(address, byte);
  };
  const auto glyph = [](char ch) -> std::array<std::uint8_t, 7> {
    switch (ch) {
    case '2':
      return {0x0eu, 0x11u, 0x01u, 0x02u, 0x04u, 0x08u, 0x1fu};
    case '8':
      return {0x0eu, 0x11u, 0x11u, 0x0eu, 0x11u, 0x11u, 0x0eu};
    case '9':
      return {0x0eu, 0x11u, 0x11u, 0x0fu, 0x01u, 0x11u, 0x0eu};
    case 'E':
      return {0x1fu, 0x10u, 0x10u, 0x1eu, 0x10u, 0x10u, 0x1fu};
    case 'H':
      return {0x11u, 0x11u, 0x11u, 0x1fu, 0x11u, 0x11u, 0x11u};
    case 'L':
      return {0x10u, 0x10u, 0x10u, 0x10u, 0x10u, 0x10u, 0x1fu};
    case 'O':
      return {0x0eu, 0x11u, 0x11u, 0x11u, 0x11u, 0x11u, 0x0eu};
    case 'T':
      return {0x1fu, 0x04u, 0x04u, 0x04u, 0x04u, 0x04u, 0x04u};
    default:
      return {0, 0, 0, 0, 0, 0, 0};
    }
  };

  constexpr char kText[] = "HELLO 9288T";
  constexpr std::uint32_t kScale = 2;
  std::uint32_t cursor_x = 18;
  constexpr std::uint32_t kY = 22;
  for (const char ch : kText) {
    if (ch == '\0') {
      break;
    }
    const auto rows = glyph(ch);
    for (std::uint32_t row = 0; row < rows.size(); ++row) {
      for (std::uint32_t col = 0; col < 5; ++col) {
        if ((rows[row] & (1u << (4u - col))) == 0) {
          continue;
        }
        for (std::uint32_t dy = 0; dy < kScale; ++dy) {
          for (std::uint32_t dx = 0; dx < kScale; ++dx) {
            write_pixel(cursor_x + col * kScale + dx, kY + row * kScale + dy, 3);
          }
        }
      }
    }
    cursor_x += (ch == ' ' ? 4u : 7u) * kScale;
  }
}

void mirror_9288t_gdi_vram_page(c33::Bus &bus) {
  static constexpr std::uint32_t kGuiPageOffset = 0x4000;
  static constexpr std::uint32_t kBytesPer240x160x2bpp = 240u * 160u / 4u;
  auto &vram = bus.vram();
  if (vram.size() < kGuiPageOffset + kBytesPer240x160x2bpp) {
    return;
  }
  for (std::uint32_t i = 0; i < kBytesPer240x160x2bpp; ++i) {
    vram[i] = vram[kGuiPageOffset + i];
  }
}

void clear_9288t_gdi_vram_page(c33::Bus &bus, std::uint8_t value) {
  static constexpr std::uint32_t kGdiPageOffset = 0x2800;
  static constexpr std::uint32_t kGuiPageOffset = 0x4000;
  static constexpr std::uint32_t kBytesPer240x160x2bpp = 240u * 160u / 4u;
  auto &vram = bus.vram();
  if (vram.size() < kGuiPageOffset + kBytesPer240x160x2bpp) {
    return;
  }
  std::fill(vram.begin(), vram.begin() + kBytesPer240x160x2bpp, value);
  std::fill(vram.begin() + kGdiPageOffset, vram.begin() + kGdiPageOffset + kBytesPer240x160x2bpp, value);
  std::fill(vram.begin() + kGuiPageOffset, vram.begin() + kGuiPageOffset + kBytesPer240x160x2bpp, value);
}

constexpr std::uint32_t k9288tFirmwareGuiDemoStub = 0x022217a0u;
constexpr std::uint32_t k9288tFirmwareGuiDemoText = 0x02221820u;
constexpr std::uint32_t k9288tFirmwareGuiDemoRect = 0x02221828u;

bool install_9288t_firmware_gui_demo(c33::Bus &bus) {
  static constexpr std::array<std::uint16_t, 32> kStub = {
      0x020c, 0x8402, 0x6c06, 0x6c17, 0xc042, 0xc244, 0x6ce5, 0x0605,
      0x6c06, 0x6c07, 0xc042, 0xc244, 0x6e25, 0x0605, 0x6c04, 0x5c04,
      0xc004, 0x6e04, 0x5c14, 0x6c06, 0xc044, 0xc860, 0x6e07, 0x6ff8,
      0xc044, 0xc860, 0x6e89, 0xc042, 0xc446, 0x6fa5, 0x0605, 0x1e00,
  };
  static constexpr std::array<std::uint8_t, 5> kText = {
      0xbau, 0xbau, 0xd7u, 0xd6u, 0x00u,
  };
  static constexpr std::array<std::uint32_t, 4> kRect = {0u, 24u, 239u, 159u};

  for (std::uint32_t offset = 0; offset < kStub.size() * 2u; offset += 2u) {
    if (bus.read16(k9288tFirmwareGuiDemoStub + offset) != 0xffffu) {
      return false;
    }
  }
  for (std::uint32_t offset = 0; offset < kText.size(); ++offset) {
    if (bus.read8(k9288tFirmwareGuiDemoText + offset) != 0xffu) {
      return false;
    }
  }
  for (std::uint32_t offset = 0; offset < kRect.size() * 4u; ++offset) {
    if (bus.read8(k9288tFirmwareGuiDemoRect + offset) != 0xffu) {
      return false;
    }
  }
  for (std::size_t i = 0; i < kStub.size(); ++i) {
    bus.write16(k9288tFirmwareGuiDemoStub + static_cast<std::uint32_t>(i * 2u), kStub[i]);
  }
  for (std::size_t i = 0; i < kText.size(); ++i) {
    bus.write8(k9288tFirmwareGuiDemoText + static_cast<std::uint32_t>(i), kText[i]);
  }
  for (std::size_t i = 0; i < kRect.size(); ++i) {
    bus.write32(k9288tFirmwareGuiDemoRect + static_cast<std::uint32_t>(i * 4u), kRect[i]);
  }
  return true;
}

bool is_9288t_idle_scheduler_pc(std::uint32_t pc) {
  return pc == 0x020fecc0u || pc == 0x020fecc8u || pc == 0x020fecd0u || pc == 0x021776d0u;
}

bool is_9288t_poweridle_pc(std::uint32_t pc) {
  return pc >= 0x020f4928u && pc <= 0x020f4950u;
}

bool drain_uart_log(c33::Bus &bus, std::ostream *uart_log, std::uint8_t &current_channel, bool &line_start,
                    bool include_pc, std::uint32_t pc) {
  if (uart_log == nullptr || bus.serial_output().empty()) {
    return true;
  }
  for (const auto &byte : bus.serial_output()) {
    if (line_start || byte.channel != current_channel) {
      if (!line_start) {
        *uart_log << "\n";
      }
      current_channel = byte.channel;
      *uart_log << "[uart" << static_cast<unsigned>(current_channel) << "] ";
      if (include_pc) {
        *uart_log << "[pc=0x" << std::hex << std::setw(8) << std::setfill('0') << pc << std::dec
                  << std::setfill(' ') << "] ";
      }
      line_start = false;
    }
    if (byte.value == '\r') {
      continue;
    }
    if (byte.value == '\n') {
      *uart_log << "\n";
      line_start = true;
      continue;
    }
    if (std::isprint(static_cast<unsigned char>(byte.value)) != 0 || byte.value == '\t' || byte.value >= 0x80u) {
      *uart_log << static_cast<char>(byte.value);
    } else {
      *uart_log << "\\x" << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(byte.value)
                << std::dec << std::setfill(' ');
    }
  }
  bus.clear_serial_output();
  uart_log->flush();
  return static_cast<bool>(*uart_log);
}

} // namespace

int main(int argc, char **argv) {
  Options options;
  if (!parse_args(argc, argv, options)) {
    usage();
    return 2;
  }
  const bool has_raw_stdout_output =
      std::any_of(options.vram_image_dumps.begin(), options.vram_image_dumps.end(),
                  [](const VramImageDumpRequest &dump) {
                    return dump.raw_rgb_stdout || dump.raw_2bpp_stdout;
                  });
  if ((has_raw_stdout_output || options.live_vs1003_audio_stdout ||
       options.live_cpu_telemetry_stdout) && !set_stdout_binary_mode()) {
    std::cerr << "failed to switch stdout to binary mode\n";
    return 1;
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
  LiveInputState live_input_state;
  const auto record_live_input_profile = [](std::uint64_t elapsed_microseconds) {
    record_profile_duration(elapsed_microseconds, g_live_metrics.live_input_apply_count,
                            g_live_metrics.total_live_input_apply_us,
                            g_live_metrics.last_live_input_apply_us,
                            g_live_metrics.max_live_input_apply_us);
  };
  auto apply_live_input_file_profiled = [&](std::uint64_t step) {
    const auto start = std::chrono::steady_clock::now();
    apply_live_input_file(bus, live_input_state, options.live_input, step);
    record_live_input_profile(elapsed_us(start));
  };
  auto drain_live_input_stdin_profiled = [&](std::uint64_t step) {
    const auto start = std::chrono::steady_clock::now();
    const auto count = drain_live_input_stdin(bus, live_input_state, step);
    record_live_input_profile(elapsed_us(start));
    return count;
  };
  const bool peripheral_realtime_enabled = [] {
    const char *value = std::getenv("C33_REALTIME_PERIPHERALS");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
  }();
  static constexpr std::uint64_t kNominalPeripheralCyclesPerUs = 48u;
  static constexpr std::uint64_t kRealtimePeripheralMaxBudgetUs = 50000u;
  static constexpr std::uint64_t kRealtimePeripheralMaxBudgetCycles =
      kRealtimePeripheralMaxBudgetUs * kNominalPeripheralCyclesPerUs;
  auto peripheral_realtime_last_budget_time = std::chrono::steady_clock::now();
  std::uint64_t peripheral_realtime_budget_cycles = 0;
  g_live_metrics.peripheral_realtime_enabled = peripheral_realtime_enabled;
  auto clamp_realtime_peripheral_cycles = [&](std::uint64_t requested_cycles) {
    if (!peripheral_realtime_enabled || requested_cycles == 0) {
      return requested_cycles;
    }
    const auto budget_time = std::chrono::steady_clock::now();
    const auto elapsed_budget_us = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(budget_time - peripheral_realtime_last_budget_time)
            .count());
    // Calls commonly arrive less than one microsecond apart. Advancing the
    // origin even when duration_cast rounded that interval to zero discarded
    // almost all wall time under a busy firmware loop, leaving LCDC and audio
    // clocks hundreds of milliseconds behind. Consume whole microseconds and
    // retain the fractional remainder for the next call.
    if (elapsed_budget_us != 0) {
      peripheral_realtime_last_budget_time += std::chrono::microseconds(elapsed_budget_us);
    }
    const auto accrued_cycles = std::min(elapsed_budget_us * kNominalPeripheralCyclesPerUs,
                                         kRealtimePeripheralMaxBudgetCycles);
    peripheral_realtime_budget_cycles =
        std::min(peripheral_realtime_budget_cycles + accrued_cycles, kRealtimePeripheralMaxBudgetCycles);
    if (peripheral_realtime_budget_cycles == 0) {
      ++g_live_metrics.peripheral_realtime_throttle_count;
      g_live_metrics.peripheral_realtime_clamped_cycles += requested_cycles;
      return std::uint64_t{0};
    }
    const auto applied_cycles = std::min(requested_cycles, peripheral_realtime_budget_cycles);
    peripheral_realtime_budget_cycles -= applied_cycles;
    if (applied_cycles != requested_cycles) {
      ++g_live_metrics.peripheral_realtime_throttle_count;
      g_live_metrics.peripheral_realtime_clamped_cycles += requested_cycles - applied_cycles;
    }
    return applied_cycles;
  };
  auto advance_peripherals_profiled = [&](std::uint64_t cycles) -> std::uint64_t {
    const auto requested_cycles = cycles;
    cycles = clamp_realtime_peripheral_cycles(cycles);
    const auto start = std::chrono::steady_clock::now();
    bus.advance_peripherals(cycles);
    record_profile_duration(elapsed_us(start), g_live_metrics.peripheral_advance_count,
                            g_live_metrics.total_peripheral_advance_us,
                            g_live_metrics.last_peripheral_advance_us,
                            g_live_metrics.max_peripheral_advance_us);
    return std::min(requested_cycles, cycles);
  };
  auto advance_sleep_wakeup_profiled = [&](std::uint64_t cycles) -> std::uint64_t {
    const auto requested_cycles = cycles;
    cycles = clamp_realtime_peripheral_cycles(cycles);
    const auto start = std::chrono::steady_clock::now();
    bus.advance_sleep_wakeup(cycles);
    record_profile_duration(elapsed_us(start), g_live_metrics.sleep_wakeup_advance_count,
                            g_live_metrics.total_sleep_wakeup_advance_us,
                            g_live_metrics.last_sleep_wakeup_advance_us,
                            g_live_metrics.max_sleep_wakeup_advance_us);
    return std::min(requested_cycles, cycles);
  };
  if (options.live_input_stdin) {
    start_live_input_stdin_reader();
  }
  if (!options.live_input.path.empty() || options.live_input_stdin) {
    apply_live_input_file_profiled(0);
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

  std::vector<std::uint8_t> patch_9288t_fat_root_sector;
  std::fstream nand_backing_file;
  if (!options.nand_dump_path.empty()) {
    std::vector<std::uint8_t> nand;
    if (!read_entire_file(options.nand_dump_path, nand, error)) {
      std::cerr << error << "\n";
      return 1;
    }
    if (options.emulate_loader_poweridle) {
      (void)read_samsung_ftl_logical_sector(nand, 0x300u, patch_9288t_fat_root_sector);
    }
    bus.set_nand_dump(std::move(nand));
    bus.set_nand_dump_base_offset(options.nand_dump_base_offset);
    bus.set_nand_dump_base_start(options.nand_dump_base_start);
    bus.set_nand_dump_base_end(options.nand_dump_base_end);
    bus.set_nand_writable(!options.nand_read_only);
    if (!options.nand_read_only) {
      nand_backing_file.open(options.nand_dump_path, std::ios::in | std::ios::out | std::ios::binary);
      if (!nand_backing_file) {
        std::cerr << "failed to open writable NAND dump: " << options.nand_dump_path << "\n";
        return 1;
      }
    }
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
  std::ofstream uart_log_file;
  std::ostream *uart_log = nullptr;
  std::uint8_t uart_log_channel = 0xffu;
  bool uart_log_line_start = true;
  if (!options.uart_log_path.empty()) {
    uart_log_file.open(options.uart_log_path, std::ios::out | std::ios::binary);
    if (!uart_log_file) {
      std::cerr << "failed to open UART log: " << options.uart_log_path << "\n";
      return 1;
    }
    uart_log = &uart_log_file;
  }
  std::ofstream nand_trace_file;
  if (!options.nand_trace_path.empty()) {
    nand_trace_file.open(options.nand_trace_path, std::ios::out | std::ios::binary);
    if (!nand_trace_file) {
      std::cerr << "failed to open NAND trace log: " << options.nand_trace_path << "\n";
      return 1;
    }
    bus.set_nand_trace(&nand_trace_file);
  }

  c33::Cpu cpu(bus);
  cpu.set_jit_enabled(options.jit);
  const auto sync_jit_metrics = [&]() {
    const auto &stats = cpu.jit_stats();
    g_live_metrics.jit_supported = cpu.jit_supported();
    g_live_metrics.jit_enabled = cpu.jit_enabled();
    g_live_metrics.jit_lookups = stats.lookups;
    g_live_metrics.jit_hits = stats.hits;
    g_live_metrics.jit_compile_count = stats.compile_count;
    g_live_metrics.jit_fallback_count = stats.fallback_count;
    g_live_metrics.jit_code_bytes = stats.code_bytes;
    g_live_metrics.jit_block_runs = stats.block_runs;
    g_live_metrics.jit_block_instructions = stats.block_instructions;
    g_live_metrics.jit_block_compile_count = stats.block_compile_count;
  };
  sync_jit_metrics();
  if (options.has_entry) {
    cpu.state().clear();
    cpu.state().pc = options.entry & 0x0ffffffeu;
  } else {
    cpu.reset();
  }
  if (options.has_ttbr) {
    bus.set_ttbr(options.ttbr);
    cpu.state().ttbr = bus.ttbr();
  }
  if (options.bootloader_lcdc_240x160_2bpp) {
    std::fill(bus.vram().begin(), bus.vram().end(), 0xffu);
  }
  force_configured_lcdc(bus, options);

  const auto unknown_total = [&]() {
    return static_cast<std::uint64_t>(bus.unknown_accesses().size()) + bus.suppressed_unknown_access_count();
  };

  CoverageStats coverage;
  std::vector<TraceTailEntry> trace_tail;
  std::size_t trace_tail_next = 0;
  bool pc_outside_armed = !options.has_pc_outside_after_hit;
  bool pc_inside_armed = !options.has_pc_inside_after_hit;
  bool pc_outside_fault_guard_armed = false;
  std::map<std::uint32_t, std::uint64_t> stop_pc_hit_counts;
  std::uint64_t executed_steps = 0;
  bool key1_wake_active = false;
  bool key1_wake_ever_injected = false;
  bool force_gui_timer_armed = false;
  std::uint64_t force_gui_paint_last_step = 0;
  bool force_9288t_resource_ready_logged = false;
  const bool key1_wake_uses_implicit_matrix_key = options.matrix_keys.empty();
  bool matrix_keys_active = !options.matrix_keys.empty();
  std::uint64_t key1_wake_release_step = 0;
  std::uint64_t live_input_next_step = options.live_input.interval;
  static constexpr std::uint64_t kLiveInputStdinPollIntervalSteps = 1000ull;
  std::uint64_t live_input_stdin_next_step = 0;
  std::vector<std::uint64_t> live_dump_last_frames(
      options.vram_image_dumps.size(), std::numeric_limits<std::uint64_t>::max());
  std::vector<std::uint64_t> live_dump_next_steps(options.vram_image_dumps.size(), 0);
  std::vector<std::chrono::steady_clock::time_point> live_dump_last_wall_writes(
      options.vram_image_dumps.size(), std::chrono::steady_clock::time_point::min());
  static constexpr std::uint64_t kLiveOutputPollIntervalSteps = 512ull;
  std::uint64_t live_output_next_poll_step = 0;
  auto live_output_next_poll_wall = std::chrono::steady_clock::time_point::min();
  std::uint64_t live_status_last_frame = std::numeric_limits<std::uint64_t>::max();
  std::uint64_t live_status_next_step = options.live_status.interval;
  auto live_status_last_wall_write = std::chrono::steady_clock::time_point::min();
  std::uint64_t peripheral_cycle_accum = 0;
  static constexpr std::uint64_t kRealtimePeripheralCatchupPollSteps = 1000ull;
  std::uint64_t realtime_peripheral_catchup_next_step = 0;
  auto realtime_peripheral_catchup_next_wall = std::chrono::steady_clock::time_point::min();
  auto advance_realtime_peripherals_to_wall = [&]() {
    if (!peripheral_realtime_enabled) {
      return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (executed_steps < realtime_peripheral_catchup_next_step &&
        now < realtime_peripheral_catchup_next_wall) {
      return;
    }
    realtime_peripheral_catchup_next_step = executed_steps + kRealtimePeripheralCatchupPollSteps;
    realtime_peripheral_catchup_next_wall = now + std::chrono::milliseconds(1);
    const auto applied_cycles =
        cpu.state().halt_mode == c33::HaltMode::Sleep
            ? advance_sleep_wakeup_profiled(kRealtimePeripheralMaxBudgetCycles)
            : advance_peripherals_profiled(kRealtimePeripheralMaxBudgetCycles);
    if (applied_cycles != 0) {
      request_peripheral_interrupts(cpu, bus);
    }
  };
  auto advance_accumulated_peripherals = [&]() {
    if (peripheral_cycle_accum < options.peripheral_quantum) {
      advance_realtime_peripherals_to_wall();
      return;
    }
    const auto applied_cycles = advance_peripherals_profiled(peripheral_cycle_accum);
    // In real-time mode peripherals follow the host wall clock. CPU cycles
    // produced ahead of that clock are intentionally clamped and must not be
    // retained as an ever-growing backlog; wall catch-up below supplies time
    // when the CPU is slower instead.
    peripheral_cycle_accum = peripheral_realtime_enabled || applied_cycles >= peripheral_cycle_accum
                                 ? 0
                                 : peripheral_cycle_accum - applied_cycles;
    if (applied_cycles != 0) {
      request_peripheral_interrupts(cpu, bus);
    }
    advance_realtime_peripherals_to_wall();
  };
  bool force_9288t_poweridle_return_logged = false;
  std::uint64_t lowpower_wrapper_return_log_next_step = 0;
  std::uint64_t resource_lookup_log_next_step = 0;
  std::uint64_t fast_9288t_resource_lookup_count = 0;
  std::uint64_t fast_9288t_resource_lookup_miss_count = 0;
  bool force_9288t_dictview_paint_injected = false;
  bool inject_9288t_vram_demo_done = false;
  std::uint64_t inject_9288t_firmware_gui_demo_last_step = 0;
  bool inject_9288t_firmware_gui_demo_available = false;
  bool inject_9288t_gdi_hdc_wait_logged = false;
  bool skip_9288t_poweridle_create_logged = false;
  bool skip_9288t_poweridle_init_logged = false;
  bool skip_9288t_poweridle_task_logged = false;
  bool skip_9288t_invalid_string_scan_logged = false;
  bool skip_9288t_loader_idle_logged = false;
  bool skip_9288t_nand_ecc_logged = false;
  bool skip_9288t_lcd_ready_delay_logged = false;
  bool patch_9288t_fat_cluster_limit_logged = false;
  std::uint64_t patch_9288t_fat_cluster_limit_next_step = 0;
  std::uint32_t skip_9288t_resource_parse_error_log_count = 0;
  std::uint32_t log_9288t_f_search_entry_count = 0;
  std::uint32_t log_9288t_f_search_return_count = 0;
  std::uint32_t log_9288t_program_f_search_count = 0;
  std::uint32_t log_9288t_fopen_path_count = 0;
  std::uint32_t suppress_9288t_date_prompt_count = 0;
  std::uint32_t suppress_9288t_time_autostart_count = 0;
  std::uint32_t log_9288t_fopen_branch_count = 0;
  std::uint32_t log_9288t_data_fopen_count = 0;
  std::uint32_t log_9288t_dictionary_open_detail_count = 0;
  std::uint32_t patch_9288t_dictionary_data_open_count = 0;
  std::uint32_t patch_9288t_dictionary_voice_index_alias_count = 0;
  std::uint32_t patch_9288t_dictionary_voice_index_result_count = 0;
  std::string last_9288t_fopen_path;
  std::string last_9288t_fopen_mode;
  std::string last_9288t_data_fopen_path;
  std::string last_9288t_data_fopen_mode;
  std::string last_9288t_program_f_search_path;
  std::uint32_t last_9288t_program_f_search_sp = 0;
  std::uint32_t log_9288t_desktop_app_check_count = 0;
  std::uint32_t log_9288t_desktop_open_entry_count = 0;
  std::uint32_t log_9288t_desktop_open_result_count = 0;
  std::uint32_t patch_9288t_data_write_open_count = 0;
  std::uint32_t patch_9288t_data_read_open_count = 0;
  std::uint32_t log_9288t_icmpchar_patch_count = 0;
  std::uint32_t log_9288t_name_check_count = 0;
  std::uint32_t log_9288t_program_name_check_count = 0;
  std::uint32_t log_9288t_name_check_patch_count = 0;
  std::uint32_t patch_9288t_root_cache_count = 0;
  std::string last_9288t_name_check_path;
  std::uint32_t last_9288t_name_check_source = 0;
  bool skip_9288t_os_sleep_logged = false;
  bool emulate_9288t_system_reboot_logged = false;
  bool lowram_helper_pending = false;
  std::uint32_t lowram_helper_return_pc = 0;
  std::uint32_t lowram_helper_return_sp = 0;
  bool lowram_helper_enter_logged = false;
  bool lowram_helper_complete_logged = false;
  std::uint32_t low_poweridle_return_log_count = 0;
  std::uint32_t log_9288t_msg_paint_compare_count = 0;
  bool scheduler_empty_diag_logged = false;
  bool resource_init_call_injected = false;
  bool resource_init_boot_sector_logged = false;
  bool resource_init_exit_logged = false;
  std::uint64_t logged_hsdma_run_count = 0;
  std::uint32_t logged_nand_hsdma_count = 0;
  std::uint64_t logged_nand_direct_read_serial = 0;
  std::uint32_t logged_nand_direct_read_count = 0;
  std::uint32_t logged_resource_nand_direct_read_count = 0;
  std::map<std::string, bool> logged_9288t_path_probes;
  std::uint32_t logged_9288t_path_probe_count = 0;
  std::map<std::uint32_t, std::uint64_t> pc_sample_counts;
  std::uint64_t pc_sample_count = 0;
  auto update_pc_hotspots = [&]() {
    std::vector<std::pair<std::uint32_t, std::uint64_t>> entries(pc_sample_counts.begin(), pc_sample_counts.end());
    std::sort(entries.begin(), entries.end(), [](const auto &left, const auto &right) {
      if (left.second != right.second) {
        return left.second > right.second;
      }
      return left.first < right.first;
    });
    std::ostringstream out;
    const auto limit = std::min<std::size_t>(entries.size(), 10u);
    for (std::size_t i = 0; i < limit; ++i) {
      if (i != 0) {
        out << ",";
      }
      out << "0x" << std::hex << std::setw(8) << std::setfill('0') << entries[i].first
          << std::dec << "=" << entries[i].second;
    }
    g_live_metrics.pc_sample_count = pc_sample_count;
    g_live_metrics.pc_hotspots = out.str();
    pc_sample_counts.clear();
    pc_sample_count = 0;
  };
  const auto apply_low_poweridle_return = [&](std::uint32_t return_pc, std::uint32_t return_sp,
                                              std::uint64_t cycle_cost, const char *source) {
    auto &state = cpu.state();
    state.sp = return_sp;
    state.pc = return_pc;
    state.ext.clear();
    state.delay.clear();
    state.halted = false;
    state.halt_mode = c33::HaltMode::None;
    state.cycles += cycle_cost;
    if (debug_output != nullptr && low_poweridle_return_log_count < 32u) {
      *debug_output << "[9288t-low-poweridle-return step=" << std::dec << executed_steps
                    << " cycles=" << state.cycles << " source=" << source << " return=";
      format_hex32(*debug_output, state.pc);
      *debug_output << " sp=0x" << std::hex << std::setw(8) << std::setfill('0')
                    << state.sp << std::setfill(' ') << "]\n";
      debug_output->flush();
      ++low_poweridle_return_log_count;
    }
    return true;
  };
  const auto return_from_low_poweridle = [&](std::uint64_t cycle_cost) {
    auto &state = cpu.state();
    if (lowram_helper_pending && is_sdram_executable_return(bus, lowram_helper_return_pc)) {
      state.r[4] = 0u;
      lowram_helper_pending = false;
      lowram_helper_complete_logged = true;
      return apply_low_poweridle_return(lowram_helper_return_pc, lowram_helper_return_sp, cycle_cost,
                                        "lowram-pending");
    }
    const auto lr_return_pc = state.r[14] & 0x0ffffffeu;
    if (is_sdram_executable_return(bus, lr_return_pc)) {
      return apply_low_poweridle_return(lr_return_pc, state.sp, cycle_cost, "lr");
    }
    const auto scan_start = state.sp >= 0x100u ? (state.sp - 0x100u) & ~3u : 0u;
    for (std::uint32_t address = scan_start; address < state.sp + 0x400u; address += 4u) {
      const auto return_pc = bus.read32(address) & 0x0ffffffeu;
      if (return_pc >= 0x020f4900u && return_pc <= 0x020f4960u) {
        continue;
      }
      if (!is_sdram_executable_return(bus, return_pc)) {
        continue;
      }
      return apply_low_poweridle_return(return_pc, address + 4u, cycle_cost, "stack");
    }
    return false;
  };
  if (options.trace_tail != 0) {
    trace_tail.reserve(options.trace_tail);
  }
  if (const char *preview_mode = std::getenv("C33_PREVIEW_MODE")) {
    if (*preview_mode != '\0') {
      g_live_metrics.preview_mode = preview_mode;
    }
  }
  g_live_metrics.live_input_interval_steps = options.live_input.interval;
  g_live_metrics.live_status_interval_steps = options.live_status.interval;
  g_live_metrics.live_input_stdin_enabled = options.live_input_stdin;
  g_live_metrics.live_input_stdin_poll_interval_steps =
      options.live_input_stdin ? static_cast<std::uint32_t>(kLiveInputStdinPollIntervalSteps) : 0u;
  // LCDC advances at about 60 Hz (16.67 ms). A 16 ms wall gate left almost no
  // scheduler margin on Windows: a poll just before the boundary discarded
  // that hardware frame and the browser visibly fell toward 30-45 FPS under
  // input load. The frame-number check below remains the authoritative limit,
  // so a 10 ms gate cannot manufacture frames beyond the emulated LCDC rate.
  static constexpr auto kInteractiveLiveOutputMinInterval = std::chrono::milliseconds(10);
  // The browser only reads the diagnostic status at 500 ms by default.  Writing
  // the same large JavaScript object ten times per second needlessly competes
  // with the emulation and display threads, even while diagnostics are hidden.
  static constexpr auto kInteractiveLiveStatusMinInterval = std::chrono::milliseconds(500);
  static constexpr auto kInteractiveCpuTelemetryInterval = std::chrono::milliseconds(50);
  const bool live_output_wall_pacing = g_live_metrics.preview_mode == "interactive";
  g_live_metrics.live_output_wall_pacing_enabled = live_output_wall_pacing;
  g_live_metrics.live_output_min_interval_ms =
      live_output_wall_pacing ? static_cast<std::uint32_t>(kInteractiveLiveOutputMinInterval.count()) : 0u;
  auto should_write_live_dump = [&](std::size_t dump_index, const VramImageDumpRequest &dump,
                                    std::uint64_t live_frame_count,
                                    std::chrono::steady_clock::time_point live_output_now) {
    if (dump.live_interval == 0) {
      return false;
    }
    const bool frame_due = live_frame_count != 0 && live_frame_count != live_dump_last_frames[dump_index];
    const bool step_due = executed_steps >= live_dump_next_steps[dump_index];
    const bool raw_interactive_frame_only =
        live_output_wall_pacing && (dump.raw_rgb_stdout || dump.raw_2bpp_stdout);
    if (raw_interactive_frame_only) {
      if (!frame_due) {
        if (step_due) {
          live_dump_next_steps[dump_index] = executed_steps + dump.live_interval;
        }
        return false;
      }
    } else if (!frame_due && !step_due) {
      return false;
    }
    const bool wall_due =
        !live_output_wall_pacing ||
        live_dump_last_wall_writes[dump_index] == std::chrono::steady_clock::time_point::min() ||
        live_output_now - live_dump_last_wall_writes[dump_index] >= kInteractiveLiveOutputMinInterval;
    if (!wall_due) {
      ++g_live_metrics.live_output_skip_count;
      if (step_due) {
        live_dump_next_steps[dump_index] = executed_steps + dump.live_interval;
      }
      return false;
    }
    return true;
  };
  auto note_live_dump_written = [&](std::size_t dump_index, const VramImageDumpRequest &dump,
                                    std::uint64_t live_frame_count,
                                    std::chrono::steady_clock::time_point live_output_now) {
    live_dump_last_frames[dump_index] = live_frame_count;
    live_dump_next_steps[dump_index] = executed_steps + dump.live_interval;
    live_dump_last_wall_writes[dump_index] = live_output_now;
  };
  static constexpr std::size_t kLiveVs1003AudioMinChunkBytes = 512u;
  static constexpr std::size_t kLiveVs1003AudioMaxChunkBytes = 16u * 1024u;
  static constexpr auto kLiveVs1003AudioMaxDelay = std::chrono::milliseconds(30);
  auto live_vs1003_audio_first_pending = std::chrono::steady_clock::time_point::min();
  auto live_vs1003_audio_generation = bus.vs1003_audio_stream_generation();
  auto flush_live_vs1003_audio_stdout = [&](bool force, std::string &audio_error) -> bool {
    if (!options.live_vs1003_audio_stdout) {
      return true;
    }
    const auto current_generation = bus.vs1003_audio_stream_generation();
    if (current_generation != live_vs1003_audio_generation) {
      // A generation can end without leaving payload bytes behind (for
      // example, VS1003 reset/exit commands). Export a one-byte boundary so
      // browser playback can finalize the preceding stream immediately.
      const std::vector<std::uint8_t> boundary{0u};
      if (!write_vs1003_audio_stdout_chunk(current_generation, c33::vs1003::StreamKind::None,
                                           boundary, audio_error)) {
        return false;
      }
      live_vs1003_audio_generation = current_generation;
    }
    auto pending = bus.vs1003_audio_stream_bytes_pending();
    if (pending == 0) {
      live_vs1003_audio_first_pending = std::chrono::steady_clock::time_point::min();
      return true;
    }
    const auto now = std::chrono::steady_clock::now();
    if (live_vs1003_audio_first_pending == std::chrono::steady_clock::time_point::min()) {
      live_vs1003_audio_first_pending = now;
    }
    const bool chunk_due = pending >= kLiveVs1003AudioMinChunkBytes;
    const bool delay_due = now - live_vs1003_audio_first_pending >= kLiveVs1003AudioMaxDelay;
    if (!force && !chunk_due && !delay_due) {
      return true;
    }
    while ((pending = bus.vs1003_audio_stream_bytes_pending()) != 0) {
      const auto bytes = bus.take_vs1003_audio_stream_bytes(kLiveVs1003AudioMaxChunkBytes);
      if (!write_vs1003_audio_stdout_chunk(bus.vs1003_audio_stream_generation(),
                                           bus.vs1003_stream_kind(), bytes, audio_error)) {
        return false;
      }
      if (pending <= kLiveVs1003AudioMaxChunkBytes) {
        break;
      }
    }
    live_vs1003_audio_first_pending = std::chrono::steady_clock::time_point::min();
    return true;
  };
  // Keep writable NAND crash-safe without continually flushing tiny dirty
  // ranges.  A normal shutdown still forces the final pending ranges to disk.
  static constexpr auto kNandPersistenceMaxDelay = std::chrono::seconds(2);
  static constexpr std::uint64_t kNandPersistenceCheckSteps = 10000u;
  auto nand_persistence_last_flush = std::chrono::steady_clock::now();
  std::uint64_t nand_persistence_next_check = 0;
  auto flush_nand_persistence = [&](bool force, std::string &persistence_error) -> bool {
    if (!nand_backing_file.is_open() || bus.nand_dirty_ranges().empty()) {
      return true;
    }
    if (!force && executed_steps < nand_persistence_next_check) {
      return true;
    }
    nand_persistence_next_check = executed_steps + kNandPersistenceCheckSteps;
    const auto now = std::chrono::steady_clock::now();
    if (!force && now - nand_persistence_last_flush < kNandPersistenceMaxDelay) {
      return true;
    }
    if (!flush_nand_backing_file(bus, nand_backing_file, options.nand_dump_path, persistence_error)) {
      return false;
    }
    nand_persistence_last_flush = now;
    return true;
  };
  const auto live_status_output_enabled = [&]() {
    return !options.live_input_stdin ||
           live_input_stdin_queue().live_status_enabled.load(std::memory_order_acquire);
  };
  auto cpu_telemetry_last_write = std::chrono::steady_clock::time_point::min();
  std::uint64_t cpu_telemetry_sequence = 0;
  bus.set_bus_access_observation_enabled(options.observe_bus_accesses);
  force_configured_lcdc(bus, options);
  if (options.inject_9288t_firmware_gui_demo) {
    inject_9288t_firmware_gui_demo_available = install_9288t_firmware_gui_demo(bus);
    if (debug_output != nullptr) {
      *debug_output << "[9288t-firmware-gui-demo-install address=";
      format_hex32(*debug_output, k9288tFirmwareGuiDemoStub);
      *debug_output << " ok=" << (inject_9288t_firmware_gui_demo_available ? "true" : "false") << "]\n";
    }
  }
  if (!options.live_status.path.empty() && !write_live_status_js(cpu.state(), bus, executed_steps, options.live_status, error)) {
    std::cerr << error << "\n";
    return 1;
  }
  live_status_last_frame = bus.lcdc_frame_count();
  std::vector<std::vector<std::uint8_t>> memory_watch_snapshots;
  memory_watch_snapshots.reserve(options.memory_watches.size());
  for (const auto &watch : options.memory_watches) {
    memory_watch_snapshots.push_back(sample_memory_watch(bus, watch));
  }
  const auto poll_live_outputs = [&]() -> bool {
    const auto poll_now = std::chrono::steady_clock::now();
    if (live_output_wall_pacing) {
      // Wait-loop accelerators can charge thousands of non-aligned steps, and
      // firmware shims can complete a state transition without charging a CPU
      // instruction at all. Poll when either the step or wall threshold is
      // reached so neither case can freeze a real-time LCDC frame.
      if (executed_steps < live_output_next_poll_step && poll_now < live_output_next_poll_wall) {
        return true;
      }
      live_output_next_poll_step = executed_steps + kLiveOutputPollIntervalSteps;
      live_output_next_poll_wall = poll_now + std::chrono::milliseconds(1);
    }
    sync_jit_metrics();
    refresh_configured_lcdc_geometry(bus, options);
    const auto live_frame_count = bus.lcdc_frame_count();
    const auto live_output_now = poll_now;
    if (options.live_cpu_telemetry_stdout &&
        (cpu_telemetry_last_write == std::chrono::steady_clock::time_point::min() ||
         live_output_now - cpu_telemetry_last_write >= kInteractiveCpuTelemetryInterval)) {
      if (!write_cpu_telemetry_stdout(cpu.state(), bus, executed_steps,
                                      ++cpu_telemetry_sequence, error)) {
        return false;
      }
      cpu_telemetry_last_write = live_output_now;
    }
    for (std::size_t dump_index = 0; dump_index < options.vram_image_dumps.size(); ++dump_index) {
      const auto &dump = options.vram_image_dumps[dump_index];
      if (!should_write_live_dump(dump_index, dump, live_frame_count, live_output_now)) {
        continue;
      }
      if (!write_vram_image_timed(bus, dump, error)) {
        return false;
      }
      note_live_dump_written(dump_index, dump, live_frame_count, live_output_now);
    }
    if (!options.live_status.path.empty() && live_status_output_enabled()) {
      const bool frame_due = live_frame_count != 0 && live_frame_count != live_status_last_frame;
      const bool step_due = executed_steps >= live_status_next_step;
      if (frame_due || step_due) {
        const bool wall_due =
            !live_output_wall_pacing ||
            live_status_last_wall_write == std::chrono::steady_clock::time_point::min() ||
            live_output_now - live_status_last_wall_write >= kInteractiveLiveStatusMinInterval;
        if (!wall_due) {
          ++g_live_metrics.live_output_skip_count;
          live_status_last_frame = live_frame_count;
          live_status_next_step = executed_steps + options.live_status.interval;
        } else {
          if (!write_live_status_js(cpu.state(), bus, executed_steps, options.live_status, error)) {
            return false;
          }
          live_status_last_frame = live_frame_count;
          live_status_next_step = executed_steps + options.live_status.interval;
          live_status_last_wall_write = live_output_now;
        }
      }
    }
    return true;
  };
  std::map<std::uint64_t, std::uint64_t> wait_skip_log_counts;
  const auto try_enter_9288t_gdi_demo = [&]() -> bool {
    if (!options.inject_9288t_firmware_gui_demo || !inject_9288t_firmware_gui_demo_available ||
        executed_steps < 5000000u ||
        (inject_9288t_firmware_gui_demo_last_step != 0u &&
         executed_steps - inject_9288t_firmware_gui_demo_last_step < 50000000u) ||
        bus.read32(0x0253a3a0u) != 0x54434944u || bus.read32(0x0253a3a4u) != 0x57454956u) {
      return false;
    }
    auto &state = cpu.state();
    const auto return_pc = state.pc;
    clear_9288t_gdi_vram_page(bus, 0xffu);
    state.sp -= 4u;
    bus.write32(state.sp, state.pc);
    state.pc = k9288tFirmwareGuiDemoStub;
    state.ext.clear();
    state.delay.clear();
    state.halt_mode = c33::HaltMode::None;
    state.halted = false;
    inject_9288t_firmware_gui_demo_last_step = executed_steps;
    if (debug_output != nullptr) {
      *debug_output << "[9288t-firmware-gdi-demo-enter step=" << std::dec << executed_steps
                    << " cycles=" << state.cycles << " return=";
      format_hex32(*debug_output, return_pc);
      *debug_output << " stub=";
      format_hex32(*debug_output, k9288tFirmwareGuiDemoStub);
      *debug_output << "]\n";
      debug_output->flush();
    }
    return true;
  };
  while (executed_steps < options.steps && !cpu.state().faulted) {
    if (options.live_input_stdin &&
        live_input_stdin_queue().shutdown_requested.load(std::memory_order_acquire)) {
      break;
    }
    if (!flush_nand_persistence(false, error)) {
      std::cerr << error << "\n";
      return 1;
    }
    if (!flush_live_vs1003_audio_stdout(false, error)) {
      std::cerr << error << "\n";
      return 1;
    }
    // Hardware clocks keep running while firmware shims handle an operation
    // without executing a normal CPU instruction. Advance from wall time here
    // so LCDC, timers and audio cannot stall behind an unchanged step count.
    advance_realtime_peripherals_to_wall();
    // Successful wait-loop accelerators continue before the normal tail of
    // this loop. Poll here as well so consecutive skips cannot starve LCDC
    // delivery while keys are driving repaint-heavy firmware paths.
    if (live_output_wall_pacing && !poll_live_outputs()) {
      std::cerr << error << "\n";
      return 1;
    }
    const bool hsdma_nand_block62 =
        bus.nand_current_row() >= 0x00000f80u && bus.nand_current_row() < 0x00000fc0u;
    if (debug_output != nullptr && bus.hsdma_run_count() != logged_hsdma_run_count &&
        bus.last_hsdma_source() == 0x04000000u && (logged_nand_hsdma_count < 256u || hsdma_nand_block62)) {
      const auto &bytes = bus.last_hsdma_nand_bytes();
      *debug_output << "[9288t-nand-hsdma step=" << std::dec << executed_steps
                    << " count=" << bus.hsdma_run_count() << " pc=";
      format_hex32(*debug_output, bus.last_hsdma_pc());
      *debug_output << " dest=";
      format_hex32(*debug_output, bus.last_hsdma_dest());
      *debug_output << " bytes=" << std::dec << bus.last_hsdma_bytes() << " row=";
      format_hex32(*debug_output, bus.nand_current_row());
      *debug_output << " nandOffStart=";
      format_hex32(*debug_output, bus.last_hsdma_nand_offset_start());
      *debug_output << " nandOffEnd=";
      format_hex32(*debug_output, bus.last_hsdma_nand_offset_end());
      *debug_output << " effStart=";
      format_hex32(*debug_output, static_cast<std::uint32_t>(bus.last_hsdma_nand_effective_start()));
      *debug_output << " effEnd=";
      format_hex32(*debug_output, static_cast<std::uint32_t>(bus.last_hsdma_nand_effective_end()));
      *debug_output << " data=";
      for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (i != 0) {
          *debug_output << " ";
        }
        *debug_output << std::hex << std::setw(2) << std::setfill('0')
                      << static_cast<unsigned>(bytes[i]) << std::setfill(' ');
      }
      if (hsdma_nand_block62) {
        const auto &state = cpu.state();
        *debug_output << " regs=[";
        for (unsigned i = 0; i < state.r.size(); ++i) {
          if (i != 0) {
            *debug_output << ",";
          }
          format_hex32(*debug_output, state.r[i]);
        }
        *debug_output << "] sp=";
        format_hex32(*debug_output, state.sp);
        for (std::uint32_t offset = 0; offset < 0x40u; offset += 4u) {
          *debug_output << " stack" << std::dec << (offset / 4u) << "=";
          format_hex32(*debug_output, bus.read32(state.sp + offset));
        }
      }
      *debug_output << "]\n";
      debug_output->flush();
      logged_hsdma_run_count = bus.hsdma_run_count();
      if (!hsdma_nand_block62 || logged_nand_hsdma_count < 512u) {
        ++logged_nand_hsdma_count;
      }
    }
    const bool should_log_nand_direct_read =
        debug_output != nullptr && bus.nand_direct_read_serial() != logged_nand_direct_read_serial &&
        bus.nand_direct_read_preview_count() != 0 && logged_nand_direct_read_count < 256u;
    if (should_log_nand_direct_read) {
      const auto &bytes = bus.nand_direct_read_bytes();
      *debug_output << "[9288t-nand-direct-read step=" << std::dec << executed_steps
                    << " serial=" << bus.nand_direct_read_serial() << " pc=";
      format_hex32(*debug_output, cpu.state().pc);
      *debug_output << " row=";
      format_hex32(*debug_output, bus.nand_current_row());
      *debug_output << " offStart=";
      format_hex32(*debug_output, bus.nand_direct_read_offset_start());
      *debug_output << " offEnd=";
      format_hex32(*debug_output, bus.nand_direct_read_offset_end());
      *debug_output << " effStart=";
      format_hex32(*debug_output, static_cast<std::uint32_t>(bus.nand_direct_read_effective_start()));
      *debug_output << " effEnd=";
      format_hex32(*debug_output, static_cast<std::uint32_t>(bus.nand_direct_read_effective_end()));
      *debug_output << " data=";
      for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (i != 0) {
          *debug_output << " ";
        }
        *debug_output << std::hex << std::setw(2) << std::setfill('0')
                      << static_cast<unsigned>(bytes[i]) << std::setfill(' ');
      }
      *debug_output << "]\n";
      debug_output->flush();
      logged_nand_direct_read_serial = bus.nand_direct_read_serial();
      ++logged_nand_direct_read_count;
    }
    if (options.live_input_stdin &&
        (live_input_stdin_queue().pending.load(std::memory_order_acquire) ||
         executed_steps >= live_input_stdin_next_step)) {
      drain_live_input_stdin_profiled(executed_steps);
      live_input_stdin_next_step = executed_steps + kLiveInputStdinPollIntervalSteps;
      request_peripheral_interrupts(cpu, bus);
    }
    if (!options.live_input.path.empty() && executed_steps >= live_input_next_step) {
      apply_live_input_file_profiled(executed_steps);
      live_input_next_step = executed_steps + options.live_input.interval;
      request_peripheral_interrupts(cpu, bus);
    }
    if (options.emulate_loader_poweridle && debug_output != nullptr && logged_9288t_path_probe_count < 96u &&
        log_9288t_path_register_probe(*debug_output, bus, cpu.state(), executed_steps, logged_9288t_path_probes)) {
      ++logged_9288t_path_probe_count;
      debug_output->flush();
    }
    if (try_enter_9288t_gdi_demo()) {
      continue;
    }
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
      bus.set_port0_external_input(0x00u, 0x10u);
      if (key1_wake_uses_implicit_matrix_key) {
        bus.set_key_matrix(0, 0, false);
      }
      key1_wake_active = false;
    }

    if (cpu.state().halted) {
      if (!options.run_peripherals) {
        break;
      }
      std::size_t live_input_events = 0;
      if (options.live_input_stdin) {
        live_input_events = drain_live_input_stdin_profiled(executed_steps);
        request_peripheral_interrupts(cpu, bus);
      }
      if (!options.live_input.path.empty()) {
        apply_live_input_file_profiled(executed_steps);
        request_peripheral_interrupts(cpu, bus);
      }
      if (options.force_gui_timer && force_gui_timer_armed) {
        force_gui_timer(bus);
      }
      if (options.wake_key1_on_halt && !key1_wake_active &&
          (options.wake_key1_repeat || !key1_wake_ever_injected)) {
        bus.set_key_input(0x1fu, 0xfeu);
        bus.set_port0_external_input(0x10u, 0x00u);
        if (key1_wake_uses_implicit_matrix_key) {
          bus.set_key_matrix(0, 0, true);
        }
        key1_wake_active = true;
        key1_wake_ever_injected = true;
        key1_wake_release_step = executed_steps + options.wake_key1_release_steps;
      }
      if (cpu.state().halt_mode == c33::HaltMode::Sleep) {
        advance_sleep_wakeup_profiled(peripheral_cycle_accum + 65536u);
      } else {
        advance_peripherals_profiled(peripheral_cycle_accum + 65536u);
      }
      peripheral_cycle_accum = 0;
      log_memory_watch_changes(bus, options.memory_watches, memory_watch_snapshots, *debug_output, executed_steps,
                               cpu.state().pc, bus.fetch16(cpu.state().pc), "halt-peripherals", cpu.state());
      if (live_input_events != 0) {
        // Matrix applications can enter HALT after masking their key interrupt
        // channels. The physical keyboard is still a hardware wake source, so
        // let a delivered host key edge resume execution for firmware polling.
        cpu.state().ext.clear();
        cpu.state().delay.clear();
        cpu.state().halted = false;
        cpu.state().halt_mode = c33::HaltMode::None;
        continue;
      }
      if (options.emulate_loader_poweridle &&
          is_runtime_low_poweridle_recovery_pc(cpu.state().pc, pc_outside_fault_guard_armed)) {
        if (!bus.interrupt_requests().empty()) {
          request_peripheral_interrupts(cpu, bus);
          cpu.state().ext.clear();
          cpu.state().delay.clear();
          cpu.state().halted = false;
          cpu.state().halt_mode = c33::HaltMode::None;
          cpu.state().psr.set_ie(true);
          cpu.state().psr.set_il(0);
          continue;
        }
        if (is_runtime_low_poweridle_recovery_pc(cpu.state().pc, pc_outside_fault_guard_armed) &&
            return_from_low_poweridle(4u)) {
          continue;
        }
        refresh_configured_lcdc_geometry(bus, options);
        const auto live_frame_count = bus.lcdc_frame_count();
        const auto live_output_now = std::chrono::steady_clock::now();
        for (std::size_t dump_index = 0; dump_index < options.vram_image_dumps.size(); ++dump_index) {
          const auto &dump = options.vram_image_dumps[dump_index];
          if (!should_write_live_dump(dump_index, dump, live_frame_count, live_output_now)) {
            continue;
          }
          if (!write_vram_image_timed(bus, dump, error)) {
            std::cerr << error << "\n";
            return 1;
          }
          note_live_dump_written(dump_index, dump, live_frame_count, live_output_now);
        }
        if (!options.live_status.path.empty() && live_status_output_enabled()) {
          const bool wall_due =
              !live_output_wall_pacing ||
              live_status_last_wall_write == std::chrono::steady_clock::time_point::min() ||
              live_output_now - live_status_last_wall_write >= kInteractiveLiveStatusMinInterval;
          if (!wall_due) {
            ++g_live_metrics.live_output_skip_count;
          } else {
            if (!write_live_status_js(cpu.state(), bus, executed_steps, options.live_status, error)) {
              std::cerr << error << "\n";
              return 1;
            }
            live_status_last_wall_write = live_output_now;
          }
        }
        continue;
      }
      if (cpu.state().halt_mode == c33::HaltMode::Halt &&
          ((bus.read8(0x00040190u) & 0x08u) != 0 || cpu.state().pc == 0x0000005cu) &&
          bus.interrupt_requests().empty()) {
        cpu.state().halted = false;
        cpu.state().halt_mode = c33::HaltMode::None;
        continue;
      }
      const bool requested_interrupt = request_peripheral_interrupts(cpu, bus);
      if (requested_interrupt && !cpu.state().psr.ie()) {
        // Epson firmware uses HALT inside PowerIdle; let a pending wake source enter its ISR
        // even when the saved PSR has IE clear at the halt point.
        cpu.state().psr.set_ie(true);
      }
      if (requested_interrupt) {
        cpu.state().halted = false;
        cpu.state().halt_mode = c33::HaltMode::None;
        continue;
      }
      if (!requested_interrupt) {
        refresh_configured_lcdc_geometry(bus, options);
        const auto live_frame_count = bus.lcdc_frame_count();
        const auto live_output_now = std::chrono::steady_clock::now();
        for (std::size_t dump_index = 0; dump_index < options.vram_image_dumps.size(); ++dump_index) {
          const auto &dump = options.vram_image_dumps[dump_index];
          if (!should_write_live_dump(dump_index, dump, live_frame_count, live_output_now)) {
            continue;
          }
          if (!write_vram_image_timed(bus, dump, error)) {
            std::cerr << error << "\n";
            return 1;
          }
          note_live_dump_written(dump_index, dump, live_frame_count, live_output_now);
        }
        if (!options.live_status.path.empty() && live_status_output_enabled()) {
          const bool wall_due =
              !live_output_wall_pacing ||
              live_status_last_wall_write == std::chrono::steady_clock::time_point::min() ||
              live_output_now - live_status_last_wall_write >= kInteractiveLiveStatusMinInterval;
          if (!wall_due) {
            ++g_live_metrics.live_output_skip_count;
          } else {
            if (!write_live_status_js(cpu.state(), bus, executed_steps, options.live_status, error)) {
              std::cerr << error << "\n";
              return 1;
            }
            live_status_last_wall_write = live_output_now;
          }
        }
        if (should_stop_on_pc(cpu.state().pc, options.stop_pcs) ||
            should_stop_on_pc_hit(cpu.state().pc, options.stop_pc_hits, stop_pc_hit_counts) ||
            (options.has_pc_outside_range && pc_outside_armed && !pc_in_range(cpu.state().pc, options.pc_outside_range) &&
             !(options.emulate_loader_poweridle &&
               is_runtime_low_poweridle_recovery_pc(cpu.state().pc, pc_outside_fault_guard_armed))) ||
            (options.has_pc_inside_range && pc_inside_armed && pc_in_range(cpu.state().pc, options.pc_inside_range) &&
             (!options.has_pc_inside_after_hit || cpu.state().pc != options.pc_inside_after_hit))) {
          break;
        }
        continue;
      }
    } else if (options.run_peripherals && options.peripheral_quantum == 1) {
      request_peripheral_interrupts(cpu, bus);
    }

    const auto pc = cpu.state().pc;
    if ((executed_steps & 0x3ffu) == 0) {
      ++pc_sample_counts[pc];
      ++pc_sample_count;
      if ((pc_sample_count & 0x3fu) == 0) {
        update_pc_hotspots();
      }
    }
    bus.set_current_pc(pc);
    bus.set_current_sp(cpu.state().sp);
    if (!pc_outside_fault_guard_armed && pc >= 0x020f0000u &&
        pc < c33::Bus::kExternalSdramBase + bus.sdram().size()) {
      pc_outside_fault_guard_armed = true;
    }
    if (pc_outside_fault_guard_armed && !is_plausible_execute_pc(bus, pc)) {
      cpu.state().faulted = true;
      if (debug_output != nullptr) {
        log_pc_outside_fault(*debug_output, cpu.state(), bus, executed_steps, trace_tail, trace_tail_next);
      }
      if (!options.live_status.path.empty() && live_status_output_enabled()) {
        write_live_status_js(cpu.state(), bus, executed_steps, options.live_status, error);
      }
      break;
    }
    if (options.disable_power_on_music && pc >= 0x020f0000u &&
        executed_steps >= patch_9288t_fat_cluster_limit_next_step) {
      patch_9288t_fat_cluster_limit(bus, executed_steps, debug_output, &patch_9288t_fat_cluster_limit_logged);
      patch_9288t_fat_cluster_limit_next_step = executed_steps + 1000000u;
    }
    if (options.emulate_loader_poweridle && pc == 0x021367e2u && options.has_entry) {
      auto &state = cpu.state();
      const auto stacked_return = bus.read32(state.sp) & 0x0ffffffeu;
      const bool reboot_return_into_lowram_image =
          state.sp < 0x00010000u && stacked_return >= 0x021a8000u && stacked_return < 0x021aa000u;
      if (reboot_return_into_lowram_image || !is_sdram_executable_return(bus, stacked_return)) {
        const auto old_cycles = state.cycles;
        state.clear();
        state.pc = options.entry & 0x0ffffffeu;
        state.ttbr = bus.ttbr();
        state.cycles = old_cycles + 48000u;
        state.halt_mode = c33::HaltMode::None;
        state.halted = false;
        lowram_helper_pending = false;
        lowram_helper_enter_logged = false;
        lowram_helper_complete_logged = false;
        skip_9288t_poweridle_create_logged = false;
        skip_9288t_poweridle_init_logged = false;
        skip_9288t_loader_idle_logged = false;
        skip_9288t_nand_ecc_logged = false;
        skip_9288t_lcd_ready_delay_logged = false;
        patch_9288t_fat_cluster_limit_logged = false;
        patch_9288t_fat_cluster_limit_next_step = 0;
        skip_9288t_resource_parse_error_log_count = 0;
        suppress_9288t_date_prompt_count = 0;
        suppress_9288t_time_autostart_count = 0;
        skip_9288t_os_sleep_logged = false;
        force_9288t_dictview_paint_injected = false;
        resource_init_call_injected = false;
        resource_init_boot_sector_logged = false;
        resource_init_exit_logged = false;
        force_configured_lcdc(bus, options);
        if (debug_output != nullptr && !emulate_9288t_system_reboot_logged) {
          *debug_output << "[9288t-system-reboot-emulated step=" << std::dec << executed_steps
                        << " cycles=" << old_cycles << " stacked_return=";
          format_hex32(*debug_output, stacked_return);
          *debug_output << " entry=";
          format_hex32(*debug_output, state.pc);
          *debug_output << "]\n";
          debug_output->flush();
          emulate_9288t_system_reboot_logged = true;
        }
        continue;
      }
    }
    if (options.emulate_loader_poweridle && lowram_helper_complete_logged && pc == 0x020feba6u &&
        debug_output != nullptr && log_9288t_msg_paint_compare_count < 32u) {
      const auto &state = cpu.state();
      *debug_output << "[9288t-msg-paint-compare step=" << std::dec << executed_steps
                    << " count=" << log_9288t_msg_paint_compare_count
                    << " cycles=" << state.cycles << " hwnd=";
      format_hex32(*debug_output, state.r[1]);
      *debug_output << " msg=";
      format_hex32(*debug_output, state.r[2]);
      *debug_output << " psr=";
      format_hex32(*debug_output, state.psr.value());
      *debug_output << "]\n";
      debug_output->flush();
      ++log_9288t_msg_paint_compare_count;
    }
    if (options.emulate_loader_poweridle && resource_init_call_injected && debug_output != nullptr &&
        !resource_init_boot_sector_logged && pc == 0x02151a78u) {
      const auto &state = cpu.state();
      *debug_output << "[9288t-resource-init-boot-sector step=" << std::dec << executed_steps
                    << " cycles=" << state.cycles << " sp=";
      format_hex32(*debug_output, state.sp);
      log_memory_ascii_probe(*debug_output, bus, "sector", state.sp, 64);
      *debug_output << "]\n";
      debug_output->flush();
      resource_init_boot_sector_logged = true;
    }
    if (options.emulate_loader_poweridle && resource_init_call_injected && debug_output != nullptr &&
        !resource_init_exit_logged && pc == 0x02151b4au) {
      const auto &state = cpu.state();
      *debug_output << "[9288t-resource-init-exit step=" << std::dec << executed_steps
                    << " cycles=" << state.cycles << " sp=";
      format_hex32(*debug_output, state.sp);
      *debug_output << " r4=";
      format_hex32(*debug_output, state.r[4]);
      *debug_output << " state040=";
      format_hex32(*debug_output, bus.read32(0x0229e040u));
      *debug_output << " error044=";
      format_hex32(*debug_output, bus.read32(0x0229e044u));
      *debug_output << " ready014=0x" << std::hex << std::setw(2) << std::setfill('0')
                    << static_cast<unsigned>(bus.read8(0x0229e014u)) << std::setfill(' ');
      log_memory_ascii_probe(*debug_output, bus, "sector", state.sp, 64);
      *debug_output << "]\n";
      debug_output->flush();
      resource_init_exit_logged = true;
    }
    if (options.disable_power_on_music && pc == 0x02152d86u) {
      auto &state = cpu.state();
      const auto stack_ok = readable_byte_address(bus, state.sp) && readable_byte_address(bus, state.sp + 3u);
      const auto return_pc = stack_ok ? (bus.read32(state.sp) & 0x0ffffffeu) : 0u;
      const auto resource_id = static_cast<std::uint16_t>(state.r[7] & 0xffffu);
      std::uint16_t lookup_result = 0;
      if (stack_ok && is_sdram_executable_return(bus, return_pc) &&
          try_fast_9288t_resource_index_lookup(bus, resource_id, &lookup_result)) {
        state.r[4] = lookup_result;
        state.sp += 4u;
        state.pc = return_pc;
        state.ext.clear();
        state.delay.clear();
        state.halt_mode = c33::HaltMode::None;
        state.halted = false;
        state.cycles += 8u;
        ++fast_9288t_resource_lookup_count;
        if (debug_output != nullptr &&
            (fast_9288t_resource_lookup_count <= 8u ||
             (fast_9288t_resource_lookup_count & (fast_9288t_resource_lookup_count - 1u)) == 0u)) {
          *debug_output << "[9288t-resource-lookup-fast step=" << std::dec << executed_steps
                        << " count=" << fast_9288t_resource_lookup_count << " cycles=" << state.cycles
                        << " id=" << resource_id << " result=" << lookup_result << " return=";
          format_hex32(*debug_output, state.pc);
          *debug_output << "]\n";
          debug_output->flush();
        }
        continue;
      }
      if (stack_ok && is_sdram_executable_return(bus, return_pc)) {
        ++fast_9288t_resource_lookup_miss_count;
        if (debug_output != nullptr && fast_9288t_resource_lookup_miss_count <= 8u) {
          *debug_output << "[9288t-resource-lookup-fast-miss step=" << std::dec << executed_steps
                        << " count=" << fast_9288t_resource_lookup_miss_count << " id=" << resource_id
                        << " return=";
          format_hex32(*debug_output, return_pc);
          *debug_output << "]\n";
          debug_output->flush();
        }
      }
    }
    if (options.disable_power_on_music && pc == 0x02152da4u) {
      auto &state = cpu.state();
      const auto stack_ok = readable_byte_address(bus, state.sp) && readable_byte_address(bus, state.sp + 0x23u);
      const auto return_pc = stack_ok ? (bus.read32(state.sp + 0x20u) & 0x0ffffffeu) : 0u;
      const auto resource_id = static_cast<std::uint16_t>(state.r[7] & 0xffffu);
      std::uint16_t lookup_result = 0;
      if (stack_ok && is_sdram_executable_return(bus, return_pc) &&
          try_fast_9288t_resource_index_lookup(bus, resource_id, &lookup_result)) {
        for (unsigned reg = 0; reg <= 3; ++reg) {
          state.r[reg] = bus.read32(state.sp + 0x10u + (reg * 4u));
        }
        state.r[4] = lookup_result;
        state.sp += 0x24u;
        state.pc = return_pc;
        state.ext.clear();
        state.delay.clear();
        state.halt_mode = c33::HaltMode::None;
        state.halted = false;
        state.cycles += 8u;
        ++fast_9288t_resource_lookup_count;
        if (debug_output != nullptr &&
            (fast_9288t_resource_lookup_count <= 8u ||
             (fast_9288t_resource_lookup_count & (fast_9288t_resource_lookup_count - 1u)) == 0u)) {
          *debug_output << "[9288t-resource-lookup-fast step=" << std::dec << executed_steps
                        << " count=" << fast_9288t_resource_lookup_count << " cycles=" << state.cycles
                        << " id=" << resource_id << " result=" << lookup_result << " return=";
          format_hex32(*debug_output, state.pc);
          *debug_output << " frame=1]\n";
          debug_output->flush();
        }
        continue;
      }
      if (stack_ok && is_sdram_executable_return(bus, return_pc)) {
        ++fast_9288t_resource_lookup_miss_count;
        if (debug_output != nullptr && fast_9288t_resource_lookup_miss_count <= 8u) {
          *debug_output << "[9288t-resource-lookup-fast-miss step=" << std::dec << executed_steps
                        << " count=" << fast_9288t_resource_lookup_miss_count << " id=" << resource_id
                        << " return=";
          format_hex32(*debug_output, return_pc);
          *debug_output << " frame=1]\n";
          debug_output->flush();
        }
      }
    }
    if (debug_output != nullptr && pc >= 0x02152da4u && pc <= 0x02153262u &&
        executed_steps >= resource_lookup_log_next_step) {
      const auto &state = cpu.state();
      *debug_output << "[9288t-resource-lookup step=" << std::dec << executed_steps << " cycles=" << state.cycles
                    << " pc=";
      format_hex32(*debug_output, pc);
      *debug_output << " sp=";
      format_hex32(*debug_output, state.sp);
      *debug_output << " r0=";
      format_hex32(*debug_output, state.r[0]);
      *debug_output << " r1=";
      format_hex32(*debug_output, state.r[1]);
      *debug_output << " r6=";
      format_hex32(*debug_output, state.r[6]);
      *debug_output << " r7=";
      format_hex32(*debug_output, state.r[7]);
      *debug_output << " callers=";
      int caller_count = 0;
      for (std::uint32_t address = state.sp & 0x0ffffffcu; address < (state.sp + 0x300u); address += 4u) {
        const auto value = bus.read32(address) & 0x0ffffffeu;
        if (value >= 0x02000000u && value < 0x02200000u) {
          if (caller_count > 0) {
            *debug_output << ",";
          }
          format_hex32(*debug_output, value);
          ++caller_count;
          if (caller_count >= 12) {
            break;
          }
        }
      }
      *debug_output << "]\n";
      debug_output->flush();
      resource_lookup_log_next_step = executed_steps + 10000000u;
    }
    if (options.emulate_loader_poweridle &&
        is_runtime_low_poweridle_recovery_pc(pc, pc_outside_fault_guard_armed) &&
        return_from_low_poweridle(4u)) {
      continue;
    }
    if (options.emulate_loader_poweridle && pc == 0x02154ad6u) {
      auto &state = cpu.state();
      const auto return_pc = bus.read32(state.sp) & 0x0ffffffeu;
      if (is_sdram_executable_return(bus, return_pc)) {
        state.r[4] = 0u;
        state.sp += 4u;
        state.pc = return_pc;
        state.ext.clear();
        state.delay.clear();
        state.halt_mode = c33::HaltMode::None;
        state.halted = false;
        state.cycles += 8u;
        if (debug_output != nullptr && !skip_9288t_nand_ecc_logged) {
          *debug_output << "[9288t-nand-ecc-pass-through step=" << std::dec << executed_steps
                        << " cycles=" << state.cycles << " return=";
          format_hex32(*debug_output, state.pc);
          *debug_output << "]\n";
          debug_output->flush();
          skip_9288t_nand_ecc_logged = true;
        }
        continue;
      }
    }
    if ((options.emulate_loader_poweridle || options.disable_power_on_music) &&
        (pc == 0x0215405cu || pc == 0x02154498u)) {
      if (debug_output != nullptr && skip_9288t_resource_parse_error_log_count < 64u) {
        log_9288t_fat_open_failure(*debug_output, bus, cpu.state(), executed_steps, pc);
        debug_output->flush();
        ++skip_9288t_resource_parse_error_log_count;
      }
    }
    if (kEnable9288TDictionaryVoiceIndexAlias && pc == 0x0214cf62u &&
        patch_9288t_dictionary_voice_index_alias_count < 16u) {
      auto &state = cpu.state();
      const auto path = read_c_string(bus, state.r[1], 256);
      if (string_looks_like_9288t_dictionary_us_voice_index_path(path)) {
        const auto alias = aliased_9288t_dictionary_voice_index_path(path);
        if (alias != path && write_c_string(bus, state.r[1], alias)) {
          if (debug_output != nullptr) {
            *debug_output << "[9288t-dictionary-us-voice-index-aliased step=" << std::dec << executed_steps
                          << " cycles=" << state.cycles << " from=\""
                          << escape_debug_text(path) << "\" to=\"" << escape_debug_text(alias) << "\"]\n";
            debug_output->flush();
          }
          ++patch_9288t_dictionary_voice_index_alias_count;
        }
      }
    }
    if (pc == 0x0214cf62u) {
      const auto &state = cpu.state();
      last_9288t_fopen_mode = read_c_string(bus, state.r[0], 32);
      last_9288t_fopen_path = read_c_string(bus, state.r[1], 256);
      if (debug_output != nullptr && log_9288t_fopen_path_count < 256u) {
        *debug_output << "[9288t-fopen-path step=" << std::dec << executed_steps
                      << " cycles=" << state.cycles << " mode=\""
                      << escape_debug_text(last_9288t_fopen_mode) << "\" path=\""
                      << escape_debug_text(last_9288t_fopen_path) << "\" r1=";
        format_hex32(*debug_output, state.r[1]);
        *debug_output << "]\n";
        debug_output->flush();
        ++log_9288t_fopen_path_count;
      }
    }
    if (options.suppress_9288t_boot_dialogs && pc == 0x0214e3c2u) {
      auto &state = cpu.state();
      std::uint32_t path_address = 0;
      const auto path = find_9288t_program_path_argument(bus, state, &path_address);
      if (string_looks_like_9288t_time_program_path(path)) {
        state.pc = 0x0214d04au;
        bus.write32(0x0229e044u, 0u);
        if (debug_output != nullptr && suppress_9288t_time_autostart_count < 8u) {
          *debug_output << "[9288t-date-time-autostart-suppressed step=" << std::dec
                        << executed_steps << " cycles=" << state.cycles << " path_addr=";
          format_hex32(*debug_output, path_address);
          *debug_output << " path=\"" << escape_debug_text(path)
                        << "\" return=0x0214d04a]\n";
          debug_output->flush();
          ++suppress_9288t_time_autostart_count;
        }
        continue;
      }
    }
    const bool in_9288t_boot_date_handler = pc >= 0x020f7200u && pc < 0x020f73e8u;
    const bool has_9288t_date_prompt_argument =
        in_9288t_boot_date_handler &&
        (registers_contain_9288t_date_time_prompt(bus, cpu.state()) ||
         stack_contains_9288t_date_time_prompt(bus, cpu.state()));
    if (options.suppress_9288t_boot_dialogs &&
        (pc == 0x020f722eu || has_9288t_date_prompt_argument) &&
        suppress_9288t_date_prompt_count == 0u) {
      auto &state = cpu.state();
      // This branch is the one-shot boot date-change warning.  Continuing at
      // its normal post-dialog cleanup avoids the firmware's legacy reboot
      // path while leaving later application dialogs untouched.
      state.pc = 0x020f73e8u;
      ++suppress_9288t_date_prompt_count;
      if (debug_output != nullptr) {
        *debug_output << "[9288t-date-change-boot-dialog-skipped step=" << std::dec
                      << executed_steps << " cycles=" << state.cycles << "]\n";
        debug_output->flush();
      }
      continue;
    }
    if (pc == 0x0214cf62u && debug_output != nullptr &&
        log_9288t_f_search_entry_count < 4u) {
      const auto &state = cpu.state();
      *debug_output << "[9288t-fopen-entry step=" << std::dec << executed_steps
                    << " cycles=" << state.cycles << " pc=";
      format_hex32(*debug_output, pc);
      *debug_output << " mode=\"" << last_9288t_fopen_mode << "\" path=\"" << last_9288t_fopen_path << "\"";
      *debug_output << " regs=[";
      for (unsigned i = 0; i < state.r.size(); ++i) {
        if (i != 0) {
          *debug_output << ",";
        }
        format_hex32(*debug_output, state.r[i]);
      }
      *debug_output << "]";
      log_memory_ascii_probe(*debug_output, bus, "r0", state.r[0], 96);
      log_memory_ascii_probe(*debug_output, bus, "r1", state.r[1], 96);
      log_memory_ascii_probe(*debug_output, bus, "r6", state.r[6], 96);
      log_memory_ascii_probe(*debug_output, bus, "r7", state.r[7], 96);
      *debug_output << "]\n";
      debug_output->flush();
      ++log_9288t_f_search_entry_count;
    }
    if (pc == 0x0214cf62u) {
      const auto &state = cpu.state();
      const auto mode = read_c_string(bus, state.r[0], 32);
      const auto path = read_c_string(bus, state.r[1], 256);
      if (string_looks_like_9288t_data_path(path)) {
        last_9288t_data_fopen_mode = mode;
        last_9288t_data_fopen_path = path;
        if (debug_output != nullptr && log_9288t_dictionary_open_detail_count < 64u &&
            string_looks_like_9288t_dictionary_bin_path(path)) {
          log_9288t_dictionary_open_detail(*debug_output, bus, state, executed_steps, pc,
                                           "entry", mode, path);
          ++log_9288t_dictionary_open_detail_count;
        }
        if (debug_output != nullptr && log_9288t_data_fopen_count < 128u) {
          *debug_output << "[9288t-data-fopen-entry step=" << std::dec << executed_steps
                        << " cycles=" << state.cycles << " pc=";
          format_hex32(*debug_output, pc);
          *debug_output << " mode=\"" << escape_debug_text(mode) << "\" path=\""
                        << escape_debug_text(path) << "\"";
          *debug_output << " path_r1=";
          format_hex32(*debug_output, state.r[1]);
          *debug_output << "]\n";
          debug_output->flush();
          ++log_9288t_data_fopen_count;
        }
      }
    }
    if (pc == 0x0214e3c2u && debug_output != nullptr &&
        log_9288t_program_f_search_count < 8u) {
      const auto &state = cpu.state();
      std::uint32_t path_address = 0;
      const auto path = find_9288t_program_path_argument(bus, state, &path_address);
      if (!path.empty()) {
        last_9288t_program_f_search_path = path;
        last_9288t_program_f_search_sp = state.sp;
        *debug_output << "[9288t-f-search-program-entry step=" << std::dec << executed_steps
                      << " cycles=" << state.cycles << " pc=";
        format_hex32(*debug_output, pc);
        *debug_output << " sp=";
        format_hex32(*debug_output, state.sp);
        *debug_output << " path_addr=";
        format_hex32(*debug_output, path_address);
        *debug_output << " path=\"" << escape_debug_text(path) << "\" regs=[";
        for (unsigned i = 0; i < state.r.size(); ++i) {
          if (i != 0) {
            *debug_output << ",";
          }
          format_hex32(*debug_output, state.r[i]);
        }
        *debug_output << "]";
        for (std::uint32_t offset = 0; offset < 0x30u; offset += 4u) {
          const auto candidate_address = bus.read32(state.sp + offset);
          if (!readable_byte_address(bus, candidate_address)) {
            continue;
          }
          const auto candidate = read_c_string(bus, candidate_address, 120);
          *debug_output << " stack" << std::dec << offset << "=";
          format_hex32(*debug_output, candidate_address);
          *debug_output << ":\"" << escape_debug_text(candidate) << "\"";
        }
        *debug_output << "]\n";
        debug_output->flush();
        ++log_9288t_program_f_search_count;
      }
    }
    if (options.emulate_loader_poweridle && (pc == 0x0214e56au || pc == 0x0214e57au) &&
        patch_9288t_fat_root_sector.size() == 512u) {
      const auto &state = cpu.state();
      std::string current_f_search_path = last_9288t_program_f_search_path;
      const auto current_path_address = readable_byte_address(bus, state.r[3]) ? bus.read32(state.r[3] + 0x14u) : 0u;
      if (current_f_search_path.empty() && readable_byte_address(bus, current_path_address)) {
        current_f_search_path = read_c_string(bus, current_path_address, 180);
      }
      const auto local_logical_sector = bus.read32(state.sp + 22u * 4u);
      const auto root_directory_probe =
          string_looks_like_9288t_program_path(current_f_search_path) &&
          (state.r[0] == 0x300u || local_logical_sector == 0x300u);
      auto buffer = root_directory_probe
                        ? (bus.read32(state.sp + 23u * 4u) & 0x0fffffffu)
                        : 0u;
      if (buffer < 0x02000000u || buffer >= 0x04000000u || !readable_byte_address(bus, buffer) ||
          bus.read8(buffer) == patch_9288t_fat_root_sector[0]) {
        buffer = 0;
      }
      if (buffer != 0) {
        for (std::size_t i = 0; i < patch_9288t_fat_root_sector.size(); ++i) {
          bus.write8(static_cast<std::uint32_t>(buffer + i), patch_9288t_fat_root_sector[i]);
        }
        if (debug_output != nullptr && patch_9288t_root_cache_count < 32u) {
          *debug_output << "[9288t-root-cache-restore step=" << std::dec << executed_steps << " cycles="
                        << state.cycles << " pc=";
          format_hex32(*debug_output, pc);
          *debug_output << " buffer=";
          format_hex32(*debug_output, buffer);
          *debug_output << " path=\"" << escape_debug_text(current_f_search_path) << "\"]\n";
          debug_output->flush();
        }
        ++patch_9288t_root_cache_count;
      }
    }
    if ((pc == 0x0214e548u || pc == 0x0214e56au || pc == 0x0214e6d8u || pc == 0x0214e7d2u ||
         pc == 0x0214e830u || pc == 0x0214e834u || pc == 0x0214ecd0u) &&
        debug_output != nullptr && !last_9288t_program_f_search_path.empty() &&
        log_9288t_program_f_search_count < 12u) {
      const auto &state = cpu.state();
      *debug_output << "[9288t-f-search-program-stage step=" << std::dec << executed_steps
                    << " cycles=" << state.cycles << " pc=";
      format_hex32(*debug_output, pc);
      *debug_output << " sp=";
      format_hex32(*debug_output, state.sp);
      *debug_output << " r0=";
      format_hex32(*debug_output, state.r[0]);
      *debug_output << " r3=";
      format_hex32(*debug_output, state.r[3]);
      *debug_output << " r4=";
      format_hex32(*debug_output, state.r[4]);
      *debug_output << " path=\"" << escape_debug_text(last_9288t_program_f_search_path) << "\"";
      log_memory_ascii_probe(*debug_output, bus, "entry_r0", state.r[0], 32);
      log_memory_ascii_probe(*debug_output, bus, "pfile_r3", state.r[3], 80);
      for (std::uint32_t offset = 0x12u * 4u; offset <= 0x21u * 4u; offset += 4u) {
        const auto value = bus.read32(state.sp + offset);
        *debug_output << " local" << std::dec << (offset / 4u) << "=";
        format_hex32(*debug_output, value);
      }
      *debug_output << "]\n";
      debug_output->flush();
      ++log_9288t_program_f_search_count;
    }
    if ((pc == 0x0214ed00u || pc == 0x0214ed02u) &&
        debug_output != nullptr && !last_9288t_program_f_search_path.empty() &&
        log_9288t_program_f_search_count < 16u) {
      const auto &state = cpu.state();
      *debug_output << "[9288t-f-search-program-exit step=" << std::dec << executed_steps
                    << " cycles=" << state.cycles << " pc=";
      format_hex32(*debug_output, pc);
      *debug_output << " sp=";
      format_hex32(*debug_output, state.sp);
      *debug_output << " entry_sp=";
      format_hex32(*debug_output, last_9288t_program_f_search_sp);
      *debug_output << " result_r4=";
      format_hex32(*debug_output, state.r[4]);
      *debug_output << " errno=";
      format_hex32(*debug_output, bus.read32(0x0229e044u));
      *debug_output << " path=\"" << escape_debug_text(last_9288t_program_f_search_path) << "\" regs=[";
      for (unsigned i = 0; i < state.r.size(); ++i) {
        if (i != 0) {
          *debug_output << ",";
        }
        format_hex32(*debug_output, state.r[i]);
      }
      *debug_output << "]";
      for (std::uint32_t offset = 0x12u * 4u; offset <= 0x21u * 4u; offset += 4u) {
        const auto value = bus.read32(state.sp + offset);
        *debug_output << " local" << std::dec << (offset / 4u) << "=";
        format_hex32(*debug_output, value);
      }
      *debug_output << "]\n";
      debug_output->flush();
      ++log_9288t_program_f_search_count;
      if (pc == 0x0214ed02u) {
        last_9288t_program_f_search_path.clear();
      }
    }
    if ((pc == 0x0214d068u || pc == 0x0214d088u || pc == 0x0214d0a8u || pc == 0x0214d0bau) &&
        debug_output != nullptr && log_9288t_fopen_branch_count < 128u) {
      const auto &state = cpu.state();
      *debug_output << "[9288t-fopen-branch step=" << std::dec << executed_steps
                    << " cycles=" << state.cycles << " pc=";
      format_hex32(*debug_output, pc);
      *debug_output << " mode=\"" << last_9288t_fopen_mode << "\" path=\"" << last_9288t_fopen_path << "\"";
      *debug_output << " result_r4=";
      format_hex32(*debug_output, state.r[4]);
      *debug_output << " handle_r0=";
      format_hex32(*debug_output, state.r[0]);
      *debug_output << " mode_flags_r2=";
      format_hex32(*debug_output, state.r[2]);
      *debug_output << " path_r1=";
      format_hex32(*debug_output, state.r[1]);
      *debug_output << " errno=";
      format_hex32(*debug_output, bus.read32(0x0229e044u));
      log_memory_ascii_probe(*debug_output, bus, "path", state.r[1], 96);
      *debug_output << "]\n";
      debug_output->flush();
      ++log_9288t_fopen_branch_count;
      if (pc == 0x0214d0a8u) {
        ++log_9288t_f_search_return_count;
      }
    }
    if (pc == 0x0214d0a8u && !last_9288t_data_fopen_path.empty()) {
      auto &state = cpu.state();
      const auto data_write_open = string_looks_like_9288t_file_write_mode(last_9288t_data_fopen_mode) &&
                                   string_looks_like_9288t_config_data_path(last_9288t_data_fopen_path);
      if (data_write_open && state.r[4] == 0xffffffffu && patch_9288t_data_write_open_count < 32u) {
        state.r[4] = 0u;
        state.pc = 0x0214d0bau;
        state.ext.clear();
        state.delay.clear();
        state.halt_mode = c33::HaltMode::None;
        state.halted = false;
        state.cycles += 8u;
        if (debug_output != nullptr) {
          *debug_output << "[9288t-data-create-result-forced step=" << std::dec << executed_steps
                        << " cycles=" << state.cycles << " pc=0x0214d0a8 mode=\""
                        << escape_debug_text(last_9288t_data_fopen_mode) << "\" path=\""
                        << escape_debug_text(last_9288t_data_fopen_path) << "\"]\n";
          debug_output->flush();
        }
        last_9288t_data_fopen_path.clear();
        last_9288t_data_fopen_mode.clear();
        ++patch_9288t_data_write_open_count;
        continue;
      }
    }
    if (pc == 0x0214d088u && !last_9288t_data_fopen_path.empty()) {
      auto &state = cpu.state();
      const auto data_empty_file_open = string_looks_like_9288t_file_read_mode(last_9288t_data_fopen_mode) &&
                                        string_looks_like_9288t_config_data_path(last_9288t_data_fopen_path);
      if (data_empty_file_open && patch_9288t_data_read_open_count < 32u) {
        state.r[4] = 0u;
        state.pc = 0x0214d0bau;
        state.ext.clear();
        state.delay.clear();
        state.halt_mode = c33::HaltMode::None;
        state.halted = false;
        state.cycles += 8u;
        bus.write32(0x0229e044u, 0u);
        if (debug_output != nullptr) {
          *debug_output << "[9288t-data-empty-read-open-forced step=" << std::dec << executed_steps
                        << " cycles=" << state.cycles << " pc=0x0214d088 mode=\""
                        << escape_debug_text(last_9288t_data_fopen_mode) << "\" path=\""
                        << escape_debug_text(last_9288t_data_fopen_path) << "\"]\n";
          debug_output->flush();
        }
        last_9288t_data_fopen_path.clear();
        last_9288t_data_fopen_mode.clear();
        ++patch_9288t_data_read_open_count;
        continue;
      }
    }
    if (kEnable9288TDictionaryOpenResultPatches && pc == 0x0214d068u) {
      auto &state = cpu.state();
      if (readable_byte_address(bus, state.r[1])) {
        const auto result_path = read_c_string(bus, state.r[1], 256);
        if (string_looks_like_9288t_dictionary_us_voice_index_path(result_path) &&
            state.r[4] == 0xffffffffu) {
          const auto handle = state.r[0];
          state.r[4] = 0u;
          bus.write32(0x0229e044u, 0u);
          if (debug_output != nullptr && patch_9288t_dictionary_voice_index_result_count < 64u) {
            *debug_output << "[9288t-dictionary-us-voice-index-result-forced step=" << std::dec
                          << executed_steps << " cycles=" << state.cycles
                          << " pc=0x0214d068 path=\"" << escape_debug_text(result_path)
                          << "\" handle=";
            format_hex32(*debug_output, handle);
            *debug_output << "]\n";
            debug_output->flush();
            ++patch_9288t_dictionary_voice_index_result_count;
          }
        }
      }
    }
    if (kEnable9288TDictionaryOpenResultPatches && pc == 0x0214d068u &&
        !last_9288t_data_fopen_path.empty()) {
      auto &state = cpu.state();
      auto effective_data_fopen_path = last_9288t_data_fopen_path;
      if (readable_byte_address(bus, state.r[1])) {
        const auto result_path = read_c_string(bus, state.r[1], 256);
        if (string_looks_like_9288t_data_path(result_path)) {
          effective_data_fopen_path = result_path;
        }
      }
      const auto dictionary_data_open =
          string_looks_like_9288t_dictionary_bin_path(effective_data_fopen_path);
      const auto existing_dictionary_data_open =
          string_looks_like_existing_9288t_dictionary_data_path(effective_data_fopen_path);
      const auto dictionary_us_voice_index_open =
          string_looks_like_9288t_dictionary_us_voice_index_path(effective_data_fopen_path);
      const auto handle = state.r[0];
      if (dictionary_us_voice_index_open && state.r[4] == 0xffffffffu) {
        state.r[4] = 0u;
        bus.write32(0x0229e044u, 0u);
        if (debug_output != nullptr && patch_9288t_dictionary_voice_index_result_count < 64u) {
          *debug_output << "[9288t-dictionary-us-voice-index-result-forced step=" << std::dec << executed_steps
                        << " cycles=" << state.cycles << " pc=0x0214d068 path=\""
                        << escape_debug_text(effective_data_fopen_path) << "\" handle=";
          format_hex32(*debug_output, handle);
          *debug_output << "]\n";
          debug_output->flush();
          ++patch_9288t_dictionary_voice_index_result_count;
        }
      }
      if (dictionary_data_open && existing_dictionary_data_open && state.r[4] == 0x020cu &&
          handle >= c33::Bus::kExternalSdramBase &&
          handle < c33::Bus::kExternalSdramBase + bus.sdram().size()) {
        state.r[4] = handle;
        bus.write32(0x0229e044u, 0u);
        if (debug_output != nullptr && patch_9288t_dictionary_data_open_count < 64u) {
          *debug_output << "[9288t-dictionary-data-open-result-forced step=" << std::dec << executed_steps
                        << " cycles=" << state.cycles << " pc=0x0214d068 mode=\""
                        << escape_debug_text(last_9288t_data_fopen_mode) << "\" path=\""
                        << escape_debug_text(effective_data_fopen_path) << "\" from=0x0000020c handle=";
          format_hex32(*debug_output, handle);
          *debug_output << "]\n";
          debug_output->flush();
          ++patch_9288t_dictionary_data_open_count;
        }
      }
    }
    if ((pc == 0x0214d068u || pc == 0x0214d088u || pc == 0x0214d0a8u || pc == 0x0214d0bau) &&
        debug_output != nullptr && log_9288t_data_fopen_count < 256u &&
        !last_9288t_data_fopen_path.empty()) {
      auto &state = cpu.state();
      if (log_9288t_dictionary_open_detail_count < 64u &&
          string_looks_like_9288t_dictionary_bin_path(last_9288t_data_fopen_path)) {
        log_9288t_dictionary_open_detail(*debug_output, bus, state, executed_steps, pc,
                                         "result", last_9288t_data_fopen_mode,
                                         last_9288t_data_fopen_path);
        ++log_9288t_dictionary_open_detail_count;
      }
      *debug_output << "[9288t-data-fopen-result step=" << std::dec << executed_steps
                    << " cycles=" << state.cycles << " pc=";
      format_hex32(*debug_output, pc);
      *debug_output << " mode=\"" << escape_debug_text(last_9288t_data_fopen_mode)
                    << "\" path=\"" << escape_debug_text(last_9288t_data_fopen_path) << "\"";
      *debug_output << " result_r4=";
      format_hex32(*debug_output, state.r[4]);
      *debug_output << " handle_r0=";
      format_hex32(*debug_output, state.r[0]);
      *debug_output << " errno=";
      format_hex32(*debug_output, bus.read32(0x0229e044u));
      log_memory_ascii_probe(*debug_output, bus, "path", state.r[1], 96);
      *debug_output << "]\n";
      debug_output->flush();
      ++log_9288t_data_fopen_count;
      if (pc == 0x0214d068u || pc == 0x0214d088u || pc == 0x0214d0a8u || pc == 0x0214d0bau) {
        last_9288t_data_fopen_path.clear();
        last_9288t_data_fopen_mode.clear();
      }
    }
    if ((pc == 0x0214d068u || pc == 0x0214d088u || pc == 0x0214d0a8u || pc == 0x0214d0bau) &&
        !last_9288t_data_fopen_path.empty()) {
      last_9288t_data_fopen_path.clear();
      last_9288t_data_fopen_mode.clear();
    }
    if (options.emulate_loader_poweridle && pc == 0x021524f4u) {
      auto &state = cpu.state();
      const auto return_pc = bus.read32(state.sp) & 0x0ffffffeu;
      if (is_sdram_executable_return(bus, return_pc)) {
        auto fold_ascii = [](std::uint32_t value) {
          auto ch = static_cast<std::uint8_t>(value & 0xffu);
          if (ch >= static_cast<std::uint8_t>('a') && ch <= static_cast<std::uint8_t>('z')) {
            ch = static_cast<std::uint8_t>(ch - ('a' - 'A'));
          }
          return ch;
        };
        const auto lhs = fold_ascii(state.r[6]);
        const auto rhs = fold_ascii(state.r[7]);
        const auto raw_lhs = static_cast<std::uint8_t>(state.r[6] & 0xffu);
        const auto raw_rhs = static_cast<std::uint8_t>(state.r[7] & 0xffu);
        state.r[4] = lhs == rhs ? 1u : 0u;
        state.sp += 4u;
        state.pc = return_pc;
        state.ext.clear();
        state.delay.clear();
        state.halt_mode = c33::HaltMode::None;
        state.halted = false;
        state.cycles += 8u;
        if (debug_output != nullptr && log_9288t_icmpchar_patch_count < 4u &&
            (raw_lhs != lhs || raw_rhs != rhs || lhs == rhs)) {
          *debug_output << "[9288t-icmpchar-patched step=" << std::dec << executed_steps
                        << " cycles=" << state.cycles << " lhs=0x" << std::hex << std::setw(2)
                        << std::setfill('0') << static_cast<unsigned>(raw_lhs) << " rhs=0x" << std::setw(2)
                        << static_cast<unsigned>(raw_rhs) << " folded_lhs=0x" << std::setw(2)
                        << static_cast<unsigned>(lhs) << " folded_rhs=0x" << std::setw(2)
                        << static_cast<unsigned>(rhs) << std::setfill(' ') << " result=" << std::dec
                        << state.r[4] << " return=";
          format_hex32(*debug_output, state.pc);
          *debug_output << "]\n";
          debug_output->flush();
          ++log_9288t_icmpchar_patch_count;
        }
        continue;
      }
    }
    if (options.emulate_loader_poweridle && pc == 0x0214ef98u) {
      auto &state = cpu.state();
      const auto dir_entry = state.r[9];
      const auto dest_address = bus.read32(state.sp + 4u);
      if (readable_byte_address(bus, dir_entry) && readable_byte_address(bus, dest_address)) {
        const auto first = bus.read8(dir_entry);
        const auto attr = bus.read8(dir_entry + 11u);
        if (first != 0x00u && first != 0xe5u && first != static_cast<std::uint8_t>('.') &&
            (attr & 0x0fu) != 0x0fu) {
          const auto matched_next = match_fat83_path_component(bus, dir_entry, dest_address);
          if (matched_next != 0u) {
            const auto return_pc = bus.read32(state.sp) & 0x0ffffffeu;
            state.r[4] = matched_next;
            state.sp += 4u;
            state.pc = return_pc;
            state.ext.clear();
            state.delay.clear();
            state.halt_mode = c33::HaltMode::None;
            state.halted = false;
            state.cycles += 8u;
            const auto dest_text = read_c_string(bus, dest_address, 160);
            const auto is_program_path = string_looks_like_9288t_program_path(dest_text);
            if (debug_output != nullptr &&
                (log_9288t_name_check_patch_count < 8u ||
                 (is_program_path && log_9288t_program_name_check_count < 16u))) {
              *debug_output << "[9288t-name-check-fat83-patched step=" << std::dec << executed_steps
                            << " cycles=" << state.cycles << " entry=";
              format_hex32(*debug_output, dir_entry);
              log_memory_ascii_probe(*debug_output, bus, "entry", dir_entry, 32);
              *debug_output << " dest=";
              format_hex32(*debug_output, dest_address);
              log_memory_ascii_probe(*debug_output, bus, "dest", dest_address, 96);
              *debug_output << " next=";
              format_hex32(*debug_output, matched_next);
              *debug_output << " return=";
              format_hex32(*debug_output, state.pc);
              *debug_output << "]\n";
              debug_output->flush();
              ++log_9288t_name_check_patch_count;
              if (is_program_path) {
                ++log_9288t_program_name_check_count;
              }
            }
            continue;
          }
        }
      }
    }
    if (options.emulate_loader_poweridle && pc == 0x0214ef98u && debug_output != nullptr) {
      const auto &state = cpu.state();
      std::string path;
      std::uint32_t path_address = 0;
      const auto dest_argument = bus.read32(state.sp + 4u);
      if (readable_byte_address(bus, dest_argument)) {
        const auto candidate = read_c_string(bus, dest_argument, 160);
        if (string_looks_like_9288t_program_path(candidate)) {
          path = candidate;
          path_address = dest_argument;
        }
      }
      for (unsigned reg = 0; reg < state.r.size(); ++reg) {
        if (!path.empty()) {
          break;
        }
        if (!readable_byte_address(bus, state.r[reg])) {
          continue;
        }
        const auto candidate = read_c_string(bus, state.r[reg], 160);
        if (string_looks_like_9288t_program_path(candidate)) {
          path = candidate;
          path_address = state.r[reg];
          break;
        }
      }
      if (path.empty()) {
        for (std::uint32_t offset = 0; offset < 0x60u; offset += 4u) {
          const auto candidate_address = bus.read32(state.sp + offset);
          if (!readable_byte_address(bus, candidate_address)) {
            continue;
          }
          const auto candidate = read_c_string(bus, candidate_address, 160);
          if (string_looks_like_9288t_program_path(candidate)) {
            path = candidate;
            path_address = candidate_address;
            break;
          }
        }
      }
      const bool is_program_check = string_looks_like_9288t_program_path(path);
      if ((is_program_check && log_9288t_program_name_check_count < 16u) ||
          log_9288t_name_check_count < 4u) {
        last_9288t_name_check_path = path;
        last_9288t_name_check_source = state.r[9];
        *debug_output << "[9288t-name-check-entry step=" << std::dec << executed_steps
                      << " cycles=" << state.cycles << " pc=";
        format_hex32(*debug_output, pc);
        *debug_output << " drive_r6=";
        format_hex32(*debug_output, state.r[6]);
        *debug_output << " is_root_r7=";
        format_hex32(*debug_output, state.r[7]);
        *debug_output << " lfninfo_r8=";
        format_hex32(*debug_output, state.r[8]);
        *debug_output << " entry_r9=";
        format_hex32(*debug_output, state.r[9]);
        *debug_output << " dest_arg=";
        format_hex32(*debug_output, dest_argument);
        *debug_output << " path_addr=";
        format_hex32(*debug_output, path_address);
        *debug_output << " path=\"" << escape_debug_text(path) << "\"";
        *debug_output << " regs=[";
        for (unsigned i = 0; i < state.r.size(); ++i) {
          if (i != 0) {
            *debug_output << ",";
          }
          format_hex32(*debug_output, state.r[i]);
        }
        *debug_output << "]";
        for (std::uint32_t offset = 0; offset < 0x30u; offset += 4u) {
          const auto candidate_address = bus.read32(state.sp + offset);
          if (!readable_byte_address(bus, candidate_address)) {
            continue;
          }
          const auto candidate = read_c_string(bus, candidate_address, 160);
          *debug_output << " stack" << std::dec << offset << "=";
          format_hex32(*debug_output, candidate_address);
          *debug_output << ":\"" << escape_debug_text(candidate) << "\"";
        }
        log_memory_ascii_probe(*debug_output, bus, "lfninfo", state.r[8], 32);
        log_memory_ascii_probe(*debug_output, bus, "entry", state.r[9], 32);
        log_memory_ascii_probe(*debug_output, bus, "r10", state.r[10], 96);
        log_memory_ascii_probe(*debug_output, bus, "r11", state.r[11], 96);
        *debug_output << "]\n";
        debug_output->flush();
        ++log_9288t_name_check_count;
        if (is_program_check) {
          ++log_9288t_program_name_check_count;
        }
      }
    }
    if (options.emulate_loader_poweridle && (pc == 0x0214e834u || pc == 0x0214eb9eu) &&
        debug_output != nullptr && !last_9288t_name_check_path.empty() && log_9288t_name_check_count < 8u) {
      const auto &state = cpu.state();
      *debug_output << "[9288t-name-check-return step=" << std::dec << executed_steps
                    << " cycles=" << state.cycles << " pc=";
      format_hex32(*debug_output, pc);
      *debug_output << " result_r4=";
      format_hex32(*debug_output, state.r[4]);
      *debug_output << " last_entry=";
      format_hex32(*debug_output, last_9288t_name_check_source);
      *debug_output << " path=\"" << escape_debug_text(last_9288t_name_check_path) << "\"";
      if (state.r[4] != 0u) {
        log_memory_ascii_probe(*debug_output, bus, "next", state.r[4], 80);
      }
      *debug_output << "]\n";
      debug_output->flush();
      ++log_9288t_name_check_count;
      last_9288t_name_check_path.clear();
    }
    if (pc == 0x020f5feeu && debug_output != nullptr &&
        log_9288t_desktop_app_check_count < 16u) {
      auto &state = cpu.state();
      *debug_output << "[9288t-desktop-app-check-result step=" << std::dec << executed_steps
                    << " cycles=" << state.cycles << " pc=";
      format_hex32(*debug_output, pc);
      *debug_output << " result_r0=";
      format_hex32(*debug_output, state.r[0]);
      *debug_output << " path_r6=";
      format_hex32(*debug_output, state.r[6]);
      log_memory_ascii_probe(*debug_output, bus, "path", state.r[6], 96);
      *debug_output << " arg_r7=";
      format_hex32(*debug_output, state.r[7]);
      log_memory_ascii_probe(*debug_output, bus, "arg", state.r[7], 64);
      *debug_output << "]\n";
      debug_output->flush();
      ++log_9288t_desktop_app_check_count;
    }
    if (pc == 0x020f6028u && debug_output != nullptr &&
        log_9288t_desktop_open_entry_count < 16u) {
      const auto &state = cpu.state();
      *debug_output << "[9288t-desktop-open-entry step=" << std::dec << executed_steps
                    << " cycles=" << state.cycles << " pc=";
      format_hex32(*debug_output, pc);
      *debug_output << " path_r6=";
      format_hex32(*debug_output, state.r[6]);
      log_memory_ascii_probe(*debug_output, bus, "path", state.r[6], 96);
      *debug_output << " mode_r7=";
      format_hex32(*debug_output, state.r[7]);
      log_memory_ascii_probe(*debug_output, bus, "mode", state.r[7], 16);
      *debug_output << "]\n";
      debug_output->flush();
      ++log_9288t_desktop_open_entry_count;
    }
    if (pc == 0x020f602eu && debug_output != nullptr &&
        log_9288t_desktop_open_result_count < 16u) {
      const auto &state = cpu.state();
      *debug_output << "[9288t-desktop-open-result step=" << std::dec << executed_steps
                    << " cycles=" << state.cycles << " pc=";
      format_hex32(*debug_output, pc);
      *debug_output << " result_r0=";
      format_hex32(*debug_output, state.r[0]);
      *debug_output << " path_r6=";
      format_hex32(*debug_output, state.r[6]);
      *debug_output << " errno=";
      format_hex32(*debug_output, bus.read32(0x0229e044u));
      log_memory_ascii_probe(*debug_output, bus, "path", state.r[6], 96);
      *debug_output << "]\n";
      debug_output->flush();
      ++log_9288t_desktop_open_result_count;
    }
    if (options.emulate_loader_poweridle && pc == 0x0211f942u && !lowram_helper_pending) {
      auto &state = cpu.state();
      const auto return_pc = bus.read32(state.sp) & 0x0ffffffeu;
      if (is_sdram_executable_return(bus, return_pc)) {
        lowram_helper_pending = true;
        lowram_helper_return_pc = return_pc;
        lowram_helper_return_sp = state.sp + 4u;
        if (debug_output != nullptr && !lowram_helper_enter_logged) {
          *debug_output << "[9288t-lowram-helper-enter step=" << std::dec << executed_steps
                        << " cycles=" << state.cycles << " return=";
          format_hex32(*debug_output, lowram_helper_return_pc);
          *debug_output << " sp=0x" << std::hex << std::setw(8) << std::setfill('0')
                        << lowram_helper_return_sp << std::setfill(' ') << "]\n";
          debug_output->flush();
          lowram_helper_enter_logged = true;
        }
      }
    }
    if (options.emulate_loader_poweridle && lowram_helper_pending &&
        (pc == 0x000019dcu || pc == 0x000019deu || pc == 0x000030f4u || pc == 0x00000200u ||
         pc == 0x0000045au)) {
      auto &state = cpu.state();
      state.r[4] = 0u;
      state.sp = lowram_helper_return_sp;
      state.pc = lowram_helper_return_pc;
      state.ext.clear();
      state.delay.clear();
      state.halt_mode = c33::HaltMode::None;
      state.halted = false;
      state.cycles += 8u;
      lowram_helper_pending = false;
      if (debug_output != nullptr && !lowram_helper_complete_logged) {
        *debug_output << "[9288t-lowram-helper-complete step=" << std::dec << executed_steps
                      << " cycles=" << state.cycles << " from=";
        format_hex32(*debug_output, pc);
        *debug_output << " return=";
        format_hex32(*debug_output, state.pc);
        *debug_output << " sp=0x" << std::hex << std::setw(8) << std::setfill('0')
                      << state.sp << std::setfill(' ') << "]\n";
        debug_output->flush();
        lowram_helper_complete_logged = true;
      }
      continue;
    }
    if (options.emulate_loader_poweridle && (pc == 0x0213a170u || pc == 0x0213a172u) &&
        (bus.read32(cpu.state().sp + 4u) & 0x0ffffffeu) == 0x02139f2eu) {
      auto &state = cpu.state();
      state.r[0] = 0x000186a0u;
      state.r[4] = 1u;
      state.pc = 0x0213a182u;
      state.ext.clear();
      state.delay.clear();
      state.halt_mode = c33::HaltMode::None;
      state.halted = false;
      state.cycles += 0x186a0u;
      if (debug_output != nullptr && !skip_9288t_lcd_ready_delay_logged) {
        *debug_output << "[wait-skip kind=9288t-lcd-ready-delay step=" << std::dec << executed_steps
                      << " cycles=" << state.cycles << " from=";
        format_hex32(*debug_output, pc);
        *debug_output << " return=0x02139f2e]\n";
        debug_output->flush();
        skip_9288t_lcd_ready_delay_logged = true;
      }
      continue;
    }
    if (options.emulate_loader_poweridle && !resource_init_call_injected &&
        pc == 0x02151440u && bus.read32(0x0229e040u) == 0u) {
      auto &state = cpu.state();
      if (state.sp >= 4u) {
        state.sp -= 4u;
        bus.write32(state.sp, pc);
        state.pc = 0x02151a52u;
        state.ext.clear();
        state.delay.clear();
        state.halt_mode = c33::HaltMode::None;
        state.halted = false;
        state.cycles += 8u;
        resource_init_call_injected = true;
        if (debug_output != nullptr) {
          *debug_output << "[9288t-resource-init-call-injected step=" << std::dec << executed_steps
                        << " cycles=" << state.cycles << " target=0x02151a52 return=0x02151440 sp=0x"
                        << std::hex << std::setw(8) << std::setfill('0') << state.sp << std::setfill(' ')
                        << "]\n";
          debug_output->flush();
        }
        continue;
      }
    }
    if (false && options.emulate_loader_poweridle && pc == 0x021772fcu && cpu.state().r[6] <= 10u) {
      auto &state = cpu.state();
      const auto return_pc = bus.read32(state.sp) & 0x0ffffffeu;
      if (is_sdram_executable_return(bus, return_pc)) {
        const auto ticks = std::max<std::uint32_t>(1u, state.r[6]);
        state.r[0] = 0u;
        state.sp += 4u;
        state.pc = return_pc;
        state.ext.clear();
        state.delay.clear();
        state.halt_mode = c33::HaltMode::None;
        state.halted = false;
        state.cycles += static_cast<std::uint64_t>(ticks) * 48000u;
        if (options.run_peripherals) {
          advance_peripherals_profiled(static_cast<std::uint64_t>(ticks) * 48000u);
          request_peripheral_interrupts(cpu, bus);
        }
        if (debug_output != nullptr && !skip_9288t_os_sleep_logged) {
          *debug_output << "[wait-skip kind=9288t-os-sleep step=" << std::dec << executed_steps
                        << " cycles=" << state.cycles << " ticks=" << ticks << " return=";
          format_hex32(*debug_output, state.pc);
          *debug_output << "]\n";
          debug_output->flush();
          skip_9288t_os_sleep_logged = true;
        }
        continue;
      }
    }
    if (false && options.emulate_loader_poweridle && pc == 0x0211f942u) {
      auto &state = cpu.state();
      const auto return_pc = bus.read32(state.sp) & 0x0ffffffeu;
      if (is_sdram_executable_return(bus, return_pc)) {
        state.sp += 4u;
        state.pc = return_pc;
        state.ext.clear();
        state.delay.clear();
        state.halt_mode = c33::HaltMode::None;
        state.halted = false;
        state.cycles += 8u;
        if (debug_output != nullptr && executed_steps >= lowpower_wrapper_return_log_next_step) {
          *debug_output << "[loader-service 9288t-lowpower-wrapper-return step=" << std::dec << executed_steps
                        << " cycles=" << state.cycles << " return=";
          format_hex32(*debug_output, state.pc);
          *debug_output << "]\n";
          lowpower_wrapper_return_log_next_step = executed_steps + 10000000u;
        }
        continue;
      }
    }
    if (options.emulate_loader_poweridle &&
        (pc == 0x020f4932u || pc == 0x020f494cu || pc == 0x020f494eu)) {
      auto &state = cpu.state();
      const auto return_pc = bus.read32(state.sp) & 0x0ffffffeu;
      if (is_sdram_executable_return(bus, return_pc)) {
        state.sp += 4u;
        state.pc = return_pc;
        state.ext.clear();
        state.delay.clear();
        state.halt_mode = c33::HaltMode::None;
        state.halted = false;
        state.cycles += 4u;
        if (debug_output != nullptr && !force_9288t_poweridle_return_logged) {
          *debug_output << "[9288t-poweridle-return step=" << std::dec << executed_steps
                        << " cycles=" << state.cycles << " return=";
          format_hex32(*debug_output, state.pc);
          *debug_output << "]\n";
          force_9288t_poweridle_return_logged = true;
        }
        continue;
      }
      state.pc = 0x021776d0u;
      state.ext.clear();
      state.delay.clear();
      state.halt_mode = c33::HaltMode::None;
      state.halted = false;
      state.psr.set_ie(true);
      state.psr.set_il(0);
      state.cycles += 48000u;
      if (options.run_peripherals) {
        advance_peripherals_profiled(48000u);
        peripheral_cycle_accum = 0;
        request_peripheral_interrupts(cpu, bus);
      }
      if (debug_output != nullptr && !skip_9288t_poweridle_task_logged) {
        *debug_output << "[9288t-poweridle-task-yield step=" << std::dec << executed_steps
                      << " cycles=" << state.cycles << " entry=";
        format_hex32(*debug_output, pc);
        *debug_output << " sp=";
        format_hex32(*debug_output, state.sp);
        *debug_output << " scheduler=0x021776d0]\n";
        debug_output->flush();
        skip_9288t_poweridle_task_logged = true;
      }
      continue;
    }
    if (options.emulate_loader_poweridle &&
        (pc == 0x02178ba6u || pc == 0x02178baeu || pc == 0x02178bb0u) &&
        !readable_byte_address(bus, cpu.state().r[0])) {
      auto &state = cpu.state();
      const auto bad_pointer = state.r[0];
      state.r[2] = 0u;
      state.r[4] = 0u;
      state.pc = 0x02178bb4u;
      state.ext.clear();
      state.delay.clear();
      state.halt_mode = c33::HaltMode::None;
      state.halted = false;
      state.cycles += 8u;
      if (debug_output != nullptr && !skip_9288t_invalid_string_scan_logged) {
        *debug_output << "[9288t-invalid-string-scan-skipped step=" << std::dec << executed_steps
                      << " cycles=" << state.cycles << " pc=";
        format_hex32(*debug_output, pc);
        *debug_output << " pointer=";
        format_hex32(*debug_output, bad_pointer);
        *debug_output << " resume=0x02178bb4]\n";
        debug_output->flush();
        skip_9288t_invalid_string_scan_logged = true;
      }
      continue;
    }
    if (options.emulate_loader_poweridle && executed_steps >= 100000u && pc >= 0x00002600u && pc < 0x00004000u) {
      auto &state = cpu.state();
      if (pc >= 0x0000266cu && pc <= 0x000027ffu) {
        const std::uint32_t scan_start = state.sp >= 0x40u ? (state.sp - 0x40u) & ~3u : 0u;
        bool returned_from_draw_helper = false;
        for (std::uint32_t address = scan_start; address < state.sp + 0x100u; address += 4u) {
          const auto stacked_return = bus.read32(address) & 0x0ffffffeu;
          if (stacked_return == 0x021367e0u) {
            state.sp = address + 4u;
            state.pc = 0x021367e2u;
            state.ext.clear();
            state.delay.clear();
            state.halt_mode = c33::HaltMode::None;
            state.halted = false;
            state.cycles += 8u;
            if (debug_output != nullptr && (executed_steps & 0xfffffu) == 0) {
              *debug_output << "[loader-service 9288t-draw-helper-return step=" << std::dec << executed_steps
                            << " cycles=" << state.cycles << " return=0x021367e2 sp=0x" << std::hex << std::setw(8)
                            << std::setfill('0') << state.sp << std::setfill(' ') << "]\n";
            }
            returned_from_draw_helper = true;
            break;
          }
        }
        if (returned_from_draw_helper) {
          continue;
        }
      }
      const auto return_pc = state.alr & 0x0ffffffeu;
      if (is_sdram_executable_return(bus, return_pc)) {
        if (debug_output != nullptr && (executed_steps & 0xfffffu) == 0) {
          *debug_output << "[loader-service low-helper-return step=" << std::dec << executed_steps << " pc=0x"
                        << std::hex << std::setw(8) << std::setfill('0') << pc << " return=0x"
                        << std::setw(8) << return_pc << std::setfill(' ') << "]\n";
        }
        state.pc = return_pc;
        state.ext.clear();
        state.delay.clear();
        state.halt_mode = c33::HaltMode::None;
        state.halted = false;
        state.cycles += 8u;
        continue;
      }
    }
    if (pc == 0x02120c78u) {
      force_gui_timer_armed = true;
    }
    if (false && options.emulate_loader_poweridle && pc == 0x020f496cu) {
      auto &state = cpu.state();
      state.r[4] = 0u;
      state.pc = 0x020f4740u;
      state.ext.clear();
      state.delay.clear();
      state.halt_mode = c33::HaltMode::None;
      state.halted = false;
      state.cycles += 8u;
      if (debug_output != nullptr && !skip_9288t_poweridle_init_logged) {
        *debug_output << "[9288t-poweridle-init-skipped step=" << std::dec << executed_steps
                      << " cycles=" << state.cycles << " return=";
        format_hex32(*debug_output, state.pc);
        *debug_output << "]\n";
        debug_output->flush();
        skip_9288t_poweridle_init_logged = true;
      }
      continue;
    }
    if (false && options.emulate_loader_poweridle && pc == 0x020f485eu) {
      auto &state = cpu.state();
      state.pc = 0x020f4746u;
      state.ext.clear();
      state.delay.clear();
      state.halt_mode = c33::HaltMode::None;
      state.halted = false;
      state.cycles += 4u;
      if (debug_output != nullptr && !skip_9288t_loader_idle_logged) {
        *debug_output << "[9288t-loader-idle-skipped step=" << std::dec << executed_steps
                      << " cycles=" << state.cycles << " return=";
        format_hex32(*debug_output, state.pc);
        *debug_output << "]\n";
        debug_output->flush();
        skip_9288t_loader_idle_logged = true;
      }
      continue;
    }
    if (false && options.emulate_loader_poweridle && pc == 0x02175402u &&
        is_9288t_poweridle_pc(cpu.state().r[7])) {
      auto &state = cpu.state();
      const auto entry = state.r[7] & 0x0ffffffeu;
      state.r[4] = 0u;
      state.pc = 0x02175462u;
      state.ext.clear();
      state.delay.clear();
      state.halt_mode = c33::HaltMode::None;
      state.halted = false;
      state.cycles += 8u;
      if (debug_output != nullptr && !skip_9288t_poweridle_create_logged) {
        *debug_output << "[9288t-poweridle-create-skipped step=" << std::dec << executed_steps
                      << " cycles=" << state.cycles << " entry=";
        format_hex32(*debug_output, entry);
        *debug_output << " ret=";
        format_hex32(*debug_output, state.pc);
        *debug_output << "]\n";
        debug_output->flush();
        skip_9288t_poweridle_create_logged = true;
      }
      continue;
    }
    if (options.emulate_loader_poweridle && pc == 0x021776d0u) {
      if (!force_9288t_dictview_paint_injected &&
          lowram_helper_complete_logged &&
          bus.read32(0x0229e040u) == 1u &&
          bus.read32(0x0253a050u) != 0u &&
          bus.read32(0x0253a3a0u) == 0x54434944u && bus.read32(0x0253a3a4u) == 0x57454956u) {
        auto &state = cpu.state();
        const auto hwnd = bus.read32(0x0253a050u);
        const auto wndproc = bus.read32(hwnd + 0x74u) & 0x0ffffffeu;
        state.sp -= 4u;
        bus.write32(state.sp, state.pc);
        state.r[1] = hwnd;
        state.r[2] = 0x000000b1u;
        state.r[3] = 0u;
        state.r[4] = 0u;
        state.r[6] = hwnd;
        state.r[7] = 0x000000b1u;
        state.r[8] = 0u;
        state.r[9] = 0u;
        state.pc = wndproc;
        state.ext.clear();
        state.delay.clear();
        state.halt_mode = c33::HaltMode::None;
        state.halted = false;
        force_9288t_dictview_paint_injected = true;
        if (debug_output != nullptr) {
          *debug_output << "[9288t-dictview-paint-injected step=" << std::dec << executed_steps
                        << " cycles=" << state.cycles << " hwnd=";
          format_hex32(*debug_output, hwnd);
          *debug_output << " wndproc=";
          format_hex32(*debug_output, wndproc);
          *debug_output << " message=0x00b1 via=direct-wndproc]\n";
          debug_output->flush();
        }
        continue;
      }
      static constexpr std::uint64_t kIdleSchedulerBoostCycles = 48000u;
      if (debug_output != nullptr && !scheduler_empty_diag_logged && bus.read32(0x022ac880u) == 0u) {
        *debug_output << "[9288t-scheduler-empty step=" << std::dec << executed_steps
                      << " cycles=" << cpu.state().cycles << " pc=";
        format_hex32(*debug_output, pc);
        *debug_output << " flags=0x" << std::hex << std::setw(2) << std::setfill('0')
                      << static_cast<unsigned>(bus.read8(0x022ac88au)) << std::setfill(' ')
                      << " tick=";
        format_hex32(*debug_output, bus.read32(0x022ac890u));
        *debug_output << " current=";
        format_hex32(*debug_output, bus.read32(0x022ac880u));
        *debug_output << " delay_head_next=";
        const auto delay_head = bus.read32(0x022ac898u);
        format_hex32(*debug_output, delay_head);
        *debug_output << " delay_head_prev=";
        format_hex32(*debug_output, bus.read32(0x022ac89cu));
        *debug_output << " ready_heads=[";
        for (std::uint32_t i = 0; i < 8u; ++i) {
          if (i != 0) {
            *debug_output << ",";
          }
          const auto head = 0x022ac8a0u + i * 8u;
          format_hex32(*debug_output, bus.read32(head));
          *debug_output << "/";
          format_hex32(*debug_output, bus.read32(head + 4u));
        }
        *debug_output << "]";
        if (delay_head >= 0x02200000u && delay_head < c33::Bus::kExternalSdramBase + bus.sdram().size()) {
          *debug_output << " delay0={next=";
          format_hex32(*debug_output, bus.read32(delay_head));
          *debug_output << ",prev=";
          format_hex32(*debug_output, bus.read32(delay_head + 4u));
          *debug_output << ",sp=";
          format_hex32(*debug_output, bus.read32(delay_head + 0x10u));
          *debug_output << ",wake=";
          format_hex32(*debug_output, bus.read32(delay_head + 0x34u));
          *debug_output << ",tick=0x" << std::hex << std::setw(4) << std::setfill('0')
                        << bus.read16(delay_head + 0x38u) << std::setfill(' ')
                        << ",state=0x" << std::setw(2) << std::setfill('0')
                        << static_cast<unsigned>(bus.read8(delay_head + 0x3fu)) << std::setfill(' ')
                        << ",flags=0x" << std::setw(4) << std::setfill('0')
                        << bus.read16(delay_head + 0x40u) << std::setfill(' ')
                        << ",psr=";
          format_hex32(*debug_output, bus.read32(delay_head + 0x44u));
          *debug_output << "}";
        }
        *debug_output << "]\n";
        debug_output->flush();
        scheduler_empty_diag_logged = true;
      }
      cpu.state().cycles += kIdleSchedulerBoostCycles;
      ++g_live_metrics.idle_boost_count;
      g_live_metrics.idle_boost_cycles += kIdleSchedulerBoostCycles;
      cpu.state().psr.set_ie(true);
      cpu.state().psr.set_il(0);
      if (options.run_peripherals) {
        advance_peripherals_profiled(kIdleSchedulerBoostCycles);
        peripheral_cycle_accum = 0;
        request_peripheral_interrupts(cpu, bus);
      }
      if (debug_output != nullptr && (executed_steps & 0xfffffu) == 0) {
        *debug_output << "[9288t-idle-scheduler-boost step=" << std::dec << executed_steps
                      << " cycles=" << cpu.state().cycles << " pc=";
        format_hex32(*debug_output, pc);
        *debug_output << "]\n";
      }
    }
    if (options.inject_9288t_vram_demo && !inject_9288t_vram_demo_done &&
        executed_steps >= 5000000u &&
        (bus.vram_write_bytes() >= 9600u ||
         (bus.read32(0x0253a3a0u) == 0x54434944u && bus.read32(0x0253a3a4u) == 0x57454956u))) {
      inject_9288t_vram_demo(bus);
      inject_9288t_vram_demo_done = true;
      if (debug_output != nullptr) {
        *debug_output << "[9288t-vram-demo-injected step=" << std::dec << executed_steps
                      << " cycles=" << cpu.state().cycles << " pc=";
        format_hex32(*debug_output, pc);
        *debug_output << " writeBytes=" << bus.vram_write_bytes()
                      << " nonFfWriteBytes=" << bus.vram_non_ff_write_bytes() << "]\n";
      }
    }
    if (options.inject_9288t_firmware_gui_demo && inject_9288t_firmware_gui_demo_available &&
        executed_steps >= 5000000u &&
        (inject_9288t_firmware_gui_demo_last_step == 0u ||
         executed_steps - inject_9288t_firmware_gui_demo_last_step >= 50000000u) &&
        bus.read32(0x0253a3a0u) == 0x54434944u && bus.read32(0x0253a3a4u) == 0x57454956u) {
      try_enter_9288t_gdi_demo();
      continue;
    }
    if ((options.force_gui_timer || options.force_gui_paint) && executed_steps >= 15000000u &&
        executed_steps - force_gui_paint_last_step >= 500000u) {
      if (options.force_gui_timer) {
        force_gui_timer(bus);
      }
      if (options.force_gui_paint) {
        force_gui_paint(bus);
      }
      force_gui_paint_last_step = executed_steps;
    }
    if (false && options.force_gui_paint && options.force_9288t_tp_calibration_ok &&
        !force_9288t_dictview_paint_injected && executed_steps >= 25000000u &&
        pc >= 0x02120900u && pc <= 0x021209b8u &&
        bus.read32(0x0253a3a0u) == 0x54434944u && bus.read32(0x0253a3a4u) == 0x57454956u) {
      auto &state = cpu.state();
      state.sp -= 4u;
      bus.write32(state.sp, state.pc);
      state.r[6] = 0x0253a3a0u;
      state.r[7] = 0x00000010u;
      state.r[8] = 0u;
      state.r[9] = 0u;
      state.pc = 0x02162478u;
      state.ext.clear();
      state.delay.clear();
      force_9288t_dictview_paint_injected = true;
      if (debug_output != nullptr) {
        *debug_output << "[9288t-dictview-paint-injected step=" << std::dec << executed_steps
                      << " cycles=" << state.cycles << " object=0x0253a3a0 message=0x10]\n";
      }
      continue;
    }
    const bool idle_boost_requested =
        live_output_wall_pacing || options.force_gui_timer || options.force_gui_paint;
    const bool rtos_ready_for_idle_boost =
        idle_boost_requested &&
        (bus.read32(0x000a3f30u) != 0 || bus.read32(0x000a3f44u) != 0);
    const bool preview_idle_boost =
        live_output_wall_pacing && !live_input_state.key_latch.active && !live_input_state.key6_latch.active &&
        rtos_ready_for_idle_boost;
    const bool poweridle_ready_for_idle_boost =
        is_9288t_poweridle_pc(pc) && bus.read8(0x0229e03cu) == 1u;
    if ((preview_idle_boost || options.force_gui_timer || options.force_gui_paint) &&
        (is_9288t_idle_scheduler_pc(pc) || is_9288t_poweridle_pc(pc)) &&
        cpu.state().cycles >= 20000000u &&
        (rtos_ready_for_idle_boost || poweridle_ready_for_idle_boost)) {
      static constexpr std::uint64_t kIdleBoostCycles = 48000u;
      cpu.state().cycles += kIdleBoostCycles;
      ++g_live_metrics.idle_boost_count;
      g_live_metrics.idle_boost_cycles += kIdleBoostCycles;
      if (poweridle_ready_for_idle_boost) {
        cpu.state().psr.set_ie(true);
        cpu.state().psr.set_il(0);
      }
      if (options.run_peripherals) {
        advance_peripherals_profiled(kIdleBoostCycles);
        request_peripheral_interrupts(cpu, bus);
      }
      if (options.force_gui_timer) {
        force_gui_timer(bus);
      }
      if (options.force_gui_paint) {
        force_gui_paint(bus);
      }
      if (debug_output != nullptr && (executed_steps & 0xfffffu) == 0) {
        *debug_output << "[9288t-idle-boost step=" << std::dec << executed_steps
                      << " cycles=" << cpu.state().cycles << " pc=";
        format_hex32(*debug_output, pc);
        *debug_output << "]\n";
      }
    }
    if (false && options.force_9288t_tp_calibration_ok && pc >= 0x02152dc8u && pc <= 0x02152dcau &&
        bus.read8(0x0229e03cu) != 1u) {
      bus.write8(0x0229e03cu, 1u);
      if (debug_output != nullptr && !force_9288t_resource_ready_logged) {
        *debug_output << "[9288t-resource-ready-forced step=" << std::dec << executed_steps
                      << " cycles=" << cpu.state().cycles << " pc=";
        format_hex32(*debug_output, pc);
        *debug_output << " address=0x0229e03c]\n";
        force_9288t_resource_ready_logged = true;
      }
    }
    if (options.force_dt2_tp_calibration_ok && pc == 0x02008cc8u) {
      cpu.state().r[4] = 1u;
    }
    if (options.force_d300_tp_calibration_ok && pc == 0x02019554u) {
      seed_d300_tp_calibration(bus);
      auto &state = cpu.state();
      state.r[4] = 1u;
      state.pc = state.alr & 0x0ffffffeu;
      state.ext.clear();
      state.delay.clear();
      continue;
    }
    if (options.force_9288t_tp_calibration_ok && pc == 0x02019554u) {
      seed_9288t_tp_calibration(bus);
      auto &state = cpu.state();
      state.r[4] = 1u;
      state.pc = state.alr & 0x0ffffffeu;
      state.ext.clear();
      state.delay.clear();
      continue;
    }
    if (options.has_pc_outside_after_hit && pc == options.pc_outside_after_hit) {
      pc_outside_armed = true;
    }
    if (options.has_pc_inside_after_hit && pc == options.pc_inside_after_hit) {
      pc_inside_armed = true;
    }
    if (should_stop_on_pc(pc, options.stop_pcs) ||
        should_stop_on_pc_hit(pc, options.stop_pc_hits, stop_pc_hit_counts)) {
      break;
    }
    if (options.has_pc_outside_range && pc_outside_armed && !pc_in_range(pc, options.pc_outside_range) &&
        !(options.emulate_loader_poweridle &&
          is_runtime_low_poweridle_recovery_pc(pc, pc_outside_fault_guard_armed))) {
      break;
    }
    if (options.has_pc_inside_range && pc_inside_armed && pc_in_range(pc, options.pc_inside_range) &&
        (!options.has_pc_inside_after_hit || pc != options.pc_inside_after_hit)) {
      break;
    }
    log_d300_gui_probe(cpu.state(), bus, *debug_output, executed_steps);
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
    const bool wait_skip_realtime_ready =
        !options.run_peripherals || !peripheral_realtime_enabled ||
        peripheral_cycle_accum == 0;
    if (options.skip_wait_loops && wait_skip_realtime_ready && !options.trace && !options.coverage) {
      const auto cycles_before = cpu.state().cycles;
      LcdBitbangSkipResult lcd_bitbang_skip;
      if (wait_skip_kind_enabled(options, WaitSkipKind::kLcdBitbang) &&
          try_skip_9288t_lcd_bitbang_command(cpu, bus, lcd_bitbang_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, WaitSkipKind::kLcdBitbangIndex,
                                                  lcd_bitbang_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 18u, lcd_bitbang_skip.pc)) {
          log_lcd_bitbang_skip(*debug_output, executed_steps, cpu.state(), lcd_bitbang_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          advance_accumulated_peripherals();
        }
        continue;
      }
      WordCopySkipResult copy_skip;
      if (wait_skip_kind_enabled(options, WaitSkipKind::kWordCopy) &&
          try_skip_word_copy_loop(cpu, bus, copy_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, WaitSkipKind::kWordCopyIndex, copy_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 6u, copy_skip.pc)) {
          log_word_copy_skip(*debug_output, executed_steps, cpu.state(), copy_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          advance_accumulated_peripherals();
        }
        continue;
      }
      ByteFillSkipResult byte_fill_skip;
      if (wait_skip_kind_enabled(options, WaitSkipKind::kByteFill) &&
          try_skip_byte_fill_loop(cpu, bus, byte_fill_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, WaitSkipKind::kByteFillIndex,
                                                  byte_fill_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 13u, byte_fill_skip.pc)) {
          log_byte_fill_skip(*debug_output, executed_steps, cpu.state(), byte_fill_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          advance_accumulated_peripherals();
        }
        continue;
      }
      HalfwordFillSkipResult halfword_fill_skip;
      if (wait_skip_kind_enabled(options, WaitSkipKind::kHalfwordFill) &&
          try_skip_9288t_halfword_fill_loop(cpu, bus, halfword_fill_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, WaitSkipKind::kHalfwordFillIndex,
                                                  halfword_fill_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 15u, halfword_fill_skip.pc)) {
          log_halfword_fill_skip(*debug_output, executed_steps, cpu.state(), halfword_fill_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          advance_accumulated_peripherals();
        }
        continue;
      }
      HalfwordTableCopySkipResult halfword_table_copy_skip;
      if (wait_skip_kind_enabled(options, WaitSkipKind::kHalfwordTableCopy) &&
          try_skip_9288t_halfword_table_copy_loop(cpu, bus, halfword_table_copy_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, WaitSkipKind::kHalfwordTableCopyIndex,
                                                  halfword_table_copy_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 16u, halfword_table_copy_skip.pc)) {
          log_halfword_table_copy_skip(*debug_output, executed_steps, cpu.state(), halfword_table_copy_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          advance_accumulated_peripherals();
        }
        continue;
      }
      Div1LoopSkipResult div1_loop_skip;
      if (wait_skip_kind_enabled(options, WaitSkipKind::kDiv1) &&
          try_skip_9288t_div1_loop(cpu, bus, div1_loop_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, WaitSkipKind::kDiv1Index, div1_loop_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 17u, div1_loop_skip.pc)) {
          log_div1_loop_skip(*debug_output, executed_steps, cpu.state(), div1_loop_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          advance_accumulated_peripherals();
        }
        continue;
      }
      RegisterIncrementSkipResult odd_word_table_scan_skip;
      if (wait_skip_kind_enabled(options, WaitSkipKind::kOddWordTableScan) &&
          try_skip_9288t_odd_word_table_scan_loop(cpu, bus, odd_word_table_scan_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, WaitSkipKind::kOddWordTableScanIndex,
                                                  odd_word_table_scan_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 18u, odd_word_table_scan_skip.pc)) {
          log_register_increment_wait_skip(*debug_output, executed_steps, cpu.state(), odd_word_table_scan_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          advance_accumulated_peripherals();
        }
        continue;
      }
      ByteCopySkipResult byte_copy_skip;
      if (wait_skip_kind_enabled(options, WaitSkipKind::kFixedSourceByteCopy) &&
          try_skip_fixed_source_byte_copy_loop(cpu, bus, byte_copy_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, WaitSkipKind::kFixedSourceByteCopyIndex,
                                                  byte_copy_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 14u, byte_copy_skip.pc)) {
          log_byte_copy_skip(*debug_output, executed_steps, cpu.state(), byte_copy_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          advance_accumulated_peripherals();
        }
        continue;
      }
      if (wait_skip_kind_enabled(options, WaitSkipKind::kByteCopy) &&
          try_skip_byte_copy_loop(cpu, bus, byte_copy_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, WaitSkipKind::kByteCopyIndex, byte_copy_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 9u, byte_copy_skip.pc)) {
          log_byte_copy_skip(*debug_output, executed_steps, cpu.state(), byte_copy_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          advance_accumulated_peripherals();
        }
        continue;
      }
      if (wait_skip_kind_enabled(options, WaitSkipKind::kFramedPortByteCopy) &&
          try_skip_framed_port_byte_copy_loop(cpu, bus, byte_copy_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, WaitSkipKind::kFramedPortByteCopyIndex,
                                                  byte_copy_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 10u, byte_copy_skip.pc)) {
          log_byte_copy_skip(*debug_output, executed_steps, cpu.state(), byte_copy_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          advance_accumulated_peripherals();
        }
        continue;
      }
      PollWaitSkipResult skip;
      if (wait_skip_kind_enabled(options, WaitSkipKind::kPoll) &&
          try_skip_poll_wait_loop(cpu, bus, skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, WaitSkipKind::kPollIndex, skip.instructions);
        log_poll_wait_skip(*debug_output, executed_steps, cpu.state(), skip);
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          advance_accumulated_peripherals();
        }
        continue;
      }
      MemoryCountdownSkipResult countdown_skip;
      if (wait_skip_kind_enabled(options, WaitSkipKind::kMemoryCountdown) &&
          try_skip_memory_countdown_loop(cpu, bus, countdown_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, WaitSkipKind::kMemoryCountdownIndex,
                                                  countdown_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 1u, countdown_skip.pc)) {
          log_memory_countdown_wait_skip(*debug_output, executed_steps, cpu.state(), countdown_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          advance_accumulated_peripherals();
        }
        continue;
      }
      if (wait_skip_kind_enabled(options, WaitSkipKind::kDelayedMemoryCountdown) &&
          try_skip_delayed_memory_countdown_loop(cpu, bus, countdown_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, WaitSkipKind::kDelayedMemoryCountdownIndex,
                                                  countdown_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 12u, countdown_skip.pc)) {
          log_memory_countdown_wait_skip(*debug_output, executed_steps, cpu.state(), countdown_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          advance_accumulated_peripherals();
        }
        continue;
      }
      MemoryIncrementSkipResult increment_memory_skip;
      if (wait_skip_kind_enabled(options, WaitSkipKind::kMemoryIncrement) &&
          try_skip_memory_increment_loop(cpu, bus, increment_memory_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, WaitSkipKind::kMemoryIncrementIndex,
                                                  increment_memory_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 7u, increment_memory_skip.pc)) {
          log_memory_increment_wait_skip(*debug_output, executed_steps, cpu.state(), increment_memory_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          advance_accumulated_peripherals();
        }
        continue;
      }
      RegisterIncrementSkipResult increment_skip;
      if (wait_skip_kind_enabled(options, WaitSkipKind::kRegisterIncrement) &&
          try_skip_register_increment_loop(cpu, bus, increment_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, WaitSkipKind::kRegisterIncrementIndex,
                                                  increment_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 2u, increment_skip.pc)) {
          log_register_increment_wait_skip(*debug_output, executed_steps, cpu.state(), increment_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          advance_accumulated_peripherals();
        }
        continue;
      }
      RegisterDecrementDelaySkipResult decrement_skip;
      if (wait_skip_kind_enabled(options, WaitSkipKind::kKeyboardInterruptDelay) &&
          try_skip_keyboard_interrupt_delay_loop(cpu, bus, decrement_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, WaitSkipKind::kKeyboardInterruptDelayIndex,
                                                  decrement_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 11u, decrement_skip.pc)) {
          log_register_decrement_delay_skip(*debug_output, executed_steps, cpu.state(), decrement_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          advance_accumulated_peripherals();
        }
        continue;
      }
      if (wait_skip_kind_enabled(options, WaitSkipKind::kRegisterDecrementDelay) &&
          try_skip_register_decrement_delay_loop(cpu, bus, decrement_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, WaitSkipKind::kRegisterDecrementDelayIndex,
                                                  decrement_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 8u, decrement_skip.pc)) {
          log_register_decrement_delay_skip(*debug_output, executed_steps, cpu.state(), decrement_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          advance_accumulated_peripherals();
        }
        continue;
      }
      DelayLoopSkipResult delay_skip;
      if (wait_skip_kind_enabled(options, WaitSkipKind::kNestedDelay) &&
          try_skip_nested_delay_function(cpu, bus, delay_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, WaitSkipKind::kNestedDelayIndex, delay_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 4u, delay_skip.pc)) {
          log_delay_wait_skip(*debug_output, executed_steps, cpu.state(), delay_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          advance_accumulated_peripherals();
        }
        continue;
      }
      if (wait_skip_kind_enabled(options, WaitSkipKind::kFastDelay) &&
          try_fast_forward_delay_loop(cpu, bus, 0x100000u, &delay_skip)) {
        if (options.trace_tail != 0) {
          record_trace_tail(trace_tail, trace_tail_next, options.trace_tail, pc, bus.fetch16(pc));
        }
        executed_steps += charged_wait_skip_steps(options, WaitSkipKind::kFastDelayIndex, delay_skip.instructions);
        if (should_log_wait_skip(wait_skip_log_counts, 3u, delay_skip.pc)) {
          log_delay_wait_skip(*debug_output, executed_steps, cpu.state(), delay_skip);
        }
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          advance_accumulated_peripherals();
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
        executed_steps += charged_wait_skip_steps(options, WaitSkipKind::kFastDelayIndex, skip.instructions);
        if (options.run_peripherals) {
          const auto cycles_after = cpu.state().cycles;
          peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
          advance_accumulated_peripherals();
        }
        if (!drain_uart_log(bus, uart_log, uart_log_channel, uart_log_line_start, options.uart_log_pc,
                            cpu.state().pc)) {
          std::cerr << "failed to write UART log: " << options.uart_log_path << "\n";
          return 1;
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
    if (options.disable_power_on_music && pc == 0x020fb406u && cpu.state().r[4] == 0x02198f7cu) {
      cpu.state().r[0] = 0;
    }
    const auto unknown_before = unknown_total();
    const auto cycles_before = cpu.state().cycles;
    bus.set_current_pc(pc);
    bus.set_current_sp(cpu.state().sp);
    // High-resolution clock queries are surprisingly expensive on Windows.
    // Sampling one instruction in 1024 preserves a useful diagnostic profile
    // without putting two clock reads in the hottest interpreter path.
    static constexpr std::uint64_t kCpuProfileSampleMask = 0x3ffu;
    const bool sample_cpu_step = (executed_steps & kCpuProfileSampleMask) == 0u;
    const auto cpu_step_start = sample_cpu_step ? std::chrono::steady_clock::now()
                                                : std::chrono::steady_clock::time_point{};
    const bool jit_block_runtime_enabled =
        options.jit && !options.trace && options.trace_tail == 0u && !options.coverage &&
        options.memory_watches.empty() && options.stop_pcs.empty() && options.stop_pc_hits.empty() &&
        options.stop_register_values.empty() && options.printf_hook_pcs.empty() &&
        !options.stop_on_unknown_access && !options.has_pc_outside_range && !options.has_pc_inside_range;
    std::uint32_t logical_steps = 0;
    const bool jit_block_probe_due = (executed_steps & 0x3fu) == 0u;
    if (jit_block_runtime_enabled && !preview_jit_block_stop_before(nullptr, pc) &&
        (jit_block_probe_due || cpu.jit_may_have_compiled_block(pc))) {
      logical_steps = cpu.run_jit_block(32u, nullptr, preview_jit_block_stop_before);
    }
    c33::StepResult result;
    if (logical_steps != 0u) {
      result = {true, pc, bus.fetch16(pc), {}};
    } else {
      result = cpu.step();
      logical_steps = 1u;
    }
    if (sample_cpu_step) {
      record_profile_duration(elapsed_us(cpu_step_start), g_live_metrics.cpu_step_count,
                              g_live_metrics.total_cpu_step_us,
                              g_live_metrics.last_cpu_step_us,
                              g_live_metrics.max_cpu_step_us);
    }
    executed_steps += logical_steps;
    if (!drain_uart_log(bus, uart_log, uart_log_channel, uart_log_line_start, options.uart_log_pc, result.pc)) {
      std::cerr << "failed to write UART log: " << options.uart_log_path << "\n";
      return 1;
    }
    if (options.run_peripherals && result.ok) {
      const auto cycles_after = cpu.state().cycles;
      peripheral_cycle_accum += cycles_after >= cycles_before ? cycles_after - cycles_before : 0;
      advance_accumulated_peripherals();
    }
    log_memory_watch_changes(bus, options.memory_watches, memory_watch_snapshots, *debug_output, executed_steps,
                             result.pc, result.opcode, "step", cpu.state());
    if (options.coverage) {
      record_coverage(coverage, result.opcode);
    }
    if (!result.ok) {
      std::cerr << result.diagnostic << "\n";
      force_configured_lcdc(bus, options);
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
    bool stop_on_register_value = false;
    for (const auto &request : options.stop_register_values) {
      if (request.reg == 0xffu) {
        for (const auto value : cpu.state().r) {
          if (value == request.value) {
            stop_on_register_value = true;
            break;
          }
        }
      } else if (cpu.state().r[request.reg] == request.value) {
        stop_on_register_value = true;
      }
      if (stop_on_register_value) {
        break;
      }
    }
    if (stop_on_register_value) {
      break;
    }

    // Diagnostic mode preserves per-step output polling; interactive mode was
    // already polled at the loop head so accelerated branches share the same
    // path as ordinary CPU execution.
    if (!live_output_wall_pacing && !poll_live_outputs()) {
      std::cerr << error << "\n";
      return 1;
    }
  }

  force_configured_lcdc(bus, options);
  if (!flush_nand_persistence(true, error)) {
    std::cerr << error << "\n";
    return 1;
  }
  if (!flush_live_vs1003_audio_stdout(true, error)) {
    std::cerr << error << "\n";
    return 1;
  }
  for (const auto &dump : options.vram_image_dumps) {
    if (!write_vram_image_timed(bus, dump, error)) {
      std::cerr << error << "\n";
      return 1;
    }
  }
  if (!options.live_status.path.empty() && !write_live_status_js(cpu.state(), bus, executed_steps, options.live_status, error)) {
    std::cerr << error << "\n";
    return 1;
  }
  for (const auto &dump : options.binary_memory_dumps) {
    if (!write_binary_memory_dump(bus, dump, error)) {
      std::cerr << error << "\n";
      return 1;
    }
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
