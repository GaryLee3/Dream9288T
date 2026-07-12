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

struct Mp3FrameInfo {
  std::uint32_t bytes = 0;
  std::uint32_t samples = 0;
  std::uint32_t sample_rate = 0;
};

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

std::uint32_t mp3_sample_rate(std::uint8_t version, std::uint8_t sample_index) {
  const auto audata = mp3_audata(version, sample_index, 3u);
  return static_cast<std::uint32_t>(audata & 0xfffeu);
}

std::uint16_t mp3_bitrate(std::uint8_t version, std::uint8_t layer, std::uint8_t index) {
  static constexpr std::array<std::uint16_t, 16> kMpeg1Layer1{
      0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448, 0};
  static constexpr std::array<std::uint16_t, 16> kMpeg1Layer2{
      0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 0};
  static constexpr std::array<std::uint16_t, 16> kMpeg1Layer3{
      0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
  static constexpr std::array<std::uint16_t, 16> kMpeg2Layer1{
      0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256, 0};
  static constexpr std::array<std::uint16_t, 16> kMpeg2Layer23{
      0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
  if (index >= 16u) {
    return 0;
  }
  if (version == 3u) {
    return layer == 3u ? kMpeg1Layer1[index] : (layer == 2u ? kMpeg1Layer2[index] : kMpeg1Layer3[index]);
  }
  return layer == 3u ? kMpeg2Layer1[index] : kMpeg2Layer23[index];
}

bool parse_mp3_frame_header(const std::array<std::uint8_t, 4> &header, Mp3FrameInfo &info) {
  const auto b0 = header[0];
  const auto b1 = header[1];
  const auto b2 = header[2];
  if (b0 != 0xffu || (b1 & 0xe0u) != 0xe0u) {
    return false;
  }
  const auto version = static_cast<std::uint8_t>((b1 >> 3u) & 0x03u);
  const auto layer = static_cast<std::uint8_t>((b1 >> 1u) & 0x03u);
  const auto bitrate_index = static_cast<std::uint8_t>((b2 >> 4u) & 0x0fu);
  const auto sample_index = static_cast<std::uint8_t>((b2 >> 2u) & 0x03u);
  if (version == 1u || layer == 0u || bitrate_index == 0u || bitrate_index == 0x0fu || sample_index == 3u) {
    return false;
  }
  const auto bitrate = static_cast<std::uint32_t>(mp3_bitrate(version, layer, bitrate_index)) * 1000u;
  const auto sample_rate = mp3_sample_rate(version, sample_index);
  if (bitrate == 0 || sample_rate == 0) {
    return false;
  }
  const auto padding = static_cast<std::uint32_t>((b2 >> 1u) & 0x01u);
  if (layer == 3u) {
    info.bytes = ((12u * bitrate / sample_rate) + padding) * 4u;
    info.samples = 384u;
  } else if (layer == 1u && version != 3u) {
    info.bytes = 72u * bitrate / sample_rate + padding;
    info.samples = 576u;
  } else {
    info.bytes = 144u * bitrate / sample_rate + padding;
    info.samples = 1152u;
  }
  info.sample_rate = sample_rate;
  return info.bytes >= header.size();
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
  mp3_frame_header_.fill(0);
  mp3_frame_header_size_ = 0;
  mp3_frame_bytes_remaining_ = 0;
  mp3_frame_samples_ = 0;
  mp3_frame_sample_rate_ = 0;
  mp3_decoded_time_us_ = 0;
  mp3_bitrate_kbps_ = 0;
  sample_rate_hz_ = 0;
  channel_count_ = 0;
  id3_tag_bytes_ = 0;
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

  if (stream_kind_ != StreamKind::None && stream_kind_ != StreamKind::Mp3 && clocks != 0) {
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
    if (index == kSciDecodeTime) {
      mp3_decoded_time_us_ = static_cast<std::uint64_t>(value) * 1000000u;
    }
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
  track_mp3_frame_byte(value);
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

  if (stream_window_size_ == 10u && stream_window_[0] == 'I' && stream_window_[1] == 'D' &&
      stream_window_[2] == '3' && (stream_window_[6] & 0x80u) == 0 && (stream_window_[7] & 0x80u) == 0 &&
      (stream_window_[8] & 0x80u) == 0 && (stream_window_[9] & 0x80u) == 0) {
    id3_tag_bytes_ = 10u + (static_cast<std::uint32_t>(stream_window_[6]) << 21u) +
                     (static_cast<std::uint32_t>(stream_window_[7]) << 14u) +
                     (static_cast<std::uint32_t>(stream_window_[8]) << 7u) + stream_window_[9];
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
        sample_rate_hz_ = sample_rate;
        channel_count_ = static_cast<std::uint8_t>(channels > 1u ? 2u : 1u);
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
    mp3_bitrate_kbps_ = mp3_bitrate(version, layer, bitrate_index);
    sample_rate_hz_ = mp3_sample_rate(version, sample_index);
    channel_count_ = static_cast<std::uint8_t>(channel_mode == 3u ? 1u : 2u);
    return;
  }
}

void Device::track_mp3_frame_byte(std::uint8_t value) {
  if (mp3_frame_bytes_remaining_ != 0) {
    --mp3_frame_bytes_remaining_;
    if (mp3_frame_bytes_remaining_ == 0) {
      complete_mp3_frame();
    }
    return;
  }

  if (mp3_frame_header_size_ < mp3_frame_header_.size()) {
    mp3_frame_header_[mp3_frame_header_size_++] = value;
  }
  if (mp3_frame_header_size_ < mp3_frame_header_.size()) {
    return;
  }

  Mp3FrameInfo frame;
  if (parse_mp3_frame_header(mp3_frame_header_, frame)) {
    mp3_frame_header_size_ = 0;
    mp3_frame_bytes_remaining_ = frame.bytes - static_cast<std::uint32_t>(mp3_frame_header_.size());
    mp3_frame_samples_ = frame.samples;
    mp3_frame_sample_rate_ = frame.sample_rate;
    if (mp3_frame_bytes_remaining_ == 0) {
      complete_mp3_frame();
    }
    return;
  }

  std::move(mp3_frame_header_.begin() + 1, mp3_frame_header_.end(), mp3_frame_header_.begin());
  mp3_frame_header_size_ = static_cast<std::uint8_t>(mp3_frame_header_.size() - 1u);
}

void Device::complete_mp3_frame() {
  if (mp3_frame_samples_ == 0 || mp3_frame_sample_rate_ == 0) {
    return;
  }
  mp3_decoded_time_us_ +=
      static_cast<std::uint64_t>(mp3_frame_samples_) * 1000000u / mp3_frame_sample_rate_;
  sci_regs_[kSciDecodeTime] = static_cast<std::uint16_t>(
      std::min<std::uint64_t>(mp3_decoded_time_us_ / 1000000u, 0xffffu));
  mp3_frame_samples_ = 0;
  mp3_frame_sample_rate_ = 0;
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
