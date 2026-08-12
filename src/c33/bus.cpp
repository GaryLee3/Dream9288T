#include "c33/bus.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <utility>

namespace c33 {

namespace {

constexpr std::uint32_t kPort2Data = 0x000402d9u;
constexpr std::uint32_t kPort2Ext = 0x000402dau;
constexpr std::uint32_t kAreaAccess = 0x00048131u;
constexpr std::uint32_t kPenPortData = 0x00300020u;
constexpr std::uint32_t kP51Data = 0x00300022u;
constexpr std::uint32_t kP34P35Function = 0x00300047u;
constexpr std::uint32_t kP51Function = 0x0030004au;
constexpr std::uint32_t kPeripheralRegsBase = 0x00040000u;
constexpr std::uint32_t kBusControlRegsBase = 0x00048100u;
constexpr std::uint32_t kExtendedIoRegsBase = 0x00300000u;
constexpr std::uint32_t kClockTimerRunStop = 0x00040151u;
constexpr std::uint32_t kClockTimerInterruptControl = 0x00040152u;
constexpr std::uint32_t kClockTimerDivider = 0x00040153u;
constexpr std::uint32_t kClockTimerSecond = 0x00040154u;
constexpr std::uint32_t kClockTimerMinute = 0x00040155u;
constexpr std::uint32_t k9288tMp3DurationInitPc = 0x0214471au;
constexpr std::uint32_t kClockTimerHour = 0x00040156u;
constexpr std::uint32_t kClockTimerDayLow = 0x00040157u;
constexpr std::uint32_t kClockTimerDayHigh = 0x00040158u;
constexpr std::uint32_t kClockTimerCompareMinute = 0x00040159u;
constexpr std::uint32_t kClockTimerCompareHour = 0x0004015au;
constexpr std::uint32_t kClockTimerCompareDay = 0x0004015bu;
constexpr std::uint32_t kClockTimerRegisterEnd = kClockTimerCompareDay;
constexpr std::uint64_t kClockTimerInputCycles = 48000000u / 256u;
constexpr std::uint32_t kClockTimerFactorFlag = 0x00040287u;
constexpr std::uint8_t kClockTimerFactorMask = 0x02u;
// MMIO writes into the SPI transmit register are instantaneous in the CPU
// model, but a byte still takes time to cross the serial wire on hardware.
// Charge that transfer interval to the decoder so a firmware SDI burst cannot
// unrealistically fill the 2 KiB VS1003 FIFO before DREQ can react.
constexpr std::uint64_t kVs1003SdiWireByteClocks = 1152u;
constexpr std::uint32_t k9288tLowStringCopyPcA = 0x000005e6u;
constexpr std::uint32_t k9288tLowStringCopyPcB = 0x000007cau;
// The low-RAM conversion helper stores its final NUL through a separate
// epilogue instruction.  Treat it as part of the same bounded copy; otherwise
// a long dictionary entry can preserve every payload byte yet still clear the
// high byte of the caller's saved SDRAM return address.
constexpr std::uint32_t k9288tLowStringCopyTerminatorPc = 0x0000087cu;
constexpr std::uint32_t k9288tDictionaryStackCopySafeBytes = 0x000000b0u;
constexpr std::uint32_t k9288tDictionaryStackCopyGuardBytes = 0x00000200u;
constexpr std::uint32_t kAdResultLow = 0x00040240u;
constexpr std::uint32_t kAdResultHigh = 0x00040241u;
constexpr std::uint32_t kAdTrigger = 0x00040242u;
constexpr std::uint32_t kAdChannelSelect = 0x00040243u;
constexpr std::uint32_t kAdEnable = 0x00040244u;
constexpr std::uint32_t kAdSampling = 0x00040245u;
constexpr std::uint32_t kAdCompleteFlags = 0x00040246u;
constexpr std::uint32_t kAdOverwriteFlags = 0x00040247u;
constexpr std::uint32_t kAdChannelDataBase = 0x00040248u;
constexpr std::uint32_t kAdChannelDataEnd = kAdChannelDataBase + 16u;
constexpr std::uint32_t kAdInterruptMask = 0x0004025cu;
constexpr std::uint8_t kAdTriggerWritableMask = 0x38u;
constexpr std::uint8_t kAdEnableWritableMask = 0x77u;
constexpr std::uint8_t kAdEnableCnvint = 0x10u;
constexpr std::uint8_t kAdEnableAdf = 0x08u;

void log_key_matrix_diag(const char *kind, std::uint32_t pc, std::uint32_t address,
                         std::uint8_t value, std::uint8_t scan_output,
                         std::uint8_t sample) {
  static std::ofstream out;
  static unsigned count = 0;
  if (std::strcmp(kind, "write-scan") == 0 && sample == 0xffu) {
    return;
  }
  if (count >= 512u) {
    return;
  }
  if (!out.is_open()) {
    const char *path = std::getenv("C33_KEY_DIAG_LOG");
    if (path == nullptr || *path == '\0') {
      return;
    }
    out.open(path, std::ios::out | std::ios::app);
    if (!out) {
      return;
    }
  }
  out << "[key-matrix " << kind << " pc=0x" << std::hex << std::setw(8)
      << std::setfill('0') << pc << " addr=0x" << std::setw(8) << address
      << " value=0x" << std::setw(2) << static_cast<unsigned>(value)
      << " scan=0x" << std::setw(2) << static_cast<unsigned>(scan_output)
      << " sample=0x" << std::setw(2) << static_cast<unsigned>(sample)
      << std::dec << "]\n";
  out.flush();
  ++count;
}

void log_key_state_diag(const char *kind, std::uint32_t pc, std::uint32_t address,
                        std::uint8_t value, std::uint8_t scan_output,
                        std::uint8_t sample) {
  if (address != 0x0228ca4cu && address != 0x0228ca50u && address != 0x0228ca70u &&
      (address < 0x0228ca74u || address >= 0x0228caf4u)) {
    return;
  }
  if (address >= 0x0228ca74u && address < 0x0228caf4u) {
    if (sample == 0xffu && value == 0x00u) {
      return;
    }
  }
  static std::ofstream out;
  static unsigned count = 0;
  if (count >= 512u) {
    return;
  }
  if (!out.is_open()) {
    const char *path = std::getenv("C33_KEY_DIAG_LOG");
    if (path == nullptr || *path == '\0') {
      return;
    }
    out.open(path, std::ios::out | std::ios::app);
    if (!out) {
      return;
    }
  }
  out << "[key-state " << kind << " pc=0x" << std::hex << std::setw(8)
      << std::setfill('0') << pc << " addr=0x" << std::setw(8) << address
      << " value=0x" << std::setw(2) << static_cast<unsigned>(value)
      << " scan=0x" << std::setw(2) << static_cast<unsigned>(scan_output)
      << " sample=0x" << std::setw(2) << static_cast<unsigned>(sample)
      << std::dec << "]\n";
  out.flush();
  ++count;
}

void log_io_diag(const char *kind, std::uint32_t pc, std::uint32_t address,
                 std::uint8_t value, std::uint8_t scan_output,
                 std::uint8_t sample) {
  static std::ofstream out;
  static unsigned count = 0;
  if (count >= 4096u) {
    return;
  }
  if (!out.is_open()) {
    const char *path = std::getenv("C33_IO_DIAG_LOG");
    if (path == nullptr || *path == '\0') {
      return;
    }
    out.open(path, std::ios::out | std::ios::app);
    if (!out) {
      return;
    }
  }
  out << "[io " << kind << " pc=0x" << std::hex << std::setw(8)
      << std::setfill('0') << pc << " addr=0x" << std::setw(8) << address
      << " value=0x" << std::setw(2) << static_cast<unsigned>(value)
      << " scan=0x" << std::setw(2) << static_cast<unsigned>(scan_output)
      << " sample=0x" << std::setw(2) << static_cast<unsigned>(sample)
      << std::dec << "]\n";
  out.flush();
  ++count;
}

bool is_clock_timer_register(std::uint32_t address) {
  return address >= kClockTimerRunStop && address <= kClockTimerRegisterEnd;
}

std::uint16_t clock_timer_day_count(const std::array<std::uint8_t, 0x400> &regs) {
  return static_cast<std::uint16_t>(
      static_cast<std::uint16_t>(regs[kClockTimerDayLow - kPeripheralRegsBase]) |
      (static_cast<std::uint16_t>(regs[kClockTimerDayHigh - kPeripheralRegsBase]) << 8u));
}

void set_clock_timer_day_count(std::array<std::uint8_t, 0x400> &regs, std::uint16_t days) {
  regs[kClockTimerDayLow - kPeripheralRegsBase] = static_cast<std::uint8_t>(days & 0xffu);
  regs[kClockTimerDayHigh - kPeripheralRegsBase] = static_cast<std::uint8_t>((days >> 8u) & 0xffu);
}

bool stable_preview_clock_timer_enabled() {
  const char *mode = std::getenv("C33_PREVIEW_MODE");
  if (mode == nullptr || std::strcmp(mode, "interactive") != 0) {
    return false;
  }
  const char *profile = std::getenv("DREAM9288T_DEVICE_PROFILE");
  return profile == nullptr || *profile == '\0' || std::strcmp(profile, "9288T") == 0;
}

bool is_9288t_low_string_copy_pc(std::uint32_t pc) {
  const auto normalized = pc & 0x0ffffffeu;
  return normalized == k9288tLowStringCopyPcA || normalized == k9288tLowStringCopyPcB ||
         normalized == k9288tLowStringCopyTerminatorPc;
}

constexpr std::uint8_t kAdEnableAde = 0x04u;
constexpr std::uint8_t kAdEnableAdst = 0x02u;
constexpr std::uint32_t kInterruptFlagResetMode = 0x0004029fu;
constexpr std::uint32_t kLcdcRegsBase = 0x00380000u;
constexpr std::uint32_t kLcdcFrameInterruptLow = 0x00380010u;
constexpr std::uint32_t kLcdcFrameInterruptHigh = 0x00380011u;
constexpr std::uint32_t kLcdcStatusLow = 0x00380014u;
constexpr std::uint32_t kLcdcStatusHigh = 0x00380015u;
constexpr std::uint32_t kBusArbiterRegsBase = 0x00390000u;
constexpr std::uint32_t kBusArbiterWaitControl = 0x00390002u;
constexpr std::uint32_t kIdmaRegsBase = 0x00048200u;
constexpr std::uint32_t kIdmaBaseLow = 0x00048200u;
constexpr std::uint32_t kIdmaBaseHigh = 0x00048202u;
constexpr std::uint32_t kIdmaStart = 0x00048204u;
constexpr std::uint32_t kIdmaEnable = 0x00048205u;
constexpr std::uint32_t kIdmaRegsEnd = 0x00048206u;
constexpr std::uint32_t kHsdmaTriggerSetupBase = 0x00040298u;
constexpr std::uint32_t kHsdmaSoftwareTrigger = 0x0004029au;
constexpr std::uint32_t kUsbRegsBase = 0x01000000u;
constexpr std::uint32_t kSpiRegsBase = 0x003a0000u;
constexpr std::uint32_t kSpiDataRead = kSpiRegsBase + 0x00u;
constexpr std::uint32_t kSpiDataWrite = kSpiRegsBase + 0x02u;
constexpr std::uint32_t kSpiControl = kSpiRegsBase + 0x04u;
constexpr std::uint32_t kSpiDelay = kSpiRegsBase + 0x08u;
constexpr std::uint32_t kSpiStatus = kSpiRegsBase + 0x0au;
constexpr std::uint8_t kSpiStatusRxFull = 0x04u;
constexpr std::uint8_t kSpiStatusTxEmpty = 0x10u;
constexpr std::uint32_t kNandCeSelect = 0x00300100u;
constexpr std::uint32_t kNandEccReady = 0x00300101u;
constexpr std::uint32_t kNandEccEnable = 0x00300102u;
constexpr std::uint32_t kNandMode = 0x00300103u;
constexpr std::uint32_t kNandEccParityBase = 0x00300104u;
constexpr std::uint32_t kNandEccParityEnd = 0x00300109u;
constexpr std::uint32_t kNandDataAddress = 0x04000000u;
constexpr std::uint32_t kNandArea5DataAddress = 0x00200000u;
constexpr std::uint32_t kNandPageDataSize = 2048u;
constexpr std::uint32_t kNandPageSpareSize = 64u;
constexpr std::uint32_t kNandPageSize = kNandPageDataSize + kNandPageSpareSize;
constexpr std::uint32_t kNandSectorsPerPage = 4u;
constexpr std::uint32_t kNandRowsPerFtlBlock = 64u;
constexpr std::uint32_t kNandSectorsPerFtlBlock = kNandRowsPerFtlBlock * kNandSectorsPerPage;
constexpr std::uint32_t kNandSystemReservedBytes = 0x00500000u;
constexpr std::uint32_t kRamMirrorEnd = 0x00030000u;
constexpr std::uint32_t kExternalLowBase = Bus::kExternalLowBase;
constexpr std::uint32_t kExternalLowSize = Bus::kExternalSdramBase - kExternalLowBase;
constexpr std::uint32_t kSdramRegsBase = 0x003a0200u;
constexpr std::size_t kSdramSelfRefreshLow = 0x06u;
constexpr std::size_t kSdramSelfRefreshHigh = 0x07u;
constexpr std::uint8_t kSdramSelfRefreshSelen = 0x80u;
constexpr std::uint8_t kSdramSelfRefreshSckon = 0x01u;
constexpr std::uint8_t kSdramSelfRefreshSeldo = 0x02u;
constexpr std::uint32_t kHsdmaBase = 0x00048220u;
constexpr std::size_t kHsdmaChannelStride = 0x10u;
constexpr std::size_t kHsdmaChannelCount = 4u;
constexpr std::uint32_t kKey5Data = 0x000402c1u;
constexpr std::uint32_t kKey6Data = 0x000402c4u;
constexpr std::uint32_t kPortInputSelectLow = 0x000402c6u;
constexpr std::uint32_t kPortInputSelectHigh = 0x000402c7u;
constexpr std::uint32_t kPortInputPolarity = 0x000402c8u;
constexpr std::uint32_t kPortInputEdgeLevel = 0x000402c9u;
constexpr std::uint32_t kKeyInputSelect = 0x000402cau;
constexpr std::uint32_t kKeyInputCompare0 = 0x000402ccu;
constexpr std::uint32_t kKeyInputCompare1 = 0x000402cdu;
constexpr std::uint32_t kKeyInputMask0 = 0x000402ceu;
constexpr std::uint32_t kKeyInputMask1 = 0x000402cfu;
constexpr std::uint32_t kPort0Control = 0x000402d2u;
constexpr std::uint32_t kPort1Data = 0x000402d5u;
constexpr std::uint32_t kPort1Control = 0x000402d6u;
constexpr std::uint32_t kPort0Data = 0x000402d1u;
constexpr std::uint32_t kPort3Data = 0x000402ddu;
constexpr std::uint32_t kPort3Control = 0x000402deu;
constexpr std::uint32_t kKeyScanOutput = 0x00300f46u;
constexpr std::uint32_t kTimer16Base = 0x00048180u;
constexpr std::size_t kTimer16Stride = 0x08u;
constexpr std::size_t kTimer16Count = 6u;
constexpr std::uint32_t kTtbrBase = 0x00048134u;
constexpr std::uint32_t kTimer8Base = 0x00040160u;
constexpr std::uint32_t kTimer8ExtBase = 0x00040174u;
constexpr std::size_t kTimer8Stride = 0x04u;
constexpr std::size_t kTimer8Count = 6u;
constexpr std::size_t kUsbCpuJoinRead = 0x80u;
constexpr std::size_t kUsbCpuJoinWrite = 0x81u;
constexpr std::size_t kUsbCpuFifoAccess = 0x82u;
constexpr std::size_t kUsbCpuFifoData = 0x83u;
constexpr std::size_t kUsbCpuReadRemainHigh = 0x84u;
constexpr std::size_t kUsbCpuReadRemainLow = 0x85u;
constexpr std::size_t kUsbCpuWriteRemainHigh = 0x86u;
constexpr std::size_t kUsbCpuWriteRemainLow = 0x87u;
constexpr std::size_t kUsbVbusStatus = 0x22u;
constexpr std::size_t kUsbCpuFifoCapacity = 1024u;
constexpr std::uint32_t kSerialBase0 = 0x000401e0u;
constexpr std::uint32_t kSerialBase1 = 0x000401e5u;
constexpr std::uint32_t kSerialBase2 = 0x000401f0u;
constexpr std::uint32_t kSerialBase3 = 0x000401f5u;
constexpr std::uint32_t kFifoSerialTxd0 = 0x00300200u;
constexpr std::uint32_t kFifoSerialTxEnd = 0x00300210u;
constexpr std::uint8_t kSerialStatusErrorMask = 0x1cu;
constexpr std::uint8_t kSerialStatusTdbEmpty = 0x02u;
constexpr std::uint8_t kSerialIrdaMask = 0x1fu;

std::uint8_t serial_ready_status(std::uint8_t value) {
  return static_cast<std::uint8_t>((value & ~kSerialStatusErrorMask) | kSerialStatusTdbEmpty);
}

std::uint8_t normalize_usb_join(std::uint8_t value) {
  value &= 0x0fu;
  if ((value & 0x08u) != 0) {
    return 0x08u;
  }
  if ((value & 0x04u) != 0) {
    return 0x04u;
  }
  if ((value & 0x02u) != 0) {
    return 0x02u;
  }
  if ((value & 0x01u) != 0) {
    return 0x01u;
  }
  return 0x00u;
}

std::size_t usb_join_endpoint(std::uint8_t join) {
  switch (normalize_usb_join(join)) {
  case 0x01u:
    return 1u;
  case 0x02u:
    return 2u;
  case 0x04u:
    return 3u;
  case 0x08u:
    return 4u;
  default:
    return 0u;
  }
}

bool serial_register(std::uint32_t address, std::uint32_t &offset, std::uint8_t *channel = nullptr) {
  std::uint8_t index = 0;
  for (const auto candidate : {kSerialBase0, kSerialBase1, kSerialBase2, kSerialBase3}) {
    if (address >= candidate && address < candidate + 5u) {
      offset = address - candidate;
      if (channel != nullptr) {
        *channel = index;
      }
      return true;
    }
    ++index;
  }
  return false;
}

} // namespace

Bus::Bus(std::size_t ram_size) : ram_(ram_size, 0), vram_(kInternalVramSize, 0) {
  ram_code_page_generation_.assign((ram_.size() + 4095u) / 4096u, 0);
  vram_code_page_generation_.assign((vram_.size() + 4095u) / 4096u, 0);
  ram_code_page_watched_.assign(ram_code_page_generation_.size(), 0);
  vram_code_page_watched_.assign(vram_code_page_generation_.size(), 0);
  stable_preview_clock_timer_ = stable_preview_clock_timer_enabled();
  bus_arbiter_regs_[kBusArbiterWaitControl - kBusArbiterRegsBase] = 0x0f;
  sdram_regs_[kSdramSelfRefreshLow] = 0x7f;
  key_matrix_rows_.fill(0xffu);
  ad_values_.fill(0x0200u);
  peripheral_regs_[kInterruptFlagResetMode - kPeripheralRegsBase] = 0x07;
  peripheral_regs_[kAdEnable - kPeripheralRegsBase] = kAdEnableCnvint;
  peripheral_regs_[kAdSampling - kPeripheralRegsBase] = 0x03;
  peripheral_regs_[kAdInterruptMask - kPeripheralRegsBase] = 0xff;
  for (std::uint8_t channel = 0; channel < ad_values_.size(); ++channel) {
    update_ad_result_register(channel);
  }
  update_ad_result_register(0);
  peripheral_regs_[kKey5Data - kPeripheralRegsBase] = 0x1f;
  peripheral_regs_[kKey6Data - kPeripheralRegsBase] = 0xff;
  peripheral_regs_[kPort0Data - kPeripheralRegsBase] = 0xff;
  peripheral_regs_[0x000402d5u - kPeripheralRegsBase] = 0x7f;
  port2_data_ = 0xff;
  peripheral_regs_[kPort3Data - kPeripheralRegsBase] = 0x3f;
  peripheral_regs_[kPortInputPolarity - kPeripheralRegsBase] = 0xff;
  peripheral_regs_[kPortInputEdgeLevel - kPeripheralRegsBase] = 0xff;
  for (const auto base : {kSerialBase0, kSerialBase1, kSerialBase2, kSerialBase3}) {
    peripheral_regs_[base + 2u - kPeripheralRegsBase] = kSerialStatusTdbEmpty;
  }
  refresh_key_input_match_latches();
  for (std::size_t factor = 0; factor < port_input_previous_.size(); ++factor) {
    port_input_previous_[factor] = port_input_sample(factor);
  }
  set_ttbr(kRomBase);
}

void Bus::set_rom(std::vector<std::uint8_t> rom) {
  rom_ = std::move(rom);
}

void Bus::set_nand_dump(std::vector<std::uint8_t> dump) {
  nand_dump_ = std::move(dump);
  nand_original_dump_ = nand_dump_;
  nand_dirty_ranges_.clear();
  nand_resource_page_map_.clear();
  nand_ftl_block_map_.clear();
  nand_ftl_block_map_ready_ = false;
  nand_read_offset_ = 0;
  nand_current_row_ = 0;
  nand_address_.fill(0);
  nand_address_count_ = 0;
  nand_program_offset_ = 0;
  nand_program_data_active_ = false;
  nand_copyback_pending_ = false;
  nand_copyback_program_active_ = false;
  nand_copyback_buffer_.clear();
  nand_id_index_ = 0;
  nand_mode_ = NandMode::Idle;
  reset_nand_ecc();
}

void Bus::set_nand_dump_base_offset(std::uint32_t offset) {
  nand_dump_base_offset_ = offset;
  nand_resource_page_map_.clear();
  nand_ftl_block_map_.clear();
  nand_ftl_block_map_ready_ = false;
}

void Bus::set_nand_dump_base_start(std::uint32_t offset) {
  nand_dump_base_start_ = offset;
  nand_resource_page_map_.clear();
  nand_ftl_block_map_.clear();
  nand_ftl_block_map_ready_ = false;
}

void Bus::set_nand_dump_base_end(std::uint32_t offset) {
  nand_dump_base_end_ = offset;
  nand_resource_page_map_.clear();
  nand_ftl_block_map_.clear();
  nand_ftl_block_map_ready_ = false;
}

void Bus::set_nand_writable(bool writable) {
  nand_writable_ = writable;
}

void Bus::set_nand_trace(std::ostream *trace) {
  nand_trace_ = trace;
}

std::vector<NandDirtyRange> Bus::take_nand_dirty_ranges() {
  std::vector<NandDirtyRange> ranges;
  ranges.swap(nand_dirty_ranges_);
  return ranges;
}

void Bus::mark_nand_dirty(std::uint64_t offset, std::uint64_t size) {
  if (size == 0 || offset >= nand_dump_.size()) {
    return;
  }
  const auto end = std::min<std::uint64_t>(offset + size, nand_dump_.size());
  if (nand_dirty_ranges_.empty()) {
    nand_dirty_ranges_.push_back({offset, end - offset});
    return;
  }

  // Page programs arrive one byte at a time in ascending order. Keep that hot
  // path allocation-free; rebuilding the complete range vector for every NAND
  // byte creates visible frame stalls during firmware filesystem writes.
  auto &tail = nand_dirty_ranges_.back();
  const auto tail_end = tail.offset + tail.size;
  if (offset >= tail.offset) {
    if (offset <= tail_end) {
      tail.size = std::max(tail_end, end) - tail.offset;
    } else {
      nand_dirty_ranges_.push_back({offset, end - offset});
    }
    return;
  }

  auto first_it = std::lower_bound(
      nand_dirty_ranges_.begin(), nand_dirty_ranges_.end(), offset,
      [](const NandDirtyRange &range, std::uint64_t value) { return range.offset < value; });
  std::size_t first = static_cast<std::size_t>(first_it - nand_dirty_ranges_.begin());
  if (first != 0u) {
    const auto &previous = nand_dirty_ranges_[first - 1u];
    if (previous.offset + previous.size >= offset) {
      --first;
    }
  }
  auto merged_start = offset;
  auto merged_end = end;
  std::size_t last = first;
  while (last < nand_dirty_ranges_.size() && nand_dirty_ranges_[last].offset <= merged_end) {
    merged_start = std::min(merged_start, nand_dirty_ranges_[last].offset);
    merged_end = std::max(merged_end,
                          nand_dirty_ranges_[last].offset + nand_dirty_ranges_[last].size);
    ++last;
  }
  if (first == last) {
    nand_dirty_ranges_.insert(nand_dirty_ranges_.begin() + static_cast<std::ptrdiff_t>(first),
                              {merged_start, merged_end - merged_start});
    return;
  }
  nand_dirty_ranges_[first] = {merged_start, merged_end - merged_start};
  nand_dirty_ranges_.erase(nand_dirty_ranges_.begin() + static_cast<std::ptrdiff_t>(first + 1u),
                           nand_dirty_ranges_.begin() + static_cast<std::ptrdiff_t>(last));
}

void Bus::set_sdram_size(std::size_t size) {
  sdram_.assign(size, 0);
  external_low_.assign(size == 0 ? 0 : kExternalLowSize, 0);
  sdram_code_page_generation_.assign((sdram_.size() + 4095u) / 4096u, 0);
  external_low_code_page_generation_.assign((external_low_.size() + 4095u) / 4096u, 0);
  sdram_code_page_watched_.assign(sdram_code_page_generation_.size(), 0);
  external_low_code_page_watched_.assign(external_low_code_page_generation_.size(), 0);
}

void Bus::set_unknown_access_limit(std::size_t limit) {
  unknown_access_limit_ = limit;
  if (unknown_access_limit_ != 0 && unknown_accesses_.size() > unknown_access_limit_) {
    suppressed_unknown_access_count_ += unknown_accesses_.size() - unknown_access_limit_;
    unknown_accesses_.erase(unknown_accesses_.begin(),
                            unknown_accesses_.begin() +
                                static_cast<std::ptrdiff_t>(unknown_accesses_.size() - unknown_access_limit_));
  }
}

void Bus::clear_serial_output() {
  serial_output_.clear();
}

void Bus::clear_unknown_accesses() {
  unknown_accesses_.clear();
  suppressed_unknown_access_count_ = 0;
}

void Bus::set_key_input(std::uint8_t k5, std::uint8_t k6) {
  peripheral_regs_[kKey5Data - kPeripheralRegsBase] = static_cast<std::uint8_t>(k5 & 0x1fu);
  peripheral_regs_[kKey6Data - kPeripheralRegsBase] = k6;
  input_interrupts_dirty_ = true;
}

void Bus::set_key6_input_bit(std::uint8_t bit, bool pressed) {
  if (bit >= 8u) {
    return;
  }
  const auto mask = static_cast<std::uint8_t>(1u << bit);
  auto &key6 = peripheral_regs_[kKey6Data - kPeripheralRegsBase];
  if (pressed) {
    key6 = static_cast<std::uint8_t>(key6 & ~mask);
  } else {
    key6 = static_cast<std::uint8_t>(key6 | mask);
  }
  input_interrupts_dirty_ = true;
}

void Bus::set_key_matrix(std::uint8_t row, std::uint8_t column, bool pressed) {
  if (row >= key_matrix_rows_.size() || column >= 8u) {
    return;
  }
  const auto mask = static_cast<std::uint8_t>(1u << column);
  const bool was_pressed = (key_matrix_rows_[row] & mask) == 0;
  if (pressed) {
    key_matrix_rows_[row] = static_cast<std::uint8_t>(key_matrix_rows_[row] & ~mask);
  } else {
    key_matrix_rows_[row] = static_cast<std::uint8_t>(key_matrix_rows_[row] | mask);
  }
  if (was_pressed != pressed) {
    if (pressed) {
      ++key_matrix_press_edge_count_;
    } else {
      ++key_matrix_release_edge_count_;
    }
    last_key_matrix_edge_row_ = row;
    last_key_matrix_edge_column_ = column;
    last_key_matrix_edge_pressed_ = pressed;
  }
  const bool any_pressed =
      std::any_of(key_matrix_rows_.begin(), key_matrix_rows_.end(), [](std::uint8_t value) { return value != 0xffu; });
  if (any_pressed) {
    peripheral_regs_[kKey6Data - kPeripheralRegsBase] =
        static_cast<std::uint8_t>(peripheral_regs_[kKey6Data - kPeripheralRegsBase] & ~0x01u);
  } else {
    peripheral_regs_[kKey6Data - kPeripheralRegsBase] =
        static_cast<std::uint8_t>(peripheral_regs_[kKey6Data - kPeripheralRegsBase] | 0x01u);
  }
  update_key_matrix_ports();
  input_interrupts_dirty_ = true;
  if (pressed && !was_pressed) {
    if (column < 4u) {
      set_interrupt_flag(0x00040280u, static_cast<std::uint8_t>(1u << column));
    } else {
      set_interrupt_flag(0x00040287u, static_cast<std::uint8_t>(1u << (column - 2u)));
    }
  }
}

void Bus::set_port0_external_input(std::uint8_t low_mask, std::uint8_t high_mask) {
  port0_external_low_mask_ = low_mask;
  port0_external_high_mask_ = high_mask;
  input_interrupts_dirty_ = true;
}

void Bus::set_pen_input(bool down, std::uint16_t x, std::uint16_t y,
                        std::uint16_t width, std::uint16_t height) {
  const auto scale = [](std::uint16_t value, std::uint16_t limit) -> std::uint16_t {
    if (limit <= 1u) {
      return 0;
    }
    const auto clamped = std::min<std::uint32_t>(value, static_cast<std::uint32_t>(limit - 1u));
    const auto denominator = std::max<std::uint32_t>(1u, static_cast<std::uint32_t>(limit - 1u));
    return static_cast<std::uint16_t>((clamped * 1023u) / denominator);
  };

  if (down) {
    const auto raw_x = scale(x, width);
    const auto raw_y = scale(y, height);
    ad_values_[1] = raw_x;
    ad_values_[2] = raw_y;
    ad_values_[3] = raw_x;
    ad_values_[4] = raw_y;
    pen_raw_x_ = raw_x;
    pen_raw_y_ = raw_y;
    update_ad_result_register(ad_active_channel_);
  }

  const auto was_down = pen_down_;
  pen_down_ = down;
  complete_ad_conversion();
  if (down && !was_down) {
    set_interrupt_flag(0x00040287u, 0x1cu);
    for (std::size_t factor = 4u; factor <= 6u && factor < port_input_previous_.size(); ++factor) {
      port_input_previous_[factor] = port_input_sample(factor);
    }
  }
  input_interrupts_dirty_ = true;
}

void Bus::set_ttbr(std::uint32_t value) {
  value &= 0x0ffffc00u;
  const auto offset = kTtbrBase - kBusControlRegsBase;
  bus_control_regs_[offset] = static_cast<std::uint8_t>(value & 0xffu);
  bus_control_regs_[offset + 1u] = static_cast<std::uint8_t>((value >> 8) & 0xffu);
  bus_control_regs_[offset + 2u] = static_cast<std::uint8_t>((value >> 16) & 0xffu);
  bus_control_regs_[offset + 3u] = static_cast<std::uint8_t>((value >> 24) & 0xffu);
}

std::uint32_t Bus::ttbr() const {
  const auto offset = kTtbrBase - kBusControlRegsBase;
  const auto value = static_cast<std::uint32_t>(bus_control_regs_[offset]) |
                     (static_cast<std::uint32_t>(bus_control_regs_[offset + 1u]) << 8) |
                     (static_cast<std::uint32_t>(bus_control_regs_[offset + 2u]) << 16) |
                     (static_cast<std::uint32_t>(bus_control_regs_[offset + 3u]) << 24);
  return value & 0x0ffffc00u;
}

void Bus::advance_peripherals(std::uint64_t cycles) {
  refresh_input_interrupts();
  if (cycles == 0) {
    return;
  }
  peripheral_advanced_cycles_ += cycles;
  vs1003_.advance(cycles);
  if (mp3_duration_field_address_ != 0 &&
      vs1003_.sdi_bytes_accepted_total() > mp3_duration_sdi_baseline_) {
    const auto duration_ms = std::min<std::uint32_t>(vs1003_.mp3_decoded_time_ms(), 0x7ffffffeu);
    if (duration_ms != mp3_duration_field_last_ms_) {
      mp3_duration_field_last_ms_ = duration_ms;
      write32(mp3_duration_field_address_, duration_ms);
    }
  }
  for (std::size_t timer = 0; timer < kTimer16Count; ++timer) {
    advance_timer16(timer, cycles);
  }
  for (std::size_t timer = 0; timer < kTimer8Count; ++timer) {
    advance_timer8(timer, cycles);
  }
  advance_clock_timer(cycles);
  advance_lcdc(cycles);
}

void Bus::advance_sleep_wakeup(std::uint64_t cycles) {
  refresh_input_interrupts();
  sleep_wakeup_advanced_cycles_ += cycles;
  update_sleep_level_wakeup_interrupts();
  advance_clock_timer(cycles);
}

void Bus::refresh_input_interrupts() {
  if (!input_interrupts_dirty_) {
    return;
  }
  update_input_interrupts();
  input_interrupts_dirty_ = false;
}

std::vector<InterruptRequest> Bus::interrupt_requests() {
  refresh_input_interrupts();

  struct Source {
    std::uint8_t vector;
    std::uint32_t flag_address;
    std::uint8_t flag_mask;
    std::uint32_t enable_address;
    std::uint8_t enable_mask;
    std::uint32_t priority_address;
    bool priority_high_nibble;
  };

  const auto reg = [&](std::uint32_t address) -> std::uint8_t {
    if (address >= kPeripheralRegsBase && address < kPeripheralRegsBase + peripheral_regs_.size()) {
      return peripheral_regs_[address - kPeripheralRegsBase];
    }
    return 0;
  };
  const auto priority_level = [&](std::uint32_t address, bool high) -> std::uint8_t {
    const auto value = reg(address);
    return static_cast<std::uint8_t>((high ? (value >> 4u) : value) & 0x07u);
  };

  static constexpr Source kSources[] = {
      {16, 0x00040280u, 0x01u, 0x00040270u, 0x01u, 0x00040260u, false},
      {17, 0x00040280u, 0x02u, 0x00040270u, 0x02u, 0x00040260u, true},
      {18, 0x00040280u, 0x04u, 0x00040270u, 0x04u, 0x00040261u, false},
      {19, 0x00040280u, 0x08u, 0x00040270u, 0x08u, 0x00040261u, true},
      {20, 0x00040280u, 0x10u, 0x00040270u, 0x10u, 0x00040262u, false},
      {21, 0x00040280u, 0x20u, 0x00040270u, 0x20u, 0x00040262u, true},
      {22, 0x00040281u, 0x01u, 0x00040271u, 0x01u, 0x00040263u, false},
      {23, 0x00040281u, 0x02u, 0x00040271u, 0x02u, 0x00040263u, true},
      {24, 0x00040281u, 0x04u, 0x00040271u, 0x04u, 0x00040264u, false},
      {25, 0x00040281u, 0x08u, 0x00040271u, 0x08u, 0x00040264u, true},
      {26, 0x00040281u, 0x10u, 0x00040271u, 0x10u, 0x00040265u, false},
      {30, 0x00040282u, 0x04u, 0x00040272u, 0x04u, 0x00040266u, false},
      {31, 0x00040282u, 0x08u, 0x00040272u, 0x08u, 0x00040266u, false},
      {34, 0x00040282u, 0x40u, 0x00040272u, 0x40u, 0x00040266u, true},
      {35, 0x00040282u, 0x80u, 0x00040272u, 0x80u, 0x00040266u, true},
      {38, 0x00040283u, 0x04u, 0x00040273u, 0x04u, 0x00040267u, false},
      {39, 0x00040283u, 0x08u, 0x00040273u, 0x08u, 0x00040267u, false},
      {42, 0x00040283u, 0x40u, 0x00040273u, 0x40u, 0x00040267u, true},
      {43, 0x00040283u, 0x80u, 0x00040273u, 0x80u, 0x00040267u, true},
      {46, 0x00040284u, 0x04u, 0x00040274u, 0x04u, 0x00040268u, false},
      {47, 0x00040284u, 0x08u, 0x00040274u, 0x08u, 0x00040268u, false},
      {50, 0x00040284u, 0x40u, 0x00040274u, 0x40u, 0x00040268u, true},
      {51, 0x00040284u, 0x80u, 0x00040274u, 0x80u, 0x00040268u, true},
      {52, 0x00040285u, 0x01u, 0x00040275u, 0x01u, 0x00040269u, false},
      {53, 0x00040285u, 0x02u, 0x00040275u, 0x02u, 0x00040269u, false},
      {54, 0x00040285u, 0x04u, 0x00040275u, 0x04u, 0x00040269u, false},
      {55, 0x00040285u, 0x08u, 0x00040275u, 0x08u, 0x00040269u, false},
      {56, 0x00040286u, 0x01u, 0x00040276u, 0x01u, 0x00040269u, true},
      {57, 0x00040286u, 0x02u, 0x00040276u, 0x02u, 0x00040269u, true},
      {58, 0x00040286u, 0x04u, 0x00040276u, 0x04u, 0x00040269u, true},
      {60, 0x00040286u, 0x08u, 0x00040276u, 0x08u, 0x0004026au, false},
      {61, 0x00040286u, 0x10u, 0x00040276u, 0x10u, 0x0004026au, false},
      {62, 0x00040286u, 0x20u, 0x00040276u, 0x20u, 0x0004026au, false},
      {64, 0x00040287u, 0x01u, 0x00040277u, 0x01u, 0x0004026au, true},
      {65, 0x00040287u, 0x02u, 0x00040277u, 0x02u, 0x0004026bu, false},
      {68, 0x00040287u, 0x04u, 0x00040277u, 0x04u, 0x0004026cu, false},
      {69, 0x00040287u, 0x08u, 0x00040277u, 0x08u, 0x0004026cu, true},
      {70, 0x00040287u, 0x10u, 0x00040277u, 0x10u, 0x0004026du, false},
      {71, 0x00040287u, 0x20u, 0x00040277u, 0x20u, 0x0004026du, true},
      {72, 0x00040288u, 0x01u, 0x00040278u, 0x01u, 0x00040269u, false},
      {73, 0x00040288u, 0x02u, 0x00040278u, 0x02u, 0x00040269u, false},
      {76, 0x00040289u, 0x01u, 0x00040279u, 0x01u, 0x0004026eu, false},
      {77, 0x00040289u, 0x02u, 0x00040279u, 0x02u, 0x0004026eu, false},
      {78, 0x00040289u, 0x04u, 0x00040279u, 0x04u, 0x0004026eu, false},
      {80, 0x00040289u, 0x08u, 0x00040279u, 0x08u, 0x0004026eu, true},
      {81, 0x00040289u, 0x10u, 0x00040279u, 0x10u, 0x0004026eu, true},
      {82, 0x00040289u, 0x20u, 0x00040279u, 0x20u, 0x0004026eu, true},
      {89, 0x000402a9u, 0x20u, 0x000402a6u, 0x20u, 0x000402a2u, true},
      {90, 0x000402a9u, 0x40u, 0x000402a6u, 0x40u, 0x000402a3u, false},
      {91, 0x000402a9u, 0x80u, 0x000402a6u, 0x80u, 0x000402a3u, true},
      {112, 0x000402abu, 0x01u, 0x000402a7u, 0x01u, 0x000402a4u, false},
      {113, 0x000402abu, 0x02u, 0x000402a7u, 0x02u, 0x000402a4u, false},
      {114, 0x000402abu, 0x04u, 0x000402a7u, 0x04u, 0x000402a4u, false},
  };

  std::vector<InterruptRequest> requests;
  for (const auto &source : kSources) {
    if ((reg(source.flag_address) & source.flag_mask) == 0) {
      continue;
    }
    if ((reg(source.enable_address) & source.enable_mask) == 0) {
      continue;
    }
    const auto level = priority_level(source.priority_address, source.priority_high_nibble);
    if (level == 0) {
      continue;
    }
    requests.push_back({static_cast<std::uint8_t>(source.vector - 16u), level});
  }
  return requests;
}

std::uint64_t Bus::executable_page_generation(std::uint32_t address) const {
  std::size_t offset = 0;
  const auto region = region_for(address, 1u, offset);
  const std::vector<std::uint64_t> *generations = nullptr;
  switch (region) {
  case Region::Ram: generations = &ram_code_page_generation_; break;
  case Region::Vram: generations = &vram_code_page_generation_; break;
  case Region::Sdram: generations = &sdram_code_page_generation_; break;
  case Region::ExternalLow: generations = &external_low_code_page_generation_; break;
  case Region::Rom: return 0;
  case Region::Unknown: return std::numeric_limits<std::uint64_t>::max();
  }
  const auto page = offset / 4096u;
  return page < generations->size() ? (*generations)[page]
                                    : std::numeric_limits<std::uint64_t>::max();
}

void Bus::watch_executable_page(std::uint32_t address) {
  std::size_t offset = 0;
  const auto region = region_for(address, 1u, offset);
  std::vector<std::uint8_t> *watched = nullptr;
  switch (region) {
  case Region::Ram: watched = &ram_code_page_watched_; break;
  case Region::Vram: watched = &vram_code_page_watched_; break;
  case Region::Sdram: watched = &sdram_code_page_watched_; break;
  case Region::ExternalLow: watched = &external_low_code_page_watched_; break;
  case Region::Rom:
  case Region::Unknown:
    return;
  }
  const auto page = offset / 4096u;
  if (page < watched->size()) {
    (*watched)[page] = 1u;
  }
}

void Bus::note_executable_write(Region region, std::size_t offset, std::size_t width) {
  std::vector<std::uint64_t> *generations = nullptr;
  const std::vector<std::uint8_t> *watched = nullptr;
  switch (region) {
  case Region::Ram: generations = &ram_code_page_generation_; watched = &ram_code_page_watched_; break;
  case Region::Vram: generations = &vram_code_page_generation_; watched = &vram_code_page_watched_; break;
  case Region::Sdram: generations = &sdram_code_page_generation_; watched = &sdram_code_page_watched_; break;
  case Region::ExternalLow:
    generations = &external_low_code_page_generation_;
    watched = &external_low_code_page_watched_;
    break;
  case Region::Rom:
  case Region::Unknown:
    return;
  }
  if (width == 0u || generations->empty()) {
    return;
  }
  const auto first = offset / 4096u;
  const auto last = (offset + width - 1u) / 4096u;
  for (auto page = first; page <= last && page < generations->size(); ++page) {
    if (page < watched->size() && (*watched)[page] != 0u) {
      ++(*generations)[page];
    }
  }
}

std::uint16_t Bus::fetch16(std::uint32_t address) {
  std::size_t offset = 0;
  const auto region = region_for(address, 2, offset);
  if (bus_access_observation_enabled_) {
    ++bus_fetch16_count_;
    note_bus_access_region(region, address);
  }
  switch (region) {
  case Region::Ram:
    return static_cast<std::uint16_t>(ram_[offset] | (ram_[offset + 1] << 8));
  case Region::Vram:
    return static_cast<std::uint16_t>(vram_[offset] | (vram_[offset + 1] << 8));
  case Region::Sdram:
    return static_cast<std::uint16_t>(sdram_[offset] | (sdram_[offset + 1] << 8));
  case Region::ExternalLow:
    return static_cast<std::uint16_t>(external_low_[offset] | (external_low_[offset + 1] << 8));
  case Region::Rom:
    return static_cast<std::uint16_t>(rom_[offset] | (rom_[offset + 1] << 8));
  case Region::Unknown:
    log_unknown(UnknownAccess::Kind::Fetch16, address);
    return 0xffff;
  }
  return 0xffff;
}

std::uint8_t Bus::read8(std::uint32_t address) {
  std::size_t offset = 0;
  const auto region = region_for(address, 1, offset);
  if (bus_access_observation_enabled_) {
    ++bus_read8_count_;
    note_bus_access_region(region, address);
  }
  switch (region) {
  case Region::Ram:
    return ram_[offset];
  case Region::Vram:
    return vram_[offset];
  case Region::Sdram:
    if (address >= 0x021a86f8u && address < 0x021a8740u && key_matrix_sample() != 0xffu) {
      log_key_matrix_diag("read-keymap", current_pc_, address, sdram_[offset], key_scan_output_, key_matrix_sample());
    }
    return sdram_[offset];
  case Region::ExternalLow:
    return external_low_[offset];
  case Region::Rom:
    return rom_[offset];
  case Region::Unknown:
    if (is_handled_io8(address)) {
      return read_io8(address);
    }
    log_unknown(UnknownAccess::Kind::Read8, address);
    return 0xff;
  }
  return 0xff;
}

std::uint16_t Bus::read16(std::uint32_t address) {
  std::size_t offset = 0;
  const auto region = region_for(address, 2, offset);
  if (bus_access_observation_enabled_) {
    ++bus_read16_count_;
    note_bus_access_region(region, address);
  }
  switch (region) {
  case Region::Ram:
    return static_cast<std::uint16_t>(ram_[offset] | (ram_[offset + 1] << 8));
  case Region::Vram:
    return static_cast<std::uint16_t>(vram_[offset] | (vram_[offset + 1] << 8));
  case Region::Sdram:
    return static_cast<std::uint16_t>(sdram_[offset] | (sdram_[offset + 1] << 8));
  case Region::ExternalLow:
    return static_cast<std::uint16_t>(external_low_[offset] | (external_low_[offset + 1] << 8));
  case Region::Rom:
    return static_cast<std::uint16_t>(rom_[offset] | (rom_[offset + 1] << 8));
  case Region::Unknown:
    if (address != 0xffffffffu && is_handled_io8(address) && is_handled_io8(address + 1)) {
      return static_cast<std::uint16_t>(read_io8(address) |
                                        (static_cast<std::uint16_t>(read_io8(address + 1)) << 8));
    }
    if (is_handled_io8(address)) {
      return static_cast<std::uint16_t>(read_io8(address) | 0xff00u);
    }
    log_unknown(UnknownAccess::Kind::Read16, address);
    return 0xffff;
  }
  return 0xffff;
}

std::uint32_t Bus::read32(std::uint32_t address) {
  std::size_t offset = 0;
  const auto region = region_for(address, 4, offset);
  if (bus_access_observation_enabled_) {
    ++bus_read32_count_;
    note_bus_access_region(region, address);
  }
  switch (region) {
  case Region::Ram:
    return static_cast<std::uint32_t>(ram_[offset]) |
           (static_cast<std::uint32_t>(ram_[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(ram_[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(ram_[offset + 3]) << 24);
  case Region::Vram:
    return static_cast<std::uint32_t>(vram_[offset]) |
           (static_cast<std::uint32_t>(vram_[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(vram_[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(vram_[offset + 3]) << 24);
  case Region::Sdram:
    return static_cast<std::uint32_t>(sdram_[offset]) |
           (static_cast<std::uint32_t>(sdram_[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(sdram_[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(sdram_[offset + 3]) << 24);
  case Region::ExternalLow:
    return static_cast<std::uint32_t>(external_low_[offset]) |
           (static_cast<std::uint32_t>(external_low_[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(external_low_[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(external_low_[offset + 3]) << 24);
  case Region::Rom:
    return static_cast<std::uint32_t>(rom_[offset]) |
           (static_cast<std::uint32_t>(rom_[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(rom_[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(rom_[offset + 3]) << 24);
  case Region::Unknown:
    if (address <= 0xfffffffcu && is_handled_io8(address) && is_handled_io8(address + 1) &&
        is_handled_io8(address + 2) && is_handled_io8(address + 3)) {
      return static_cast<std::uint32_t>(read_io8(address)) |
             (static_cast<std::uint32_t>(read_io8(address + 1)) << 8) |
             (static_cast<std::uint32_t>(read_io8(address + 2)) << 16) |
             (static_cast<std::uint32_t>(read_io8(address + 3)) << 24);
    }
    if (is_handled_io8(address)) {
      return static_cast<std::uint32_t>(read_io8(address)) | 0xffffff00u;
    }
    log_unknown(UnknownAccess::Kind::Read32, address);
    return 0xffffffffu;
  }
  return 0xffffffffu;
}

void Bus::write8(std::uint32_t address, std::uint8_t value) {
  std::size_t offset = 0;
  const auto region = region_for(address, 1, offset);
  if (bus_access_observation_enabled_) {
    ++bus_write8_count_;
    note_bus_access_region(region, address);
  }
  note_executable_write(region, offset, 1u);
  switch (region) {
  case Region::Ram:
    ram_[offset] = value;
    return;
  case Region::Vram:
    vram_[offset] = value;
    note_vram_write(address, value);
    return;
  case Region::Sdram:
    if (should_suppress_9288t_dictionary_stack_write(address)) {
      return;
    }
    sdram_[offset] = value;
    log_key_state_diag("write8", current_pc_, address, value, key_scan_output_, key_matrix_sample());
    return;
  case Region::ExternalLow:
    external_low_[offset] = value;
    return;
  case Region::Rom:
  case Region::Unknown:
    if (is_handled_io8(address)) {
      write_io8(address, value);
      return;
    }
    log_unknown(UnknownAccess::Kind::Write8, address, value);
    return;
  }
}

void Bus::write16(std::uint32_t address, std::uint16_t value) {
  std::size_t offset = 0;
  const auto region = region_for(address, 2, offset);
  if (bus_access_observation_enabled_) {
    ++bus_write16_count_;
    note_bus_access_region(region, address);
  }
  note_executable_write(region, offset, 2u);
  switch (region) {
  case Region::Ram:
    ram_[offset] = static_cast<std::uint8_t>(value & 0xff);
    ram_[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xff);
    return;
  case Region::Vram:
    vram_[offset] = static_cast<std::uint8_t>(value & 0xff);
    vram_[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xff);
    note_vram_write(address, static_cast<std::uint8_t>(value & 0xff));
    note_vram_write(address + 1, static_cast<std::uint8_t>((value >> 8) & 0xff));
    return;
  case Region::Sdram:
    for (std::uint32_t byte = 0; byte < 2u; ++byte) {
      const auto byte_address = address + byte;
      const auto byte_value = static_cast<std::uint8_t>((value >> (byte * 8u)) & 0xffu);
      if (should_suppress_9288t_dictionary_stack_write(byte_address)) {
        continue;
      }
      sdram_[offset + byte] = byte_value;
      log_key_state_diag("write16", current_pc_, byte_address, byte_value, key_scan_output_, key_matrix_sample());
    }
    return;
  case Region::ExternalLow:
    external_low_[offset] = static_cast<std::uint8_t>(value & 0xff);
    external_low_[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xff);
    return;
  case Region::Rom:
  case Region::Unknown:
    if (address != 0xffffffffu && is_handled_io8(address) && is_handled_io8(address + 1)) {
      write_io8(address, static_cast<std::uint8_t>(value & 0xffu));
      write_io8(address + 1, static_cast<std::uint8_t>((value >> 8) & 0xffu));
      return;
    }
    if (is_handled_io8(address)) {
      write_io8(address, static_cast<std::uint8_t>(value & 0xffu));
      return;
    }
    log_unknown(UnknownAccess::Kind::Write16, address, value);
    return;
  }
}

void Bus::write32(std::uint32_t address, std::uint32_t value) {
  // The 9288T player initializes its total-duration field to INT32_MAX and
  // expects the decoder integration to replace it with milliseconds.  Keep
  // the field at a harmless zero until complete MP3 frames provide a duration.
  if (value == 0x7fffffffu && current_pc_ == k9288tMp3DurationInitPc) {
    mp3_duration_field_address_ = address;
    mp3_duration_field_last_ms_ = 0;
    mp3_duration_sdi_baseline_ = vs1003_.sdi_bytes_accepted_total();
    value = 0;
  }
  std::size_t offset = 0;
  const auto region = region_for(address, 4, offset);
  if (bus_access_observation_enabled_) {
    ++bus_write32_count_;
    note_bus_access_region(region, address);
  }
  note_executable_write(region, offset, 4u);
  switch (region) {
  case Region::Ram:
    ram_[offset] = static_cast<std::uint8_t>(value & 0xff);
    ram_[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xff);
    ram_[offset + 2] = static_cast<std::uint8_t>((value >> 16) & 0xff);
    ram_[offset + 3] = static_cast<std::uint8_t>((value >> 24) & 0xff);
    return;
  case Region::Vram:
    vram_[offset] = static_cast<std::uint8_t>(value & 0xff);
    vram_[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xff);
    vram_[offset + 2] = static_cast<std::uint8_t>((value >> 16) & 0xff);
    vram_[offset + 3] = static_cast<std::uint8_t>((value >> 24) & 0xff);
    note_vram_write(address, static_cast<std::uint8_t>(value & 0xff));
    note_vram_write(address + 1, static_cast<std::uint8_t>((value >> 8) & 0xff));
    note_vram_write(address + 2, static_cast<std::uint8_t>((value >> 16) & 0xff));
    note_vram_write(address + 3, static_cast<std::uint8_t>((value >> 24) & 0xff));
    return;
  case Region::Sdram:
    for (std::uint32_t byte = 0; byte < 4u; ++byte) {
      const auto byte_address = address + byte;
      const auto byte_value = static_cast<std::uint8_t>((value >> (byte * 8u)) & 0xffu);
      if (should_suppress_9288t_dictionary_stack_write(byte_address)) {
        continue;
      }
      sdram_[offset + byte] = byte_value;
      log_key_state_diag("write32", current_pc_, byte_address, byte_value, key_scan_output_, key_matrix_sample());
    }
    return;
  case Region::ExternalLow:
    external_low_[offset] = static_cast<std::uint8_t>(value & 0xff);
    external_low_[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xff);
    external_low_[offset + 2] = static_cast<std::uint8_t>((value >> 16) & 0xff);
    external_low_[offset + 3] = static_cast<std::uint8_t>((value >> 24) & 0xff);
    return;
  case Region::Rom:
  case Region::Unknown:
    if (address <= 0xfffffffcu && is_handled_io8(address) && is_handled_io8(address + 1) &&
        is_handled_io8(address + 2) && is_handled_io8(address + 3)) {
      write_io8(address, static_cast<std::uint8_t>(value & 0xffu));
      write_io8(address + 1, static_cast<std::uint8_t>((value >> 8) & 0xffu));
      write_io8(address + 2, static_cast<std::uint8_t>((value >> 16) & 0xffu));
      write_io8(address + 3, static_cast<std::uint8_t>((value >> 24) & 0xffu));
      return;
    }
    if (is_handled_io8(address)) {
      write_io8(address, static_cast<std::uint8_t>(value & 0xffu));
      return;
    }
    log_unknown(UnknownAccess::Kind::Write32, address, value);
    return;
  }
}

bool Bus::should_suppress_9288t_dictionary_stack_write(std::uint32_t address) {
  if (!stable_preview_clock_timer_ || !is_9288t_low_string_copy_pc(current_pc_)) {
    return false;
  }
  if (current_sp_ < kExternalSdramBase || current_sp_ >= kExternalSdramBase + sdram_.size()) {
    return false;
  }
  const auto write_address = static_cast<std::uint64_t>(address);
  const auto stack_base = static_cast<std::uint64_t>(current_sp_);
  const auto guard_start = stack_base + k9288tDictionaryStackCopySafeBytes;
  const auto guard_end = stack_base + k9288tDictionaryStackCopyGuardBytes;
  if (write_address < guard_start || write_address >= guard_end) {
    return false;
  }
  const auto terminator_address = guard_start - 1u;
  if (terminator_address >= kExternalSdramBase) {
    const auto terminator_offset =
        static_cast<std::uint64_t>(terminator_address - kExternalSdramBase);
    if (terminator_offset < sdram_.size()) {
      sdram_[static_cast<std::size_t>(terminator_offset)] = 0x00u;
    }
  }
  return true;
}

void Bus::note_bus_access_region(Region region, std::uint32_t address) {
  switch (region) {
  case Region::Ram:
    ++bus_ram_access_count_;
    break;
  case Region::Vram:
    ++bus_vram_access_count_;
    break;
  case Region::Sdram:
    ++bus_sdram_access_count_;
    break;
  case Region::ExternalLow:
    ++bus_external_low_access_count_;
    break;
  case Region::Rom:
    ++bus_rom_access_count_;
    break;
  case Region::Unknown:
    if (is_handled_io8(address)) {
      ++bus_io_access_count_;
    } else {
      ++bus_unknown_region_access_count_;
    }
    break;
  }
}

Bus::Region Bus::region_for(std::uint32_t address, std::size_t width, std::size_t &offset) const {
  const auto in_region = [&](std::uint32_t base, std::size_t size) -> bool {
    if (width > size || address < base) {
      return false;
    }
    const std::uint32_t relative = address - base;
    return relative <= size - width;
  };

  if (is_handled_io8(address)) {
    return Region::Unknown;
  }
  if (in_region(kInternalVramBase, vram_.size())) {
    offset = address - kInternalVramBase;
    return Region::Vram;
  }
  if (in_region(kRamBase, ram_.size())) {
    offset = address - kRamBase;
    return Region::Ram;
  }
  if (ram_.size() == kRamSize && address >= kRamBase + ram_.size() && address < kRamMirrorEnd) {
    const auto relative = address - kRamBase;
    offset = relative % ram_.size();
    if (offset <= ram_.size() - width) {
      return Region::Ram;
    }
  }
  if (in_region(kExternalSdramBase, sdram_.size())) {
    offset = address - kExternalSdramBase;
    return Region::Sdram;
  }
  if (in_region(kExternalLowBase, external_low_.size())) {
    offset = address - kExternalLowBase;
    return Region::ExternalLow;
  }
  if (in_region(kRomBase, rom_.size())) {
    offset = address - kRomBase;
    return Region::Rom;
  }
  return Region::Unknown;
}

bool Bus::is_handled_io8(std::uint32_t address) const {
  if (address >= kSpiRegsBase && address <= kSpiStatus + 1u) {
    return true;
  }
  if (address >= kSdramRegsBase && address < kSdramRegsBase + sdram_regs_.size()) {
    return true;
  }
  if (address >= kLcdcRegsBase && address < kLcdcRegsBase + lcdc_regs_.size()) {
    return true;
  }
  if (address >= kBusArbiterRegsBase && address < kBusArbiterRegsBase + bus_arbiter_regs_.size()) {
    return true;
  }
  if (address >= kIdmaRegsBase && address < kIdmaRegsEnd) {
    return true;
  }
  if (address >= kHsdmaTriggerSetupBase && address <= kHsdmaSoftwareTrigger) {
    return true;
  }
  if (address >= kHsdmaBase && address < kHsdmaBase + hsdma_regs_.size()) {
    return true;
  }
  if (address >= kUsbRegsBase && address < kUsbRegsBase + usb_regs_.size()) {
    return true;
  }
  if (address >= kPeripheralRegsBase && address < kPeripheralRegsBase + peripheral_regs_.size()) {
    return true;
  }
  if (address >= kBusControlRegsBase && address < kBusControlRegsBase + bus_control_regs_.size()) {
    return true;
  }
  if (address >= kExtendedIoRegsBase && address < kExtendedIoRegsBase + extended_io_regs_.size()) {
    return true;
  }

  switch (address) {
  case kPort2Data:
  case kPort2Ext:
  case kAreaAccess:
  case kP51Data:
  case kP34P35Function:
  case kP51Function:
  case kNandCeSelect:
  case kNandEccReady:
  case kNandEccEnable:
  case kNandMode:
    return true;
  case kNandDataAddress:
  case kNandArea5DataAddress:
    return true;
  default:
    return address >= kNandEccParityBase && address <= kNandEccParityEnd;
  }
}

std::uint8_t Bus::read_io8(std::uint32_t address) {
  const auto log_clock_read = [&](std::uint8_t value) {
    if (io_diagnostics_enabled_ && is_clock_timer_register(address)) {
      log_io_diag("clock-read", current_pc_, address, value, key_scan_output_, key_matrix_sample());
    }
    return value;
  };
  if (address >= kSpiRegsBase && address <= kSpiStatus + 1u) {
    return read_spi8(address);
  }
  if (address >= kSdramRegsBase && address < kSdramRegsBase + sdram_regs_.size()) {
    const auto offset = static_cast<std::size_t>(address - kSdramRegsBase);
    if (offset == kSdramSelfRefreshHigh) {
      return static_cast<std::uint8_t>((sdram_regs_[offset] & kSdramSelfRefreshSckon) |
                                       ((sdram_regs_[kSdramSelfRefreshLow] & kSdramSelfRefreshSelen) != 0
                                            ? kSdramSelfRefreshSeldo
                                            : 0));
    }
    return sdram_regs_[offset];
  }
  if (address >= kLcdcRegsBase && address < kLcdcRegsBase + lcdc_regs_.size()) {
    const auto offset = address - kLcdcRegsBase;
    if (address == kLcdcStatusLow) {
      return static_cast<std::uint8_t>(lcdc_regs_[offset] | 0xc0u);
    }
    return lcdc_regs_[offset];
  }
  if (address >= kBusArbiterRegsBase && address < kBusArbiterRegsBase + bus_arbiter_regs_.size()) {
    const auto offset = address - kBusArbiterRegsBase;
    return bus_arbiter_regs_[offset];
  }
  if (address >= kIdmaRegsBase && address < kIdmaRegsEnd) {
    switch (address) {
    case kIdmaBaseLow:
      return static_cast<std::uint8_t>(idma_base_address_ & 0xffu);
    case kIdmaBaseLow + 1u:
      return static_cast<std::uint8_t>((idma_base_address_ >> 8u) & 0xffu);
    case kIdmaBaseHigh:
      return static_cast<std::uint8_t>((idma_base_address_ >> 16u) & 0xffu);
    case kIdmaBaseHigh + 1u:
      return static_cast<std::uint8_t>((idma_base_address_ >> 24u) & 0x0fu);
    case kIdmaStart:
      return idma_start_channel_;
    case kIdmaEnable:
      return idma_enable_;
    default:
      return 0;
    }
  }
  if (address >= kHsdmaTriggerSetupBase && address < kHsdmaTriggerSetupBase + hsdma_trigger_setup_.size()) {
    return hsdma_trigger_setup_[address - kHsdmaTriggerSetupBase];
  }
  if (address == kHsdmaSoftwareTrigger) {
    return 0;
  }
  if (address >= kHsdmaBase && address < kHsdmaBase + hsdma_regs_.size()) {
    return hsdma_regs_[address - kHsdmaBase];
  }
  if (address >= kUsbRegsBase && address < kUsbRegsBase + usb_regs_.size()) {
    const auto offset = static_cast<std::size_t>(address - kUsbRegsBase);
    if (offset == kUsbVbusStatus) {
      return static_cast<std::uint8_t>(usb_regs_[offset] & 0x80u);
    }
    if (offset >= kUsbCpuJoinRead && offset <= kUsbCpuWriteRemainLow) {
      switch (offset) {
      case kUsbCpuJoinRead:
      case kUsbCpuJoinWrite:
        return static_cast<std::uint8_t>(usb_regs_[offset] & 0x0fu);
      case kUsbCpuFifoAccess:
        return static_cast<std::uint8_t>(usb_regs_[offset] & 0x03u);
      case kUsbCpuFifoData: {
        if ((usb_regs_[kUsbCpuFifoAccess] & 0x01u) == 0) {
          return 0;
        }
        auto &fifo = usb_cpu_fifos_[usb_join_endpoint(usb_regs_[kUsbCpuJoinRead])];
        if (fifo.empty()) {
          return 0;
        }
        const auto value = fifo.front();
        fifo.erase(fifo.begin());
        return value;
      }
      case kUsbCpuReadRemainHigh:
      case kUsbCpuReadRemainLow: {
        const auto count = static_cast<std::uint16_t>(
            std::min(usb_cpu_fifos_[usb_join_endpoint(usb_regs_[kUsbCpuJoinRead])].size(), kUsbCpuFifoCapacity));
        return offset == kUsbCpuReadRemainHigh ? static_cast<std::uint8_t>((count >> 8) & 0x0fu)
                                               : static_cast<std::uint8_t>(count & 0xffu);
      }
      case kUsbCpuWriteRemainHigh:
      case kUsbCpuWriteRemainLow: {
        const auto used = std::min(usb_cpu_fifos_[usb_join_endpoint(usb_regs_[kUsbCpuJoinWrite])].size(),
                                   kUsbCpuFifoCapacity);
        const auto remain = static_cast<std::uint16_t>(kUsbCpuFifoCapacity - used);
        return offset == kUsbCpuWriteRemainHigh ? static_cast<std::uint8_t>((remain >> 8) & 0x0fu)
                                                : static_cast<std::uint8_t>(remain & 0xffu);
      }
      default:
        break;
      }
    }
    if (offset == 0x90u) {
      return static_cast<std::uint8_t>(usb_regs_[offset] & 0x40u);
    }
    if (offset == 0x92u) {
      return 0x00;
    }
    return usb_regs_[offset];
  }

  switch (address) {
  case kPort2Data:
    return port2_data_sample();
  case kPort2Ext:
    return port2_ext_;
  case kAreaAccess:
    return area_access_;
  case kPenPortData: {
    auto raw = extended_io_regs_[kPenPortData - kExtendedIoRegsBase];
    const auto value = touch_dout_ ? static_cast<std::uint8_t>(raw | 0x10u)
                                   : static_cast<std::uint8_t>(raw & ~0x10u);
    if (io_diagnostics_enabled_) {
      log_io_diag("read", current_pc_, address, value, key_scan_output_, key_matrix_sample());
    }
    return value;
  }
  case kP51Data: {
    ++vs1003_dreq_read_count_;
    last_vs1003_access_pc_ = current_pc_;
    last_vs1003_dreq_ = vs1003_.dreq();
    return static_cast<std::uint8_t>((p51_data_ & ~0x01u) | (last_vs1003_dreq_ ? 0x01u : 0x00u));
  }
  case kP34P35Function:
    return p34_p35_function_;
  case kP51Function:
    return p51_function_;
  case kNandCeSelect:
    return nand_ce_select_;
  case kNandEccReady:
    return nand_ecc_ready_ ? 0x01 : 0x00;
  case kNandEccEnable:
    return nand_ecc_enable_;
  case kNandMode:
    return nand_mode_reg_;
  case kNandDataAddress:
  case kNandArea5DataAddress:
    return read_nand8();
  default:
    if (address >= kNandEccParityBase && address <= kNandEccParityEnd) {
      return nand_ecc_parity_byte(address);
    }
    if (address == kClockTimerRunStop) {
      return log_clock_read(static_cast<std::uint8_t>(peripheral_regs_[address - kPeripheralRegsBase] & 0x01u));
    }
    if (address == kClockTimerInterruptControl) {
      return log_clock_read(peripheral_regs_[address - kPeripheralRegsBase]);
    }
    if (address == kInterruptFlagResetMode) {
      return static_cast<std::uint8_t>(peripheral_regs_[address - kPeripheralRegsBase] & 0x07u);
    }
    if (address == kKey5Data) {
      const auto raw = static_cast<std::uint8_t>(peripheral_regs_[address - kPeripheralRegsBase] & 0x1fu);
      const auto sample = key_matrix_sample();
      ++key_matrix_cpu_sample_read_count_;
      last_key_matrix_cpu_sample_scan_ = key_scan_output_;
      note_key_matrix_sample_read(sample);
      const auto value = static_cast<std::uint8_t>((raw & 0x10u) | (raw & sample & 0x0fu));
      if (io_diagnostics_enabled_) {
        log_io_diag("read", current_pc_, address, value, key_scan_output_, sample);
      }
      return value;
    }
    if (address == kKey6Data) {
      const auto value = peripheral_regs_[address - kPeripheralRegsBase];
      if (io_diagnostics_enabled_) {
        log_io_diag("read", current_pc_, address, value, key_scan_output_, key_matrix_sample());
      }
      return value;
    }
    if (address == kPort0Data) {
      const auto sample = key_matrix_sample();
      ++key_matrix_cpu_sample_read_count_;
      last_key_matrix_cpu_sample_scan_ = key_scan_output_;
      note_key_matrix_sample_read(sample);
      const auto value = port0_data_sample();
      if (io_diagnostics_enabled_) {
        log_io_diag("read", current_pc_, address, value, key_scan_output_, sample);
      }
      return value;
    }
    if (address == kPort1Data) {
      const auto value = port1_data_sample();
      if (io_diagnostics_enabled_) {
        log_io_diag("read", current_pc_, address, value, key_scan_output_, key_matrix_sample());
      }
      return value;
    }
    if (address == kPort3Data) {
      const auto value = port3_data_sample();
      if (io_diagnostics_enabled_) {
        log_io_diag("read", current_pc_, address, value, key_scan_output_, key_matrix_sample());
      }
      return value;
    }
    if (is_ad_register(address)) {
      return read_ad8(address);
    }
    if (const auto mask = interrupt_enable_mask(address); mask != 0) {
      return static_cast<std::uint8_t>(peripheral_regs_[address - kPeripheralRegsBase] & mask);
    }
    if (is_interrupt_flag_register(address)) {
      return static_cast<std::uint8_t>(peripheral_regs_[address - kPeripheralRegsBase] &
                                       interrupt_flag_mask(address));
    }
    if (is_idma_request_register(address) || is_idma_enable_register(address)) {
      return static_cast<std::uint8_t>(peripheral_regs_[address - kPeripheralRegsBase] &
                                       idma_control_mask(address));
    }
    {
      std::size_t timer = 0;
      if (is_timer8_control(address, timer)) {
        return static_cast<std::uint8_t>(peripheral_regs_[address - kPeripheralRegsBase] & 0x05u);
      }
    }
    {
      std::uint32_t serial_offset = 0;
      if (serial_register(address, serial_offset)) {
        auto &reg = peripheral_regs_[address - kPeripheralRegsBase];
        if (serial_offset == 1u) {
          return 0;
        }
        if (serial_offset == 2u) {
          reg = serial_ready_status(reg);
          return reg;
        }
        if (serial_offset == 4u) {
          return static_cast<std::uint8_t>(reg & kSerialIrdaMask);
        }
        return reg;
      }
    }
    if (address >= kPeripheralRegsBase && address < kPeripheralRegsBase + peripheral_regs_.size()) {
      return log_clock_read(peripheral_regs_[address - kPeripheralRegsBase]);
    }
    if (address >= kBusControlRegsBase && address < kBusControlRegsBase + bus_control_regs_.size()) {
      return bus_control_regs_[address - kBusControlRegsBase];
    }
    if (address >= kExtendedIoRegsBase && address < kExtendedIoRegsBase + extended_io_regs_.size()) {
      return extended_io_regs_[address - kExtendedIoRegsBase];
    }
    return 0xff;
  }
}

void Bus::write_io8(std::uint32_t address, std::uint8_t value) {
  if (io_diagnostics_enabled_ && is_clock_timer_register(address)) {
    log_io_diag("clock-write", current_pc_, address, value, key_scan_output_, key_matrix_sample());
  }
  if (address >= kSpiRegsBase && address <= kSpiStatus + 1u) {
    write_spi8(address, value);
    return;
  }
  if (address >= kSdramRegsBase && address < kSdramRegsBase + sdram_regs_.size()) {
    const auto offset = static_cast<std::size_t>(address - kSdramRegsBase);
    if (offset == 0) {
      sdram_regs_[offset] = value;
      if ((value & 0x08u) == 0) {
        sdram_regs_[2] = static_cast<std::uint8_t>(sdram_regs_[2] & ~0x08u);
      }
      return;
    }
    if (offset == 2) {
      if ((value & 0x05u) != 0) {
        sdram_regs_[2] = static_cast<std::uint8_t>(sdram_regs_[2] | 0x08u);
      }
      return;
    }
    if (offset == 3) {
      return;
    }
    if (offset == kSdramSelfRefreshHigh) {
      sdram_regs_[offset] = static_cast<std::uint8_t>(value & kSdramSelfRefreshSckon);
      return;
    }
    sdram_regs_[offset] = value;
    return;
  }
  if (address >= kLcdcRegsBase && address < kLcdcRegsBase + lcdc_regs_.size()) {
    const auto offset = static_cast<std::size_t>(address - kLcdcRegsBase);
    if (address == kLcdcStatusLow) {
      constexpr std::uint8_t kWriteOneToClearLow = 0x20u;
      constexpr std::uint8_t kWritableLow = 0x0bu;
      lcdc_regs_[offset] = static_cast<std::uint8_t>((lcdc_regs_[offset] & ~value & kWriteOneToClearLow) |
                                                     (value & kWritableLow));
      return;
    }
    if (address == kLcdcStatusHigh) {
      constexpr std::uint8_t kWriteOneToClearHigh = 0x82u;
      lcdc_regs_[offset] = static_cast<std::uint8_t>(lcdc_regs_[offset] & ~value & kWriteOneToClearHigh);
      return;
    }
    lcdc_regs_[offset] = value;
    return;
  }
  if (address >= kBusArbiterRegsBase && address < kBusArbiterRegsBase + bus_arbiter_regs_.size()) {
    const auto offset = static_cast<std::size_t>(address - kBusArbiterRegsBase);
    if (address == kBusArbiterRegsBase || address == kBusArbiterWaitControl) {
      bus_arbiter_regs_[offset] = static_cast<std::uint8_t>(value & 0x0fu);
      return;
    }
    bus_arbiter_regs_[offset] = value;
    return;
  }
  if (address >= kIdmaRegsBase && address < kIdmaRegsEnd) {
    if ((idma_enable_ & 0x01u) == 0) {
      switch (address) {
      case kIdmaBaseLow:
        idma_base_address_ = (idma_base_address_ & 0x0fffff00u) | value;
        return;
      case kIdmaBaseLow + 1u:
        idma_base_address_ =
            (idma_base_address_ & 0x0fff00ffu) | (static_cast<std::uint32_t>(value) << 8u);
        return;
      case kIdmaBaseHigh:
        idma_base_address_ =
            (idma_base_address_ & 0x0f00ffffu) | (static_cast<std::uint32_t>(value) << 16u);
        return;
      case kIdmaBaseHigh + 1u:
        idma_base_address_ =
            (idma_base_address_ & 0x00ffffffu) | ((static_cast<std::uint32_t>(value) & 0x0fu) << 24u);
        return;
      default:
        break;
      }
    }
    if (address == kIdmaStart) {
      idma_start_channel_ = static_cast<std::uint8_t>(value & 0x7fu);
      if ((value & 0x80u) != 0) {
        run_idma_channel(idma_start_channel_, true);
      }
      return;
    }
    if (address == kIdmaEnable) {
      idma_enable_ = static_cast<std::uint8_t>(value & 0x01u);
      if ((idma_enable_ & 0x01u) != 0 && idma_pending_) {
        const auto channel = idma_pending_channel_;
        idma_pending_ = false;
        run_idma_channel(channel, true);
      }
      return;
    }
    return;
  }
  if (address >= kHsdmaTriggerSetupBase && address < kHsdmaTriggerSetupBase + hsdma_trigger_setup_.size()) {
    hsdma_trigger_setup_[address - kHsdmaTriggerSetupBase] = value;
    return;
  }
  if (address == kHsdmaSoftwareTrigger) {
    const auto trigger_setup = [&](std::size_t channel) -> std::uint8_t {
      const auto setup = hsdma_trigger_setup_[channel / 2u];
      return static_cast<std::uint8_t>((setup >> ((channel % 2u) * 4u)) & 0x0fu);
    };
    for (std::size_t channel = 0; channel < kHsdmaChannelCount; ++channel) {
      if ((value & (1u << channel)) == 0 || trigger_setup(channel) != 0) {
        continue;
      }
      const auto channel_base = channel * kHsdmaChannelStride;
      if ((hsdma_regs_[channel_base + 0x0c] & 0x01u) != 0) {
        run_hsdma_channel(channel);
      } else {
        hsdma_regs_[channel_base + 0x0e] = static_cast<std::uint8_t>(hsdma_regs_[channel_base + 0x0e] | 0x01u);
      }
    }
    return;
  }
  if (address >= kHsdmaBase && address < kHsdmaBase + hsdma_regs_.size()) {
    const auto offset = static_cast<std::size_t>(address - kHsdmaBase);
    hsdma_regs_[offset] = value;
    const auto channel = offset / kHsdmaChannelStride;
    const auto channel_offset = offset % kHsdmaChannelStride;
    if (channel < kHsdmaChannelCount && channel_offset == 0x0c && (value & 0x01u) != 0) {
      const auto channel_base = channel * kHsdmaChannelStride;
      if ((hsdma_regs_[channel_base + 0x0e] & 0x01u) != 0 ||
          should_auto_trigger_hsdma_on_enable(channel)) {
        run_hsdma_channel(channel);
      }
      return;
    }
    if (channel < kHsdmaChannelCount && channel_offset == 0x0e && (value & 0x01u) != 0) {
      hsdma_regs_[offset] = static_cast<std::uint8_t>(hsdma_regs_[offset] & ~0x01u);
      return;
    }
    return;
  }
  if (address >= kUsbRegsBase && address < kUsbRegsBase + usb_regs_.size()) {
    const auto offset = static_cast<std::size_t>(address - kUsbRegsBase);
    if (offset >= kUsbCpuJoinRead && offset <= kUsbCpuWriteRemainLow) {
      switch (offset) {
      case kUsbCpuJoinRead:
      case kUsbCpuJoinWrite:
        usb_regs_[offset] = normalize_usb_join(value);
        return;
      case kUsbCpuFifoAccess:
        usb_regs_[offset] = static_cast<std::uint8_t>(value & 0x03u);
        return;
      case kUsbCpuFifoData:
        if ((usb_regs_[kUsbCpuFifoAccess] & 0x02u) != 0) {
          auto &fifo = usb_cpu_fifos_[usb_join_endpoint(usb_regs_[kUsbCpuJoinWrite])];
          if (fifo.size() < kUsbCpuFifoCapacity) {
            fifo.push_back(value);
          }
        }
        return;
      case kUsbCpuReadRemainHigh:
      case kUsbCpuReadRemainLow:
      case kUsbCpuWriteRemainHigh:
      case kUsbCpuWriteRemainLow:
        return;
      default:
        break;
      }
    }
    if (offset == 0x90u) {
      usb_regs_[offset] = static_cast<std::uint8_t>(value & 0x40u);
      return;
    }
    if (offset == 0x92u) {
      usb_regs_[offset] = static_cast<std::uint8_t>(value & 0x0bu);
      return;
    }
    usb_regs_[offset] = value;
    return;
  }

  switch (address) {
  case kPort2Data:
    port2_data_ = value;
    return;
  case kPort2Ext:
    port2_ext_ = value;
    return;
  case kAreaAccess:
    area_access_ = value;
    return;
  case kP51Data:
    p51_data_ = value;
    return;
  case kP34P35Function:
    p34_p35_function_ = value;
    return;
  case kP51Function:
    p51_function_ = value;
    return;
  case kNandCeSelect:
    nand_ce_select_ = value;
    return;
  case kNandEccReady:
    if ((value & 0x01u) != 0) {
      reset_nand_ecc();
    }
    return;
  case kNandEccEnable:
    nand_ecc_enable_ = value & 0x01u;
    return;
  case kNandMode:
    nand_mode_reg_ = value & 0x01u;
    return;
  case kNandDataAddress:
  case kNandArea5DataAddress:
    write_nand8(value);
    return;
  default:
    if (address == kClockTimerRunStop) {
      if ((value & 0x02u) != 0) {
        for (std::uint32_t reg = kClockTimerDivider; reg <= kClockTimerDivider + 5u; ++reg) {
          peripheral_regs_[reg - kPeripheralRegsBase] = 0;
        }
        clock_timer_cycle_accum_ = 0;
      }
      peripheral_regs_[address - kPeripheralRegsBase] = static_cast<std::uint8_t>(value & 0x01u);
      return;
    }
    if (address == kClockTimerInterruptControl) {
      auto &reg = peripheral_regs_[address - kPeripheralRegsBase];
      const auto pending = static_cast<std::uint8_t>(reg & ~value & 0x03u);
      reg = static_cast<std::uint8_t>((value & 0xfcu) | pending);
      return;
    }
    if (address == kClockTimerDivider || address == kClockTimerSecond) {
      return;
    }
    if (address == kClockTimerMinute) {
      peripheral_regs_[address - kPeripheralRegsBase] = static_cast<std::uint8_t>(value & 0x3fu);
      return;
    }
    if (address == kClockTimerHour || address == kClockTimerCompareHour ||
        address == kClockTimerCompareDay) {
      peripheral_regs_[address - kPeripheralRegsBase] = static_cast<std::uint8_t>(value & 0x1fu);
      return;
    }
    if (address == kClockTimerCompareMinute) {
      peripheral_regs_[address - kPeripheralRegsBase] = static_cast<std::uint8_t>(value & 0x3fu);
      return;
    }
    if (address == kInterruptFlagResetMode) {
      peripheral_regs_[address - kPeripheralRegsBase] = static_cast<std::uint8_t>(value & 0x07u);
      return;
    }
    if (is_ad_register(address)) {
      write_ad8(address, value);
      return;
    }
    if (const auto mask = interrupt_enable_mask(address); mask != 0) {
      peripheral_regs_[address - kPeripheralRegsBase] = static_cast<std::uint8_t>(value & mask);
      return;
    }
    if (is_interrupt_flag_register(address)) {
      auto &reg = peripheral_regs_[address - kPeripheralRegsBase];
      const auto mask = interrupt_flag_mask(address);
      if ((peripheral_regs_[kInterruptFlagResetMode - kPeripheralRegsBase] & 0x01u) != 0) {
        reg = static_cast<std::uint8_t>(reg & ~(value & mask));
      } else {
        reg = static_cast<std::uint8_t>(value & mask);
      }
      input_interrupts_dirty_ = true;
      return;
    }
    if (is_idma_request_register(address) || is_idma_enable_register(address)) {
      const auto mask = idma_control_mask(address);
      const auto set_only_bit = is_idma_request_register(address) ? 0x02u : 0x04u;
      auto &reg = peripheral_regs_[address - kPeripheralRegsBase];
      if ((peripheral_regs_[kInterruptFlagResetMode - kPeripheralRegsBase] & set_only_bit) != 0) {
        reg = static_cast<std::uint8_t>(reg | (value & mask));
      } else {
        reg = static_cast<std::uint8_t>(value & mask);
      }
      return;
    }
    {
      std::size_t timer = 0;
      if (is_timer8_control(address, timer)) {
        if ((value & 0x02u) != 0) {
          peripheral_regs_[timer8_counter_address(timer) - kPeripheralRegsBase] =
              peripheral_regs_[timer8_reload_address(timer) - kPeripheralRegsBase];
          timer8_cycle_accum_[timer] = 0;
        }
        peripheral_regs_[address - kPeripheralRegsBase] = static_cast<std::uint8_t>(value & 0x05u);
        return;
      }
      for (std::size_t index = 0; index < kTimer8Count; ++index) {
        if (address == timer8_counter_address(index)) {
          return;
        }
      }
    }
    {
      std::uint32_t serial_offset = 0;
      std::uint8_t serial_channel = 0;
      if (serial_register(address, serial_offset, &serial_channel)) {
        auto &reg = peripheral_regs_[address - kPeripheralRegsBase];
        if (serial_offset == 0u) {
          serial_output_.push_back({serial_channel, value});
          reg = value;
          peripheral_regs_[address + 2u - kPeripheralRegsBase] =
              serial_ready_status(peripheral_regs_[address + 2u - kPeripheralRegsBase]);
          return;
        }
        if (serial_offset == 1u) {
          return;
        }
        if (serial_offset == 2u) {
          reg = serial_ready_status(static_cast<std::uint8_t>(reg & value));
          return;
        }
        if (serial_offset == 4u) {
          reg = static_cast<std::uint8_t>(value & kSerialIrdaMask);
          return;
        }
        reg = value;
        return;
      }
    }
    if (address >= kPortInputSelectLow && address <= kPortInputEdgeLevel) {
      peripheral_regs_[address - kPeripheralRegsBase] = value;
      if (io_diagnostics_enabled_) {
        log_io_diag("write", current_pc_, address, value, key_scan_output_, key_matrix_sample());
      }
      for (std::size_t factor = 0; factor < port_input_previous_.size(); ++factor) {
        port_input_previous_[factor] = port_input_sample(factor);
      }
      input_interrupts_dirty_ = true;
      return;
    }
    if (address == kKeyInputSelect || address == kKeyInputCompare0 || address == kKeyInputCompare1 ||
        address == kKeyInputMask0 || address == kKeyInputMask1) {
      peripheral_regs_[address - kPeripheralRegsBase] = value;
      if (io_diagnostics_enabled_) {
        log_io_diag("write", current_pc_, address, value, key_scan_output_, key_matrix_sample());
      }
      refresh_key_input_match_latches();
      input_interrupts_dirty_ = true;
      return;
    }
    if (address >= kPeripheralRegsBase && address < kPeripheralRegsBase + peripheral_regs_.size()) {
      peripheral_regs_[address - kPeripheralRegsBase] = value;
      if (address == kKey5Data || address == kKey6Data || address == kPort0Data || address == kPort0Control ||
          address == kPort1Data || address == kPort1Control || address == kPort2Data || address == kPort2Ext ||
          address == kPort3Data || address == kPort3Control) {
        if (io_diagnostics_enabled_) {
          log_io_diag("write", current_pc_, address, value, key_scan_output_, key_matrix_sample());
        }
      }
      if (address == kPort1Data) {
        update_touch_serial_from_ports(extended_io_regs_[kPenPortData - kExtendedIoRegsBase], value);
      }
      return;
    }
    if (address >= kBusControlRegsBase && address < kBusControlRegsBase + bus_control_regs_.size()) {
      if (address >= kTtbrBase && address < kTtbrBase + 4u) {
        bus_control_regs_[address - kBusControlRegsBase] = value;
        set_ttbr(ttbr());
        return;
      }
      std::size_t timer = 0;
      if (is_timer16_control(address, timer)) {
        const auto base = kTimer16Base + static_cast<std::uint32_t>(timer * kTimer16Stride);
        if ((value & 0x02u) != 0) {
          bus_control_regs_[base + 4u - kBusControlRegsBase] = 0;
          bus_control_regs_[base + 5u - kBusControlRegsBase] = 0;
          timer16_cycle_accum_[timer] = 0;
        }
        bus_control_regs_[address - kBusControlRegsBase] = static_cast<std::uint8_t>(value & ~0x02u);
        return;
      }
      bus_control_regs_[address - kBusControlRegsBase] = value;
      return;
    }
    if (address >= kExtendedIoRegsBase && address < kExtendedIoRegsBase + extended_io_regs_.size()) {
      extended_io_regs_[address - kExtendedIoRegsBase] = value;
      if (address == kPenPortData) {
        ++vs1003_pen_port_write_count_;
        last_vs1003_access_pc_ = current_pc_;
        last_vs1003_port_value_ = value;
        if (io_diagnostics_enabled_) {
          log_io_diag("write", current_pc_, address, value, key_scan_output_, key_matrix_sample());
        }
        const bool cs_high = (value & 0x02u) != 0;
        if (cs_high) {
          reset_vs1003_spi_transaction();
        }
      }
      if (address >= kFifoSerialTxd0 && address < kFifoSerialTxEnd) {
        serial_output_.push_back({static_cast<std::uint8_t>(4u + (address - kFifoSerialTxd0)), value});
      }
      if (address == kPenPortData) {
        update_touch_serial_from_ports(value, peripheral_regs_[kPort1Data - kPeripheralRegsBase]);
      }
      if (address == kKeyScanOutput) {
        key_scan_output_ = value;
        if (io_observation_enabled_) {
          ++key_scan_write_count_;
          last_key_scan_write_ = value;
        }
        update_key_matrix_ports();
        if (io_diagnostics_enabled_) {
          log_io_diag("write", current_pc_, address, value, key_scan_output_, key_matrix_sample());
        }
        log_key_matrix_diag("write-scan", current_pc_, address, value, key_scan_output_, key_matrix_sample());
      }
      return;
    }
    return;
  }
}

void Bus::set_interrupt_flag(std::uint32_t address, std::uint8_t mask) {
  const auto valid_mask = interrupt_flag_mask(address);
  if (valid_mask == 0 || address < kPeripheralRegsBase ||
      address >= kPeripheralRegsBase + peripheral_regs_.size()) {
    return;
  }
  peripheral_regs_[address - kPeripheralRegsBase] =
      static_cast<std::uint8_t>(peripheral_regs_[address - kPeripheralRegsBase] | (mask & valid_mask));
}

std::uint8_t Bus::interrupt_flag_mask(std::uint32_t address) const {
  switch (address) {
  case 0x00040280u:
    return 0x3fu;
  case 0x00040281u:
    return 0x1fu;
  case 0x00040282u:
  case 0x00040283u:
  case 0x00040284u:
    return 0xccu;
  case 0x00040285u:
    return 0x0fu;
  case 0x00040286u:
  case 0x00040287u:
  case 0x00040289u:
    return 0x3fu;
  case 0x00040288u:
    return 0x03u;
  case 0x000402a9u:
    return 0xe0u;
  case 0x000402aau:
  case 0x000402abu:
    return 0xffu;
  default:
    return 0;
  }
}

std::uint8_t Bus::interrupt_enable_mask(std::uint32_t address) const {
  switch (address) {
  case 0x00040270u:
  case 0x00040276u:
  case 0x00040277u:
  case 0x00040279u:
    return 0x3fu;
  case 0x00040271u:
    return 0x1fu;
  case 0x00040272u:
  case 0x00040273u:
  case 0x00040274u:
    return 0xccu;
  case 0x00040275u:
    return 0x0fu;
  case 0x00040278u:
    return 0x03u;
  case 0x000402a6u:
    return 0xe0u;
  case 0x000402a7u:
    return 0xffu;
  default:
    return 0;
  }
}

bool Bus::is_interrupt_flag_register(std::uint32_t address) const {
  return interrupt_flag_mask(address) != 0;
}

bool Bus::is_idma_request_register(std::uint32_t address) const {
  switch (address) {
  case 0x00040290u:
  case 0x00040291u:
  case 0x00040292u:
  case 0x00040293u:
  case 0x0004029bu:
  case 0x000402acu:
  case 0x000402adu:
    return true;
  default:
    return false;
  }
}

bool Bus::is_idma_enable_register(std::uint32_t address) const {
  switch (address) {
  case 0x00040294u:
  case 0x00040295u:
  case 0x00040296u:
  case 0x00040297u:
  case 0x0004029cu:
  case 0x000402aeu:
  case 0x000402afu:
    return true;
  default:
    return false;
  }
}

std::uint8_t Bus::idma_control_mask(std::uint32_t address) const {
  switch (address) {
  case 0x00040293u:
  case 0x00040297u:
    return 0xefu;
  case 0x0004029bu:
  case 0x0004029cu:
    return 0x3fu;
  case 0x000402acu:
  case 0x000402aeu:
    return 0xe0u;
  default:
    return 0xffu;
  }
}

bool Bus::is_ad_register(std::uint32_t address) const {
  return (address >= kAdResultLow && address <= kAdOverwriteFlags) ||
         (address >= kAdChannelDataBase && address < kAdChannelDataEnd) || address == kAdInterruptMask;
}

std::uint8_t Bus::read_ad8(std::uint32_t address) {
  auto &enable = peripheral_regs_[kAdEnable - kPeripheralRegsBase];
  if (address == kAdResultLow || address == kAdResultHigh) {
    const auto value = peripheral_regs_[address - kPeripheralRegsBase];
    enable = static_cast<std::uint8_t>(enable & ~kAdEnableAdf);
    return value;
  }
  if (address >= kAdChannelDataBase && address < kAdChannelDataEnd) {
    const auto channel = static_cast<std::uint8_t>((address - kAdChannelDataBase) / 2u);
    const auto value = peripheral_regs_[address - kPeripheralRegsBase];
    peripheral_regs_[kAdCompleteFlags - kPeripheralRegsBase] =
        static_cast<std::uint8_t>(peripheral_regs_[kAdCompleteFlags - kPeripheralRegsBase] &
                                  ~(1u << channel));
    return value;
  }
  if (address == kAdTrigger) {
    return static_cast<std::uint8_t>((peripheral_regs_[kAdTrigger - kPeripheralRegsBase] &
                                      kAdTriggerWritableMask) |
                                     (ad_active_channel_ & 0x07u));
  }
  if (address == kAdEnable) {
    return static_cast<std::uint8_t>(enable & 0x7fu);
  }
  if (address == kAdSampling) {
    return peripheral_regs_[kAdSampling - kPeripheralRegsBase];
  }
  if (address == kAdCompleteFlags || address == kAdOverwriteFlags || address == kAdInterruptMask ||
      address == kAdChannelSelect) {
    return peripheral_regs_[address - kPeripheralRegsBase];
  }
  return 0;
}

void Bus::write_ad8(std::uint32_t address, std::uint8_t value) {
  if (address == kAdResultLow || address == kAdResultHigh ||
      (address >= kAdChannelDataBase && address < kAdChannelDataEnd)) {
    return;
  }
  if (address == kAdTrigger) {
    peripheral_regs_[kAdTrigger - kPeripheralRegsBase] =
        static_cast<std::uint8_t>((value & kAdTriggerWritableMask) | (ad_active_channel_ & 0x07u));
    return;
  }
  if (address == kAdChannelSelect) {
    peripheral_regs_[kAdChannelSelect - kPeripheralRegsBase] = static_cast<std::uint8_t>(value & 0x77u);
    return;
  }
  if (address == kAdEnable) {
    auto &enable = peripheral_regs_[kAdEnable - kPeripheralRegsBase];
    enable = static_cast<std::uint8_t>((value & kAdEnableWritableMask) | (enable & kAdEnableAdf));
    if ((enable & kAdEnableAde) == 0) {
      enable = static_cast<std::uint8_t>(enable & ~kAdEnableAdst);
      return;
    }
    if ((enable & kAdEnableAdst) != 0) {
      complete_ad_conversion();
    }
    return;
  }
  if (address == kAdSampling) {
    peripheral_regs_[kAdSampling - kPeripheralRegsBase] = value;
    return;
  }
  if (address == kAdCompleteFlags || address == kAdOverwriteFlags) {
    return;
  }
  if (address == kAdInterruptMask) {
    peripheral_regs_[kAdInterruptMask - kPeripheralRegsBase] = value;
  }
}

void Bus::update_ad_result_register(std::uint8_t channel) {
  channel &= 0x07u;
  ad_active_channel_ = channel;
  const auto value = static_cast<std::uint16_t>(ad_values_[channel] & 0x03ffu);
  peripheral_regs_[kAdResultLow - kPeripheralRegsBase] = static_cast<std::uint8_t>(value & 0xffu);
  peripheral_regs_[kAdResultHigh - kPeripheralRegsBase] = static_cast<std::uint8_t>((value >> 8u) & 0x03u);

  const auto buffer = kAdChannelDataBase + static_cast<std::uint32_t>(channel) * 2u;
  peripheral_regs_[buffer - kPeripheralRegsBase] = static_cast<std::uint8_t>(value & 0xffu);
  peripheral_regs_[buffer + 1u - kPeripheralRegsBase] = static_cast<std::uint8_t>((value >> 8u) & 0x03u);
}

void Bus::complete_ad_conversion() {
  auto &enable = peripheral_regs_[kAdEnable - kPeripheralRegsBase];
  if ((enable & kAdEnableAde) == 0) {
    enable = static_cast<std::uint8_t>(enable & ~kAdEnableAdst);
    return;
  }

  const auto select = peripheral_regs_[kAdChannelSelect - kPeripheralRegsBase];
  const auto start = static_cast<std::uint8_t>((select >> 4u) & 0x07u);
  const auto end = static_cast<std::uint8_t>(select & 0x07u);
  std::uint8_t converted_mask = 0;
  auto channel = start;
  while (true) {
    update_ad_result_register(channel);
    converted_mask = static_cast<std::uint8_t>(converted_mask | (1u << channel));
    if (channel == end) {
      break;
    }
    channel = static_cast<std::uint8_t>((channel + 1u) & 0x07u);
  }

  auto &complete = peripheral_regs_[kAdCompleteFlags - kPeripheralRegsBase];
  auto &overwrite = peripheral_regs_[kAdOverwriteFlags - kPeripheralRegsBase];
  overwrite = static_cast<std::uint8_t>(overwrite | (complete & converted_mask));
  complete = static_cast<std::uint8_t>(complete | converted_mask);
  enable = static_cast<std::uint8_t>((enable | kAdEnableAdf) & ~kAdEnableAdst);
  peripheral_regs_[kAdTrigger - kPeripheralRegsBase] =
      static_cast<std::uint8_t>((peripheral_regs_[kAdTrigger - kPeripheralRegsBase] &
                                 kAdTriggerWritableMask) |
                                (ad_active_channel_ & 0x07u));

  if ((enable & kAdEnableCnvint) != 0 &&
      (converted_mask & peripheral_regs_[kAdInterruptMask - kPeripheralRegsBase]) != 0) {
    set_interrupt_flag(0x00040287u, 0x01u);
  }
}

bool Bus::is_timer16_control(std::uint32_t address, std::size_t &timer) const {
  if (address < kTimer16Base || address >= kTimer16Base + kTimer16Count * kTimer16Stride) {
    return false;
  }
  const auto offset = address - kTimer16Base;
  if ((offset % kTimer16Stride) != 6u) {
    return false;
  }
  timer = offset / kTimer16Stride;
  return true;
}

std::uint32_t Bus::timer8_control_address(std::size_t timer) const {
  if (timer < 4u) {
    return kTimer8Base + static_cast<std::uint32_t>(timer * kTimer8Stride);
  }
  return kTimer8ExtBase + static_cast<std::uint32_t>((timer - 4u) * kTimer8Stride);
}

std::uint32_t Bus::timer8_reload_address(std::size_t timer) const {
  return timer8_control_address(timer) + 1u;
}

std::uint32_t Bus::timer8_counter_address(std::size_t timer) const {
  return timer8_control_address(timer) + 2u;
}

bool Bus::is_timer8_control(std::uint32_t address, std::size_t &timer) const {
  for (std::size_t index = 0; index < kTimer8Count; ++index) {
    if (address == timer8_control_address(index)) {
      timer = index;
      return true;
    }
  }
  return false;
}

std::uint32_t Bus::timer16_divisor(std::size_t timer) const {
  if (timer >= kTimer16Count) {
    return 0;
  }
  static constexpr std::array<std::uint32_t, 8> kDivisors{1, 2, 4, 16, 64, 256, 1024, 4096};
  const auto control = peripheral_regs_[0x147u + timer];
  if ((control & 0x08u) == 0) {
    return 0;
  }
  return kDivisors[control & 0x07u];
}

std::uint32_t Bus::timer8_divisor(std::size_t timer) const {
  if (timer >= kTimer8Count) {
    return 0;
  }

  static constexpr std::array<std::uint32_t, 8> kT8Psc0{2, 4, 8, 16, 32, 64, 128, 256};
  static constexpr std::array<std::uint32_t, 8> kT8Psc1{32, 64, 128, 256, 512, 1024, 2048, 4096};
  static constexpr std::array<std::uint32_t, 8> kT8Psc2{2, 4, 8, 16, 32, 64, 2048, 4096};

  const std::uint32_t address = (timer < 2u) ? 0x0004014du : (timer < 4u ? 0x0004014eu : 0x00040145u);
  const auto value = peripheral_regs_[address - kPeripheralRegsBase];
  const bool high_nibble = (timer % 2u) != 0;
  const auto nibble = static_cast<std::uint8_t>((high_nibble ? (value >> 4u) : value) & 0x0fu);
  if ((nibble & 0x08u) == 0) {
    return 0;
  }
  const auto select = static_cast<std::uint8_t>(nibble & 0x07u);
  if (timer == 1u) {
    return kT8Psc1[select];
  }
  if (timer == 2u || timer == 4u) {
    return kT8Psc2[select];
  }
  return kT8Psc0[select];
}

std::uint8_t Bus::key_matrix_sample() const {
  std::uint8_t sample = 0xffu;
  for (std::size_t row = 0; row < key_matrix_rows_.size(); ++row) {
    if (((key_scan_output_ >> row) & 0x01u) == 0) {
      sample = static_cast<std::uint8_t>(sample & key_matrix_rows_[row]);
    }
  }
  return sample;
}

void Bus::note_key_matrix_sample_read(std::uint8_t sample) {
  if (!io_observation_enabled_) {
    return;
  }
  ++key_matrix_sample_read_count_;
  if (has_key_matrix_sample_read_ && sample != last_key_matrix_sample_read_) {
    ++key_matrix_sample_change_count_;
  }
  last_key_matrix_sample_read_ = sample;
  has_key_matrix_sample_read_ = true;
}

void Bus::update_key_matrix_ports() {
  const auto sample = key_matrix_sample();
  peripheral_regs_[kKey5Data - kPeripheralRegsBase] =
      static_cast<std::uint8_t>((peripheral_regs_[kKey5Data - kPeripheralRegsBase] & 0x10u) | (sample & 0x0fu));
  peripheral_regs_[kPort0Data - kPeripheralRegsBase] =
      static_cast<std::uint8_t>((peripheral_regs_[kPort0Data - kPeripheralRegsBase] & 0x0fu) | (sample & 0xf0u));
  input_interrupts_dirty_ = true;
}

std::uint8_t Bus::port0_data_sample() const {
  const auto raw = peripheral_regs_[kPort0Data - kPeripheralRegsBase];
  const auto control = peripheral_regs_[kPort0Control - kPeripheralRegsBase];
  const auto external_raw =
      static_cast<std::uint8_t>((0xffu & 0x0fu) | (key_matrix_sample() & 0xf0u));
  const auto external = static_cast<std::uint8_t>(
      (external_raw & ~port0_external_low_mask_) | port0_external_high_mask_);
  auto sample = static_cast<std::uint8_t>((raw & control) | (external & ~control));
  if (pen_down_) {
    sample = static_cast<std::uint8_t>(sample & ~0x40u);
  }
  return sample;
}

void Bus::update_touch_serial_from_ports(std::uint8_t pen_port, std::uint8_t port1) {
  const bool cs = (port1 & 0x02u) != 0;
  const bool din = (port1 & 0x08u) != 0;
  const bool dclk = (pen_port & 0x80u) != 0;

  if (cs) {
    touch_cs_ = true;
    touch_dclk_ = dclk;
    touch_command_ = 0;
    touch_command_bits_ = 0;
    touch_output_bits_ = 0;
    touch_ignore_clocks_ = 0;
    touch_dout_ = false;
    return;
  }

  if (touch_cs_) {
    touch_command_ = 0;
    touch_command_bits_ = 0;
    touch_output_bits_ = 0;
    touch_ignore_clocks_ = 0;
    touch_dout_ = false;
  }
  touch_cs_ = false;

  if (!touch_dclk_ && dclk) {
    if (touch_ignore_clocks_ != 0) {
      --touch_ignore_clocks_;
      touch_dout_ = false;
    } else if (touch_command_bits_ < 8u) {
      touch_command_ = static_cast<std::uint8_t>((touch_command_ << 1u) | (din ? 1u : 0u));
      ++touch_command_bits_;
      if (touch_command_bits_ == 8u) {
        if (touch_command_ == 0x90u || touch_command_ == 0x93u) {
          touch_shift_ = static_cast<std::uint16_t>(0x03ffu - (pen_raw_y_ & 0x03ffu));
        } else if (touch_command_ == 0xd0u || touch_command_ == 0xd3u) {
          touch_shift_ = pen_raw_x_;
        } else {
          touch_shift_ = 0x03ffu;
        }
        touch_last_command_ = touch_command_;
        touch_last_sample_ = static_cast<std::uint16_t>(touch_shift_ & 0x03ffu);
        touch_shift_ = static_cast<std::uint16_t>(touch_last_sample_ << 2u);
        touch_output_bits_ = 12u;
        touch_ignore_clocks_ = 1u;
      }
    } else if (touch_output_bits_ != 0) {
      touch_dout_ = (touch_shift_ & 0x0800u) != 0;
      touch_shift_ = static_cast<std::uint16_t>((touch_shift_ << 1u) & 0x0fffu);
      --touch_output_bits_;
      if (touch_output_bits_ == 0) {
        touch_command_ = 0;
        touch_command_bits_ = 0;
        touch_ignore_clocks_ = 3u;
      }
    } else {
      touch_dout_ = false;
    }
  }

  touch_dclk_ = dclk;
}

std::uint8_t Bus::port1_data_sample() const {
  const auto raw = static_cast<std::uint8_t>(peripheral_regs_[kPort1Data - kPeripheralRegsBase] & 0x7fu);
  const auto control = static_cast<std::uint8_t>(peripheral_regs_[kPort1Control - kPeripheralRegsBase] & 0x7fu);
  return static_cast<std::uint8_t>(((raw & control) | (0x7fu & ~control)) & 0x7fu);
}

std::uint8_t Bus::port2_data_sample() const {
  return static_cast<std::uint8_t>((port2_data_ & port2_ext_) | (0xffu & ~port2_ext_));
}

std::uint8_t Bus::port3_data_sample() const {
  const auto raw = static_cast<std::uint8_t>(peripheral_regs_[kPort3Data - kPeripheralRegsBase] & 0x3fu);
  const auto control = static_cast<std::uint8_t>(peripheral_regs_[kPort3Control - kPeripheralRegsBase] & 0x3fu);
  return static_cast<std::uint8_t>(((raw & control) | (0x3fu & ~control)) & 0x3fu);
}

std::uint8_t Bus::key_input_group(std::size_t system) const {
  const auto k5 = static_cast<std::uint8_t>(peripheral_regs_[kKey5Data - kPeripheralRegsBase] & 0x1fu);
  const auto k6 = peripheral_regs_[kKey6Data - kPeripheralRegsBase];
  const auto p0 = port0_data_sample();
  const auto p2 = port2_data_sample();
  const auto selector =
      static_cast<std::uint8_t>((peripheral_regs_[kKeyInputSelect - kPeripheralRegsBase] >> (system == 0 ? 0u : 2u)) &
                                0x03u);

  if (system == 0) {
    switch (selector) {
    case 0:
      return k5;
    case 1:
      return static_cast<std::uint8_t>(k6 & 0x1fu);
    case 2:
      return static_cast<std::uint8_t>(p0 & 0x1fu);
    default:
      return static_cast<std::uint8_t>(p2 & 0x1fu);
    }
  }

  switch (selector) {
  case 0:
    return static_cast<std::uint8_t>(k6 & 0x0fu);
  case 1:
    return static_cast<std::uint8_t>((k6 >> 4u) & 0x0fu);
  case 2:
    return static_cast<std::uint8_t>((p0 >> 4u) & 0x0fu);
  default:
    return static_cast<std::uint8_t>((p2 >> 4u) & 0x0fu);
  }
}

bool Bus::key_input_matches(std::size_t system) const {
  if (system >= key_input_matched_.size()) {
    return false;
  }
  const auto value_mask = static_cast<std::uint8_t>(system == 0 ? 0x1fu : 0x0fu);
  const auto compare_address = system == 0 ? kKeyInputCompare0 : kKeyInputCompare1;
  const auto mask_address = system == 0 ? kKeyInputMask0 : kKeyInputMask1;
  const auto input = static_cast<std::uint8_t>(key_input_group(system) & value_mask);
  const auto compare = static_cast<std::uint8_t>(peripheral_regs_[compare_address - kPeripheralRegsBase] & value_mask);
  const auto mask = static_cast<std::uint8_t>(peripheral_regs_[mask_address - kPeripheralRegsBase] & value_mask);
  return static_cast<std::uint8_t>((input ^ compare) & mask) == 0;
}

bool Bus::port_input_sample(std::size_t factor) const {
  if (factor >= port_input_previous_.size()) {
    return false;
  }

  const auto select_address = factor < 4u ? kPortInputSelectLow : kPortInputSelectHigh;
  const auto shift = static_cast<unsigned>((factor % 4u) * 2u);
  const auto selector = static_cast<std::uint8_t>((peripheral_regs_[select_address - kPeripheralRegsBase] >> shift) &
                                                 0x03u);
  const auto k5 = peripheral_regs_[kKey5Data - kPeripheralRegsBase];
  const auto k6 = peripheral_regs_[kKey6Data - kPeripheralRegsBase];
  const auto p0 = port0_data_sample();
  const auto p2 = port2_data_sample();
  const auto p3 = port3_data_sample();

  const auto bit = [](std::uint8_t value, std::size_t index) {
    return ((value >> index) & 0x01u) != 0;
  };

  if (factor < 4u) {
    switch (selector) {
    case 0:
      return bit(k6, factor);
    case 1:
      return bit(k5, factor);
    case 2:
      return bit(p0, factor);
    default:
      return bit(p2, factor);
    }
  }

  switch (selector) {
  case 0:
    return bit(k6, factor);
  case 1:
    if (factor == 4u) {
      return bit(k5, 4u);
    }
    return bit(p3, factor - 4u);
  case 2:
    return bit(p0, factor);
  default:
    return bit(p2, factor);
  }
}

void Bus::refresh_key_input_match_latches() {
  note_key_matrix_sample_read(key_matrix_sample());
  for (std::size_t system = 0; system < key_input_matched_.size(); ++system) {
    key_input_matched_[system] = key_input_matches(system);
  }
}

void Bus::update_input_interrupts() {
  note_key_matrix_sample_read(key_matrix_sample());
  for (std::size_t system = 0; system < key_input_matched_.size(); ++system) {
    const auto matched = key_input_matches(system);
    if (key_input_matched_[system] && !matched) {
      set_interrupt_flag(0x00040280u, static_cast<std::uint8_t>(system == 0 ? 0x10u : 0x20u));
    }
    key_input_matched_[system] = matched;
  }

  for (std::size_t factor = 0; factor < port_input_previous_.size(); ++factor) {
    const auto sample = port_input_sample(factor);
    const auto mask = static_cast<std::uint8_t>(1u << factor);
    const auto active_high = (peripheral_regs_[kPortInputPolarity - kPeripheralRegsBase] & mask) != 0;
    const auto edge_selected = (peripheral_regs_[kPortInputEdgeLevel - kPeripheralRegsBase] & mask) != 0;
    const auto active = sample == active_high;
    bool should_set = false;
    if (edge_selected) {
      should_set = port_input_previous_[factor] != sample && active;
    } else {
      should_set = active;
    }
    port_input_previous_[factor] = sample;
    if (!should_set) {
      continue;
    }

    if (factor < 4u) {
      set_interrupt_flag(0x00040280u, static_cast<std::uint8_t>(1u << factor));
    } else {
      set_interrupt_flag(0x00040287u, static_cast<std::uint8_t>(1u << (factor - 2u)));
    }
  }
}

void Bus::update_sleep_level_wakeup_interrupts() {
  note_key_matrix_sample_read(key_matrix_sample());
  for (std::size_t system = 0; system < key_input_matched_.size(); ++system) {
    if (!key_input_matches(system)) {
      set_interrupt_flag(0x00040280u, static_cast<std::uint8_t>(system == 0 ? 0x10u : 0x20u));
    }
  }

  for (std::size_t factor = 0; factor < port_input_previous_.size(); ++factor) {
    const auto mask = static_cast<std::uint8_t>(1u << factor);
    const auto active_high = (peripheral_regs_[kPortInputPolarity - kPeripheralRegsBase] & mask) != 0;
    if (port_input_sample(factor) != active_high) {
      continue;
    }

    if (factor < 4u) {
      set_interrupt_flag(0x00040280u, mask);
    } else {
      set_interrupt_flag(0x00040287u, static_cast<std::uint8_t>(1u << (factor - 2u)));
    }
  }
}

std::uint8_t Bus::read_spi8(std::uint32_t address) {
  switch (address) {
  case kSpiDataRead: {
    ++vs1003_spi_data_read_count_;
    last_vs1003_access_pc_ = current_pc_;
    if (spi_rx_fifo_.empty()) {
      last_vs1003_spi_read_byte_ = 0x00u;
      return 0x00u;
    }
    const auto value = spi_rx_fifo_.front();
    spi_rx_fifo_.erase(spi_rx_fifo_.begin());
    last_vs1003_spi_read_byte_ = value;
    return value;
  }
  case kSpiDataRead + 1u:
    return 0x00u;
  case kSpiStatus:
  case kSpiStatus + 1u:
    ++vs1003_spi_status_read_count_;
    last_vs1003_access_pc_ = current_pc_;
    return static_cast<std::uint8_t>(kSpiStatusTxEmpty | kSpiStatusRxFull);
  default:
    return 0x00u;
  }
}

void Bus::write_spi8(std::uint32_t address, std::uint8_t value) {
  switch (address) {
  case kSpiDataWrite:
    ++vs1003_spi_data_write_count_;
    last_vs1003_access_pc_ = current_pc_;
    last_vs1003_spi_byte_ = value;
    vs1003_spi_write_byte(value);
    return;
  case kSpiControl:
  case kSpiControl + 1u:
  case kSpiDelay:
  case kSpiDelay + 1u:
  default:
    return;
  }
}

void Bus::reset_vs1003_spi_transaction() {
  vs1003_spi_command_ = 0;
  vs1003_spi_index_ = 0;
  vs1003_spi_phase_ = 0;
  vs1003_spi_read_phase_ = 0;
  vs1003_spi_read_value_ = 0;
}

void Bus::vs1003_spi_write_byte(std::uint8_t value) {
  const auto port = extended_io_regs_[kPenPortData - kExtendedIoRegsBase];
  last_vs1003_port_value_ = port;
  const bool sci_selected = (port & 0x02u) == 0;
  if (!sci_selected) {
    vs1003_sdi_write_byte(value);
    return;
  }

  if (vs1003_spi_phase_ == 0) {
    vs1003_spi_command_ = value;
    vs1003_spi_phase_ = 1;
    return;
  }
  if (vs1003_spi_phase_ == 1) {
    vs1003_spi_index_ = static_cast<std::uint8_t>(value & 0x0fu);
    last_vs1003_sci_index_ = vs1003_spi_index_;
    vs1003_spi_phase_ = 2;
    if (vs1003_spi_command_ == 0x03u) {
      ++vs1003_sci_read_count_;
      vs1003_spi_read_value_ = vs1003_.sci_read(vs1003_spi_index_);
      last_vs1003_sci_value_ = vs1003_spi_read_value_;
      vs1003_spi_read_phase_ = 0;
    }
    return;
  }

  if (vs1003_spi_command_ == 0x02u) {
    if (vs1003_spi_phase_ == 2) {
      vs1003_spi_read_value_ = static_cast<std::uint16_t>(value) << 8u;
      vs1003_spi_phase_ = 3;
      return;
    }
    if (vs1003_spi_phase_ == 3) {
      vs1003_spi_read_value_ = static_cast<std::uint16_t>(vs1003_spi_read_value_ | value);
      ++vs1003_sci_write_count_;
      last_vs1003_sci_value_ = vs1003_spi_read_value_;
      vs1003_.sci_write(vs1003_spi_index_, vs1003_spi_read_value_);
      vs1003_spi_phase_ = 4;
      return;
    }
  }

  if (vs1003_spi_command_ == 0x03u) {
    const auto response = vs1003_spi_read_phase_ == 0
                              ? static_cast<std::uint8_t>((vs1003_spi_read_value_ >> 8u) & 0xffu)
                              : static_cast<std::uint8_t>(vs1003_spi_read_value_ & 0xffu);
    spi_rx_fifo_.push_back(response);
    if (vs1003_spi_read_phase_ < 2u) {
      ++vs1003_spi_read_phase_;
    }
  }
}

void Bus::vs1003_sdi_write_byte(std::uint8_t value) {
  ++vs1003_sdi_write_count_;
  last_vs1003_access_pc_ = current_pc_;
  last_vs1003_sdi_byte_ = value;
  vs1003_.advance(kVs1003SdiWireByteClocks);
  vs1003_.sdi_write(value);
}

std::vector<std::uint8_t> Bus::take_vs1003_audio_stream_bytes(std::size_t max_bytes) {
  return vs1003_.take_audio_stream_bytes(max_bytes);
}

void Bus::advance_timer16(std::size_t timer, std::uint64_t cycles) {
  if (timer >= kTimer16Count) {
    return;
  }

  const auto base = kTimer16Base + static_cast<std::uint32_t>(timer * kTimer16Stride);
  const auto control = bus_control_regs_[base + 6u - kBusControlRegsBase];
  const auto divisor = timer16_divisor(timer);
  if ((control & 0x01u) == 0 || divisor == 0) {
    return;
  }

  auto &accum = timer16_cycle_accum_[timer];
  accum += cycles;
  std::uint64_t ticks = accum / divisor;
  accum %= divisor;
  if (ticks == 0) {
    return;
  }
  if (ticks > 0x10000u) {
    ticks = 0x10000u;
  }

  const auto reg16 = [&](std::uint32_t offset) -> std::uint16_t {
    const auto index = static_cast<std::size_t>(base + offset - kBusControlRegsBase);
    return static_cast<std::uint16_t>(bus_control_regs_[index] |
                                      (static_cast<std::uint16_t>(bus_control_regs_[index + 1u]) << 8));
  };
  const auto write16 = [&](std::uint32_t offset, std::uint16_t value) {
    const auto index = static_cast<std::size_t>(base + offset - kBusControlRegsBase);
    bus_control_regs_[index] = static_cast<std::uint8_t>(value & 0xffu);
    bus_control_regs_[index + 1u] = static_cast<std::uint8_t>((value >> 8) & 0xffu);
  };

  const auto compare_a = reg16(0);
  const auto compare_b = reg16(2);
  const auto effective_compare_b =
      static_cast<std::uint16_t>(timer == 3u && compare_b > 32u ? 32u : compare_b);
  auto counter = reg16(4);
  const auto flag_address = 0x00040282u + static_cast<std::uint32_t>(timer / 2u);
  const auto flag_b = static_cast<std::uint8_t>((timer % 2u) == 0 ? 0x04u : 0x40u);
  const auto flag_a = static_cast<std::uint8_t>((timer % 2u) == 0 ? 0x08u : 0x80u);

  for (std::uint64_t tick = 0; tick < ticks; ++tick) {
    counter = static_cast<std::uint16_t>(counter + 1u);
    if (counter == effective_compare_b) {
      set_interrupt_flag(flag_address, flag_b);
      counter = 0;
      continue;
    }
    if (compare_a == effective_compare_b) {
      continue;
    }
    if (counter == compare_a) {
      set_interrupt_flag(flag_address, flag_a);
    }
  }
  write16(4, counter);
}

void Bus::advance_timer8(std::size_t timer, std::uint64_t cycles) {
  if (timer >= kTimer8Count) {
    return;
  }

  const auto control_address = timer8_control_address(timer);
  const auto control = peripheral_regs_[control_address - kPeripheralRegsBase];
  const auto divisor = timer8_divisor(timer);
  if ((control & 0x01u) == 0 || divisor == 0) {
    return;
  }

  auto &accum = timer8_cycle_accum_[timer];
  accum += cycles;
  std::uint64_t ticks = accum / divisor;
  accum %= divisor;
  if (ticks == 0) {
    return;
  }
  if (ticks > 0x100u) {
    ticks = 0x100u;
  }

  const auto reload = peripheral_regs_[timer8_reload_address(timer) - kPeripheralRegsBase];
  auto counter = peripheral_regs_[timer8_counter_address(timer) - kPeripheralRegsBase];
  bool underflow = false;
  for (std::uint64_t tick = 0; tick < ticks; ++tick) {
    if (counter == 0) {
      counter = reload;
      underflow = true;
    } else {
      --counter;
    }
  }
  peripheral_regs_[timer8_counter_address(timer) - kPeripheralRegsBase] = counter;
  if (underflow) {
    if (timer < 4u) {
      set_interrupt_flag(0x00040285u, static_cast<std::uint8_t>(1u << timer));
    } else {
      set_interrupt_flag(0x00040288u, static_cast<std::uint8_t>(1u << (timer - 4u)));
    }
  }
}

void Bus::advance_clock_timer(std::uint64_t cycles) {
  if ((peripheral_regs_[kClockTimerRunStop - kPeripheralRegsBase] & 0x01u) == 0) {
    return;
  }
  clock_timer_cycle_accum_ += cycles;
  auto ticks = clock_timer_cycle_accum_ / kClockTimerInputCycles;
  clock_timer_cycle_accum_ %= kClockTimerInputCycles;
  if (ticks == 0) {
    return;
  }
  // The OSC1 clock is divided to 256 Hz before it reaches TCD[7:0].  TCD0
  // therefore exposes 128 Hz and TCD7 exposes 1 Hz.  Counter and interrupt
  // events occur on the falling edge of the selected divider output.
  while (ticks-- != 0) {
    auto &divider = peripheral_regs_[kClockTimerDivider - kPeripheralRegsBase];
    const auto old_divider = divider;
    divider = static_cast<std::uint8_t>(divider + 1u);

    const auto fell = [&](std::uint8_t mask) {
      return (old_divider & mask) != 0 && (divider & mask) == 0;
    };

    bool minute_changed = false;
    bool hour_changed = false;
    bool day_changed = false;
    if (fell(0x80u)) {
      auto &second = peripheral_regs_[kClockTimerSecond - kPeripheralRegsBase];
      second = static_cast<std::uint8_t>(second + 1u);
      if (second >= 60u) {
        second = 0;
        auto &minute = peripheral_regs_[kClockTimerMinute - kPeripheralRegsBase];
        minute = static_cast<std::uint8_t>(minute + 1u);
        minute_changed = true;
        if (minute >= 60u) {
          minute = 0;
          auto &hour = peripheral_regs_[kClockTimerHour - kPeripheralRegsBase];
          hour = static_cast<std::uint8_t>(hour + 1u);
          hour_changed = true;
          if (hour >= 24u) {
            hour = 0;
            set_clock_timer_day_count(peripheral_regs_,
                                      static_cast<std::uint16_t>(clock_timer_day_count(peripheral_regs_) + 1u));
            day_changed = true;
          }
        }
      }
    }

    auto &control = peripheral_regs_[kClockTimerInterruptControl - kPeripheralRegsBase];
    const auto interrupt_select = static_cast<std::uint8_t>((control >> 5u) & 0x07u);
    bool interrupt_factor = false;
    switch (interrupt_select) {
    case 0u:
      interrupt_factor = fell(0x04u); // 32 Hz
      break;
    case 1u:
      interrupt_factor = fell(0x10u); // 8 Hz
      break;
    case 2u:
      interrupt_factor = fell(0x40u); // 2 Hz
      break;
    case 3u:
      interrupt_factor = fell(0x80u); // 1 Hz
      break;
    case 4u:
      interrupt_factor = minute_changed;
      break;
    case 5u:
      interrupt_factor = hour_changed;
      break;
    case 6u:
      interrupt_factor = day_changed;
      break;
    default:
      break; // 111 selects no periodic interrupt factor.
    }

    const auto alarm_select = static_cast<std::uint8_t>((control >> 2u) & 0x07u);
    bool alarm_boundary = false;
    if ((alarm_select & 0x01u) != 0) {
      alarm_boundary = minute_changed;
    } else if ((alarm_select & 0x02u) != 0) {
      alarm_boundary = hour_changed;
    } else if ((alarm_select & 0x04u) != 0) {
      alarm_boundary = day_changed;
    }
    bool alarm_factor = alarm_boundary;
    if ((alarm_select & 0x01u) != 0) {
      alarm_factor = alarm_factor &&
                     peripheral_regs_[kClockTimerMinute - kPeripheralRegsBase] ==
                         peripheral_regs_[kClockTimerCompareMinute - kPeripheralRegsBase];
    }
    if ((alarm_select & 0x02u) != 0) {
      alarm_factor = alarm_factor &&
                     peripheral_regs_[kClockTimerHour - kPeripheralRegsBase] ==
                         peripheral_regs_[kClockTimerCompareHour - kPeripheralRegsBase];
    }
    if ((alarm_select & 0x04u) != 0) {
      alarm_factor = alarm_factor &&
                     (clock_timer_day_count(peripheral_regs_) & 0x1fu) ==
                         peripheral_regs_[kClockTimerCompareDay - kPeripheralRegsBase];
    }

    if (interrupt_factor) {
      control = static_cast<std::uint8_t>(control | 0x02u);
    }
    if (alarm_factor) {
      control = static_cast<std::uint8_t>(control | 0x01u);
    }
    if (interrupt_factor || alarm_factor) {
      set_interrupt_flag(kClockTimerFactorFlag, kClockTimerFactorMask);
    }
  }
}

void Bus::advance_lcdc(std::uint64_t cycles) {
  lcdc_cycle_accum_ += cycles;
  while (lcdc_cycle_accum_ >= kLcdcFrameCycles) {
    lcdc_cycle_accum_ -= kLcdcFrameCycles;
    ++lcdc_frame_count_;
    if ((lcdc_regs_[kLcdcFrameInterruptHigh - kLcdcRegsBase] & 0x80u) != 0) {
      request_lcdc_frame();
    }
  }
}

void Bus::request_lcdc_frame() {
  lcdc_regs_[kLcdcStatusHigh - kLcdcRegsBase] =
      static_cast<std::uint8_t>(lcdc_regs_[kLcdcStatusHigh - kLcdcRegsBase] | 0x80u);
  if ((lcdc_regs_[kLcdcFrameInterruptHigh - kLcdcRegsBase] & 0x80u) == 0) {
    return;
  }

  const auto lcdc_int_enable = peripheral_regs_[0x000402a6u - kPeripheralRegsBase];
  const auto lcdc_int_mask = static_cast<std::uint8_t>((lcdc_int_enable & 0x40u) != 0 ? 0x40u : 0x20u);
  set_interrupt_flag(0x000402a9u, lcdc_int_mask);
  const auto lcdc_idma_request = peripheral_regs_[0x000402acu - kPeripheralRegsBase];
  const auto lcdc_idma_enable = peripheral_regs_[0x000402aeu - kPeripheralRegsBase];
  if ((lcdc_idma_request & 0x20u) != 0 && (lcdc_idma_enable & 0x20u) != 0) {
    run_idma_channel(43u, false, 0x000402a9u, 0x20u, 0x000402acu, 0x20u, 0x000402aeu, 0x20u);
  }
}

void Bus::run_idma_channel(std::uint8_t channel, bool software_trigger, std::uint32_t factor_flag_address,
                           std::uint8_t factor_flag_mask, std::uint32_t request_address,
                           std::uint8_t request_mask, std::uint32_t enable_address,
                           std::uint8_t enable_mask) {
  if ((idma_enable_ & 0x01u) == 0) {
    if (software_trigger) {
      idma_pending_ = true;
      idma_pending_channel_ = channel;
    }
    return;
  }

  const auto update_address = [](std::uint32_t address, std::uint8_t mode, std::uint32_t size) {
    address &= 0x0fffffffu;
    if (mode == 0x01u) {
      return static_cast<std::uint32_t>((address - size) & 0x0fffffffu);
    }
    if (mode == 0x02u || mode == 0x03u) {
      return static_cast<std::uint32_t>((address + size) & 0x0fffffffu);
    }
    return address;
  };

  const auto transfer_unit = [&](std::uint32_t &source, std::uint32_t &destination, std::uint8_t source_increment,
                                 std::uint8_t destination_increment, std::uint32_t size) {
    if (size == 2u) {
      const auto value = read16(source);
      write16(destination, value);
    } else {
      const auto value = read8(source);
      write8(destination, value);
    }
    source = update_address(source, source_increment, size);
    destination = update_address(destination, destination_increment, size);
  };

  bool transfer_counter_zero = false;
  bool interrupt_enabled = true;
  auto current_channel = static_cast<std::uint8_t>(channel & 0x7fu);

  for (std::size_t linked = 0; linked < 128u; ++linked) {
    const auto control_address =
        static_cast<std::uint32_t>((idma_base_address_ & 0x0ffffffcu) + current_channel * 12u);
    auto control0 = read32(control_address);
    auto control1 = read32(control_address + 4u);
    auto control2 = read32(control_address + 8u);

    const bool link_enabled = (control0 & 0x80000000u) != 0;
    const auto link_channel = static_cast<std::uint8_t>((control0 >> 24u) & 0x7fu);
    const bool channel_interrupt_enabled = (control1 & 0x80000000u) != 0;
    const auto unit_size = (control1 & 0x40000000u) != 0 ? 2u : 1u;
    const auto source_increment = static_cast<std::uint8_t>((control1 >> 28u) & 0x03u);
    const auto destination_increment = static_cast<std::uint8_t>((control2 >> 28u) & 0x03u);
    const auto mode = static_cast<std::uint8_t>((control2 >> 30u) & 0x03u);
    auto source = static_cast<std::uint32_t>(control1 & 0x0fffffffu);
    auto destination = static_cast<std::uint32_t>(control2 & 0x0fffffffu);
    transfer_counter_zero = false;
    interrupt_enabled = interrupt_enabled && channel_interrupt_enabled;

    if (mode == 0x00u) {
      auto count = control0 & 0x00ffffffu;
      transfer_unit(source, destination, source_increment, destination_increment, unit_size);
      count = static_cast<std::uint32_t>((count - 1u) & 0x00ffffffu);
      transfer_counter_zero = count == 0;
      control0 = (control0 & 0xff000000u) | count;
    } else if (mode == 0x01u) {
      auto count = control0 & 0x00ffffffu;
      std::uint32_t guard = 0;
      do {
        transfer_unit(source, destination, source_increment, destination_increment, unit_size);
        count = static_cast<std::uint32_t>((count - 1u) & 0x00ffffffu);
        guard += 1u;
      } while (count != 0 && guard < 0x100000u);
      transfer_counter_zero = count == 0;
      control0 = (control0 & 0xff000000u) | count;
    } else if (mode == 0x02u) {
      auto transfer_count = static_cast<std::uint32_t>((control0 >> 8u) & 0xffffu);
      const auto block_length = static_cast<std::uint32_t>(control0 & 0xffu);
      const auto initial_source = source;
      const auto initial_destination = destination;
      const auto units = block_length == 0 ? 256u : block_length;
      for (std::uint32_t unit = 0; unit < units; ++unit) {
        transfer_unit(source, destination, source_increment, destination_increment, unit_size);
      }
      if (source_increment == 0x02u) {
        source = initial_source;
      }
      if (destination_increment == 0x02u) {
        destination = initial_destination;
      }
      transfer_count = static_cast<std::uint32_t>((transfer_count - 1u) & 0xffffu);
      transfer_counter_zero = transfer_count == 0;
      control0 = (control0 & 0xff0000ffu) | (transfer_count << 8u);
    } else {
      break;
    }

    control1 = (control1 & 0xf0000000u) | (source & 0x0fffffffu);
    control2 = (control2 & 0xf0000000u) | (destination & 0x0fffffffu);
    write32(control_address, control0);
    write32(control_address + 4u, control1);
    write32(control_address + 8u, control2);

    if (!link_enabled) {
      break;
    }
    current_channel = link_channel;
  }

  idma_start_channel_ = static_cast<std::uint8_t>(channel & 0x7fu);
  if (software_trigger) {
    if (transfer_counter_zero && interrupt_enabled) {
      set_interrupt_flag(0x00040281u, 0x10u);
    }
    return;
  }

  if (factor_flag_address == 0) {
    return;
  }
  auto &factor_flag = peripheral_regs_[factor_flag_address - kPeripheralRegsBase];
  if (!transfer_counter_zero) {
    factor_flag = static_cast<std::uint8_t>(factor_flag & ~factor_flag_mask);
    return;
  }
  if (interrupt_enabled) {
    if (request_address >= kPeripheralRegsBase && request_address < kPeripheralRegsBase + peripheral_regs_.size()) {
      peripheral_regs_[request_address - kPeripheralRegsBase] =
          static_cast<std::uint8_t>(peripheral_regs_[request_address - kPeripheralRegsBase] & ~request_mask);
    }
  } else {
    factor_flag = static_cast<std::uint8_t>(factor_flag & ~factor_flag_mask);
    if (enable_address >= kPeripheralRegsBase && enable_address < kPeripheralRegsBase + peripheral_regs_.size()) {
      peripheral_regs_[enable_address - kPeripheralRegsBase] =
          static_cast<std::uint8_t>(peripheral_regs_[enable_address - kPeripheralRegsBase] & ~enable_mask);
    }
  }
}

std::uint8_t Bus::read_nand8() {
  static constexpr std::array<std::uint8_t, 5> kSamsungK9F2G08Id{0xec, 0xda, 0x10, 0x95, 0x44};

  if (nand_mode_ == NandMode::ReadId) {
    const auto index = nand_id_index_ < kSamsungK9F2G08Id.size()
                           ? nand_id_index_
                           : static_cast<std::uint8_t>(kSamsungK9F2G08Id.size() - 1);
    nand_id_index_ += 1;
    return kSamsungK9F2G08Id[index];
  }
  if (nand_mode_ == NandMode::ReadStatus) {
    return 0xc0;
  }
  if (nand_mode_ == NandMode::ReadSpareSetup) {
    update_nand_spare_read_offset();
    nand_mode_ = NandMode::ReadData;
  }
  if (nand_mode_ == NandMode::ReadData) {
    const auto read_offset = nand_read_offset_;
    const auto value = nand_byte_at(nand_read_offset_);
    if (nand_direct_read_preview_count_ == 0) {
      nand_direct_read_offset_start_ = read_offset;
      nand_direct_read_effective_start_ = nand_effective_offset_;
      nand_direct_read_bytes_.fill(0);
    }
    if (nand_direct_read_preview_count_ < nand_direct_read_bytes_.size()) {
      nand_direct_read_bytes_[nand_direct_read_preview_count_] = value;
    }
    nand_direct_read_preview_count_ = static_cast<std::uint8_t>(
        std::min<std::size_t>(nand_direct_read_preview_count_ + 1u, nand_direct_read_bytes_.size()));
    nand_direct_read_offset_end_ = read_offset;
    nand_direct_read_effective_end_ = nand_effective_offset_;
    nand_read_offset_ += 1;
    if (nand_ecc_enable_ != 0) {
      update_nand_ecc(value);
    }
    return value;
  }
  return 0xff;
}

void Bus::write_nand8(std::uint8_t value) {
  const bool cle = (port2_data_ & 0x10u) != 0;
  const bool ale = (port2_data_ & 0x20u) != 0;

  if (cle) {
    switch (value) {
    case 0x00:
      nand_mode_ = NandMode::ReadSetup;
      nand_address_.fill(0);
      nand_address_count_ = 0;
      nand_program_data_active_ = false;
      nand_copyback_program_active_ = false;
      return;
    case 0x30:
      update_nand_read_offset();
      nand_mode_ = NandMode::ReadData;
      return;
      case 0x35:
        update_nand_read_offset();
        capture_nand_copyback_source();
        nand_mode_ = NandMode::ReadData;
        return;
      case 0x05:
        nand_mode_ = NandMode::RandomReadSetup;
        nand_address_.fill(0);
        nand_address_count_ = 0;
        return;
      case 0xe0:
        if (nand_mode_ == NandMode::RandomReadSetup) {
          update_nand_random_read_offset();
          nand_mode_ = NandMode::ReadData;
        }
        return;
      case 0x50:
        nand_mode_ = NandMode::ReadSpareSetup;
        nand_address_.fill(0);
      nand_address_count_ = 0;
      return;
    case 0x70:
      nand_mode_ = NandMode::ReadStatus;
      return;
    case 0x80:
      nand_mode_ = NandMode::ProgramSetup;
      nand_address_.fill(0);
      nand_address_count_ = 0;
      nand_program_data_active_ = false;
      nand_copyback_pending_ = false;
      nand_copyback_program_active_ = false;
      return;
    case 0x85:
      nand_mode_ = NandMode::ProgramSetup;
      nand_address_.fill(0);
      nand_address_count_ = 0;
      nand_program_data_active_ = false;
      nand_copyback_program_active_ = nand_copyback_pending_;
      return;
    case 0x90:
      nand_mode_ = NandMode::ReadId;
      nand_id_index_ = 0;
      nand_address_.fill(0);
      nand_address_count_ = 0;
      return;
    case 0x10:
      if (nand_copyback_program_active_ && !nand_program_data_active_) {
        commit_nand_copyback();
      }
      nand_program_data_active_ = false;
      nand_copyback_pending_ = false;
      nand_copyback_program_active_ = false;
      nand_mode_ = NandMode::ReadStatus;
      return;
    case 0x60:
      nand_mode_ = NandMode::EraseSetup;
      nand_address_.fill(0);
      nand_address_count_ = 0;
      return;
    case 0xd0:
      if (nand_mode_ == NandMode::EraseSetup) {
        erase_nand_block();
      }
      nand_mode_ = NandMode::ReadStatus;
      return;
    case 0xff:
      nand_mode_ = NandMode::Idle;
      nand_address_.fill(0);
      nand_address_count_ = 0;
      nand_id_index_ = 0;
      nand_read_offset_ = 0;
      nand_program_data_active_ = false;
      nand_copyback_pending_ = false;
      nand_copyback_program_active_ = false;
      return;
    default:
      return;
    }
  }

    if (ale) {
    if (nand_address_count_ < nand_address_.size()) {
      nand_address_[nand_address_count_] = value;
      nand_address_count_ += 1;
    }
    if (nand_mode_ == NandMode::ReadId) {
      nand_id_index_ = 0;
    }
    if (nand_mode_ == NandMode::ProgramSetup && nand_address_count_ >= 5u) {
      nand_current_row_ = nand_address_row();
    }
    return;
  }

  if (nand_mode_ == NandMode::ProgramSetup) {
    program_nand_byte(value);
  }

  if (nand_ecc_enable_ != 0) {
    update_nand_ecc(value);
  }
}

std::uint32_t Bus::nand_address_column() const {
  if (nand_address_count_ >= 5) {
    return static_cast<std::uint32_t>(nand_address_[0]) |
           (static_cast<std::uint32_t>(nand_address_[1]) << 8);
  }
  if (nand_address_count_ >= 4) {
    return nand_address_[0];
  }
  return 0;
}

std::uint32_t Bus::nand_address_row() const {
  if (nand_address_count_ >= 5) {
    return static_cast<std::uint32_t>(nand_address_[2]) |
           (static_cast<std::uint32_t>(nand_address_[3]) << 8) |
           (static_cast<std::uint32_t>(nand_address_[4]) << 16);
  }
  if (nand_address_count_ >= 4) {
    return static_cast<std::uint32_t>(nand_address_[1]) |
           (static_cast<std::uint32_t>(nand_address_[2]) << 8) |
           (static_cast<std::uint32_t>(nand_address_[3]) << 16);
  }
  if (nand_address_count_ >= 3) {
    return static_cast<std::uint32_t>(nand_address_[0]) |
           (static_cast<std::uint32_t>(nand_address_[1]) << 8) |
           (static_cast<std::uint32_t>(nand_address_[2]) << 16);
  }
  if (nand_address_count_ >= 2) {
    return nand_address_[1];
  }
  return 0;
}

std::uint32_t Bus::nand_program_column() const {
  if (nand_address_count_ >= 2) {
    return static_cast<std::uint32_t>(nand_address_[0]) |
           (static_cast<std::uint32_t>(nand_address_[1]) << 8);
  }
  if (nand_address_count_ >= 1) {
    return nand_address_[0];
  }
  return 0;
}

void Bus::begin_nand_program_data() {
  const auto column = nand_program_column();
  const auto row = nand_address_count_ >= 5u ? nand_address_row() : nand_current_row_;
  nand_current_row_ = row;
  nand_program_offset_ = row * kNandPageSize + column;
  nand_program_data_active_ = true;
}

void Bus::program_nand_byte(std::uint8_t value) {
  if (nand_dump_.empty()) {
    return;
  }
  nand_copyback_program_active_ = false;
  if (!nand_program_data_active_) {
    begin_nand_program_data();
    if (nand_trace_ != nullptr) {
      (*nand_trace_) << "program row=0x" << std::hex << std::setw(6) << std::setfill('0')
                     << nand_current_row_ << " offset=0x" << std::setw(8)
                     << nand_program_offset_ << " writable=" << std::dec << (nand_writable_ ? 1 : 0)
                     << "\n";
    }
  }
  if (!nand_writable_) {
    nand_program_offset_ += 1;
    return;
  }
  if (nand_program_offset_ < nand_dump_.size()) {
    // Keep the loaded dump writable as an in-memory filesystem image. The
    // firmware rewrites FAT/FTL metadata during first boot without issuing an
    // erase for every page it touches, so strict NAND bitwise programming would
    // leave stale directory state visible forever.
    const auto offset = static_cast<std::size_t>(nand_program_offset_);
    if (nand_dump_[offset] != value) {
      nand_dump_[offset] = value;
      mark_nand_dirty(nand_program_offset_, 1u);
    }
    nand_resource_page_map_.clear();
    nand_ftl_block_map_ready_ = false;
  }
  nand_program_offset_ += 1;
}

void Bus::capture_nand_copyback_source() {
  nand_copyback_pending_ = false;
  nand_copyback_program_active_ = false;
  nand_copyback_buffer_.clear();
  if (nand_dump_.empty()) {
    return;
  }
  const auto row = nand_current_row_;
  const auto source = static_cast<std::uint64_t>(row) * kNandPageSize;
  if (source >= nand_dump_.size()) {
    return;
  }
  const auto size = static_cast<std::size_t>(
      std::min<std::uint64_t>(kNandPageSize, static_cast<std::uint64_t>(nand_dump_.size()) - source));
  nand_copyback_buffer_.assign(nand_dump_.begin() + static_cast<std::ptrdiff_t>(source),
                               nand_dump_.begin() + static_cast<std::ptrdiff_t>(source + size));
  if (nand_copyback_buffer_.size() < kNandPageSize) {
    nand_copyback_buffer_.resize(kNandPageSize, 0xffu);
  }
  nand_copyback_pending_ = true;
  if (nand_trace_ != nullptr) {
    (*nand_trace_) << "copyback-source row=0x" << std::hex << std::setw(6) << std::setfill('0') << row
                   << " offset=0x" << std::setw(8) << source << std::dec << std::setfill(' ') << "\n";
  }
}

void Bus::commit_nand_copyback() {
  if (nand_dump_.empty() || nand_copyback_buffer_.empty()) {
    return;
  }
  const auto row = nand_address_count_ >= 5u ? nand_address_row() : nand_current_row_;
  const auto column = nand_program_column();
  const auto target = static_cast<std::uint64_t>(row) * kNandPageSize + column;
  if (nand_trace_ != nullptr) {
    (*nand_trace_) << "copyback-dest row=0x" << std::hex << std::setw(6) << std::setfill('0') << row
                   << " column=0x" << std::setw(4) << column
                   << " offset=0x" << std::setw(8) << target
                   << " writable=" << std::dec << (nand_writable_ ? 1 : 0) << std::setfill(' ') << "\n";
  }
  if (!nand_writable_ || target >= nand_dump_.size()) {
    return;
  }
  const auto size = static_cast<std::size_t>(
      std::min<std::uint64_t>(nand_copyback_buffer_.size(), static_cast<std::uint64_t>(nand_dump_.size()) - target));
  std::copy_n(nand_copyback_buffer_.begin(), size, nand_dump_.begin() + static_cast<std::ptrdiff_t>(target));
  mark_nand_dirty(target, size);
  nand_resource_page_map_.clear();
  nand_ftl_block_map_ready_ = false;
}

void Bus::erase_nand_block() {
  if (nand_dump_.empty() || !nand_writable_) {
    return;
  }
  const auto row = nand_address_row();
  const auto block_start_row = row - (row % kNandRowsPerFtlBlock);
  const auto start = static_cast<std::uint64_t>(block_start_row) * kNandPageSize;
  const auto end = std::min<std::uint64_t>(start + static_cast<std::uint64_t>(kNandRowsPerFtlBlock) * kNandPageSize,
                                           nand_dump_.size());
  if (nand_trace_ != nullptr) {
    (*nand_trace_) << "erase row=0x" << std::hex << std::setw(6) << std::setfill('0') << row
                   << " block_start_row=0x" << std::setw(6) << block_start_row
                   << " offset=0x" << std::setw(8) << start << "\n";
  }
  for (std::uint64_t offset = start; offset < end; ++offset) {
    nand_dump_[static_cast<std::size_t>(offset)] = 0xffu;
  }
  mark_nand_dirty(start, end - start);
  nand_resource_page_map_.clear();
  nand_ftl_block_map_ready_ = false;
}

std::uint8_t Bus::nand_byte_at(std::uint32_t physical_offset) const {
  if (nand_dump_.empty()) {
    return 0xff;
  }

  auto dump_offset = static_cast<std::uint64_t>(physical_offset);
  auto ensure_ftl_block_map = [&]() {
    if (nand_ftl_block_map_ready_) {
      return;
    }
    const auto total_rows =
        static_cast<std::uint32_t>((nand_original_dump_.size() - std::min<std::uint64_t>(nand_dump_base_offset_,
                                                                                         nand_original_dump_.size())) /
                                   kNandPageSize);
    const auto total_blocks = total_rows / kNandRowsPerFtlBlock;
    // The 9288T full dump stores the FAT volume near logical 0x4000, and the
    // reference FTL scan accepts mapped blocks starting at physical block 1.
    const auto start_block = 1u;
    nand_ftl_block_map_.assign(total_blocks, 0);
    for (std::uint32_t physical_block = start_block; physical_block < total_blocks; ++physical_block) {
      const auto spare_offset = static_cast<std::uint64_t>(nand_dump_base_offset_) +
                                static_cast<std::uint64_t>(physical_block) * kNandRowsPerFtlBlock *
                                    kNandPageSize +
                                kNandPageDataSize;
      if (spare_offset + 8u > nand_original_dump_.size()) {
        break;
      }
      const auto status =
          static_cast<std::uint16_t>(nand_original_dump_[static_cast<std::size_t>(spare_offset + 6u)] |
                                     (static_cast<std::uint16_t>(
                                          nand_original_dump_[static_cast<std::size_t>(spare_offset + 7u)])
                                      << 8u));
      if (status == 0xffffu || status == 0xffeeu || (std::popcount(status) & 1) != 0) {
        continue;
      }
      const auto logical_block = static_cast<std::uint32_t>(status >> 1u);
      if (logical_block >= nand_ftl_block_map_.size()) {
        continue;
      }
      bool current_block_invalid = false;
      if (nand_ftl_block_map_[logical_block] != 0) {
        for (std::uint32_t sector = 0; sector < kNandSectorsPerFtlBlock; ++sector) {
          const auto row = physical_block * kNandRowsPerFtlBlock + sector / kNandSectorsPerPage;
          const auto spare_column = (sector % kNandSectorsPerPage) * (kNandPageSpareSize / kNandSectorsPerPage);
          const auto spare_flag_offset =
              static_cast<std::uint64_t>(nand_dump_base_offset_) + static_cast<std::uint64_t>(row) *
                                                                    kNandPageSize +
              kNandPageDataSize + spare_column + 1u;
          if (spare_flag_offset >= nand_original_dump_.size()) {
            current_block_invalid = true;
            break;
          }
          const auto flag = nand_original_dump_[static_cast<std::size_t>(spare_flag_offset)];
          if (flag != 0xffu && flag != 0x00u) {
            current_block_invalid = true;
            break;
          }
        }
      }
      if (!current_block_invalid) {
        nand_ftl_block_map_[logical_block] = static_cast<std::uint16_t>(physical_block);
      }
    }
    nand_ftl_block_map_ready_ = true;
  };

  const bool remap_enabled = nand_dump_base_start_ < nand_dump_base_end_;
  if (remap_enabled && physical_offset >= nand_dump_base_start_ && physical_offset < nand_dump_base_end_) {
    const auto logical_offset = physical_offset - nand_dump_base_start_;
    const auto page_base = logical_offset - (logical_offset % kNandPageSize);
    const auto page_offset = logical_offset - page_base;
    auto cached = nand_resource_page_map_.find(page_base);
    if (cached == nand_resource_page_map_.end()) {
      std::uint64_t selected = static_cast<std::uint64_t>(nand_dump_base_offset_) + page_base;

      if (!nand_ftl_block_map_ready_) {
        const auto total_rows =
            static_cast<std::uint32_t>((nand_original_dump_.size() - std::min<std::uint64_t>(nand_dump_base_offset_,
                                                                                             nand_original_dump_.size())) /
                                       kNandPageSize);
        const auto total_blocks = total_rows / kNandRowsPerFtlBlock;
        const auto start_block = 1u;
        nand_ftl_block_map_.assign(total_blocks, 0);
        for (std::uint32_t physical_block = start_block; physical_block < total_blocks; ++physical_block) {
          const auto spare_offset = static_cast<std::uint64_t>(nand_dump_base_offset_) +
              static_cast<std::uint64_t>(physical_block) * kNandRowsPerFtlBlock * kNandPageSize + kNandPageDataSize;
          if (spare_offset + 8u > nand_original_dump_.size()) {
            break;
          }
          const auto status =
              static_cast<std::uint16_t>(nand_original_dump_[static_cast<std::size_t>(spare_offset + 6u)] |
                                         (static_cast<std::uint16_t>(
                                              nand_original_dump_[static_cast<std::size_t>(spare_offset + 7u)])
                                          << 8u));
          if (status == 0xffffu || status == 0xffeeu || (std::popcount(status) & 1) != 0) {
            continue;
          }
          const auto logical_block = static_cast<std::uint32_t>(status >> 1u);
          if (logical_block < nand_ftl_block_map_.size()) {
            bool current_block_invalid = false;
            if (nand_ftl_block_map_[logical_block] != 0) {
              for (std::uint32_t sector = 0; sector < kNandSectorsPerFtlBlock; ++sector) {
                const auto row = physical_block * kNandRowsPerFtlBlock + sector / kNandSectorsPerPage;
                const auto spare_column = (sector % kNandSectorsPerPage) * (kNandPageSpareSize / kNandSectorsPerPage);
                const auto spare_flag_offset =
                    static_cast<std::uint64_t>(nand_dump_base_offset_) +
                    static_cast<std::uint64_t>(row) * kNandPageSize + kNandPageDataSize + spare_column + 1u;
                if (spare_flag_offset >= nand_original_dump_.size()) {
                  current_block_invalid = true;
                  break;
                }
                const auto flag = nand_original_dump_[static_cast<std::size_t>(spare_flag_offset)];
                if (flag != 0xffu && flag != 0x00u) {
                  current_block_invalid = true;
                  break;
                }
              }
            }
            if (!current_block_invalid) {
              nand_ftl_block_map_[logical_block] = static_cast<std::uint16_t>(physical_block);
            }
          }
        }
        nand_ftl_block_map_ready_ = true;
      }

      const auto logical_row = page_base / kNandPageSize;
      const auto logical_column = page_base % kNandPageSize;
      if (logical_column < kNandPageDataSize) {
        const auto logical_sector =
            logical_row * kNandSectorsPerPage + logical_column / (kNandPageDataSize / kNandSectorsPerPage);
        const auto logical_block = logical_sector / kNandSectorsPerFtlBlock;
        const auto sector_in_block = logical_sector % kNandSectorsPerFtlBlock;
        if (logical_block < nand_ftl_block_map_.size() && nand_ftl_block_map_[logical_block] != 0) {
          const auto physical_sector =
              static_cast<std::uint64_t>(nand_ftl_block_map_[logical_block]) * kNandSectorsPerFtlBlock +
              sector_in_block;
          selected = static_cast<std::uint64_t>(nand_dump_base_offset_) +
                     (physical_sector / kNandSectorsPerPage) * kNandPageSize +
                     (physical_sector % kNandSectorsPerPage) * (kNandPageDataSize / kNandSectorsPerPage) +
                     (logical_column % (kNandPageDataSize / kNandSectorsPerPage));
        }
      } else if (logical_column < kNandPageSize) {
        const auto spare_column = logical_column - kNandPageDataSize;
        const auto logical_sector =
            logical_row * kNandSectorsPerPage + spare_column / (kNandPageSpareSize / kNandSectorsPerPage);
        const auto logical_block = logical_sector / kNandSectorsPerFtlBlock;
        const auto sector_in_block = logical_sector % kNandSectorsPerFtlBlock;
        if (logical_block < nand_ftl_block_map_.size() && nand_ftl_block_map_[logical_block] != 0) {
          const auto physical_sector =
              static_cast<std::uint64_t>(nand_ftl_block_map_[logical_block]) * kNandSectorsPerFtlBlock +
              sector_in_block;
          selected = static_cast<std::uint64_t>(nand_dump_base_offset_) +
                     (physical_sector / kNandSectorsPerPage) * kNandPageSize + kNandPageDataSize +
                     (physical_sector % kNandSectorsPerPage) * (kNandPageSpareSize / kNandSectorsPerPage) +
                     (spare_column % (kNandPageSpareSize / kNandSectorsPerPage));
        }
      }
      cached = nand_resource_page_map_.emplace(page_base, selected).first;
    }
    dump_offset = cached->second + page_offset;
    nand_remap_score_ = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(512u, cached->second < nand_dump_.size()
                                          ? std::count_if(nand_dump_.begin() + static_cast<std::ptrdiff_t>(cached->second),
                                                          nand_dump_.begin() + static_cast<std::ptrdiff_t>(
                                                                                   std::min<std::uint64_t>(
                                                                                       cached->second + 512u,
                                                                                       nand_dump_.size())),
                                                          [](std::uint8_t value) { return value != 0xffu; })
                                          : 0u));
  } else {
    nand_remap_score_ = 0;
  }
  nand_effective_offset_ = dump_offset;
  if (dump_offset >= nand_dump_.size()) {
    return 0xff;
  }
  return nand_dump_[static_cast<std::size_t>(dump_offset)];
}

void Bus::trace_nand_read(const char *kind, std::uint32_t row, std::uint32_t column, std::uint32_t physical_offset) {
  if (nand_trace_ == nullptr) {
    return;
  }
  (*nand_trace_) << kind << " row=0x" << std::hex << std::setw(6) << std::setfill('0') << row
                 << " column=0x" << std::setw(4) << column
                 << " offset=0x" << std::setw(8) << physical_offset
                 << " dump_size=0x" << std::setw(8) << static_cast<std::uint32_t>(nand_dump_.size())
                 << std::dec << std::setfill(' ') << "\n";
}

void Bus::update_nand_read_offset() {
  std::uint32_t column = 0;
  std::uint32_t row = 0;
  if (nand_address_count_ >= 5) {
    column = static_cast<std::uint32_t>(nand_address_[0]) |
             (static_cast<std::uint32_t>(nand_address_[1]) << 8);
    row = static_cast<std::uint32_t>(nand_address_[2]) |
          (static_cast<std::uint32_t>(nand_address_[3]) << 8) |
          (static_cast<std::uint32_t>(nand_address_[4]) << 16);
  } else if (nand_address_count_ >= 4) {
    column = nand_address_[0];
    row = static_cast<std::uint32_t>(nand_address_[1]) |
          (static_cast<std::uint32_t>(nand_address_[2]) << 8) |
          (static_cast<std::uint32_t>(nand_address_[3]) << 16);
  } else if (nand_address_count_ >= 2) {
    column = nand_address_[0];
    row = nand_address_[1];
  }
  nand_current_row_ = row;
  nand_read_offset_ = row * (kNandPageDataSize + kNandPageSpareSize) + column;
  nand_direct_read_serial_ += 1;
  nand_direct_read_preview_count_ = 0;
  trace_nand_read("read", row, column, nand_read_offset_);
}

void Bus::update_nand_random_read_offset() {
  std::uint32_t column = 0;
  if (nand_address_count_ >= 2) {
    column = static_cast<std::uint32_t>(nand_address_[0]) |
             (static_cast<std::uint32_t>(nand_address_[1]) << 8);
  } else if (nand_address_count_ >= 1) {
    column = nand_address_[0];
  }
  nand_read_offset_ = nand_current_row_ * (kNandPageDataSize + kNandPageSpareSize) + column;
  nand_direct_read_serial_ += 1;
  nand_direct_read_preview_count_ = 0;
  trace_nand_read("random", nand_current_row_, column, nand_read_offset_);
}

void Bus::update_nand_spare_read_offset() {
  std::uint32_t column = 0;
  std::uint32_t row = 0;
  if (nand_address_count_ >= 5) {
    column = static_cast<std::uint32_t>(nand_address_[0]) |
             (static_cast<std::uint32_t>(nand_address_[1]) << 8);
    row = static_cast<std::uint32_t>(nand_address_[2]) |
          (static_cast<std::uint32_t>(nand_address_[3]) << 8) |
          (static_cast<std::uint32_t>(nand_address_[4]) << 16);
  } else if (nand_address_count_ >= 4) {
    column = nand_address_[0];
    row = static_cast<std::uint32_t>(nand_address_[1]) |
          (static_cast<std::uint32_t>(nand_address_[2]) << 8) |
          (static_cast<std::uint32_t>(nand_address_[3]) << 16);
  } else if (nand_address_count_ >= 2) {
    column = nand_address_[0];
    row = nand_address_[1];
  }
  nand_read_offset_ = row * (kNandPageDataSize + kNandPageSpareSize) + kNandPageDataSize + column;
  nand_direct_read_serial_ += 1;
  nand_direct_read_preview_count_ = 0;
  trace_nand_read("spare", row, column, nand_read_offset_);
}

std::uint8_t Bus::nand_ecc_parity_byte(std::uint32_t address) const {
  const auto area = (address >= kNandEccParityBase + 3u) ? 1u : 0u;
  const auto offset = (address - kNandEccParityBase) % 3u;
  const auto &ecc = nand_ecc_areas_[area];

  if (offset == 0) {
    return static_cast<std::uint8_t>(0x03u | ((ecc.cp & 0x3fu) << 2));
  }
  if (offset == 1) {
    return static_cast<std::uint8_t>(ecc.lp & 0xffu);
  }
  return static_cast<std::uint8_t>((ecc.lp >> 8) & 0xffu);
}

void Bus::reset_nand_ecc() {
  nand_ecc_enable_ = 0;
  nand_ecc_ready_ = false;
  nand_ecc_byte_count_ = 0;
  for (auto &area : nand_ecc_areas_) {
    area.cp = 0x3f;
    area.lp = 0xffff;
    area.count = 0;
  }
}

void Bus::update_nand_ecc(std::uint8_t value) {
  if (nand_ecc_byte_count_ >= 512u) {
    nand_ecc_ready_ = true;
    return;
  }

  auto &area = nand_ecc_areas_[nand_ecc_byte_count_ / 256u];
  const auto bit = [&](unsigned index) -> std::uint8_t {
    return static_cast<std::uint8_t>((value >> index) & 0x01u);
  };
  const std::uint8_t d0 = bit(0);
  const std::uint8_t d1 = bit(1);
  const std::uint8_t d2 = bit(2);
  const std::uint8_t d3 = bit(3);
  const std::uint8_t d4 = bit(4);
  const std::uint8_t d5 = bit(5);
  const std::uint8_t d6 = bit(6);
  const std::uint8_t d7 = bit(7);
  const std::uint8_t cp_delta =
      static_cast<std::uint8_t>(((d0 ^ d2 ^ d4 ^ d6) << 0) |
                                ((d1 ^ d3 ^ d5 ^ d7) << 1) |
                                ((d0 ^ d1 ^ d4 ^ d5) << 2) |
                                ((d2 ^ d3 ^ d6 ^ d7) << 3) |
                                ((d0 ^ d1 ^ d2 ^ d3) << 4) |
                                ((d4 ^ d5 ^ d6 ^ d7) << 5));
  area.cp = static_cast<std::uint8_t>((area.cp ^ cp_delta) & 0x3fu);

  const std::uint8_t dall = static_cast<std::uint8_t>(d0 ^ d1 ^ d2 ^ d3 ^ d4 ^ d5 ^ d6 ^ d7);
  if (dall != 0) {
    for (unsigned bit_index = 0; bit_index < 8; ++bit_index) {
      const auto count_bit = static_cast<std::uint16_t>((area.count >> bit_index) & 0x01u);
      if (count_bit == 0) {
        area.lp = static_cast<std::uint16_t>(area.lp ^ (1u << (bit_index * 2u)));
      } else {
        area.lp = static_cast<std::uint16_t>(area.lp ^ (1u << (bit_index * 2u + 1u)));
      }
    }
  }
  area.count = static_cast<std::uint16_t>(area.count + 1u);

  nand_ecc_byte_count_ = static_cast<std::uint16_t>(nand_ecc_byte_count_ + 1u);
  if (nand_ecc_byte_count_ >= 512u) {
    nand_ecc_ready_ = true;
  }
}

bool Bus::should_auto_trigger_hsdma_on_enable(std::size_t channel) const {
  if (channel != 2u) {
    return false;
  }

  const auto base = channel * kHsdmaChannelStride;
  const auto read_reg16 = [&](std::size_t offset) -> std::uint16_t {
    return static_cast<std::uint16_t>(hsdma_regs_[offset] |
                                      (static_cast<std::uint16_t>(hsdma_regs_[offset + 1]) << 8));
  };

  const auto counter = read_reg16(base + 0x00);
  const auto control = read_reg16(base + 0x02);
  const auto source_low = read_reg16(base + 0x04);
  const auto source_high = read_reg16(base + 0x06);
  const auto dest_high = read_reg16(base + 0x0a);

  const bool dual_address = (control & 0x8000u) != 0;
  const auto transfer_mode = static_cast<std::uint8_t>((dest_high >> 14) & 0x03u);
  const auto source_inc_mode = static_cast<std::uint8_t>((source_high >> 12) & 0x03u);
  const auto dest_inc_mode = static_cast<std::uint8_t>((dest_high >> 12) & 0x03u);
  const bool byte_width = (source_high & 0x4000u) == 0;
  const auto source = static_cast<std::uint32_t>(((source_high & 0x0fffu) << 16) | source_low);

  return dual_address && transfer_mode == 0x01u && byte_width && source_inc_mode == 0x00u &&
         (dest_inc_mode == 0x02u || dest_inc_mode == 0x03u) && counter != 0 &&
         source == kNandDataAddress;
}

void Bus::run_hsdma_channel(std::size_t channel) {
  if (channel >= kHsdmaChannelCount) {
    return;
  }

  const auto base = channel * kHsdmaChannelStride;
  const auto read_reg16 = [&](std::size_t offset) -> std::uint16_t {
    return static_cast<std::uint16_t>(hsdma_regs_[offset] |
                                      (static_cast<std::uint16_t>(hsdma_regs_[offset + 1]) << 8));
  };
  const auto write_reg16 = [&](std::size_t offset, std::uint16_t value) {
    hsdma_regs_[offset] = static_cast<std::uint8_t>(value & 0xffu);
    hsdma_regs_[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xffu);
  };
  const auto advance = [](std::uint32_t address, std::uint8_t mode, std::uint32_t amount) -> std::uint32_t {
    if (mode == 0x01u) {
      return address - amount;
    }
    if (mode == 0x02u || mode == 0x03u) {
      return address + amount;
    }
    return address;
  };

  const auto counter = read_reg16(base + 0x00);
  const auto control = read_reg16(base + 0x02);
  const auto source_low = read_reg16(base + 0x04);
  const auto source_high = read_reg16(base + 0x06);
  const auto dest_low = read_reg16(base + 0x08);
  const auto dest_high = read_reg16(base + 0x0a);

  const bool dual_address = (control & 0x8000u) != 0;
  const auto transfer_mode = static_cast<std::uint8_t>((dest_high >> 14) & 0x03u);
  const auto width = (source_high & 0x4000u) != 0 ? 2u : 1u;
  const auto source_step = static_cast<std::uint32_t>(width);
  const auto dest_step = static_cast<std::uint32_t>(width);
  const auto source_inc_mode = static_cast<std::uint8_t>((source_high >> 12) & 0x03u);
  const auto dest_inc_mode = static_cast<std::uint8_t>((dest_high >> 12) & 0x03u);

  std::uint64_t units = 0;
  if (transfer_mode == 0x02u) {
    const auto block_length = static_cast<std::uint64_t>(counter & 0xffu);
    auto block_count =
        static_cast<std::uint64_t>(((control & 0x00ffu) << 8) | ((counter >> 8) & 0x00ffu));
    if (block_count == 0) {
      block_count = 0x10000u;
    }
    units = block_length * block_count;
  } else if (transfer_mode != 0x03u) {
    units = static_cast<std::uint64_t>(((control & 0x00ffu) << 16) | counter);
    if (units == 0) {
      units = 0x1000000u;
    }
  }

  auto source = static_cast<std::uint32_t>(((source_high & 0x0fffu) << 16) | source_low);
  auto dest = static_cast<std::uint32_t>(((dest_high & 0x0fffu) << 16) | dest_low);
  const auto initial_source = source;
  const auto initial_dest = dest;

  ++hsdma_run_count_;
  last_hsdma_pc_ = current_pc_;
  last_hsdma_source_ = initial_source;
  last_hsdma_dest_ = initial_dest;
  last_hsdma_bytes_ = dual_address ? units * width : 0;
  if (initial_source == kNandDataAddress) {
    last_hsdma_nand_offset_start_ = nand_read_offset_;
    last_hsdma_nand_offset_end_ = nand_read_offset_;
    last_hsdma_nand_effective_start_ = nand_effective_offset_;
    last_hsdma_nand_effective_end_ = nand_effective_offset_;
    last_hsdma_nand_bytes_.fill(0);
  }

  if (dual_address) {
    const auto bytes = units * width;
    const auto source_offset = static_cast<std::uint64_t>(source) - kInternalVramBase;
    const auto dest_offset = static_cast<std::uint64_t>(dest) - kInternalVramBase;
    const bool source_in_vram = source >= kInternalVramBase && source_offset <= vram_.size() &&
                                bytes <= vram_.size() - source_offset;
    const bool dest_in_vram = dest >= kInternalVramBase && dest_offset <= vram_.size() &&
                              bytes <= vram_.size() - dest_offset;
    const bool forward_contiguous =
        (source_inc_mode == 0x02u || source_inc_mode == 0x03u) &&
        (dest_inc_mode == 0x02u || dest_inc_mode == 0x03u);
    // The 9288T display driver copies a complete 9600-byte 2-bpp page from
    // 0x003c2580 to 0x003c0000 on almost every repaint. Routing every byte
    // through read8/write8 repeats region decoding and executable-page checks
    // 19,200 times per repaint, which creates visible host-side stalls during
    // keyboard-driven redraws. Pure, forward VRAM transfers have no device I/O
    // side effects, so perform the same copy in bulk. Avoid the dest-inside-
    // source overlap case because the original DMA loop has forward-copy
    // semantics there, whereas memmove deliberately copies backwards.
    const bool bulk_vram_copy =
        forward_contiguous && source_in_vram && dest_in_vram &&
        (dest <= source || static_cast<std::uint64_t>(dest) >= static_cast<std::uint64_t>(source) + bytes);
    if (bulk_vram_copy) {
      auto *const destination = vram_.data() + static_cast<std::size_t>(dest_offset);
      const auto *const source_bytes = vram_.data() + static_cast<std::size_t>(source_offset);
      std::memmove(destination, source_bytes, static_cast<std::size_t>(bytes));
      note_executable_write(Region::Vram, static_cast<std::size_t>(dest_offset),
                            static_cast<std::size_t>(bytes));
      if (bus_access_observation_enabled_) {
        bus_read8_count_ += bytes;
        bus_write8_count_ += bytes;
        bus_vram_access_count_ += bytes * 2u;
      }
      vram_write_bytes_ += bytes;
      vram_non_ff_write_bytes_ += static_cast<std::uint64_t>(
          std::count_if(destination, destination + static_cast<std::size_t>(bytes),
                        [](std::uint8_t value) { return value != 0xffu; }));
      if (bytes != 0) {
        last_vram_write_pc_ = current_pc_;
        last_vram_write_address_ = dest + static_cast<std::uint32_t>(bytes - 1u);
        last_vram_write_value_ = destination[static_cast<std::size_t>(bytes - 1u)];
      }
      source += static_cast<std::uint32_t>(bytes);
      dest += static_cast<std::uint32_t>(bytes);
    } else {
      std::uint32_t nand_preview_index = 0;
      for (std::uint64_t unit = 0; unit < units; ++unit) {
        for (std::uint32_t byte = 0; byte < width; ++byte) {
          const auto value = read8(source + byte);
          if (source + byte == kNandDataAddress) {
            if (nand_preview_index == 0) {
              last_hsdma_nand_effective_start_ = nand_effective_offset_;
            }
            if (nand_preview_index < last_hsdma_nand_bytes_.size()) {
              last_hsdma_nand_bytes_[nand_preview_index] = value;
            }
            ++nand_preview_index;
            last_hsdma_nand_offset_end_ = nand_read_offset_;
            last_hsdma_nand_effective_end_ = nand_effective_offset_;
          }
          write8(dest + byte, value);
        }
        source = advance(source, source_inc_mode, source_step);
        dest = advance(dest, dest_inc_mode, dest_step);
      }
    }

    write_reg16(base + 0x04, static_cast<std::uint16_t>(source & 0xffffu));
    write_reg16(base + 0x06,
                static_cast<std::uint16_t>((source_high & 0xf000u) | ((source >> 16) & 0x0fffu)));
    write_reg16(base + 0x08, static_cast<std::uint16_t>(dest & 0xffffu));
    write_reg16(base + 0x0a, static_cast<std::uint16_t>((dest_high & 0xf000u) | ((dest >> 16) & 0x0fffu)));
  }

  if (transfer_mode == 0x02u) {
    hsdma_regs_[base + 0x01] = 0;
    hsdma_regs_[base + 0x02] = 0;
  } else if (transfer_mode != 0x03u) {
    write_reg16(base + 0x00, 0);
    write_reg16(base + 0x02, static_cast<std::uint16_t>(control & 0xff00u));
  }

  hsdma_regs_[base + 0x0c] = static_cast<std::uint8_t>(hsdma_regs_[base + 0x0c] & ~0x01u);
  hsdma_regs_[base + 0x0e] = static_cast<std::uint8_t>(hsdma_regs_[base + 0x0e] & ~0x01u);
}

void Bus::log_unknown(UnknownAccess::Kind kind, std::uint32_t address, std::uint32_t value) {
  if (unknown_access_limit_ != 0 && unknown_accesses_.size() >= unknown_access_limit_) {
    suppressed_unknown_access_count_ += 1;
    unknown_accesses_.erase(unknown_accesses_.begin());
  }
  unknown_accesses_.push_back({kind, address, value});
}

void Bus::note_vram_write(std::uint32_t address, std::uint8_t value) {
  ++vram_write_bytes_;
  if (value != 0xffu) {
    ++vram_non_ff_write_bytes_;
  }
  last_vram_write_pc_ = current_pc_;
  last_vram_write_address_ = address;
  last_vram_write_value_ = value;
}

std::string describe_unknown_access(const UnknownAccess &access) {
  const char *kind = "unknown";
  switch (access.kind) {
  case UnknownAccess::Kind::Fetch16:
    kind = "fetch16";
    break;
  case UnknownAccess::Kind::Read8:
    kind = "read8";
    break;
  case UnknownAccess::Kind::Read16:
    kind = "read16";
    break;
  case UnknownAccess::Kind::Read32:
    kind = "read32";
    break;
  case UnknownAccess::Kind::Write8:
    kind = "write8";
    break;
  case UnknownAccess::Kind::Write16:
    kind = "write16";
    break;
  case UnknownAccess::Kind::Write32:
    kind = "write32";
    break;
  }

  std::ostringstream out;
  out << kind << " @ 0x" << std::hex << std::setw(8) << std::setfill('0') << access.address;
  if (access.kind == UnknownAccess::Kind::Write8 || access.kind == UnknownAccess::Kind::Write16 ||
      access.kind == UnknownAccess::Kind::Write32) {
    out << " = 0x" << std::setw(8) << access.value;
  }
  return out.str();
}

} // namespace c33
