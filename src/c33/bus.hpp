#pragma once

#include "c33/vs1003.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <string>
#include <unordered_map>
#include <vector>

namespace c33 {

struct UnknownAccess {
  enum class Kind { Fetch16, Read8, Read16, Read32, Write8, Write16, Write32 };

  Kind kind;
  std::uint32_t address;
  std::uint32_t value;
};

struct InterruptRequest {
  std::uint8_t index = 0;
  std::uint8_t level = 0;
};

struct SerialOutputByte {
  std::uint8_t channel = 0;
  std::uint8_t value = 0;
};

struct NandDirtyRange {
  std::uint64_t offset = 0;
  std::uint64_t size = 0;
};

class Bus {
public:
  static constexpr std::uint32_t kRamBase = 0x00000000u;
  static constexpr std::uint32_t kRamSize = 16u * 1024u;
  static constexpr std::uint32_t kRomBase = 0x00c00000u;
  static constexpr std::uint32_t kInternalVramBase = 0x003c0000u;
  static constexpr std::uint32_t kInternalVramSize = 40u * 1024u;
  static constexpr std::uint32_t kExternalLowBase = 0x01000100u;
  static constexpr std::uint32_t kExternalSdramBase = 0x02000000u;
  static constexpr std::uint64_t kLcdcFrameCycles = 800000u;

  explicit Bus(std::size_t ram_size = kRamSize);

  void set_rom(std::vector<std::uint8_t> rom);
  void set_nand_dump(std::vector<std::uint8_t> dump);
  void set_nand_dump_base_offset(std::uint32_t offset);
  void set_nand_dump_base_start(std::uint32_t offset);
  void set_nand_dump_base_end(std::uint32_t offset);
  void set_nand_writable(bool writable);
  void set_nand_trace(std::ostream *trace);
  [[nodiscard]] const std::vector<std::uint8_t> &nand_dump() const { return nand_dump_; }
  [[nodiscard]] const std::vector<NandDirtyRange> &nand_dirty_ranges() const { return nand_dirty_ranges_; }
  std::vector<NandDirtyRange> take_nand_dirty_ranges();
  void set_sdram_size(std::size_t size);
  void set_unknown_access_limit(std::size_t limit);
  void clear_unknown_accesses();
  void advance_peripherals(std::uint64_t cycles);
  void advance_sleep_wakeup(std::uint64_t cycles);
  void refresh_input_interrupts();
  void set_key_input(std::uint8_t k5, std::uint8_t k6);
  void set_key6_input_bit(std::uint8_t bit, bool pressed);
  void set_key_matrix(std::uint8_t row, std::uint8_t column, bool pressed);
  [[nodiscard]] std::uint8_t key_scan_output() const { return key_scan_output_; }
  [[nodiscard]] std::uint8_t key_matrix_row(std::size_t row) const {
    return row < key_matrix_rows_.size() ? key_matrix_rows_[row] : 0xffu;
  }
  [[nodiscard]] std::uint8_t key_matrix_sample() const;
  [[nodiscard]] std::uint64_t key_scan_write_count() const { return key_scan_write_count_; }
  [[nodiscard]] std::uint64_t key_matrix_sample_read_count() const { return key_matrix_sample_read_count_; }
  [[nodiscard]] std::uint64_t key_matrix_cpu_sample_read_count() const {
    return key_matrix_cpu_sample_read_count_;
  }
  [[nodiscard]] std::uint64_t key_matrix_sample_change_count() const { return key_matrix_sample_change_count_; }
  [[nodiscard]] std::uint8_t last_key_scan_write() const { return last_key_scan_write_; }
  [[nodiscard]] std::uint8_t last_key_matrix_sample_read() const { return last_key_matrix_sample_read_; }
  [[nodiscard]] std::uint8_t last_key_matrix_cpu_sample_scan() const { return last_key_matrix_cpu_sample_scan_; }
  [[nodiscard]] std::uint64_t key_matrix_press_edge_count() const { return key_matrix_press_edge_count_; }
  [[nodiscard]] std::uint64_t key_matrix_release_edge_count() const { return key_matrix_release_edge_count_; }
  [[nodiscard]] std::uint8_t last_key_matrix_edge_row() const { return last_key_matrix_edge_row_; }
  [[nodiscard]] std::uint8_t last_key_matrix_edge_column() const { return last_key_matrix_edge_column_; }
  [[nodiscard]] bool last_key_matrix_edge_pressed() const { return last_key_matrix_edge_pressed_; }
  void set_port0_external_input(std::uint8_t low_mask, std::uint8_t high_mask);
  void set_pen_input(bool down, std::uint16_t x, std::uint16_t y,
                     std::uint16_t width = 160, std::uint16_t height = 240);
  void set_ttbr(std::uint32_t value);

  [[nodiscard]] const std::vector<std::uint8_t> &ram() const { return ram_; }
  [[nodiscard]] std::vector<std::uint8_t> &ram() { return ram_; }
  [[nodiscard]] const std::vector<std::uint8_t> &vram() const { return vram_; }
  [[nodiscard]] std::vector<std::uint8_t> &vram() { return vram_; }
  [[nodiscard]] const std::vector<std::uint8_t> &sdram() const { return sdram_; }
  [[nodiscard]] std::vector<std::uint8_t> &sdram() { return sdram_; }
  [[nodiscard]] const std::vector<std::uint8_t> &external_low() const { return external_low_; }
  [[nodiscard]] std::vector<std::uint8_t> &external_low() { return external_low_; }
  [[nodiscard]] const std::vector<std::uint8_t> &rom() const { return rom_; }
  [[nodiscard]] const std::vector<UnknownAccess> &unknown_accesses() const { return unknown_accesses_; }
  [[nodiscard]] std::uint64_t suppressed_unknown_access_count() const { return suppressed_unknown_access_count_; }
  [[nodiscard]] const std::vector<SerialOutputByte> &serial_output() const { return serial_output_; }
  [[nodiscard]] std::vector<InterruptRequest> interrupt_requests();
  [[nodiscard]] std::uint32_t ttbr() const;
  [[nodiscard]] std::uint8_t touch_last_command() const { return touch_last_command_; }
  [[nodiscard]] std::uint16_t touch_last_sample() const { return touch_last_sample_; }
  [[nodiscard]] std::uint8_t touch_command_bits() const { return touch_command_bits_; }
  [[nodiscard]] std::uint8_t touch_output_bits() const { return touch_output_bits_; }
  [[nodiscard]] bool touch_dout() const { return touch_dout_; }
  [[nodiscard]] bool pen_down() const { return pen_down_; }
  [[nodiscard]] std::uint16_t pen_raw_x() const { return pen_raw_x_; }
  [[nodiscard]] std::uint16_t pen_raw_y() const { return pen_raw_y_; }
  [[nodiscard]] vs1003::StreamKind vs1003_stream_kind() const { return vs1003_.stream_kind(); }
  // Live preview metrics are lifetime counters so a decoder reset at the end
  // of a stream cannot hide an earlier accepted byte or flow-control drop.
  [[nodiscard]] std::uint64_t vs1003_sdi_bytes_accepted() const {
    return vs1003_.sdi_bytes_accepted_total();
  }
  [[nodiscard]] std::uint64_t vs1003_sdi_bytes_dropped() const {
    return vs1003_.sdi_bytes_dropped_total();
  }
  [[nodiscard]] std::uint64_t vs1003_audio_stream_generation() const {
    return vs1003_.audio_stream_generation();
  }
  [[nodiscard]] std::size_t vs1003_audio_stream_bytes_pending() const {
    return vs1003_.audio_stream_bytes_pending();
  }
  [[nodiscard]] std::uint64_t vs1003_spi_data_write_count() const { return vs1003_spi_data_write_count_; }
  [[nodiscard]] std::uint64_t vs1003_spi_data_read_count() const { return vs1003_spi_data_read_count_; }
  [[nodiscard]] std::uint64_t vs1003_spi_status_read_count() const { return vs1003_spi_status_read_count_; }
  [[nodiscard]] std::uint64_t vs1003_sci_write_count() const { return vs1003_sci_write_count_; }
  [[nodiscard]] std::uint64_t vs1003_sci_read_count() const { return vs1003_sci_read_count_; }
  [[nodiscard]] std::uint64_t vs1003_sdi_write_count() const { return vs1003_sdi_write_count_; }
  [[nodiscard]] std::uint64_t vs1003_dreq_read_count() const { return vs1003_dreq_read_count_; }
  [[nodiscard]] std::uint64_t vs1003_pen_port_write_count() const { return vs1003_pen_port_write_count_; }
  [[nodiscard]] std::uint32_t last_vs1003_access_pc() const { return last_vs1003_access_pc_; }
  [[nodiscard]] std::uint8_t last_vs1003_port_value() const { return last_vs1003_port_value_; }
  [[nodiscard]] std::uint8_t last_vs1003_spi_byte() const { return last_vs1003_spi_byte_; }
  [[nodiscard]] std::uint8_t last_vs1003_spi_read_byte() const { return last_vs1003_spi_read_byte_; }
  [[nodiscard]] std::uint8_t last_vs1003_sci_index() const { return last_vs1003_sci_index_; }
  [[nodiscard]] std::uint16_t last_vs1003_sci_value() const { return last_vs1003_sci_value_; }
  [[nodiscard]] std::uint8_t last_vs1003_sdi_byte() const { return last_vs1003_sdi_byte_; }
  [[nodiscard]] bool last_vs1003_dreq() const { return last_vs1003_dreq_; }
  std::vector<std::uint8_t> take_vs1003_audio_stream_bytes(std::size_t max_bytes = 0);
  void set_current_pc(std::uint32_t value) { current_pc_ = value; }
  void set_current_sp(std::uint32_t value) { current_sp_ = value; }
  void set_io_diagnostics_enabled(bool enabled) { io_diagnostics_enabled_ = enabled; }
  [[nodiscard]] bool io_diagnostics_enabled() const { return io_diagnostics_enabled_; }
  void set_io_observation_enabled(bool enabled) { io_observation_enabled_ = enabled; }
  [[nodiscard]] bool io_observation_enabled() const { return io_observation_enabled_; }
  void set_bus_access_observation_enabled(bool enabled) { bus_access_observation_enabled_ = enabled; }
  [[nodiscard]] bool bus_access_observation_enabled() const { return bus_access_observation_enabled_; }
  [[nodiscard]] std::uint64_t vram_write_bytes() const { return vram_write_bytes_; }
  [[nodiscard]] std::uint64_t vram_non_ff_write_bytes() const { return vram_non_ff_write_bytes_; }
  [[nodiscard]] std::uint64_t lcdc_frame_count() const { return lcdc_frame_count_; }
  [[nodiscard]] std::uint64_t lcdc_frame_phase_cycles() const { return lcdc_cycle_accum_; }
  [[nodiscard]] std::uint64_t peripheral_advanced_cycles() const { return peripheral_advanced_cycles_; }
  [[nodiscard]] std::uint64_t sleep_wakeup_advanced_cycles() const { return sleep_wakeup_advanced_cycles_; }
  [[nodiscard]] std::uint64_t bus_fetch16_count() const { return bus_fetch16_count_; }
  [[nodiscard]] std::uint64_t bus_read_count() const {
    return bus_read8_count_ + bus_read16_count_ + bus_read32_count_;
  }
  [[nodiscard]] std::uint64_t bus_write_count() const {
    return bus_write8_count_ + bus_write16_count_ + bus_write32_count_;
  }
  [[nodiscard]] std::uint64_t bus_access_count() const {
    return bus_fetch16_count() + bus_read_count() + bus_write_count();
  }
  [[nodiscard]] std::uint64_t bus_ram_access_count() const { return bus_ram_access_count_; }
  [[nodiscard]] std::uint64_t bus_vram_access_count() const { return bus_vram_access_count_; }
  [[nodiscard]] std::uint64_t bus_sdram_access_count() const { return bus_sdram_access_count_; }
  [[nodiscard]] std::uint64_t bus_external_low_access_count() const { return bus_external_low_access_count_; }
  [[nodiscard]] std::uint64_t bus_rom_access_count() const { return bus_rom_access_count_; }
  [[nodiscard]] std::uint64_t bus_io_access_count() const { return bus_io_access_count_; }
  [[nodiscard]] std::uint64_t bus_unknown_region_access_count() const { return bus_unknown_region_access_count_; }
  [[nodiscard]] std::uint32_t last_vram_write_pc() const { return last_vram_write_pc_; }
  [[nodiscard]] std::uint32_t last_vram_write_address() const { return last_vram_write_address_; }
  [[nodiscard]] std::uint8_t last_vram_write_value() const { return last_vram_write_value_; }
  [[nodiscard]] std::uint64_t hsdma_run_count() const { return hsdma_run_count_; }
  [[nodiscard]] std::uint32_t last_hsdma_pc() const { return last_hsdma_pc_; }
  [[nodiscard]] std::uint32_t last_hsdma_source() const { return last_hsdma_source_; }
  [[nodiscard]] std::uint32_t last_hsdma_dest() const { return last_hsdma_dest_; }
  [[nodiscard]] std::uint64_t last_hsdma_bytes() const { return last_hsdma_bytes_; }
  [[nodiscard]] std::uint32_t nand_read_offset() const { return nand_read_offset_; }
  [[nodiscard]] std::uint32_t nand_current_row() const { return nand_current_row_; }
  [[nodiscard]] std::uint64_t nand_effective_offset() const { return nand_effective_offset_; }
  [[nodiscard]] std::uint32_t nand_remap_score() const { return nand_remap_score_; }
  [[nodiscard]] std::uint32_t last_hsdma_nand_offset_start() const { return last_hsdma_nand_offset_start_; }
  [[nodiscard]] std::uint32_t last_hsdma_nand_offset_end() const { return last_hsdma_nand_offset_end_; }
  [[nodiscard]] std::uint64_t last_hsdma_nand_effective_start() const { return last_hsdma_nand_effective_start_; }
  [[nodiscard]] std::uint64_t last_hsdma_nand_effective_end() const { return last_hsdma_nand_effective_end_; }
  [[nodiscard]] const std::array<std::uint8_t, 8> &last_hsdma_nand_bytes() const { return last_hsdma_nand_bytes_; }
  [[nodiscard]] std::uint64_t nand_direct_read_serial() const { return nand_direct_read_serial_; }
  [[nodiscard]] std::uint32_t nand_direct_read_offset_start() const { return nand_direct_read_offset_start_; }
  [[nodiscard]] std::uint32_t nand_direct_read_offset_end() const { return nand_direct_read_offset_end_; }
  [[nodiscard]] std::uint64_t nand_direct_read_effective_start() const { return nand_direct_read_effective_start_; }
  [[nodiscard]] std::uint64_t nand_direct_read_effective_end() const { return nand_direct_read_effective_end_; }
  [[nodiscard]] std::uint8_t nand_direct_read_preview_count() const { return nand_direct_read_preview_count_; }
  [[nodiscard]] const std::array<std::uint8_t, 8> &nand_direct_read_bytes() const { return nand_direct_read_bytes_; }
  void clear_serial_output();

  [[nodiscard]] std::uint16_t fetch16(std::uint32_t address);
  [[nodiscard]] std::uint64_t executable_page_generation(std::uint32_t address) const;
  void watch_executable_page(std::uint32_t address);
  [[nodiscard]] std::uint8_t read8(std::uint32_t address);
  [[nodiscard]] std::uint16_t read16(std::uint32_t address);
  [[nodiscard]] std::uint32_t read32(std::uint32_t address);

  void write8(std::uint32_t address, std::uint8_t value);
  void write16(std::uint32_t address, std::uint16_t value);
  void write32(std::uint32_t address, std::uint32_t value);

private:
  enum class Region { Ram, Vram, Sdram, ExternalLow, Rom, Unknown };
  enum class NandMode {
    Idle,
    ReadId,
    ReadStatus,
    ReadSetup,
    ReadSpareSetup,
    ReadData,
    RandomReadSetup,
    ProgramSetup,
    EraseSetup
  };
  struct NandEccArea {
    std::uint8_t cp = 0x3f;
    std::uint16_t lp = 0xffff;
    std::uint16_t count = 0;
  };

  [[nodiscard]] Region region_for(std::uint32_t address, std::size_t width, std::size_t &offset) const;
  [[nodiscard]] bool is_handled_io8(std::uint32_t address) const;
  [[nodiscard]] std::uint8_t read_io8(std::uint32_t address);
  void write_io8(std::uint32_t address, std::uint8_t value);
  void note_bus_access_region(Region region, std::uint32_t address);
  [[nodiscard]] std::uint8_t read_nand8();
  void write_nand8(std::uint8_t value);
  [[nodiscard]] bool should_auto_trigger_hsdma_on_enable(std::size_t channel) const;
  [[nodiscard]] std::uint8_t nand_byte_at(std::uint32_t physical_offset) const;
  [[nodiscard]] std::uint32_t nand_program_column() const;
  [[nodiscard]] std::uint32_t nand_address_column() const;
  [[nodiscard]] std::uint32_t nand_address_row() const;
  void begin_nand_program_data();
  void program_nand_byte(std::uint8_t value);
  void capture_nand_copyback_source();
  void commit_nand_copyback();
  void erase_nand_block();
  void mark_nand_dirty(std::uint64_t offset, std::uint64_t size);
  [[nodiscard]] std::uint8_t nand_ecc_parity_byte(std::uint32_t address) const;
  void trace_nand_read(const char *kind, std::uint32_t row, std::uint32_t column, std::uint32_t physical_offset);
  void update_nand_read_offset();
  void update_nand_random_read_offset();
  void update_nand_spare_read_offset();
  void reset_nand_ecc();
  void update_nand_ecc(std::uint8_t value);
  void run_hsdma_channel(std::size_t channel);
  void set_interrupt_flag(std::uint32_t address, std::uint8_t mask);
  [[nodiscard]] std::uint8_t interrupt_flag_mask(std::uint32_t address) const;
  [[nodiscard]] std::uint8_t interrupt_enable_mask(std::uint32_t address) const;
  [[nodiscard]] bool is_interrupt_flag_register(std::uint32_t address) const;
  [[nodiscard]] bool is_idma_request_register(std::uint32_t address) const;
  [[nodiscard]] bool is_idma_enable_register(std::uint32_t address) const;
  [[nodiscard]] std::uint8_t idma_control_mask(std::uint32_t address) const;
  [[nodiscard]] bool is_ad_register(std::uint32_t address) const;
  [[nodiscard]] std::uint8_t read_ad8(std::uint32_t address);
  void write_ad8(std::uint32_t address, std::uint8_t value);
  void update_ad_result_register(std::uint8_t channel);
  void complete_ad_conversion();
  [[nodiscard]] bool should_suppress_9288t_dictionary_stack_write(std::uint32_t address);
  [[nodiscard]] bool is_timer16_control(std::uint32_t address, std::size_t &timer) const;
  [[nodiscard]] bool is_timer8_control(std::uint32_t address, std::size_t &timer) const;
  [[nodiscard]] std::uint32_t timer8_control_address(std::size_t timer) const;
  [[nodiscard]] std::uint32_t timer8_reload_address(std::size_t timer) const;
  [[nodiscard]] std::uint32_t timer8_counter_address(std::size_t timer) const;
  [[nodiscard]] std::uint32_t timer16_divisor(std::size_t timer) const;
  [[nodiscard]] std::uint32_t timer8_divisor(std::size_t timer) const;
  [[nodiscard]] std::uint8_t port0_data_sample() const;
  [[nodiscard]] std::uint8_t port1_data_sample() const;
  [[nodiscard]] std::uint8_t port2_data_sample() const;
  [[nodiscard]] std::uint8_t port3_data_sample() const;
  [[nodiscard]] std::uint8_t key_input_group(std::size_t system) const;
  [[nodiscard]] bool key_input_matches(std::size_t system) const;
  [[nodiscard]] bool port_input_sample(std::size_t factor) const;
  void note_key_matrix_sample_read(std::uint8_t sample);
  void update_touch_serial_from_ports(std::uint8_t pen_port, std::uint8_t port1);
  void update_key_matrix_ports();
  void refresh_key_input_match_latches();
  void update_input_interrupts();
  void update_sleep_level_wakeup_interrupts();
  [[nodiscard]] std::uint8_t read_spi8(std::uint32_t address);
  void write_spi8(std::uint32_t address, std::uint8_t value);
  void reset_vs1003_spi_transaction();
  void vs1003_spi_write_byte(std::uint8_t value);
  void vs1003_sdi_write_byte(std::uint8_t value);
  void advance_timer16(std::size_t timer, std::uint64_t cycles);
  void advance_timer8(std::size_t timer, std::uint64_t cycles);
  void advance_clock_timer(std::uint64_t cycles);
  void advance_lcdc(std::uint64_t cycles);
  void request_lcdc_frame();
  void run_idma_channel(std::uint8_t channel, bool software_trigger, std::uint32_t factor_flag_address = 0,
                        std::uint8_t factor_flag_mask = 0, std::uint32_t request_address = 0,
                        std::uint8_t request_mask = 0, std::uint32_t enable_address = 0,
                        std::uint8_t enable_mask = 0);
  void log_unknown(UnknownAccess::Kind kind, std::uint32_t address, std::uint32_t value = 0);
  void note_vram_write(std::uint32_t address, std::uint8_t value);
  void note_executable_write(Region region, std::size_t offset, std::size_t width);

  std::vector<std::uint8_t> ram_;
  std::vector<std::uint8_t> vram_;
  std::vector<std::uint8_t> sdram_;
  std::vector<std::uint8_t> external_low_;
  std::vector<std::uint8_t> rom_;
  std::vector<std::uint64_t> ram_code_page_generation_;
  std::vector<std::uint64_t> vram_code_page_generation_;
  std::vector<std::uint64_t> sdram_code_page_generation_;
  std::vector<std::uint64_t> external_low_code_page_generation_;
  std::vector<std::uint8_t> ram_code_page_watched_;
  std::vector<std::uint8_t> vram_code_page_watched_;
  std::vector<std::uint8_t> sdram_code_page_watched_;
  std::vector<std::uint8_t> external_low_code_page_watched_;
  std::vector<std::uint8_t> nand_dump_;
  std::vector<std::uint8_t> nand_original_dump_;
  std::vector<NandDirtyRange> nand_dirty_ranges_;
  mutable std::unordered_map<std::uint32_t, std::uint64_t> nand_resource_page_map_;
  mutable std::vector<std::uint16_t> nand_ftl_block_map_;
  mutable bool nand_ftl_block_map_ready_ = false;
  std::uint32_t nand_dump_base_offset_ = 0;
  std::uint32_t nand_dump_base_start_ = 0;
  std::uint32_t nand_dump_base_end_ = 0;
  mutable std::uint64_t nand_effective_offset_ = 0;
  mutable std::uint32_t nand_remap_score_ = 0;
  std::ostream *nand_trace_ = nullptr;
  std::uint32_t current_pc_ = 0;
  std::uint32_t mp3_duration_field_address_ = 0;
  std::uint32_t mp3_duration_field_last_ms_ = 0;
  std::uint64_t mp3_duration_sdi_baseline_ = 0;
  std::uint32_t current_sp_ = 0;
  bool io_diagnostics_enabled_ = true;
  bool io_observation_enabled_ = true;
  bool bus_access_observation_enabled_ = false;
  std::uint64_t bus_fetch16_count_ = 0;
  std::uint64_t bus_read8_count_ = 0;
  std::uint64_t bus_read16_count_ = 0;
  std::uint64_t bus_read32_count_ = 0;
  std::uint64_t bus_write8_count_ = 0;
  std::uint64_t bus_write16_count_ = 0;
  std::uint64_t bus_write32_count_ = 0;
  std::uint64_t bus_ram_access_count_ = 0;
  std::uint64_t bus_vram_access_count_ = 0;
  std::uint64_t bus_sdram_access_count_ = 0;
  std::uint64_t bus_external_low_access_count_ = 0;
  std::uint64_t bus_rom_access_count_ = 0;
  std::uint64_t bus_io_access_count_ = 0;
  std::uint64_t bus_unknown_region_access_count_ = 0;
  std::uint64_t vram_write_bytes_ = 0;
  std::uint64_t vram_non_ff_write_bytes_ = 0;
  std::uint32_t last_vram_write_pc_ = 0;
  std::uint32_t last_vram_write_address_ = 0;
  std::uint8_t last_vram_write_value_ = 0;
  std::uint64_t hsdma_run_count_ = 0;
  std::uint32_t last_hsdma_pc_ = 0;
  std::uint32_t last_hsdma_source_ = 0;
  std::uint32_t last_hsdma_dest_ = 0;
  std::uint64_t last_hsdma_bytes_ = 0;
  std::uint32_t last_hsdma_nand_offset_start_ = 0;
  std::uint32_t last_hsdma_nand_offset_end_ = 0;
  std::uint64_t last_hsdma_nand_effective_start_ = 0;
  std::uint64_t last_hsdma_nand_effective_end_ = 0;
  std::array<std::uint8_t, 8> last_hsdma_nand_bytes_{};
  std::uint64_t nand_direct_read_serial_ = 0;
  std::uint32_t nand_direct_read_offset_start_ = 0;
  std::uint32_t nand_direct_read_offset_end_ = 0;
  std::uint64_t nand_direct_read_effective_start_ = 0;
  std::uint64_t nand_direct_read_effective_end_ = 0;
  std::uint8_t nand_direct_read_preview_count_ = 0;
  std::array<std::uint8_t, 8> nand_direct_read_bytes_{};
  std::uint32_t nand_read_offset_ = 0;
  std::uint32_t nand_current_row_ = 0;
  std::array<std::uint8_t, 5> nand_address_{};
  std::uint8_t nand_address_count_ = 0;
  std::uint32_t nand_program_offset_ = 0;
  bool nand_program_data_active_ = false;
  bool nand_copyback_pending_ = false;
  bool nand_copyback_program_active_ = false;
  std::vector<std::uint8_t> nand_copyback_buffer_;
  bool nand_writable_ = true;
  std::uint8_t nand_id_index_ = 0;
  NandMode nand_mode_ = NandMode::Idle;
  std::uint8_t port2_data_ = 0;
  std::uint8_t port2_ext_ = 0;
  std::uint8_t port0_external_low_mask_ = 0;
  std::uint8_t port0_external_high_mask_ = 0;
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
  std::array<std::uint8_t, 0x20> sdram_regs_{};
  std::array<std::uint8_t, 8> key_matrix_rows_{};
  std::uint8_t key_scan_output_ = 0xff;
  std::uint64_t key_scan_write_count_ = 0;
  std::uint64_t key_matrix_sample_read_count_ = 0;
  std::uint64_t key_matrix_cpu_sample_read_count_ = 0;
  std::uint64_t key_matrix_sample_change_count_ = 0;
  std::uint8_t last_key_scan_write_ = 0xff;
  std::uint8_t last_key_matrix_sample_read_ = 0xff;
  std::uint8_t last_key_matrix_cpu_sample_scan_ = 0xff;
  bool has_key_matrix_sample_read_ = false;
  std::uint64_t key_matrix_press_edge_count_ = 0;
  std::uint64_t key_matrix_release_edge_count_ = 0;
  std::uint8_t last_key_matrix_edge_row_ = 0xff;
  std::uint8_t last_key_matrix_edge_column_ = 0xff;
  bool last_key_matrix_edge_pressed_ = false;
  std::uint32_t idma_base_address_ = 0x00c003a0u;
  std::uint8_t idma_start_channel_ = 0;
  std::uint8_t idma_enable_ = 0;
  bool idma_pending_ = false;
  std::uint8_t idma_pending_channel_ = 0;
  std::array<std::uint8_t, 2> hsdma_trigger_setup_{};
  std::array<std::uint8_t, 0x40> hsdma_regs_{};
  std::array<bool, 2> key_input_matched_{};
  std::array<bool, 8> port_input_previous_{};
  std::array<std::uint16_t, 8> ad_values_{};
  std::uint8_t ad_active_channel_ = 0;
  bool pen_down_ = false;
  std::uint16_t pen_raw_x_ = 0x03ffu;
  std::uint16_t pen_raw_y_ = 0x03ffu;
  bool touch_dclk_ = false;
  bool touch_cs_ = true;
  std::uint8_t touch_command_ = 0;
  std::uint8_t touch_last_command_ = 0;
  std::uint16_t touch_last_sample_ = 0x03ffu;
  std::uint8_t touch_command_bits_ = 0;
  std::uint16_t touch_shift_ = 0x03ffu;
  std::uint8_t touch_output_bits_ = 0;
  std::uint8_t touch_ignore_clocks_ = 0;
  bool touch_dout_ = false;
  vs1003::Device vs1003_;
  std::uint8_t vs1003_spi_command_ = 0;
  std::uint8_t vs1003_spi_index_ = 0;
  std::uint8_t vs1003_spi_phase_ = 0;
  std::uint8_t vs1003_spi_read_phase_ = 0;
  std::uint16_t vs1003_spi_read_value_ = 0;
  std::uint64_t vs1003_spi_data_write_count_ = 0;
  std::uint64_t vs1003_spi_data_read_count_ = 0;
  std::uint64_t vs1003_spi_status_read_count_ = 0;
  std::uint64_t vs1003_sci_write_count_ = 0;
  std::uint64_t vs1003_sci_read_count_ = 0;
  std::uint64_t vs1003_sdi_write_count_ = 0;
  std::uint64_t vs1003_dreq_read_count_ = 0;
  std::uint64_t vs1003_pen_port_write_count_ = 0;
  std::uint32_t last_vs1003_access_pc_ = 0;
  std::uint8_t last_vs1003_port_value_ = 0;
  std::uint8_t last_vs1003_spi_byte_ = 0;
  std::uint8_t last_vs1003_spi_read_byte_ = 0;
  std::uint8_t last_vs1003_sci_index_ = 0;
  std::uint16_t last_vs1003_sci_value_ = 0;
  std::uint8_t last_vs1003_sdi_byte_ = 0;
  bool last_vs1003_dreq_ = false;
  std::vector<std::uint8_t> spi_rx_fifo_;
  bool input_interrupts_dirty_ = true;
  std::array<std::uint64_t, 6> timer16_cycle_accum_{};
  std::array<std::uint64_t, 6> timer8_cycle_accum_{};
  std::uint64_t clock_timer_cycle_accum_ = 0;
  bool stable_preview_clock_timer_ = false;
  std::uint64_t lcdc_cycle_accum_ = 0;
  std::uint64_t lcdc_frame_count_ = 0;
  std::uint64_t peripheral_advanced_cycles_ = 0;
  std::uint64_t sleep_wakeup_advanced_cycles_ = 0;
  std::size_t unknown_access_limit_ = 0;
  std::uint64_t suppressed_unknown_access_count_ = 0;
  std::vector<UnknownAccess> unknown_accesses_;
  std::vector<SerialOutputByte> serial_output_;
};

std::string describe_unknown_access(const UnknownAccess &access);

} // namespace c33
