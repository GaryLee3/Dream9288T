#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace c33::vs1003 {

enum class StreamKind {
  None,
  Mp3,
  Wav,
  Wma,
  Midi,
  Adpcm,
};

class Device {
public:
  static constexpr std::uint8_t kSciMode = 0x0u;
  static constexpr std::uint8_t kSciStatus = 0x1u;
  static constexpr std::uint8_t kSciClockf = 0x3u;
  static constexpr std::uint8_t kSciDecodeTime = 0x4u;
  static constexpr std::uint8_t kSciAudata = 0x5u;
  static constexpr std::uint8_t kSciWram = 0x6u;
  static constexpr std::uint8_t kSciWramAddr = 0x7u;
  static constexpr std::uint8_t kSciHdat0 = 0x8u;
  static constexpr std::uint8_t kSciHdat1 = 0x9u;
  static constexpr std::uint8_t kSciAiaddr = 0xau;
  static constexpr std::uint8_t kSciVol = 0xbu;

  Device();

  void reset();
  void advance(std::uint64_t clocks);
  [[nodiscard]] bool dreq() const;
  [[nodiscard]] std::uint16_t sci_read(std::uint8_t index) const;
  void sci_write(std::uint8_t index, std::uint16_t value);
  void sdi_write(std::uint8_t value);

  [[nodiscard]] StreamKind stream_kind() const { return stream_kind_; }
  [[nodiscard]] std::uint16_t mp3_bitrate_kbps() const { return mp3_bitrate_kbps_; }
  [[nodiscard]] std::uint32_t sample_rate_hz() const { return sample_rate_hz_; }
  [[nodiscard]] std::uint32_t mp3_decoded_time_ms() const {
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(mp3_decoded_time_us_ / 1000u, 0xffffffffu));
  }
  [[nodiscard]] std::uint8_t channel_count() const { return channel_count_; }
  [[nodiscard]] std::uint32_t id3_tag_bytes() const { return id3_tag_bytes_; }
  [[nodiscard]] std::size_t sdi_fifo_size() const { return sdi_fifo_.size(); }
  [[nodiscard]] std::uint64_t sdi_bytes_accepted() const { return sdi_bytes_accepted_; }
  [[nodiscard]] std::uint64_t sdi_bytes_dropped() const { return sdi_bytes_dropped_; }
  [[nodiscard]] std::uint64_t sdi_bytes_accepted_total() const { return sdi_bytes_accepted_total_; }
  [[nodiscard]] std::uint64_t sdi_bytes_dropped_total() const { return sdi_bytes_dropped_total_; }
  [[nodiscard]] std::uint64_t audio_stream_generation() const { return audio_stream_generation_; }
  [[nodiscard]] std::size_t audio_stream_bytes_pending() const { return audio_stream_.size(); }
  std::vector<std::uint8_t> take_audio_stream_bytes(std::size_t max_bytes = 0);

private:
  void reset_registers();
  void detect_stream_byte(std::uint8_t value);
  void detect_mp3_header();
  void track_mp3_frame_byte(std::uint8_t value);
  void complete_mp3_frame();
  void set_stream_kind(StreamKind kind);
  void append_audio_stream_byte(std::uint8_t value);
  bool try_consume_sdi_test_byte(std::uint8_t value);
  void flush_pending_sdi_test_bytes();
  void handle_sdi_test_command();
  [[nodiscard]] bool sdi_tests_enabled() const;
  [[nodiscard]] bool pending_sdi_test_bytes_match_prefix() const;
  [[nodiscard]] bool pending_sdi_test_command_complete() const;
  [[nodiscard]] std::uint16_t read_wram() const;
  void write_wram(std::uint16_t value);

  std::array<std::uint16_t, 0x10> sci_regs_{};
  std::array<std::uint16_t, 0x10000> wram_{};
  std::deque<std::uint8_t> sdi_fifo_;
  std::vector<std::uint8_t> audio_stream_;
  std::array<std::uint8_t, 8> pending_sdi_test_command_{};
  std::uint8_t pending_sdi_test_command_size_ = 0;
  std::array<std::uint8_t, 64> stream_window_{};
  std::uint8_t stream_window_size_ = 0;
  std::array<std::uint8_t, 4> mp3_frame_header_{};
  std::uint8_t mp3_frame_header_size_ = 0;
  std::uint32_t mp3_frame_bytes_remaining_ = 0;
  std::uint32_t mp3_frame_samples_ = 0;
  std::uint32_t mp3_frame_sample_rate_ = 0;
  std::uint64_t mp3_decoded_time_us_ = 0;
  std::uint64_t busy_clocks_ = 0;
  std::uint64_t drain_clock_accum_ = 0;
  std::uint64_t decoded_clock_accum_ = 0;
  std::uint64_t sdi_bytes_accepted_ = 0;
  std::uint64_t sdi_bytes_dropped_ = 0;
  std::uint64_t sdi_bytes_accepted_total_ = 0;
  std::uint64_t sdi_bytes_dropped_total_ = 0;
  std::uint64_t audio_stream_generation_ = 0;
  std::uint16_t mp3_bitrate_kbps_ = 0;
  std::uint32_t sample_rate_hz_ = 0;
  std::uint32_t id3_tag_bytes_ = 0;
  std::uint8_t channel_count_ = 0;
  StreamKind stream_kind_ = StreamKind::None;
  bool sine_test_active_ = false;
};

} // namespace c33::vs1003
