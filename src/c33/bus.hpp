#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace c33 {

struct UnknownAccess {
  enum class Kind { Fetch16, Read8, Read16, Read32, Write8, Write16, Write32 };

  Kind kind;
  std::uint32_t address;
  std::uint32_t value;
};

class Bus {
public:
  static constexpr std::uint32_t kRamBase = 0x00000000u;
  static constexpr std::uint32_t kRamSize = 16u * 1024u;
  static constexpr std::uint32_t kRomBase = 0x00c00000u;
  static constexpr std::uint32_t kInternalVramBase = 0x003c0000u;
  static constexpr std::uint32_t kInternalVramSize = 40u * 1024u;
  static constexpr std::uint32_t kExternalSdramBase = 0x02000000u;

  explicit Bus(std::size_t ram_size = kRamSize);

  void set_rom(std::vector<std::uint8_t> rom);
  void set_nand_dump(std::vector<std::uint8_t> dump);
  void set_sdram_size(std::size_t size);
  void set_unknown_access_limit(std::size_t limit);
  void clear_unknown_accesses();

  [[nodiscard]] const std::vector<std::uint8_t> &ram() const { return ram_; }
  [[nodiscard]] std::vector<std::uint8_t> &ram() { return ram_; }
  [[nodiscard]] const std::vector<std::uint8_t> &vram() const { return vram_; }
  [[nodiscard]] std::vector<std::uint8_t> &vram() { return vram_; }
  [[nodiscard]] const std::vector<std::uint8_t> &sdram() const { return sdram_; }
  [[nodiscard]] std::vector<std::uint8_t> &sdram() { return sdram_; }
  [[nodiscard]] const std::vector<std::uint8_t> &rom() const { return rom_; }
  [[nodiscard]] const std::vector<UnknownAccess> &unknown_accesses() const { return unknown_accesses_; }
  [[nodiscard]] std::uint64_t suppressed_unknown_access_count() const { return suppressed_unknown_access_count_; }

  [[nodiscard]] std::uint16_t fetch16(std::uint32_t address);
  [[nodiscard]] std::uint8_t read8(std::uint32_t address);
  [[nodiscard]] std::uint16_t read16(std::uint32_t address);
  [[nodiscard]] std::uint32_t read32(std::uint32_t address);

  void write8(std::uint32_t address, std::uint8_t value);
  void write16(std::uint32_t address, std::uint16_t value);
  void write32(std::uint32_t address, std::uint32_t value);

private:
  enum class Region { Ram, Vram, Sdram, ExternalLow, Rom, Unknown };
  enum class NandMode { Idle, ReadId, ReadStatus, ReadSetup, ReadSpareSetup, ReadData, ProgramSetup, EraseSetup };
  struct NandEccArea {
    std::uint8_t cp = 0x3f;
    std::uint16_t lp = 0xffff;
    std::uint16_t count = 0;
  };

  [[nodiscard]] Region region_for(std::uint32_t address, std::size_t width, std::size_t &offset) const;
  [[nodiscard]] bool is_handled_io8(std::uint32_t address) const;
  [[nodiscard]] std::uint8_t read_io8(std::uint32_t address);
  void write_io8(std::uint32_t address, std::uint8_t value);
  [[nodiscard]] std::uint8_t read_nand8();
  void write_nand8(std::uint8_t value);
  [[nodiscard]] std::uint8_t nand_byte_at(std::uint32_t physical_offset) const;
  [[nodiscard]] std::uint8_t nand_ecc_parity_byte(std::uint32_t address) const;
  void update_nand_read_offset();
  void update_nand_spare_read_offset();
  void reset_nand_ecc();
  void update_nand_ecc(std::uint8_t value);
  void run_hsdma_channel(std::size_t channel);
  void log_unknown(UnknownAccess::Kind kind, std::uint32_t address, std::uint32_t value = 0);

  std::vector<std::uint8_t> ram_;
  std::vector<std::uint8_t> vram_;
  std::vector<std::uint8_t> sdram_;
  std::vector<std::uint8_t> external_low_;
  std::vector<std::uint8_t> rom_;
  std::vector<std::uint8_t> nand_dump_;
  std::uint32_t nand_read_offset_ = 0;
  std::array<std::uint8_t, 5> nand_address_{};
  std::uint8_t nand_address_count_ = 0;
  std::uint8_t nand_id_index_ = 0;
  NandMode nand_mode_ = NandMode::Idle;
  std::uint8_t port2_data_ = 0;
  std::uint8_t port2_ext_ = 0;
  std::uint8_t area_access_ = 0;
  std::uint8_t p51_data_ = 0;
  std::uint8_t p34_p35_function_ = 0;
  std::uint8_t p51_function_ = 0;
  std::uint8_t nand_ce_select_ = 0x80;
  std::uint8_t nand_ecc_enable_ = 0;
  bool nand_ecc_ready_ = false;
  std::uint16_t nand_ecc_byte_count_ = 0;
  std::array<NandEccArea, 2> nand_ecc_areas_{};
  std::uint8_t nand_mode_reg_ = 0;
  std::array<std::uint8_t, 0x400> peripheral_regs_{};
  std::array<std::uint8_t, 0x100> bus_control_regs_{};
  std::array<std::uint8_t, 0x1000> extended_io_regs_{};
  std::array<std::uint8_t, 0x900> lcdc_regs_{};
  std::array<std::uint8_t, 0x100> usb_regs_{};
  std::array<std::vector<std::uint8_t>, 5> usb_cpu_fifos_{};
  std::array<std::uint8_t, 0x100> bus_arbiter_regs_{};
  std::array<std::uint8_t, 0x12> sdram_regs_{};
  std::array<std::uint8_t, 2> hsdma_trigger_setup_{};
  std::array<std::uint8_t, 0x40> hsdma_regs_{};
  std::size_t unknown_access_limit_ = 0;
  std::uint64_t suppressed_unknown_access_count_ = 0;
  std::vector<UnknownAccess> unknown_accesses_;
};

std::string describe_unknown_access(const UnknownAccess &access);

} // namespace c33
