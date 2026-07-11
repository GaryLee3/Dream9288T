#include "c33/vs1003.hpp"

#include <algorithm>

namespace c33::vs1003 {

namespace {

constexpr std::uint16_t kModeSdinew = 0x0800u;
constexpr std::uint16_t kModeReset = 0x0004u;
constexpr std::uint16_t kModeOutOfWav = 0x0008u;
constexpr std::uint16_t kModeTests = 0x0020u;
constexpr std::uint16_t kStatusReady = 0x0030u;
constexpr std::uint16_t kStatusBusy = 0x003cu;
constexpr std::uint16_t kDefaultAudata = 0xac45u; // 44100 Hz, stereo marker compatible.
constexpr std::size_t kSdiFifoCapacity = 2048u;
constexpr std::size_t kDreqFreeThreshold = 32u;
constexpr std::uint64_t kResetBusyClocks = 16600u;
constexpr std::uint64_t kSciWriteBusyClocks = 2100u;
constexpr std::uint64_t kSdiDrainByteClocks = 1152u;
constexpr std::uint64_t kDecodeSecondClocks = 48000000u;

std::uint16_t mp3_audata(std::uint8_t version, std::uint8_t sample_index, std::uint8_t channel_mode) {
  static constexpr std::array<std::uint16_t, 3> kMpeg1Rates{44100u, 48000u, 32000u};
  static constexpr std::array<std::uint16_t, 3> kMpeg2Rates{22050u, 24000u, 16000u};
  static constexpr std::array<std::uint16_t, 3> kMpeg25Rates{11025u, 12000u, 8000u};
  if (sample_index >= 3u) {
    return kDefaultAudata;
  }
  std::uint16_t sample_rate = kMpeg1Rates[sample_index];
  if (version == 2u) {
    sample_rate = kMpeg2Rates[sample_index];
  } else if (version == 0u) {
    sample_rate = kMpeg25Rates[sample_index];
  }
  const bool mono = channel_mode == 3u;
  return static_cast<std::uint16_t>((sample_rate & 0xfffeu) | (mono ? 0u : 1u));
}

} // namespace

Device::Device() {
  reset();
}

void Device::reset_registers() {
  sci_regs_.fill(0);
  sci_regs_[kSciMode] = kModeSdinew;
  sci_regs_[kSciStatus] = kStatusBusy;
  sci_regs_[kSciAudata] = kDefaultAudata;
  sci_regs_[kSciVol] = 0x0000u;
  stream_kind_ = StreamKind::None;
  sine_test_active_ = false;
  pending_sdi_test_command_.fill(0);
  pending_sdi_test_command_size_ = 0;
  stream_window_.fill(0);
  stream_window_size_ = 0;
}

void Device::reset() {
  reset_registers();
  sdi_fifo_.clear();
  audio_stream_.clear();
  ++audio_stream_generation_;
  busy_clocks_ = kResetBusyClocks;
  drain_clock_accum_ = 0;
  decoded_clock_accum_ = 0;
  sdi_bytes_accepted_ = 0;
  sdi_bytes_dropped_ = 0;
}

void Device::advance(std::uint64_t clocks) {
  if (busy_clocks_ != 0) {
    const auto applied = std::min(busy_clocks_, clocks);
    busy_clocks_ -= applied;
    clocks -= applied;
    if (busy_clocks_ == 0) {
      sci_regs_[kSciStatus] = kStatusReady;
    }
  }

  drain_clock_accum_ += clocks;
  while (!sdi_fifo_.empty() && drain_clock_accum_ >= kSdiDrainByteClocks) {
    drain_clock_accum_ -= kSdiDrainByteClocks;
    sdi_fifo_.pop_front();
  }

  if (stream_kind_ != StreamKind::None && clocks != 0) {
    decoded_clock_accum_ += clocks;
    while (decoded_clock_accum_ >= kDecodeSecondClocks) {
      decoded_clock_accum_ -= kDecodeSecondClocks;
      ++sci_regs_[kSciDecodeTime];
    }
  }
}

bool Device::dreq() const {
  return busy_clocks_ == 0 && sdi_fifo_.size() + kDreqFreeThreshold <= kSdiFifoCapacity;
}

std::uint16_t Device::sci_read(std::uint8_t index) const {
  index = static_cast<std::uint8_t>(index & 0x0fu);
  if (index == kSciWram) {
    return read_wram();
  }
  return sci_regs_[index];
}

void Device::sci_write(std::uint8_t index, std::uint16_t value) {
  index = static_cast<std::uint8_t>(index & 0x0fu);
  if (index == kSciMode) {
    if ((value & kModeReset) != 0) {
      reset();
      sci_regs_[kSciMode] = static_cast<std::uint16_t>((value | kModeSdinew) & ~kModeReset);
      return;
    }
    sci_regs_[kSciMode] = value;
    if ((value & kModeOutOfWav) != 0) {
      set_stream_kind(StreamKind::None);
      audio_stream_.clear();
      ++audio_stream_generation_;
    }
    if ((value & kModeTests) == 0) {
      flush_pending_sdi_test_bytes();
      sine_test_active_ = false;
    }
  } else if (index == kSciWram) {
    write_wram(value);
  } else {
    sci_regs_[index] = value;
  }
  busy_clocks_ = std::max<std::uint64_t>(busy_clocks_, kSciWriteBusyClocks);
  sci_regs_[kSciStatus] = kStatusBusy;
}

void Device::sdi_write(std::uint8_t value) {
  if (sdi_fifo_.size() >= kSdiFifoCapacity) {
    ++sdi_bytes_dropped_;
    ++sdi_bytes_dropped_total_;
    return;
  }
  sdi_fifo_.push_back(value);
  ++sdi_bytes_accepted_;
  ++sdi_bytes_accepted_total_;
  if (try_consume_sdi_test_byte(value)) {
    return;
  }
  append_audio_stream_byte(value);
}

std::vector<std::uint8_t> Device::take_audio_stream_bytes(std::size_t max_bytes) {
  if (audio_stream_.empty()) {
    return {};
  }
  const auto count = max_bytes == 0 ? audio_stream_.size() : std::min(max_bytes, audio_stream_.size());
  std::vector<std::uint8_t> out(audio_stream_.begin(), audio_stream_.begin() + static_cast<std::ptrdiff_t>(count));
  audio_stream_.erase(audio_stream_.begin(), audio_stream_.begin() + static_cast<std::ptrdiff_t>(count));
  return out;
}

void Device::append_audio_stream_byte(std::uint8_t value) {
  audio_stream_.push_back(value);
  detect_stream_byte(value);
}

bool Device::sdi_tests_enabled() const {
  return (sci_regs_[kSciMode] & kModeTests) != 0;
}

bool Device::try_consume_sdi_test_byte(std::uint8_t value) {
  if (pending_sdi_test_command_size_ >= pending_sdi_test_command_.size()) {
    flush_pending_sdi_test_bytes();
  }
  pending_sdi_test_command_[pending_sdi_test_command_size_++] = value;

  if (pending_sdi_test_bytes_match_prefix()) {
    if (pending_sdi_test_command_complete()) {
      handle_sdi_test_command();
      pending_sdi_test_command_.fill(0);
      pending_sdi_test_command_size_ = 0;
    }
    return true;
  }

  const auto buffered_size = pending_sdi_test_command_size_;
  std::array<std::uint8_t, 8> buffered{};
  std::copy_n(pending_sdi_test_command_.begin(), buffered_size, buffered.begin());
  pending_sdi_test_command_.fill(0);
  pending_sdi_test_command_size_ = 0;

  if (sine_test_active_) {
    return true;
  }
  for (std::uint8_t i = 0; i < buffered_size; ++i) {
    append_audio_stream_byte(buffered[i]);
  }
  return true;
}

void Device::flush_pending_sdi_test_bytes() {
  if (pending_sdi_test_command_size_ == 0) {
    return;
  }
  if (!sine_test_active_) {
    for (std::uint8_t i = 0; i < pending_sdi_test_command_size_; ++i) {
      append_audio_stream_byte(pending_sdi_test_command_[i]);
    }
  }
  pending_sdi_test_command_.fill(0);
  pending_sdi_test_command_size_ = 0;
}

bool Device::pending_sdi_test_bytes_match_prefix() const {
  const auto size = pending_sdi_test_command_size_;
  if (size == 0) {
    return false;
  }
  const auto *b = pending_sdi_test_command_.data();
  const auto matches = [&](std::size_t index, std::uint8_t value) {
    return size <= index || b[index] == value;
  };

  const bool maybe_sine = matches(0, 0x53u) && matches(1, 0xefu) && matches(2, 0x6eu) &&
                          matches(4, 0x00u) && matches(5, 0x00u) && matches(6, 0x00u) &&
                          matches(7, 0x00u);
  const bool maybe_sci = matches(0, 0x53u) && matches(1, 0x70u) && matches(2, 0xeeu) &&
                         matches(4, 0x00u) && matches(5, 0x00u) && matches(6, 0x00u) &&
                         matches(7, 0x00u);
  const bool maybe_memory = matches(0, 0x4du) && matches(1, 0xeau) && matches(2, 0x6du) &&
                            matches(3, 0x54u) && matches(4, 0x00u) && matches(5, 0x00u) &&
                            matches(6, 0x00u) && matches(7, 0x00u);
  const bool maybe_exit = matches(0, 0x45u) && matches(1, 0x78u) && matches(2, 0x69u) &&
                          matches(3, 0x74u) && matches(4, 0x00u) && matches(5, 0x00u) &&
                          matches(6, 0x00u) && matches(7, 0x00u);
  return maybe_sine || maybe_sci || maybe_memory || maybe_exit;
}

bool Device::pending_sdi_test_command_complete() const {
  return pending_sdi_test_command_size_ == pending_sdi_test_command_.size();
}

void Device::handle_sdi_test_command() {
  const auto *b = pending_sdi_test_command_.data();
  const bool tests_enabled = sdi_tests_enabled();
  if (!tests_enabled) {
    if (audio_stream_.empty()) {
      set_stream_kind(StreamKind::None);
      ++audio_stream_generation_;
    }
    return;
  }
  if (b[0] == 0x53u && b[1] == 0xefu && b[2] == 0x6eu && b[4] == 0x00u && b[5] == 0x00u &&
      b[6] == 0x00u && b[7] == 0x00u) {
    sine_test_active_ = true;
    set_stream_kind(StreamKind::None);
    audio_stream_.clear();
    ++audio_stream_generation_;
    sci_regs_[kSciAudata] = kDefaultAudata;
    return;
  }
  if (b[0] == 0x45u && b[1] == 0x78u && b[2] == 0x69u && b[3] == 0x74u && b[4] == 0x00u &&
      b[5] == 0x00u && b[6] == 0x00u && b[7] == 0x00u) {
    sine_test_active_ = false;
    set_stream_kind(StreamKind::None);
    audio_stream_.clear();
    ++audio_stream_generation_;
    return;
  }
  if (b[0] == 0x4du && b[1] == 0xeau && b[2] == 0x6du && b[3] == 0x54u && b[4] == 0x00u &&
      b[5] == 0x00u && b[6] == 0x00u && b[7] == 0x00u) {
    set_stream_kind(StreamKind::None);
    sci_regs_[kSciHdat0] = 0x807fu;
    ++audio_stream_generation_;
    return;
  }
  if (b[0] == 0x53u && b[1] == 0x70u && b[2] == 0xeeu && b[4] == 0x00u && b[5] == 0x00u &&
      b[6] == 0x00u && b[7] == 0x00u) {
    const auto index = static_cast<std::uint8_t>(b[3] & 0x0fu);
    const auto value = sci_read(index);
    set_stream_kind(StreamKind::None);
    if (index == kSciHdat0) {
      sci_regs_[kSciHdat1] = value;
    } else {
      sci_regs_[kSciHdat0] = value;
    }
    ++audio_stream_generation_;
  }
}

void Device::detect_stream_byte(std::uint8_t value) {
  if (stream_window_size_ < stream_window_.size()) {
    stream_window_[stream_window_size_++] = value;
  } else {
    std::move(stream_window_.begin() + 1, stream_window_.end(), stream_window_.begin());
    stream_window_.back() = value;
  }

  detect_mp3_header();
  if (stream_window_size_ >= 4u && stream_window_[0] == 'R' && stream_window_[1] == 'I' &&
      stream_window_[2] == 'F' && stream_window_[3] == 'F') {
    set_stream_kind(StreamKind::Wav);
    sci_regs_[kSciHdat1] = 0x7665u;
    sci_regs_[kSciHdat0] = 0x7761u;
    if (stream_window_size_ >= 28u && stream_window_[8] == 'W' && stream_window_[9] == 'A' &&
        stream_window_[10] == 'V' && stream_window_[11] == 'E') {
      const auto channels = static_cast<std::uint16_t>(
          static_cast<std::uint16_t>(stream_window_[22]) |
          (static_cast<std::uint16_t>(stream_window_[23]) << 8u));
      const auto sample_rate = static_cast<std::uint32_t>(stream_window_[24]) |
          (static_cast<std::uint32_t>(stream_window_[25]) << 8u) |
          (static_cast<std::uint32_t>(stream_window_[26]) << 16u) |
          (static_cast<std::uint32_t>(stream_window_[27]) << 24u);
      if (sample_rate != 0 && sample_rate <= 0xffffu) {
        sci_regs_[kSciAudata] = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(sample_rate) & 0xfffeu) | (channels > 1u ? 1u : 0u));
      }
    }
  } else if (stream_window_size_ >= 4u && stream_window_[0] == 'M' && stream_window_[1] == 'T' &&
             stream_window_[2] == 'h' && stream_window_[3] == 'd') {
    set_stream_kind(StreamKind::Midi);
    sci_regs_[kSciHdat1] = 0x4d54u;
    sci_regs_[kSciHdat0] = 0x6864u;
  } else if (stream_window_size_ >= 16u && stream_window_[0] == 0x30u && stream_window_[1] == 0x26u &&
             stream_window_[2] == 0xb2u && stream_window_[3] == 0x75u) {
    set_stream_kind(StreamKind::Wma);
    sci_regs_[kSciHdat1] = 0x574du;
    sci_regs_[kSciHdat0] = 0x4100u;
  }
}

void Device::detect_mp3_header() {
  if (stream_window_size_ < 4u) {
    return;
  }
  for (std::size_t i = 0; i + 3u < stream_window_size_; ++i) {
    const auto b0 = stream_window_[i];
    const auto b1 = stream_window_[i + 1u];
    const auto b2 = stream_window_[i + 2u];
    const auto b3 = stream_window_[i + 3u];
    if (b0 != 0xffu || (b1 & 0xe0u) != 0xe0u) {
      continue;
    }
    const auto version = static_cast<std::uint8_t>((b1 >> 3u) & 0x03u);
    const auto layer = static_cast<std::uint8_t>((b1 >> 1u) & 0x03u);
    const auto bitrate_index = static_cast<std::uint8_t>((b2 >> 4u) & 0x0fu);
    const auto sample_index = static_cast<std::uint8_t>((b2 >> 2u) & 0x03u);
    if (version == 1u || layer == 0u || bitrate_index == 0u || bitrate_index == 0x0fu || sample_index == 3u) {
      continue;
    }
    const auto channel_mode = static_cast<std::uint8_t>((b3 >> 6u) & 0x03u);
    set_stream_kind(StreamKind::Mp3);
    sci_regs_[kSciHdat1] = static_cast<std::uint16_t>((static_cast<std::uint16_t>(b0) << 8u) | b1);
    sci_regs_[kSciHdat0] = static_cast<std::uint16_t>((static_cast<std::uint16_t>(b2) << 8u) | b3);
    sci_regs_[kSciAudata] = mp3_audata(version, sample_index, channel_mode);
    return;
  }
}

void Device::set_stream_kind(StreamKind kind) {
  stream_kind_ = kind;
  if (kind == StreamKind::None) {
    sci_regs_[kSciHdat0] = 0;
    sci_regs_[kSciHdat1] = 0;
  }
}

std::uint16_t Device::read_wram() const {
  return wram_[sci_regs_[kSciWramAddr]];
}

void Device::write_wram(std::uint16_t value) {
  wram_[sci_regs_[kSciWramAddr]] = value;
  ++sci_regs_[kSciWramAddr];
}

} // namespace c33::vs1003
