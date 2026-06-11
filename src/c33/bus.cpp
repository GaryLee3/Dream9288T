#include "c33/bus.hpp"

#include <iomanip>
#include <sstream>
#include <utility>

namespace c33 {

namespace {

constexpr std::uint32_t kPort2Data = 0x000402d9u;
constexpr std::uint32_t kPort2Ext = 0x000402dau;
constexpr std::uint32_t kAreaAccess = 0x00048131u;
constexpr std::uint32_t kP51Data = 0x00300022u;
constexpr std::uint32_t kP34P35Function = 0x00300047u;
constexpr std::uint32_t kP51Function = 0x0030004au;
constexpr std::uint32_t kPeripheralRegsBase = 0x00040000u;
constexpr std::uint32_t kBusControlRegsBase = 0x00048100u;
constexpr std::uint32_t kExtendedIoRegsBase = 0x00300000u;
constexpr std::uint32_t kLcdcRegsBase = 0x00380000u;
constexpr std::uint32_t kLcdcStatusLow = 0x00380014u;
constexpr std::uint32_t kLcdcStatusHigh = 0x00380015u;
constexpr std::uint32_t kBusArbiterRegsBase = 0x00390000u;
constexpr std::uint32_t kBusArbiterWaitControl = 0x00390002u;
constexpr std::uint32_t kHsdmaTriggerSetupBase = 0x00040298u;
constexpr std::uint32_t kHsdmaSoftwareTrigger = 0x0004029au;
constexpr std::uint32_t kUsbRegsBase = 0x01000000u;
constexpr std::uint32_t kNandCeSelect = 0x00300100u;
constexpr std::uint32_t kNandEccReady = 0x00300101u;
constexpr std::uint32_t kNandEccEnable = 0x00300102u;
constexpr std::uint32_t kNandMode = 0x00300103u;
constexpr std::uint32_t kNandEccParityBase = 0x00300104u;
constexpr std::uint32_t kNandEccParityEnd = 0x00300109u;
constexpr std::uint32_t kNandDataAddress = 0x04000000u;
constexpr std::uint32_t kNandPageDataSize = 2048u;
constexpr std::uint32_t kNandPageSpareSize = 64u;
constexpr std::uint32_t kExternalLowBase = kUsbRegsBase + 0x100u;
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
constexpr std::size_t kUsbCpuJoinRead = 0x80u;
constexpr std::size_t kUsbCpuJoinWrite = 0x81u;
constexpr std::size_t kUsbCpuFifoAccess = 0x82u;
constexpr std::size_t kUsbCpuFifoData = 0x83u;
constexpr std::size_t kUsbCpuReadRemainHigh = 0x84u;
constexpr std::size_t kUsbCpuReadRemainLow = 0x85u;
constexpr std::size_t kUsbCpuWriteRemainHigh = 0x86u;
constexpr std::size_t kUsbCpuWriteRemainLow = 0x87u;
constexpr std::size_t kUsbCpuFifoCapacity = 1024u;
constexpr std::uint32_t kSerialBase0 = 0x000401e0u;
constexpr std::uint32_t kSerialBase1 = 0x000401e5u;
constexpr std::uint32_t kSerialBase2 = 0x000401f0u;
constexpr std::uint32_t kSerialBase3 = 0x000401f5u;
constexpr std::uint8_t kSerialStatusErrorMask = 0x1cu;
constexpr std::uint8_t kSerialStatusTdbEmpty = 0x02u;
constexpr std::uint8_t kSerialIrdaMask = 0x1fu;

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

bool serial_register(std::uint32_t address, std::uint32_t &offset) {
  for (const auto candidate : {kSerialBase0, kSerialBase1, kSerialBase2, kSerialBase3}) {
    if (address >= candidate && address < candidate + 5u) {
      offset = address - candidate;
      return true;
    }
  }
  return false;
}

} // namespace

Bus::Bus(std::size_t ram_size) : ram_(ram_size, 0), vram_(kInternalVramSize, 0) {
  bus_arbiter_regs_[kBusArbiterWaitControl - kBusArbiterRegsBase] = 0x0f;
  sdram_regs_[kSdramSelfRefreshLow] = 0x7f;
}

void Bus::set_rom(std::vector<std::uint8_t> rom) {
  rom_ = std::move(rom);
}

void Bus::set_nand_dump(std::vector<std::uint8_t> dump) {
  nand_dump_ = std::move(dump);
  nand_read_offset_ = 0;
  nand_address_.fill(0);
  nand_address_count_ = 0;
  nand_id_index_ = 0;
  nand_mode_ = NandMode::Idle;
  reset_nand_ecc();
}

void Bus::set_sdram_size(std::size_t size) {
  sdram_.assign(size, 0);
  external_low_.assign(size == 0 ? 0 : kExternalLowSize, 0);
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

void Bus::clear_unknown_accesses() {
  unknown_accesses_.clear();
  suppressed_unknown_access_count_ = 0;
}

std::uint16_t Bus::fetch16(std::uint32_t address) {
  std::size_t offset = 0;
  switch (region_for(address, 2, offset)) {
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
  switch (region_for(address, 1, offset)) {
  case Region::Ram:
    return ram_[offset];
  case Region::Vram:
    return vram_[offset];
  case Region::Sdram:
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
  switch (region_for(address, 2, offset)) {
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
  switch (region_for(address, 4, offset)) {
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
  switch (region_for(address, 1, offset)) {
  case Region::Ram:
    ram_[offset] = value;
    return;
  case Region::Vram:
    vram_[offset] = value;
    return;
  case Region::Sdram:
    sdram_[offset] = value;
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
  switch (region_for(address, 2, offset)) {
  case Region::Ram:
    ram_[offset] = static_cast<std::uint8_t>(value & 0xff);
    ram_[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xff);
    return;
  case Region::Vram:
    vram_[offset] = static_cast<std::uint8_t>(value & 0xff);
    vram_[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xff);
    return;
  case Region::Sdram:
    sdram_[offset] = static_cast<std::uint8_t>(value & 0xff);
    sdram_[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xff);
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
  std::size_t offset = 0;
  switch (region_for(address, 4, offset)) {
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
    return;
  case Region::Sdram:
    sdram_[offset] = static_cast<std::uint8_t>(value & 0xff);
    sdram_[offset + 1] = static_cast<std::uint8_t>((value >> 8) & 0xff);
    sdram_[offset + 2] = static_cast<std::uint8_t>((value >> 16) & 0xff);
    sdram_[offset + 3] = static_cast<std::uint8_t>((value >> 24) & 0xff);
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

Bus::Region Bus::region_for(std::uint32_t address, std::size_t width, std::size_t &offset) const {
  const auto in_region = [&](std::uint32_t base, std::size_t size) -> bool {
    if (width > size || address < base) {
      return false;
    }
    const std::uint32_t relative = address - base;
    return relative <= size - width;
  };

  if (in_region(kRamBase, ram_.size())) {
    offset = address - kRamBase;
    return Region::Ram;
  }
  if (in_region(kInternalVramBase, vram_.size())) {
    offset = address - kInternalVramBase;
    return Region::Vram;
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
  if (address >= kSdramRegsBase && address < kSdramRegsBase + sdram_regs_.size()) {
    return true;
  }
  if (address >= kLcdcRegsBase && address < kLcdcRegsBase + lcdc_regs_.size()) {
    return true;
  }
  if (address >= kBusArbiterRegsBase && address < kBusArbiterRegsBase + bus_arbiter_regs_.size()) {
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
    return !nand_dump_.empty();
  default:
    return address >= kNandEccParityBase && address <= kNandEccParityEnd;
  }
}

std::uint8_t Bus::read_io8(std::uint32_t address) {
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
    return static_cast<std::uint8_t>(port2_data_ | 0x40u);
  case kPort2Ext:
    return port2_ext_;
  case kAreaAccess:
    return area_access_;
  case kP51Data:
    return p51_data_;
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
    return read_nand8();
  default:
    if (address >= kNandEccParityBase && address <= kNandEccParityEnd) {
      return nand_ecc_parity_byte(address);
    }
    {
      std::uint32_t serial_offset = 0;
      if (serial_register(address, serial_offset)) {
        auto &reg = peripheral_regs_[address - kPeripheralRegsBase];
        if (serial_offset == 1u) {
          return 0;
        }
        if (serial_offset == 2u) {
          return static_cast<std::uint8_t>((reg & kSerialStatusErrorMask) | kSerialStatusTdbEmpty);
        }
        if (serial_offset == 4u) {
          return static_cast<std::uint8_t>(reg & kSerialIrdaMask);
        }
        return reg;
      }
    }
    if (address >= kPeripheralRegsBase && address < kPeripheralRegsBase + peripheral_regs_.size()) {
      return peripheral_regs_[address - kPeripheralRegsBase];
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
      if ((value & 0x04u) != 0) {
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
      if ((hsdma_regs_[channel_base + 0x0e] & 0x01u) != 0) {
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
    write_nand8(value);
    return;
  default:
    {
      std::uint32_t serial_offset = 0;
      if (serial_register(address, serial_offset)) {
        auto &reg = peripheral_regs_[address - kPeripheralRegsBase];
        if (serial_offset == 1u) {
          return;
        }
        if (serial_offset == 2u) {
          reg = static_cast<std::uint8_t>(reg & value & kSerialStatusErrorMask);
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
    if (address >= kPeripheralRegsBase && address < kPeripheralRegsBase + peripheral_regs_.size()) {
      peripheral_regs_[address - kPeripheralRegsBase] = value;
      return;
    }
    if (address >= kBusControlRegsBase && address < kBusControlRegsBase + bus_control_regs_.size()) {
      bus_control_regs_[address - kBusControlRegsBase] = value;
      return;
    }
    if (address >= kExtendedIoRegsBase && address < kExtendedIoRegsBase + extended_io_regs_.size()) {
      extended_io_regs_[address - kExtendedIoRegsBase] = value;
      return;
    }
    return;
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
    const auto value = nand_byte_at(nand_read_offset_);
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
      return;
    case 0x30:
      update_nand_read_offset();
      nand_mode_ = NandMode::ReadData;
      return;
    case 0x35:
      update_nand_read_offset();
      nand_mode_ = NandMode::ReadData;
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
      return;
    case 0x85:
      nand_mode_ = NandMode::ProgramSetup;
      nand_address_.fill(0);
      nand_address_count_ = 0;
      return;
    case 0x90:
      nand_mode_ = NandMode::ReadId;
      nand_id_index_ = 0;
      nand_address_.fill(0);
      nand_address_count_ = 0;
      return;
    case 0x10:
      nand_mode_ = NandMode::ReadStatus;
      return;
    case 0x60:
      nand_mode_ = NandMode::EraseSetup;
      nand_address_.fill(0);
      nand_address_count_ = 0;
      return;
    case 0xd0:
      nand_mode_ = NandMode::ReadStatus;
      return;
    case 0xff:
      nand_mode_ = NandMode::Idle;
      nand_address_.fill(0);
      nand_address_count_ = 0;
      nand_id_index_ = 0;
      nand_read_offset_ = 0;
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
  }

  if (nand_ecc_enable_ != 0) {
    update_nand_ecc(value);
  }
}

std::uint8_t Bus::nand_byte_at(std::uint32_t physical_offset) const {
  if (nand_dump_.empty()) {
    return 0xff;
  }

  if (physical_offset >= nand_dump_.size()) {
    return 0xff;
  }
  return nand_dump_[physical_offset];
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
  nand_read_offset_ = row * (kNandPageDataSize + kNandPageSpareSize) + column;
}

void Bus::update_nand_spare_read_offset() {
  std::uint32_t column = 0;
  std::uint32_t row = 0;
  if (nand_address_count_ >= 4) {
    column = nand_address_[0];
    row = static_cast<std::uint32_t>(nand_address_[1]) |
          (static_cast<std::uint32_t>(nand_address_[2]) << 8) |
          (static_cast<std::uint32_t>(nand_address_[3]) << 16);
  } else if (nand_address_count_ >= 2) {
    column = nand_address_[0];
    row = nand_address_[1];
  }
  nand_read_offset_ = row * (kNandPageDataSize + kNandPageSpareSize) + kNandPageDataSize + column;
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

  if (dual_address) {
    for (std::uint64_t unit = 0; unit < units; ++unit) {
      for (std::uint32_t byte = 0; byte < width; ++byte) {
        const auto value = read8(source + byte);
        write8(dest + byte, value);
      }
      source = advance(source, source_inc_mode, source_step);
      dest = advance(dest, dest_inc_mode, dest_step);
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
