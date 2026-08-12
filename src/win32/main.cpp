#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <knownfolders.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

constexpr wchar_t kWindowClass[] = L"Dream9288T.Native.Window";
constexpr wchar_t kAboutClass[] = L"Dream9288T.Native.About";
constexpr wchar_t kFilesClass[] = L"Dream9288T.Native.Files";
constexpr wchar_t kWindowTitle[] = L"Dream9288T Preview2";
constexpr wchar_t kSingleInstanceName[] = L"Local\\Dream9288T.NativeApp";
constexpr UINT kFrameMessage = WM_APP + 1;
constexpr UINT kStatusMessage = WM_APP + 2;
constexpr UINT kTelemetryMessage = WM_APP + 3;
constexpr UINT kFilesResultMessage = WM_APP + 4;
constexpr UINT_PTR kUiTimer = 1;
constexpr int kLcdWidth = 240;
constexpr int kLcdHeight = 160;
constexpr int kLcdScale = 2;
constexpr COLORREF kWindowBackground = RGB(235, 237, 231);
constexpr COLORREF kKeyboardPanelBackground = RGB(225, 228, 220);
constexpr DWORD kMainWindowStyle =
    WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
constexpr int kUtilityFiles = 100;
constexpr int kUtilityDiagnostics = 101;
constexpr int kUtilityCpu = 102;
constexpr int kUtilityAbout = 103;
constexpr int kKeyboardBase = 200;
constexpr int kFilesUp = 400;
constexpr int kFilesRefresh = 401;
constexpr int kFilesImport = 402;
constexpr int kFilesExport = 403;
constexpr int kFilesMkdir = 404;
constexpr int kFilesRename = 405;
constexpr int kFilesDelete = 406;
constexpr int kFilesName = 407;
constexpr int kFilesList = 408;

struct KeyButton {
  HWND window = nullptr;
  std::wstring label;
  std::wstring diagnostic_label;
  int layout_row = 0;
  double width_weight = 1.0;
  int matrix_row = -1;
  int matrix_column = -1;
  int key6_bit = -1;
  unsigned hold_ms = 35;
  bool host_light = false;
};

HWND g_window = nullptr;
HANDLE g_instance_mutex = nullptr;
HANDLE g_child_process = nullptr;
HANDLE g_child_thread = nullptr;
HANDLE g_child_stdin = nullptr;
HANDLE g_child_stdout = nullptr;
HANDLE g_file_manager_process = nullptr;
HANDLE g_file_manager_job = nullptr;
std::thread g_prepare_thread;
std::thread g_reader_thread;
std::thread g_file_manager_thread;
std::atomic<bool> g_closing{false};
std::atomic<bool> g_file_manager_active{false};
std::atomic<bool> g_file_manager_busy{false};
std::atomic<std::uint64_t> g_key_sequence{0};
std::atomic<std::uint64_t> g_frame_count{0};
std::atomic<DWORD> g_child_pid{0};
std::filesystem::path g_exe_directory;
std::filesystem::path g_data_directory;
std::filesystem::path g_runtime_nand;
std::filesystem::path g_audio_temp;

struct Fat16Entry {
  bool directory = false;
  std::uint64_t size = 0;
  std::wstring short_name;
  std::wstring path;
};
enum class FilesOperation { List, Mutate, Extract };
struct FilesWorkerResult {
  FilesOperation operation = FilesOperation::List;
  bool success = false;
  std::wstring output;
};
HWND g_files_window = nullptr;
HWND g_files_list = nullptr;
HWND g_files_path_label = nullptr;
HWND g_files_status_label = nullptr;
HWND g_files_name_edit = nullptr;
std::wstring g_files_current_path = L"/";
std::vector<Fat16Entry> g_files_entries;

std::mutex g_frame_mutex;
std::array<std::uint32_t, kLcdWidth * kLcdHeight> g_frame_pixels{};
bool g_has_frame = false;
std::uint64_t g_firmware_frame = 0;
std::vector<double> g_frame_intervals_ms;
ULONGLONG g_previous_frame_tick = 0;
double g_fps = 0.0;

struct CpuTelemetry {
  bool valid = false;
  std::uint64_t sequence = 0;
  std::uint32_t pc = 0;
  std::uint32_t psr = 0;
  std::uint32_t sp = 0;
  std::uint16_t opcode = 0;
  std::uint16_t flags = 0;
  std::uint64_t executed_steps = 0;
  std::uint64_t cycles = 0;
  std::uint64_t frames = 0;
  std::uint32_t steps_per_second = 0;
  std::uint32_t cycles_per_second = 0;
  std::uint32_t bus_per_second = 0;
  std::uint32_t frame_millihz = 0;
  std::uint32_t input_events = 0;
  std::uint64_t audio_bytes = 0;
  std::array<std::uint32_t, 8> regs{};
  std::wstring disasm;
};
std::mutex g_cpu_telemetry_mutex;
CpuTelemetry g_cpu_telemetry;

std::mutex g_status_mutex;
std::wstring g_status = L"正在准备原生 Windows 程序…";
std::wstring g_error;
bool g_diagnostics_visible = false;
bool g_cpu_visible = false;
bool g_light_on = true;
bool g_about_visible = false;
int g_about_scroll = 0;
int g_about_max_scroll = 0;
RECT g_about_close_rect{};

std::mutex g_audio_mutex;
std::mutex g_file_manager_mutex;
std::uint64_t g_audio_generation = 0;
std::uint32_t g_audio_kind = 0;
std::vector<std::uint8_t> g_audio_stream;
std::vector<std::uint8_t> g_playing_wave;
struct WaveOutBuffer {
  WAVEHDR header{};
  std::vector<std::uint8_t> bytes;
};
HWAVEOUT g_wave_out = nullptr;
WAVEFORMATEX g_wave_format{};
std::deque<std::unique_ptr<WaveOutBuffer>> g_wave_buffers;
std::vector<std::uint8_t> g_wave_pending;
bool g_wave_header_parsed = false;
bool g_wave_streaming = false;
std::uint64_t g_cached_mp3_hash = 0;
std::size_t g_cached_mp3_size = 0;
std::atomic<ULONGLONG> g_speech_request_tick{0};
std::atomic<long> g_speech_first_chunk_ms{-1};
std::atomic<long> g_speech_playback_ms{-1};

HFONT g_ui_font = nullptr;
HFONT g_title_font = nullptr;
HFONT g_small_font = nullptr;
HFONT g_mono_font = nullptr;
HDC g_back_buffer_dc = nullptr;
HBITMAP g_back_buffer_bitmap = nullptr;
HGDIOBJ g_back_buffer_previous = nullptr;
int g_back_buffer_width = 0;
int g_back_buffer_height = 0;
std::array<HWND, 4> g_utility_buttons{};
HWND g_status_label = nullptr;
HWND g_credit_label = nullptr;
HWND g_about_overlay = nullptr;
std::vector<KeyButton> g_key_buttons;

std::wstring windows_error(DWORD code = GetLastError()) {
  wchar_t *message = nullptr;
  FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                     FORMAT_MESSAGE_IGNORE_INSERTS,
                 nullptr, code, 0, reinterpret_cast<wchar_t *>(&message), 0, nullptr);
  std::wstring result = message == nullptr ? L"未知 Windows 错误" : message;
  if (message != nullptr) {
    LocalFree(message);
  }
  while (!result.empty() && (result.back() == L'\r' || result.back() == L'\n')) {
    result.pop_back();
  }
  return result;
}

std::wstring utf8_to_wide(const char *text, int length) {
  if (text == nullptr || length <= 0) return {};
  const auto wide_length = MultiByteToWideChar(CP_UTF8, 0, text, length, nullptr, 0);
  if (wide_length <= 0) return {};
  std::wstring result(static_cast<std::size_t>(wide_length), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text, length, result.data(), wide_length);
  return result;
}

std::wstring quote_argument(const std::filesystem::path &path) {
  const auto text = path.wstring();
  std::wstring quoted = L"\"";
  unsigned backslashes = 0;
  for (const auto character : text) {
    if (character == L'\\') {
      ++backslashes;
      continue;
    }
    if (character == L'\"') {
      quoted.append(backslashes * 2u + 1u, L'\\');
      quoted.push_back(L'\"');
      backslashes = 0;
      continue;
    }
    quoted.append(backslashes, L'\\');
    backslashes = 0;
    quoted.push_back(character);
  }
  quoted.append(backslashes * 2u, L'\\');
  quoted.push_back(L'\"');
  return quoted;
}

void publish_status(std::wstring status, std::wstring error = {}) {
  {
    std::lock_guard lock(g_status_mutex);
    g_status = std::move(status);
    g_error = std::move(error);
  }
  if (g_window != nullptr) {
    PostMessageW(g_window, kStatusMessage, 0, 0);
  }
}

std::filesystem::path local_app_data() {
  std::array<wchar_t, 32768> override_path{};
  const auto override_length = GetEnvironmentVariableW(
      L"DREAM9288T_APP_DATA_ROOT", override_path.data(),
      static_cast<DWORD>(override_path.size()));
  if (override_length > 0 && override_length < override_path.size()) {
    return std::filesystem::path(override_path.data());
  }
  PWSTR raw = nullptr;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &raw)) && raw != nullptr) {
    std::filesystem::path result(raw);
    CoTaskMemFree(raw);
    return result;
  }
  std::array<wchar_t, 32768> fallback{};
  const auto length = GetEnvironmentVariableW(L"LOCALAPPDATA", fallback.data(),
                                               static_cast<DWORD>(fallback.size()));
  if (length > 0 && length < fallback.size()) {
    return std::filesystem::path(fallback.data());
  }
  return g_exe_directory;
}

bool read_exact(HANDLE stream, void *destination, std::size_t size) {
  auto *cursor = static_cast<std::uint8_t *>(destination);
  while (size != 0 && !g_closing.load(std::memory_order_acquire)) {
    DWORD received = 0;
    const auto chunk = static_cast<DWORD>(std::min<std::size_t>(size, 1024u * 1024u));
    if (!ReadFile(stream, cursor, chunk, &received, nullptr) || received == 0) {
      return false;
    }
    cursor += received;
    size -= received;
  }
  return size == 0;
}

std::uint16_t read_u16(const std::uint8_t *data) {
  return static_cast<std::uint16_t>(data[0] | (static_cast<std::uint16_t>(data[1]) << 8u));
}

std::uint32_t read_u32(const std::uint8_t *data) {
  return static_cast<std::uint32_t>(data[0]) |
         (static_cast<std::uint32_t>(data[1]) << 8u) |
         (static_cast<std::uint32_t>(data[2]) << 16u) |
         (static_cast<std::uint32_t>(data[3]) << 24u);
}

std::uint64_t read_u64(const std::uint8_t *data) {
  return static_cast<std::uint64_t>(read_u32(data)) |
         (static_cast<std::uint64_t>(read_u32(data + 4)) << 32u);
}

void write_u32(std::uint8_t *data, std::uint32_t value) {
  data[0] = static_cast<std::uint8_t>(value);
  data[1] = static_cast<std::uint8_t>(value >> 8u);
  data[2] = static_cast<std::uint8_t>(value >> 16u);
  data[3] = static_cast<std::uint8_t>(value >> 24u);
}

enum class WaveHeaderState { Incomplete, Valid, Invalid };

WaveHeaderState parse_wave_header(const std::vector<std::uint8_t> &data,
                                  WAVEFORMATEX &format, std::size_t &data_offset) {
  data_offset = 0;
  if (data.size() < 12) return WaveHeaderState::Incomplete;
  if (std::memcmp(data.data(), "RIFF", 4) != 0 ||
      std::memcmp(data.data() + 8, "WAVE", 4) != 0) {
    return WaveHeaderState::Invalid;
  }
  bool has_format = false;
  std::size_t offset = 12;
  while (offset + 8 <= data.size()) {
    const auto chunk_size = static_cast<std::size_t>(read_u32(data.data() + offset + 4));
    const auto payload_offset = offset + 8;
    if (std::memcmp(data.data() + offset, "data", 4) == 0) {
      if (!has_format) return WaveHeaderState::Invalid;
      data_offset = payload_offset;
      return WaveHeaderState::Valid;
    }
    if (std::memcmp(data.data() + offset, "fmt ", 4) == 0) {
      if (chunk_size < 16) return WaveHeaderState::Invalid;
      if (data.size() - payload_offset < 16) return WaveHeaderState::Incomplete;
      format = {};
      format.wFormatTag = read_u16(data.data() + payload_offset);
      format.nChannels = read_u16(data.data() + payload_offset + 2);
      format.nSamplesPerSec = read_u32(data.data() + payload_offset + 4);
      format.nAvgBytesPerSec = read_u32(data.data() + payload_offset + 8);
      format.nBlockAlign = read_u16(data.data() + payload_offset + 12);
      format.wBitsPerSample = read_u16(data.data() + payload_offset + 14);
      format.cbSize = 0;
      has_format = format.wFormatTag == WAVE_FORMAT_PCM && format.nChannels != 0 &&
                   format.nSamplesPerSec != 0 && format.nAvgBytesPerSec != 0 &&
                   format.nBlockAlign != 0;
      if (!has_format) return WaveHeaderState::Invalid;
    }
    if (chunk_size > data.size() - payload_offset) return WaveHeaderState::Incomplete;
    const auto advance = 8u + chunk_size + (chunk_size & 1u);
    if (advance > data.size() - offset) return WaveHeaderState::Incomplete;
    offset += advance;
  }
  return WaveHeaderState::Incomplete;
}

bool same_wave_format(const WAVEFORMATEX &left, const WAVEFORMATEX &right) {
  return left.wFormatTag == right.wFormatTag && left.nChannels == right.nChannels &&
         left.nSamplesPerSec == right.nSamplesPerSec &&
         left.nAvgBytesPerSec == right.nAvgBytesPerSec &&
         left.nBlockAlign == right.nBlockAlign &&
         left.wBitsPerSample == right.wBitsPerSample;
}

void cleanup_wave_buffers_locked(bool force = false) {
  for (auto iterator = g_wave_buffers.begin(); iterator != g_wave_buffers.end();) {
    auto &buffer = *iterator;
    if (force || (buffer->header.dwFlags & WHDR_DONE) != 0) {
      if (g_wave_out != nullptr) {
        waveOutUnprepareHeader(g_wave_out, &buffer->header, sizeof(buffer->header));
      }
      iterator = g_wave_buffers.erase(iterator);
    } else {
      ++iterator;
    }
  }
}

void reset_wave_output_locked(bool close_device) {
  if (g_wave_out != nullptr) {
    waveOutReset(g_wave_out);
    cleanup_wave_buffers_locked(true);
    if (close_device) {
      waveOutClose(g_wave_out);
      g_wave_out = nullptr;
      g_wave_format = {};
    }
  } else {
    g_wave_buffers.clear();
  }
  g_wave_pending.clear();
  g_wave_header_parsed = false;
  g_wave_streaming = false;
}

bool open_wave_output_locked(const WAVEFORMATEX &format) {
  cleanup_wave_buffers_locked();
  if (g_wave_out != nullptr && same_wave_format(g_wave_format, format)) return true;
  reset_wave_output_locked(true);
  auto requested = format;
  if (waveOutOpen(&g_wave_out, WAVE_MAPPER, &requested, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
    g_wave_out = nullptr;
    return false;
  }
  g_wave_format = format;
  return true;
}

void prewarm_pronunciation_audio() {
  WAVEFORMATEX format{};
  format.wFormatTag = WAVE_FORMAT_PCM;
  format.nChannels = 1;
  format.nSamplesPerSec = 8000;
  format.wBitsPerSample = 16;
  format.nBlockAlign = 2;
  format.nAvgBytesPerSec = 16000;
  std::lock_guard lock(g_audio_mutex);
  open_wave_output_locked(format);
}

bool submit_wave_pcm_locked(std::vector<std::uint8_t> bytes) {
  if (g_wave_out == nullptr || bytes.empty()) return false;
  cleanup_wave_buffers_locked();
  auto buffer = std::make_unique<WaveOutBuffer>();
  buffer->bytes = std::move(bytes);
  buffer->header.lpData = reinterpret_cast<LPSTR>(buffer->bytes.data());
  buffer->header.dwBufferLength = static_cast<DWORD>(buffer->bytes.size());
  if (waveOutPrepareHeader(g_wave_out, &buffer->header, sizeof(buffer->header)) !=
      MMSYSERR_NOERROR) {
    return false;
  }
  if (waveOutWrite(g_wave_out, &buffer->header, sizeof(buffer->header)) != MMSYSERR_NOERROR) {
    waveOutUnprepareHeader(g_wave_out, &buffer->header, sizeof(buffer->header));
    return false;
  }
  g_wave_buffers.push_back(std::move(buffer));
  if (!g_wave_streaming) {
    g_wave_streaming = true;
    const auto requested = g_speech_request_tick.load(std::memory_order_acquire);
    if (requested != 0) {
      g_speech_playback_ms.store(static_cast<long>(GetTickCount64() - requested),
                                 std::memory_order_release);
    }
  }
  return true;
}

void feed_wave_pcm_locked(const std::uint8_t *bytes, std::size_t size, bool finish) {
  if (bytes != nullptr && size != 0) {
    g_wave_pending.insert(g_wave_pending.end(), bytes, bytes + size);
  }
  // The firmware emits pronunciation PCM in bursts while it performs NAND
  // work.  Feeding those bursts to waveOut independently creates audible gaps
  // even when every individual write succeeds.  Keep the complete utterance
  // in memory and submit it as one hardware buffer at the generation boundary.
  // This intentionally favours uninterrupted speech over first-sample latency.
  if (!finish || g_wave_out == nullptr || g_wave_format.nBlockAlign == 0) return;
  const auto alignment = static_cast<std::size_t>(g_wave_format.nBlockAlign);
  const auto available = g_wave_pending.size() - (g_wave_pending.size() % alignment);
  if (available == 0) return;
  std::vector<std::uint8_t> block(g_wave_pending.begin(),
                                  g_wave_pending.begin() + static_cast<std::ptrdiff_t>(available));
  if (submit_wave_pcm_locked(std::move(block))) {
    g_wave_pending.erase(g_wave_pending.begin(),
                         g_wave_pending.begin() + static_cast<std::ptrdiff_t>(available));
  }
}

void play_wave_stream(std::vector<std::uint8_t> data) {
  if (data.size() < 44 || std::memcmp(data.data(), "RIFF", 4) != 0 ||
      std::memcmp(data.data() + 8, "WAVE", 4) != 0) {
    return;
  }
  std::size_t offset = 12;
  std::size_t data_offset = 0;
  while (offset + 8 <= data.size()) {
    const auto chunk_size = static_cast<std::size_t>(read_u32(data.data() + offset + 4));
    if (std::memcmp(data.data() + offset, "data", 4) == 0) {
      data_offset = offset + 8;
      break;
    }
    const auto advance = 8u + chunk_size + (chunk_size & 1u);
    if (advance > data.size() - offset) {
      break;
    }
    offset += advance;
  }
  if (data_offset == 0 || data_offset >= data.size()) {
    return;
  }
  const auto payload_size = data.size() - data_offset;
  write_u32(data.data() + data_offset - 4,
            static_cast<std::uint32_t>(std::min<std::size_t>(payload_size, 0xffffffffu)));
  write_u32(data.data() + 4,
            static_cast<std::uint32_t>(std::min<std::size_t>(data.size() - 8, 0xffffffffu)));

  PlaySoundW(nullptr, nullptr, SND_ASYNC);
  g_playing_wave = std::move(data);
  PlaySoundW(reinterpret_cast<LPCWSTR>(g_playing_wave.data()), nullptr,
             SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

void play_mp3_stream(const std::vector<std::uint8_t> &data) {
  if (data.size() < 8) {
    return;
  }
  reset_wave_output_locked(false);
  std::error_code error;
  std::filesystem::create_directories(g_audio_temp, error);
  const auto file = g_audio_temp / L"current.mp3";
  std::uint64_t hash = 1469598103934665603ull;
  for (const auto byte : data) {
    hash ^= byte;
    hash *= 1099511628211ull;
  }
  const bool needs_write = !std::filesystem::exists(file) || hash != g_cached_mp3_hash ||
                           data.size() != g_cached_mp3_size;
  if (needs_write) {
    std::ofstream output(file, std::ios::binary | std::ios::trunc);
    if (!output) {
      return;
    }
    output.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!output) return;
    g_cached_mp3_hash = hash;
    g_cached_mp3_size = data.size();
  }
  mciSendStringW(L"close dream9288t_audio", nullptr, 0, nullptr);
  const auto open = L"open " + quote_argument(file) + L" type mpegvideo alias dream9288t_audio";
  if (mciSendStringW(open.c_str(), nullptr, 0, nullptr) == 0) {
    mciSendStringW(L"play dream9288t_audio", nullptr, 0, nullptr);
  }
}

void finish_audio_stream_locked() {
  if (g_audio_kind == 2u) {
    if (g_wave_header_parsed) {
      feed_wave_pcm_locked(nullptr, 0, true);
    } else if (!g_audio_stream.empty()) {
      play_wave_stream(std::move(g_audio_stream));
    }
  } else if (g_audio_kind == 1u) {
    if (!g_audio_stream.empty()) play_mp3_stream(g_audio_stream);
  }
  g_audio_stream.clear();
  g_wave_pending.clear();
  g_wave_header_parsed = false;
  g_wave_streaming = false;
}

void receive_audio(std::uint64_t generation, std::uint32_t kind,
                   std::vector<std::uint8_t> payload) {
  std::lock_guard lock(g_audio_mutex);
  if (kind == 0u) {
    finish_audio_stream_locked();
    g_audio_generation = generation;
    g_audio_kind = 0;
    return;
  }
  const bool new_stream = generation != g_audio_generation || kind != g_audio_kind;
  if (new_stream) {
    finish_audio_stream_locked();
  }
  g_audio_generation = generation;
  g_audio_kind = kind;
  const auto requested = g_speech_request_tick.load(std::memory_order_acquire);
  if (requested != 0 && g_speech_first_chunk_ms.load(std::memory_order_acquire) < 0) {
    g_speech_first_chunk_ms.store(static_cast<long>(GetTickCount64() - requested),
                                  std::memory_order_release);
  }
  if (kind != 2u) {
    g_audio_stream.insert(g_audio_stream.end(), payload.begin(), payload.end());
    return;
  }
  if (new_stream) {
    mciSendStringW(L"close dream9288t_audio", nullptr, 0, nullptr);
    g_wave_pending.clear();
    g_wave_header_parsed = false;
    g_wave_streaming = false;
  }
  if (g_wave_header_parsed) {
    feed_wave_pcm_locked(payload.data(), payload.size(), false);
    return;
  }
  g_audio_stream.insert(g_audio_stream.end(), payload.begin(), payload.end());
  WAVEFORMATEX format{};
  std::size_t data_offset = 0;
  if (parse_wave_header(g_audio_stream, format, data_offset) == WaveHeaderState::Valid &&
      open_wave_output_locked(format)) {
    g_wave_header_parsed = true;
    feed_wave_pcm_locked(g_audio_stream.data() + data_offset,
                         g_audio_stream.size() - data_offset, false);
    g_audio_stream.clear();
  }
}

bool valid_magic(const std::array<char, 4> &magic) {
  return std::memcmp(magic.data(), "C3RF", 4) == 0 ||
         std::memcmp(magic.data(), "C3P2", 4) == 0 ||
         std::memcmp(magic.data(), "C3AU", 4) == 0 ||
         std::memcmp(magic.data(), "C3TM", 4) == 0;
}

bool read_stream_magic(HANDLE stream, std::array<char, 4> &magic) {
  if (!read_exact(stream, magic.data(), magic.size())) {
    return false;
  }
  while (!valid_magic(magic)) {
    char next = 0;
    if (!read_exact(stream, &next, 1)) {
      return false;
    }
    magic[0] = magic[1];
    magic[1] = magic[2];
    magic[2] = magic[3];
    magic[3] = next;
  }
  return true;
}

void frame_reader() {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
  while (!g_closing.load(std::memory_order_acquire)) {
    std::array<char, 4> magic{};
    if (!read_stream_magic(g_child_stdout, magic)) {
      break;
    }
    std::array<std::uint8_t, 16> header{};
    if (!read_exact(g_child_stdout, header.data(), header.size())) {
      break;
    }
    if (std::memcmp(magic.data(), "C3AU", 4) == 0) {
      const auto generation = read_u64(header.data());
      const auto kind = read_u32(header.data() + 8);
      const auto length = read_u32(header.data() + 12);
      if (length == 0 || length > 1024u * 1024u) {
        break;
      }
      std::vector<std::uint8_t> payload(length);
      if (!read_exact(g_child_stdout, payload.data(), payload.size())) {
        break;
      }
      receive_audio(generation, kind, std::move(payload));
      continue;
    }
    if (std::memcmp(magic.data(), "C3TM", 4) == 0) {
      const auto version = read_u16(header.data());
      const auto sequence = read_u64(header.data() + 4);
      const auto length = read_u32(header.data() + 12);
      if (version != 1u || length != 148u) {
        break;
      }
      std::array<std::uint8_t, 148> payload{};
      if (!read_exact(g_child_stdout, payload.data(), payload.size())) {
        break;
      }
      CpuTelemetry telemetry;
      telemetry.valid = true;
      telemetry.sequence = sequence;
      telemetry.pc = read_u32(payload.data());
      telemetry.psr = read_u32(payload.data() + 4);
      telemetry.sp = read_u32(payload.data() + 8);
      telemetry.opcode = read_u16(payload.data() + 12);
      telemetry.flags = read_u16(payload.data() + 14);
      telemetry.executed_steps = read_u64(payload.data() + 16);
      telemetry.cycles = read_u64(payload.data() + 24);
      telemetry.frames = read_u64(payload.data() + 32);
      telemetry.steps_per_second = read_u32(payload.data() + 40);
      telemetry.cycles_per_second = read_u32(payload.data() + 44);
      telemetry.bus_per_second = read_u32(payload.data() + 48);
      telemetry.frame_millihz = read_u32(payload.data() + 52);
      telemetry.input_events = read_u32(payload.data() + 56);
      telemetry.audio_bytes = read_u64(payload.data() + 60);
      for (std::size_t index = 0; index < telemetry.regs.size(); ++index) {
        telemetry.regs[index] = read_u32(payload.data() + 68 + index * 4u);
      }
      const auto disasm_begin = reinterpret_cast<const char *>(payload.data() + 100);
      const auto disasm_end = static_cast<const char *>(
          std::memchr(disasm_begin, '\0', 48u));
      const auto disasm_length = disasm_end == nullptr ? 48 :
          static_cast<int>(disasm_end - disasm_begin);
      telemetry.disasm = utf8_to_wide(disasm_begin, disasm_length);
      {
        std::lock_guard lock(g_cpu_telemetry_mutex);
        g_cpu_telemetry = std::move(telemetry);
      }
      if (g_window != nullptr && g_cpu_visible) {
        PostMessageW(g_window, kTelemetryMessage, 0, 0);
      }
      continue;
    }

    const auto width = read_u16(header.data());
    const auto height = read_u16(header.data() + 2);
    const auto firmware_frame = read_u64(header.data() + 4);
    const auto length = read_u32(header.data() + 12);
    const bool packed = std::memcmp(magic.data(), "C3P2", 4) == 0;
    const auto expected = packed ? (width * height + 3u) / 4u : width * height * 3u;
    if (width != kLcdWidth || height != kLcdHeight || length != expected || length > 1024u * 1024u) {
      break;
    }
    std::vector<std::uint8_t> payload(length);
    if (!read_exact(g_child_stdout, payload.data(), payload.size())) {
      break;
    }

    const auto now = GetTickCount64();
    {
      std::lock_guard lock(g_frame_mutex);
      if (packed) {
        for (std::size_t pixel = 0; pixel < g_frame_pixels.size(); ++pixel) {
          const auto value = static_cast<std::uint8_t>(
              (payload[pixel / 4u] >> (6u - static_cast<unsigned>(pixel & 3u) * 2u)) & 0x03u);
          const auto gray = static_cast<std::uint32_t>(value) * 85u;
          g_frame_pixels[pixel] = gray | (gray << 8u) | (gray << 16u);
        }
      } else {
        for (std::size_t pixel = 0; pixel < g_frame_pixels.size(); ++pixel) {
          const auto source = pixel * 3u;
          g_frame_pixels[pixel] = static_cast<std::uint32_t>(payload[source + 2]) |
                                  (static_cast<std::uint32_t>(payload[source + 1]) << 8u) |
                                  (static_cast<std::uint32_t>(payload[source]) << 16u);
        }
      }
      if (g_previous_frame_tick != 0 && now > g_previous_frame_tick) {
        const auto interval = static_cast<double>(now - g_previous_frame_tick);
        g_frame_intervals_ms.push_back(interval);
        if (g_frame_intervals_ms.size() > 120u) {
          g_frame_intervals_ms.erase(g_frame_intervals_ms.begin(),
                                     g_frame_intervals_ms.begin() +
                                         static_cast<std::ptrdiff_t>(g_frame_intervals_ms.size() - 120u));
        }
        double total = 0.0;
        for (const auto sample : g_frame_intervals_ms) {
          total += sample;
        }
        if (total > 0.0) {
          g_fps = 1000.0 * static_cast<double>(g_frame_intervals_ms.size()) / total;
        }
      }
      g_previous_frame_tick = now;
      g_has_frame = true;
      g_firmware_frame = firmware_frame;
    }
    g_frame_count.fetch_add(1, std::memory_order_relaxed);
    if (g_window != nullptr) {
      PostMessageW(g_window, kFrameMessage, 0, 0);
    }
  }

  if (!g_closing.load(std::memory_order_acquire)) {
    DWORD exit_code = STILL_ACTIVE;
    if (g_child_process != nullptr) {
      GetExitCodeProcess(g_child_process, &exit_code);
    }
    std::wostringstream message;
    message << L"模拟器已停止（代码 " << exit_code << L"）";
    publish_status(message.str(), L"请关闭程序后重新启动。运行数据会保留。" );
  }
}

bool send_child_text(const std::string &text) {
  if (g_child_stdin == nullptr || g_closing.load(std::memory_order_acquire)) {
    return false;
  }
  DWORD written = 0;
  return WriteFile(g_child_stdin, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) &&
         written == text.size();
}

void send_matrix_key(int row, int column, unsigned hold_ms) {
  if (row == 3 && column == 6) {
    g_speech_request_tick.store(GetTickCount64(), std::memory_order_release);
    g_speech_first_chunk_ms.store(-1, std::memory_order_release);
    g_speech_playback_ms.store(-1, std::memory_order_release);
  }
  const auto sequence = g_key_sequence.fetch_add(1, std::memory_order_relaxed) + 1u;
  std::ostringstream command;
  command << "key:" << sequence << ':' << row << ':' << column << ':' << hold_ms << "\n";
  send_child_text(command.str());
}

void send_key6(int bit, unsigned hold_ms) {
  const auto sequence = g_key_sequence.fetch_add(1, std::memory_order_relaxed) + 1u;
  std::ostringstream command;
  command << "key6:" << sequence << ':' << bit << ':' << hold_ms << "\n";
  send_child_text(command.str());
}

bool launch_emulator() {
  const auto emulator = g_exe_directory / L"c33emu.exe";
  const auto bootstrap = g_exe_directory / L"bootstrap_rom.bin";
  if (!std::filesystem::exists(emulator) || !std::filesystem::exists(bootstrap)) {
    publish_status(L"发布文件不完整", L"缺少 c33emu.exe 或 bootstrap_rom.bin。");
    return false;
  }
  // The firmware's pronunciation resources consistently use 8 kHz mono PCM.
  // Opening the shared waveOut device during startup removes its one-time
  // initialization cost from the user's first press of the Speech key.
  prewarm_pronunciation_audio();

  SECURITY_ATTRIBUTES security{};
  security.nLength = sizeof(security);
  security.bInheritHandle = TRUE;
  HANDLE stdout_write = nullptr;
  HANDLE stdin_read = nullptr;
  if (!CreatePipe(&g_child_stdout, &stdout_write, &security, 1024u * 1024u) ||
      !SetHandleInformation(g_child_stdout, HANDLE_FLAG_INHERIT, 0) ||
      !CreatePipe(&stdin_read, &g_child_stdin, &security, 64u * 1024u) ||
      !SetHandleInformation(g_child_stdin, HANDLE_FLAG_INHERIT, 0)) {
    publish_status(L"无法创建模拟器通信通道", windows_error());
    if (stdout_write != nullptr) CloseHandle(stdout_write);
    if (stdin_read != nullptr) CloseHandle(stdin_read);
    return false;
  }

  const auto null_handle = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                       &security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  startup.dwFlags = STARTF_USESTDHANDLES;
  startup.hStdInput = stdin_read;
  startup.hStdOutput = stdout_write;
  startup.hStdError = null_handle;

  static constexpr wchar_t kWaitKinds[] =
      L"lcd-bitbang,word-copy,byte-fill,halfword-fill,halfword-table-copy,div1,"
      L"odd-word-table-scan,fixed-source-byte-copy,framed-port-byte-copy,poll,"
      L"memory-countdown,delayed-memory-countdown,memory-increment,register-increment,"
      L"keyboard-interrupt-delay,register-decrement-delay,nested-delay,fast-delay";
  // RGB transport preserves the LCDC's complete grayscale LUT. The reader
  // keeps C3P2 support for backward compatibility with older emulator builds.
  std::wstring command = quote_argument(emulator) +
      L" --steps 200000000000 --max-unknown-accesses 100000"
      L" --ram-size 0x00100000 --sdram-size 0x02000000"
      L" --fast-forward-delay-loops --skip-wait-loops --force-lcdc-240x160-2bpp"
      L" --run-peripherals --peripheral-quantum 1000 --jit"
      L" --live-lcdc-rgb-stdout 25000 --live-vs1003-audio-stdout"
      L" --live-cpu-telemetry-stdout --live-input-stdin"
      L" --wait-skip-kinds " + std::wstring(kWaitKinds) +
      L" --nand-dump " + quote_argument(g_runtime_nand) + L" " + quote_argument(bootstrap);

  SetEnvironmentVariableW(L"C33_PREVIEW_MODE", L"interactive");
  SetEnvironmentVariableW(L"C33_REALTIME_PERIPHERALS", L"1");
  SetEnvironmentVariableW(L"C33_LIVE_STATUS_ON_DEMAND", L"1");
  SetEnvironmentVariableW(L"DREAM9288T_DEVICE_PROFILE", L"9288T");

  PROCESS_INFORMATION process{};
  std::vector<wchar_t> mutable_command(command.begin(), command.end());
  mutable_command.push_back(L'\0');
  const auto launched = CreateProcessW(
      emulator.c_str(), mutable_command.data(), nullptr, nullptr, TRUE,
      CREATE_NO_WINDOW | ABOVE_NORMAL_PRIORITY_CLASS, nullptr, g_exe_directory.c_str(),
      &startup, &process);
  CloseHandle(stdout_write);
  CloseHandle(stdin_read);
  if (null_handle != INVALID_HANDLE_VALUE) CloseHandle(null_handle);
  if (!launched) {
    publish_status(L"模拟器启动失败", windows_error());
    return false;
  }
  g_child_process = process.hProcess;
  g_child_thread = process.hThread;
  g_child_pid.store(process.dwProcessId, std::memory_order_release);
  g_reader_thread = std::thread(frame_reader);
  publish_status(L"正在启动电子词典固件…");
  return true;
}

void prepare_and_launch() {
  try {
    g_data_directory = local_app_data() / L"Dream9288T" / L"data";
    g_runtime_nand = g_data_directory / L"preview_runtime_nand.bin";
    g_audio_temp = local_app_data() / L"Dream9288T" / L"audio";
    const auto source = g_exe_directory / L"data" / L"9288t_no_music_try_zero50.bin";
    if (!std::filesystem::exists(source)) {
      publish_status(L"发布文件不完整", L"缺少 data\\9288t_no_music_try_zero50.bin。");
      return;
    }
    std::filesystem::create_directories(g_data_directory);
    const auto source_size = std::filesystem::file_size(source);
    const bool needs_copy = !std::filesystem::exists(g_runtime_nand) ||
                            std::filesystem::file_size(g_runtime_nand) != source_size;
    if (needs_copy) {
      publish_status(L"首次启动：正在准备电子词典数据…");
      const auto temporary = g_runtime_nand.wstring() + L".tmp";
      std::error_code error;
      std::filesystem::remove(temporary, error);
      std::filesystem::copy_file(source, temporary,
                                 std::filesystem::copy_options::overwrite_existing);
      std::filesystem::rename(temporary, g_runtime_nand);
    }
    if (!g_closing.load(std::memory_order_acquire)) {
      launch_emulator();
    }
  } catch (const std::exception &exception) {
    const auto length = MultiByteToWideChar(CP_UTF8, 0, exception.what(), -1, nullptr, 0);
    std::wstring detail;
    if (length > 1) {
      detail.resize(static_cast<std::size_t>(length));
      MultiByteToWideChar(CP_UTF8, 0, exception.what(), -1, detail.data(), length);
      if (!detail.empty() && detail.back() == L'\0') {
        detail.pop_back();
      }
    }
    publish_status(L"首次启动数据准备失败", detail);
  }
}

void stop_emulator() {
  g_closing.store(true, std::memory_order_release);
  if (g_child_stdin != nullptr) {
    DWORD written = 0;
    static constexpr char shutdown[] = "host:shutdown\n";
    WriteFile(g_child_stdin, shutdown, sizeof(shutdown) - 1, &written, nullptr);
  }
  if (g_child_process != nullptr) {
    if (WaitForSingleObject(g_child_process, 5000) == WAIT_TIMEOUT) {
      TerminateProcess(g_child_process, 1);
      WaitForSingleObject(g_child_process, 2000);
    }
  }
  if (g_child_stdout != nullptr) {
    CloseHandle(g_child_stdout);
    g_child_stdout = nullptr;
  }
  if (g_child_stdin != nullptr) {
    CloseHandle(g_child_stdin);
    g_child_stdin = nullptr;
  }
  if (g_reader_thread.joinable()) {
    g_reader_thread.join();
  }
  if (g_child_thread != nullptr) {
    CloseHandle(g_child_thread);
    g_child_thread = nullptr;
  }
  if (g_child_process != nullptr) {
    CloseHandle(g_child_process);
    g_child_process = nullptr;
  }
  mciSendStringW(L"close dream9288t_audio", nullptr, 0, nullptr);
  PlaySoundW(nullptr, nullptr, SND_ASYNC);
  {
    std::lock_guard lock(g_audio_mutex);
    reset_wave_output_locked(true);
    g_audio_stream.clear();
    g_audio_kind = 0;
  }
}

void reset_frame_state() {
  std::lock_guard lock(g_frame_mutex);
  g_has_frame = false;
  g_firmware_frame = 0;
  g_frame_intervals_ms.clear();
  g_previous_frame_tick = 0;
  g_fps = 0.0;
}

std::wstring fat16_join_path(const std::wstring &directory, const std::wstring &name) {
  if (directory.empty() || directory == L"/") return L"/" + name;
  return directory + L"/" + name;
}

std::wstring fat16_base_name(const std::wstring &path) {
  const auto position = path.find_last_of(L'/');
  return position == std::wstring::npos ? path : path.substr(position + 1);
}

void set_files_status(const std::wstring &text) {
  if (g_files_status_label != nullptr) SetWindowTextW(g_files_status_label, text.c_str());
}

void start_files_helper(FilesOperation operation, const std::wstring &arguments) {
  if (g_file_manager_busy.exchange(true, std::memory_order_acq_rel)) {
    set_files_status(L"正在完成上一项 FAT16 操作…");
    return;
  }
  if (g_file_manager_thread.joinable()) g_file_manager_thread.join();
  set_files_status(L"正在读取 FAT16，请稍候…");
  EnableWindow(g_files_list, FALSE);

  const auto helper = g_exe_directory / L"Dream9288T-Files.exe";
  const auto result_file = g_data_directory / L"fat16_native_result.tsv";
  std::error_code remove_error;
  std::filesystem::remove(result_file, remove_error);
  std::wstring command = quote_argument(helper) + L" --nand " + quote_argument(g_runtime_nand) +
                         L" --native-fs-result " + quote_argument(result_file) + L" " + arguments;
  g_file_manager_thread = std::thread([operation, helper, result_file, command = std::move(command)]() mutable {
    auto result = std::make_unique<FilesWorkerResult>();
    result->operation = operation;
    std::vector<wchar_t> command_line(command.begin(), command.end());
    command_line.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(helper.c_str(), command_line.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, g_exe_directory.c_str(), &startup, &process)) {
      result->output = L"无法启动 FAT16 后端：" + windows_error();
    } else {
      CloseHandle(process.hThread);
      {
        std::lock_guard lock(g_file_manager_mutex);
        g_file_manager_process = process.hProcess;
      }
      WaitForSingleObject(process.hProcess, INFINITE);
      DWORD exit_code = 1;
      GetExitCodeProcess(process.hProcess, &exit_code);
      {
        std::lock_guard lock(g_file_manager_mutex);
        if (g_file_manager_process == process.hProcess) g_file_manager_process = nullptr;
      }
      CloseHandle(process.hProcess);
      std::ifstream input(result_file, std::ios::binary);
      const std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
      result->output = utf8_to_wide(bytes.data(), static_cast<int>(bytes.size()));
      result->success = exit_code == 0 && !result->output.starts_with(L"ERROR\t");
      if (result->output.empty()) result->output = L"FAT16 后端没有返回数据。";
    }
    std::error_code cleanup_error;
    std::filesystem::remove(result_file, cleanup_error);
    g_file_manager_busy.store(false, std::memory_order_release);
    if (g_files_window != nullptr) {
      PostMessageW(g_files_window, kFilesResultMessage, 0,
                   reinterpret_cast<LPARAM>(result.release()));
    }
  });
}

void refresh_files_list() {
  const auto arguments = L"--native-fs-op list --fs-path " +
                         quote_argument(std::filesystem::path(g_files_current_path));
  start_files_helper(FilesOperation::List, arguments);
}

int selected_files_index() {
  if (g_files_list == nullptr) return -1;
  return ListView_GetNextItem(g_files_list, -1, LVNI_SELECTED);
}

void populate_files_list(const std::wstring &output) {
  g_files_entries.clear();
  ListView_DeleteAllItems(g_files_list);
  std::wstringstream stream(output);
  std::wstring line;
  std::uint64_t free_bytes = 0;
  std::uint64_t used_clusters = 0;
  std::uint64_t cluster_bytes = 0;
  while (std::getline(stream, line)) {
    if (!line.empty() && line.back() == L'\r') line.pop_back();
    std::vector<std::wstring> fields;
    std::size_t start = 0;
    while (start <= line.size()) {
      const auto tab = line.find(L'\t', start);
      fields.push_back(line.substr(start, tab == std::wstring::npos ? std::wstring::npos : tab - start));
      if (tab == std::wstring::npos) break;
      start = tab + 1;
    }
    if (fields.size() >= 4u && fields[0] == L"INFO") {
      try {
        free_bytes = std::stoull(fields[1]);
        used_clusters = std::stoull(fields[2]);
        cluster_bytes = std::stoull(fields[3]);
      } catch (...) {}
      continue;
    }
    if (fields.size() < 4u || (fields[0] != L"D" && fields[0] != L"F")) continue;
    Fat16Entry entry;
    entry.directory = fields[0] == L"D";
    try { entry.size = std::stoull(fields[1]); } catch (...) { entry.size = 0; }
    entry.short_name = fields[2];
    entry.path = fields[3].starts_with(L"/") ? fields[3] : L"/" + fields[3];
    g_files_entries.push_back(std::move(entry));
  }
  std::stable_sort(g_files_entries.begin(), g_files_entries.end(), [](const auto &left, const auto &right) {
    if (left.directory != right.directory) return left.directory > right.directory;
    return _wcsicmp(left.path.c_str(), right.path.c_str()) < 0;
  });
  for (std::size_t index = 0; index < g_files_entries.size(); ++index) {
    const auto &entry = g_files_entries[index];
    auto name = fat16_base_name(entry.path);
    LVITEMW item{};
    item.mask = LVIF_TEXT | LVIF_PARAM;
    item.iItem = static_cast<int>(index);
    item.pszText = name.data();
    item.lParam = static_cast<LPARAM>(index);
    const auto row = ListView_InsertItem(g_files_list, &item);
    const auto type = entry.directory ? L"文件夹" : L"文件";
    ListView_SetItemText(g_files_list, row, 1, const_cast<wchar_t *>(type));
    std::wostringstream size;
    if (!entry.directory) size << entry.size << L" B";
    auto size_text = size.str();
    ListView_SetItemText(g_files_list, row, 2, size_text.data());
    ListView_SetItemText(g_files_list, row, 3, const_cast<wchar_t *>(entry.short_name.c_str()));
  }
  SetWindowTextW(g_files_path_label, g_files_current_path.c_str());
  const auto total = free_bytes + used_clusters * cluster_bytes;
  std::wostringstream status;
  status << g_files_entries.size() << L" 项  ·  可用 " << std::fixed << std::setprecision(1)
         << static_cast<double>(free_bytes) / (1024.0 * 1024.0) << L" MB / "
         << static_cast<double>(total) / (1024.0 * 1024.0) << L" MB";
  set_files_status(status.str());
}

void run_files_mutation(const std::wstring &arguments) {
  start_files_helper(FilesOperation::Mutate, arguments);
}

LRESULT CALLBACK files_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
  case WM_CREATE: {
    g_files_window = window;
    auto make = [&](const wchar_t *kind, const wchar_t *text, DWORD style, int id) {
      const auto control = CreateWindowExW(0, kind, text, WS_CHILD | WS_VISIBLE | style,
          0, 0, 80, 28, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
          GetModuleHandleW(nullptr), nullptr);
      SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_ui_font), TRUE);
      return control;
    };
    make(L"BUTTON", L"上一级", WS_TABSTOP, kFilesUp);
    make(L"BUTTON", L"刷新", WS_TABSTOP, kFilesRefresh);
    make(L"BUTTON", L"导入", WS_TABSTOP, kFilesImport);
    make(L"BUTTON", L"导出", WS_TABSTOP, kFilesExport);
    make(L"BUTTON", L"新建文件夹", WS_TABSTOP, kFilesMkdir);
    make(L"BUTTON", L"重命名", WS_TABSTOP, kFilesRename);
    make(L"BUTTON", L"删除", WS_TABSTOP, kFilesDelete);
    g_files_name_edit = make(L"EDIT", L"", WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, kFilesName);
    SendMessageW(g_files_name_edit, EM_SETCUEBANNER, TRUE,
                 reinterpret_cast<LPARAM>(L"新文件夹名称 / 新名称"));
    g_files_path_label = make(L"STATIC", L"/", SS_LEFT | SS_CENTERIMAGE, 0);
    g_files_status_label = make(L"STATIC", L"正在读取 FAT16…", SS_LEFT | SS_CENTERIMAGE, 0);
    g_files_list = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
        0, 0, 100, 100, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kFilesList)),
        GetModuleHandleW(nullptr), nullptr);
    SendMessageW(g_files_list, WM_SETFONT, reinterpret_cast<WPARAM>(g_ui_font), TRUE);
    ListView_SetExtendedListViewStyle(g_files_list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    const std::array<std::pair<const wchar_t *, int>, 4> columns{{
        {L"名称", 380}, {L"类型", 100}, {L"大小", 130}, {L"FAT16 8.3 名称", 180}}};
    for (std::size_t index = 0; index < columns.size(); ++index) {
      LVCOLUMNW column{};
      column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
      column.pszText = const_cast<wchar_t *>(columns[index].first);
      column.cx = columns[index].second;
      column.fmt = index == 2u ? LVCFMT_RIGHT : LVCFMT_LEFT;
      ListView_InsertColumn(g_files_list, static_cast<int>(index), &column);
    }
    refresh_files_list();
    return 0;
  }
  case WM_SIZE: {
    const int width = LOWORD(lparam);
    const int height = HIWORD(lparam);
    constexpr int margin = 16;
    constexpr int gap = 8;
    int x = margin;
    for (int id : {kFilesUp, kFilesRefresh, kFilesImport, kFilesExport,
                   kFilesMkdir, kFilesRename, kFilesDelete}) {
      const auto control = GetDlgItem(window, id);
      const int button_width = id == kFilesMkdir ? 112 : 76;
      MoveWindow(control, x, 15, button_width, 31, TRUE);
      x += button_width + gap;
    }
    MoveWindow(g_files_name_edit, x, 15, std::max(120, width - margin - x), 31, TRUE);
    MoveWindow(g_files_path_label, margin, 53, width - margin * 2, 28, TRUE);
    MoveWindow(g_files_list, margin, 85, width - margin * 2,
               std::max(80, height - 126), TRUE);
    MoveWindow(g_files_status_label, margin, height - 35, width - margin * 2, 24, TRUE);
    return 0;
  }
  case WM_COMMAND: {
    const auto id = LOWORD(wparam);
    if (id == kFilesRefresh) refresh_files_list();
    else if (id == kFilesUp) {
      if (g_files_current_path != L"/") {
        const auto slash = g_files_current_path.find_last_of(L'/');
        g_files_current_path = slash == 0 ? L"/" : g_files_current_path.substr(0, slash);
        refresh_files_list();
      }
    } else if (id == kFilesImport) {
      std::array<wchar_t, 32768> path{};
      OPENFILENAMEW dialog{sizeof(dialog)};
      dialog.hwndOwner = window;
      dialog.lpstrFilter = L"所有文件\0*.*\0MP3 音频\0*.mp3\0";
      dialog.lpstrFile = path.data();
      dialog.nMaxFile = static_cast<DWORD>(path.size());
      dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
      if (GetOpenFileNameW(&dialog)) {
        const std::filesystem::path source(path.data());
        const auto destination = fat16_join_path(g_files_current_path, source.filename().wstring());
        run_files_mutation(L"--native-fs-op put --fs-source " + quote_argument(source) +
                           L" --fs-destination " + quote_argument(std::filesystem::path(destination)));
      }
    } else if (id == kFilesExport) {
      const auto selected = selected_files_index();
      if (selected >= 0 && static_cast<std::size_t>(selected) < g_files_entries.size() &&
          !g_files_entries[selected].directory) {
        std::array<wchar_t, 32768> path{};
        const auto suggested = fat16_base_name(g_files_entries[selected].path);
        wcsncpy_s(path.data(), path.size(), suggested.c_str(), _TRUNCATE);
        OPENFILENAMEW dialog{sizeof(dialog)};
        dialog.hwndOwner = window;
        dialog.lpstrFilter = L"所有文件\0*.*\0";
        dialog.lpstrFile = path.data();
        dialog.nMaxFile = static_cast<DWORD>(path.size());
        dialog.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
        if (GetSaveFileNameW(&dialog)) {
          start_files_helper(FilesOperation::Extract,
              L"--native-fs-op extract --fs-path " +
              quote_argument(std::filesystem::path(g_files_entries[selected].path)) +
              L" --fs-destination " + quote_argument(std::filesystem::path(path.data())));
        }
      } else set_files_status(L"请选择一个文件后再导出。");
    } else if (id == kFilesMkdir || id == kFilesRename) {
      std::array<wchar_t, 260> name{};
      GetWindowTextW(g_files_name_edit, name.data(), static_cast<int>(name.size()));
      std::wstring value(name.data());
      if (value.empty() && id == kFilesMkdir) value = L"New Folder";
      if (id == kFilesMkdir) {
        run_files_mutation(L"--native-fs-op mkdir --fs-path " +
                           quote_argument(std::filesystem::path(fat16_join_path(g_files_current_path, value))));
      } else {
        const auto selected = selected_files_index();
        if (selected >= 0 && static_cast<std::size_t>(selected) < g_files_entries.size() && !value.empty()) {
          run_files_mutation(L"--native-fs-op rename --fs-path " +
              quote_argument(std::filesystem::path(g_files_entries[selected].path)) +
              L" --fs-name " + quote_argument(std::filesystem::path(value)));
        } else set_files_status(L"请选择项目，并在右侧输入新名称。");
      }
    } else if (id == kFilesDelete) {
      const auto selected = selected_files_index();
      if (selected >= 0 && static_cast<std::size_t>(selected) < g_files_entries.size()) {
        run_files_mutation(L"--native-fs-op remove --fs-path " +
                           quote_argument(std::filesystem::path(g_files_entries[selected].path)));
      } else set_files_status(L"请选择要删除的项目。");
    }
    return 0;
  }
  case WM_NOTIFY: {
    const auto notification = reinterpret_cast<const NMHDR *>(lparam);
    if (notification->idFrom == kFilesList && notification->code == NM_DBLCLK) {
      const auto selected = selected_files_index();
      if (selected >= 0 && static_cast<std::size_t>(selected) < g_files_entries.size() &&
          g_files_entries[selected].directory) {
        g_files_current_path = g_files_entries[selected].path;
        refresh_files_list();
      }
    }
    return 0;
  }
  case kFilesResultMessage: {
    std::unique_ptr<FilesWorkerResult> result(reinterpret_cast<FilesWorkerResult *>(lparam));
    EnableWindow(g_files_list, TRUE);
    if (!result->success) {
      auto error = result->output;
      if (error.starts_with(L"ERROR\t")) error.erase(0, 6);
      set_files_status(error);
    } else if (result->operation == FilesOperation::List) {
      populate_files_list(result->output);
    } else if (result->operation == FilesOperation::Mutate) {
      SetWindowTextW(g_files_name_edit, L"");
      refresh_files_list();
    } else {
      set_files_status(L"文件已导出。");
    }
    return 0;
  }
  case WM_CLOSE:
    if (g_file_manager_busy.load(std::memory_order_acquire)) {
      set_files_status(L"正在安全完成 FAT16 写入，完成后即可关闭。");
      return 0;
    }
    DestroyWindow(window);
    return 0;
  case WM_DESTROY:
    if (g_file_manager_thread.joinable()) g_file_manager_thread.join();
    g_files_window = nullptr;
    g_files_list = nullptr;
    g_file_manager_active.store(false, std::memory_order_release);
    if (g_window != nullptr) {
      g_closing.store(false, std::memory_order_release);
      reset_frame_state();
      publish_status(L"文件管理已关闭，正在恢复电子词典…");
      launch_emulator();
    }
    return 0;
  default:
    return DefWindowProcW(window, message, wparam, lparam);
  }
}

void launch_file_manager() {
  if (g_file_manager_active.exchange(true, std::memory_order_acq_rel)) {
    if (g_files_window != nullptr) {
      ShowWindow(g_files_window, SW_RESTORE);
      SetForegroundWindow(g_files_window);
    }
    publish_status(L"FAT16 文件管理已打开");
    return;
  }
  const auto helper = g_exe_directory / L"Dream9288T-Files.exe";
  if (!std::filesystem::exists(helper) || g_runtime_nand.empty() ||
      !std::filesystem::exists(g_runtime_nand)) {
    g_file_manager_active.store(false, std::memory_order_release);
    publish_status(L"无法打开 FAT16 文件管理", L"发布包缺少文件管理组件或运行数据尚未就绪。");
    return;
  }
  publish_status(L"正在安全暂停电子词典并打开原生 FAT16 文件管理…");
  stop_emulator();
  reset_frame_state();
  g_closing.store(false, std::memory_order_release);
  g_files_current_path = L"/";
  RECT main_rect{};
  GetWindowRect(g_window, &main_rect);
  const int width = 920;
  const int height = 620;
  g_files_window = CreateWindowExW(WS_EX_APPWINDOW, kFilesClass, L"Dream9288T · FAT16 文件管理",
      WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, main_rect.left + 70, main_rect.top + 70,
      width, height, g_window, nullptr, GetModuleHandleW(nullptr), nullptr);
  if (g_files_window == nullptr) {
    g_file_manager_active.store(false, std::memory_order_release);
    launch_emulator();
    publish_status(L"FAT16 文件管理启动失败", windows_error());
    return;
  }
  ShowWindow(g_files_window, SW_SHOW);
  UpdateWindow(g_files_window);
}

void stop_file_manager() {
  if (g_file_manager_thread.joinable()) g_file_manager_thread.join();
  if (g_files_window != nullptr && IsWindow(g_files_window)) DestroyWindow(g_files_window);
  g_file_manager_active.store(false, std::memory_order_release);
}

HWND create_button(HWND parent, int id, const wchar_t *label) {
  const auto button = CreateWindowExW(0, L"BUTTON", label,
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                      0, 0, 80, 32, parent,
                                      reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                      GetModuleHandleW(nullptr), nullptr);
  SendMessageW(button, WM_SETFONT, reinterpret_cast<WPARAM>(g_ui_font), TRUE);
  return button;
}

void add_key(const wchar_t *label, int layout_row, int row, int column,
             double weight = 1.0, unsigned hold_ms = 35) {
  KeyButton button;
  button.label = label;
  button.diagnostic_label = L"R" + std::to_wstring(row) + L":C" + std::to_wstring(column);
  button.layout_row = layout_row;
  button.width_weight = weight;
  button.matrix_row = row;
  button.matrix_column = column;
  button.hold_ms = hold_ms;
  const auto id = kKeyboardBase + static_cast<int>(g_key_buttons.size());
  button.window = create_button(g_window, id, label);
  g_key_buttons.push_back(std::move(button));
}

void add_key6(const wchar_t *label, int layout_row, int bit, double weight = 1.0) {
  KeyButton button;
  button.label = label;
  button.diagnostic_label = L"K6." + std::to_wstring(bit);
  button.layout_row = layout_row;
  button.width_weight = weight;
  button.key6_bit = bit;
  const auto id = kKeyboardBase + static_cast<int>(g_key_buttons.size());
  button.window = create_button(g_window, id, label);
  g_key_buttons.push_back(std::move(button));
}

void add_light_key(const wchar_t *label, int layout_row) {
  KeyButton button;
  button.label = label;
  button.diagnostic_label = L"HOST";
  button.layout_row = layout_row;
  button.host_light = true;
  const auto id = kKeyboardBase + static_cast<int>(g_key_buttons.size());
  button.window = create_button(g_window, id, label);
  g_key_buttons.push_back(std::move(button));
}

void create_keyboard() {
  add_key(L"开始", 0, 0, 7);
  add_key(L"翻译", 0, 1, 7);
  add_key(L"朗文", 0, 2, 7);
  add_key(L"考场", 0, 3, 7);
  add_light_key(L"灯光", 0);
  add_key(L"Power", 0, 4, 7, 1.0, 1000);

  add_key(L"MP3", 1, 0, 0); add_key(L"1", 1, 1, 0); add_key(L"2", 1, 2, 0);
  add_key(L"3", 1, 3, 0); add_key(L"4", 1, 4, 0); add_key(L"5", 1, 5, 0);
  add_key(L"6", 1, 6, 0); add_key(L"7", 1, 7, 0); add_key(L"8", 1, 0, 6);
  add_key(L"9", 1, 1, 6); add_key(L"0", 1, 2, 6); add_key(L"发音", 1, 3, 6);

  add_key(L"明暗", 2, 0, 1); add_key(L"Q", 2, 1, 1); add_key(L"W", 2, 2, 1);
  add_key(L"E", 2, 3, 1); add_key(L"R", 2, 4, 1); add_key(L"T", 2, 5, 1);
  add_key(L"Y", 2, 6, 1); add_key(L"U", 2, 7, 1); add_key(L"I", 2, 4, 6);
  add_key(L"O", 2, 5, 6); add_key(L"P", 2, 6, 6); add_key(L"音量", 2, 7, 6);

  add_key(L"空格", 3, 0, 2, 1.55); add_key(L"A", 3, 2, 2); add_key(L"S", 3, 3, 2);
  add_key(L"D", 3, 4, 2); add_key(L"F", 3, 5, 2); add_key(L"G", 3, 6, 2);
  add_key(L"H", 3, 7, 2); add_key(L"J", 3, 0, 5); add_key(L"K", 3, 1, 5);
  add_key(L"L", 3, 2, 5); add_key(L"▲", 3, 3, 5);

  add_key6(L"Shift", 4, 4, 1.55); add_key(L"字体", 4, 2, 3); add_key(L"Z", 4, 3, 3);
  add_key(L"X", 4, 4, 3); add_key(L"C", 4, 5, 3); add_key(L"V", 4, 6, 3);
  add_key(L"B", 4, 7, 3); add_key(L"N", 4, 4, 5); add_key(L"M", 4, 5, 5);
  add_key(L"↑", 4, 6, 5); add_key(L"▼", 4, 7, 5);

  add_key(L"目录", 5, 0, 4); add_key(L"删除", 5, 1, 4); add_key(L"输入法", 5, 2, 4);
  add_key(L"帮助", 5, 3, 4); add_key(L"跳出", 5, 4, 4, 1.8);
  add_key(L"输入", 5, 5, 4, 2.4); add_key(L"←", 5, 6, 4);
  add_key(L"↓", 5, 7, 4); add_key(L"→", 5, 7, 7);
}

void layout_controls(int width, int height) {
  const int utility_width = 108;
  const int utility_gap = 10;
  const int utility_total = static_cast<int>(g_utility_buttons.size()) * utility_width +
                            static_cast<int>(g_utility_buttons.size() - 1u) * utility_gap;
  int utility_x = (width - utility_total) / 2;
  for (const auto button : g_utility_buttons) {
    MoveWindow(button, utility_x, 42, utility_width, 32, FALSE);
    utility_x += utility_width + utility_gap;
  }

  const int keyboard_top = g_cpu_visible ? 520 : 435;
  const int keyboard_left = 40;
  const int keyboard_width = std::max(760, width - keyboard_left * 2);
  constexpr int row_height = 43;
  constexpr int row_gap = 6;
  constexpr int button_gap = 5;
  for (int row = 0; row <= 5; ++row) {
    std::vector<KeyButton *> buttons;
    double total_weight = 0.0;
    for (auto &button : g_key_buttons) {
      if (button.layout_row == row) {
        buttons.push_back(&button);
        total_weight += button.width_weight;
      }
    }
    if (buttons.empty()) continue;
    const auto usable = static_cast<double>(keyboard_width -
        static_cast<int>(buttons.size() - 1u) * button_gap);
    int x = keyboard_left;
    const int y = keyboard_top + row * (row_height + row_gap);
    for (std::size_t index = 0; index < buttons.size(); ++index) {
      auto *button = buttons[index];
      int button_width = index + 1u == buttons.size()
          ? keyboard_left + keyboard_width - x
          : static_cast<int>(usable * button->width_weight / total_weight);
      MoveWindow(button->window, x, y, std::max(32, button_width), row_height, FALSE);
      x += button_width + button_gap;
    }
  }
  const int status_y = g_cpu_visible ? 812 : 727;
  // Keep the opaque native labels inside the panel's rounded corners.  Their
  // old full-width rectangles were the square protrusions visible at both
  // lower corners of the window.
  MoveWindow(g_status_label, 48, status_y, std::max(1, width - 96), 24, FALSE);
  MoveWindow(g_credit_label, 48, status_y + 24, std::max(1, width - 96), 24, FALSE);
  if (g_about_overlay != nullptr) {
    MoveWindow(g_about_overlay, 0, 0, std::max(1, width), std::max(1, height), FALSE);
    if (g_about_visible) {
      SetWindowPos(g_about_overlay, HWND_TOP, 0, 0, std::max(1, width),
                   std::max(1, height), SWP_SHOWWINDOW);
      InvalidateRect(g_about_overlay, nullptr, FALSE);
    }
  }
  RedrawWindow(g_window, nullptr, nullptr,
               RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

void update_status_controls() {
  bool has_frame = false;
  double fps = 0.0;
  std::uint64_t firmware_frame = 0;
  {
    std::lock_guard lock(g_frame_mutex);
    has_frame = g_has_frame;
    fps = g_fps;
    firmware_frame = g_firmware_frame;
  }
  std::wstring status;
  std::wstring error;
  {
    std::lock_guard lock(g_status_mutex);
    status = g_status;
    error = g_error;
  }
  if (has_frame && error.empty()) {
    std::wostringstream running;
    running << std::fixed << std::setprecision(1) << fps << L" FPS";
    if (g_diagnostics_visible) {
      running << L" · PID " << g_child_pid.load(std::memory_order_acquire)
              << L" · 240×160 2bpp · 固件帧 " << firmware_frame;
      const auto first_chunk = g_speech_first_chunk_ms.load(std::memory_order_acquire);
      const auto playback = g_speech_playback_ms.load(std::memory_order_acquire);
      if (first_chunk >= 0) running << L" · 发音首包 " << first_chunk << L" ms";
      if (playback >= 0) running << L" / 出声 " << playback << L" ms";
      if (playback >= 0) running << L" · 整段连续播放";
    }
    status = running.str();
  } else if (!error.empty()) {
    status += L" — " + error;
  }
  if (g_status_label != nullptr) {
    SetWindowTextW(g_status_label, status.c_str());
  }
}

void draw_centered_text(HDC dc, const RECT &rect, const std::wstring &text, HFONT font,
                        COLORREF color, UINT flags = DT_CENTER | DT_VCENTER | DT_SINGLELINE) {
  const auto old_font = SelectObject(dc, font);
  const auto old_color = SetTextColor(dc, color);
  const auto old_mode = SetBkMode(dc, TRANSPARENT);
  auto target = rect;
  DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &target, flags);
  SetBkMode(dc, old_mode);
  SetTextColor(dc, old_color);
  SelectObject(dc, old_font);
}

void show_about(bool visible) {
  g_about_visible = visible;
  if (g_about_overlay == nullptr) {
    return;
  }
  if (visible) {
    for (const auto button : g_utility_buttons) ShowWindow(button, SW_HIDE);
    for (const auto &button : g_key_buttons) ShowWindow(button.window, SW_HIDE);
    ShowWindow(g_status_label, SW_HIDE);
    ShowWindow(g_credit_label, SW_HIDE);
    g_about_scroll = 0;
    RECT client{};
    GetClientRect(g_window, &client);
    SetWindowPos(g_about_overlay, HWND_TOP, 0, 0, client.right, client.bottom,
                 SWP_SHOWWINDOW);
    SetFocus(g_about_overlay);
    InvalidateRect(g_about_overlay, nullptr, FALSE);
  } else {
    ShowWindow(g_about_overlay, SW_HIDE);
    for (const auto button : g_utility_buttons) ShowWindow(button, SW_SHOWNA);
    for (const auto &button : g_key_buttons) ShowWindow(button.window, SW_SHOWNA);
    ShowWindow(g_status_label, SW_SHOWNA);
    ShowWindow(g_credit_label, SW_SHOWNA);
    InvalidateRect(g_window, nullptr, FALSE);
    SetFocus(g_window);
  }
}

void paint_about(HWND window) {
  PAINTSTRUCT paint{};
  const auto dc = BeginPaint(window, &paint);
  RECT client{};
  GetClientRect(window, &client);

  const auto background = CreateSolidBrush(kWindowBackground);
  FillRect(dc, &client, background);
  DeleteObject(background);

  const int client_width = static_cast<int>(client.right);
  const int client_height = static_cast<int>(client.bottom);
  const int side = std::clamp(client_width / 14, 46, 76);
  RECT card{side, 28, std::max(side + 1, client_width - side),
            std::max(29, client_height - 28)};

  auto shadow = card;
  OffsetRect(&shadow, 0, 4);
  const auto shadow_brush = CreateSolidBrush(RGB(207, 211, 203));
  const auto null_pen = GetStockObject(NULL_PEN);
  const auto old_shadow_brush = SelectObject(dc, shadow_brush);
  const auto old_shadow_pen = SelectObject(dc, null_pen);
  RoundRect(dc, shadow.left, shadow.top, shadow.right, shadow.bottom, 20, 20);
  SelectObject(dc, old_shadow_pen);
  SelectObject(dc, old_shadow_brush);
  DeleteObject(shadow_brush);

  const auto card_brush = CreateSolidBrush(RGB(247, 248, 244));
  const auto card_pen = CreatePen(PS_SOLID, 1, RGB(164, 171, 158));
  const auto old_card_brush = SelectObject(dc, card_brush);
  const auto old_card_pen = SelectObject(dc, card_pen);
  RoundRect(dc, card.left, card.top, card.right, card.bottom, 20, 20);
  SelectObject(dc, old_card_pen);
  SelectObject(dc, old_card_brush);
  DeleteObject(card_pen);
  DeleteObject(card_brush);

  RECT eyebrow{card.left + 30, card.top + 18, card.right - 120, card.top + 42};
  draw_centered_text(dc, eyebrow, L"ABOUT  ·  DREAM9288T PREVIEW2", g_small_font,
                     RGB(96, 104, 91), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
  g_about_close_rect = RECT{card.right - 104, card.top + 14, card.right - 26,
                            card.top + 48};
  const auto close_fill = CreateSolidBrush(RGB(225, 229, 220));
  const auto close_pen = CreatePen(PS_SOLID, 1, RGB(137, 145, 132));
  const auto old_close_brush = SelectObject(dc, close_fill);
  const auto old_close_pen = SelectObject(dc, close_pen);
  RoundRect(dc, g_about_close_rect.left, g_about_close_rect.top,
            g_about_close_rect.right, g_about_close_rect.bottom, 10, 10);
  SelectObject(dc, old_close_pen);
  SelectObject(dc, old_close_brush);
  DeleteObject(close_pen);
  DeleteObject(close_fill);
  draw_centered_text(dc, g_about_close_rect, L"返回", g_small_font, RGB(40, 45, 37));

  const int content_left = card.left + 36;
  const int content_right = card.right - 36;
  const int viewport_top = card.top + 62;
  const int viewport_bottom = card.bottom - 24;
  const int saved = SaveDC(dc);
  IntersectClipRect(dc, content_left, viewport_top, content_right, viewport_bottom);

  static const std::wstring introduction =
      L"　　如果你正在读这段话，说明一台属于旧时光的 9288T，又一次亮了起来。上初中的时候，我的父母去北京看病。那时家里并不宽裕，他们还是花掉了一个多月的工资，为我买下了这台 9288T 电子辞典，只希望我能好好学习。对别人来说，它也许只是一件已经淘汰的电子产品；对我来说，它却保存着父母的期望、少年时代的好奇，以及一个普通家庭毫无保留的爱。那些查过的单词、听过的发音、按下去略显生硬的键盘，都成了无法替代的记忆。\n"
      L"　　很多年以后，我开始尝试让它重新运行起来。为此，我研究 S1C33L05 处理器、NAND、FAT16 文件系统、液晶控制器、键盘矩阵和语音芯片，一点点还原它当年的启动、显示、输入、文件和发音过程。我想保存的不只是一台机器的外观，而是它真正运行时的灵魂。我决定开发 Dream9288T，只是想让一份珍贵的记忆不必随着硬件老化而消失，也向那个物质并不充裕、却依然愿意把最好的东西留给孩子的年代致敬。\n"
      L"　　感谢每一位打开它、使用它、帮助它变得更完整的人。愿这块重新亮起的液晶屏，也能唤起你生命中某件舍不得忘记的小东西。谨以此项目，感谢我的父母，献给我们的少年时代，也献给所有曾被爱认真托举过的人。";
  static const std::wstring declaration =
      L"　　Dream9288T 是一个源于个人记忆、技术研究与设备保存目的的免费非商业项目。我希望它始终保持纯粹，不被制作成收费软件，也不希望任何人在二次打包中加入广告、推广、捆绑组件或其他与项目无关的内容。出于对 BBK 原作、相关权利以及项目长期维护的尊重，我暂不向公众开放本项目源代码。\n"
      L"　　我欢迎个人免费使用、体验与非商业分享，也请保留项目名称和开发者信息。请不要通过逆向本项目，制作删改署名、夹带其他内容、收费分发或用于商业发布的二次版本。\n"
      L"　　如果未来出现以本项目为基础的逆向修改、夹带内容、二次商业打包或收费分发，为了避免项目被误解、滥用或偏离最初的纪念意义，我将遗憾地永久停止后续公开版本的更新与发布。我更愿意把这段说明看作一份温和的约定：愿这份由记忆和爱出发的作品，也一直以免费、干净和真诚的方式被保存与传递。";

  int content_y = viewport_top - g_about_scroll;
  auto draw_block = [&](const std::wstring &text, HFONT font, COLORREF color,
                        int spacing) {
    RECT measure{content_left, content_y, content_right, content_y};
    const auto old_font = SelectObject(dc, font);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &measure,
              DT_LEFT | DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
    const auto old_color = SetTextColor(dc, color);
    const auto old_mode = SetBkMode(dc, TRANSPARENT);
    RECT target{content_left, content_y, content_right, content_y + (measure.bottom - measure.top)};
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &target,
              DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
    SetBkMode(dc, old_mode);
    SetTextColor(dc, old_color);
    SelectObject(dc, old_font);
    content_y = target.bottom + spacing;
  };
  auto draw_right_block = [&](const std::wstring &text, HFONT font, COLORREF color,
                              int spacing) {
    RECT measure{content_left, content_y, content_right, content_y};
    const auto old_font = SelectObject(dc, font);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &measure,
              DT_LEFT | DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
    const auto old_color = SetTextColor(dc, color);
    const auto old_mode = SetBkMode(dc, TRANSPARENT);
    RECT target{content_left, content_y, content_right,
                content_y + (measure.bottom - measure.top)};
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &target,
              DT_RIGHT | DT_WORDBREAK | DT_NOPREFIX);
    SetBkMode(dc, old_mode);
    SetTextColor(dc, old_color);
    SelectObject(dc, old_font);
    content_y = target.bottom + spacing;
  };

  draw_block(L"写给每一位打开 Dream9288T 的人", g_title_font, RGB(26, 30, 24), 16);
  draw_block(introduction, g_small_font, RGB(54, 60, 50), 24);
  draw_block(L"关于项目的使用与发布", g_ui_font, RGB(31, 37, 28), 12);
  draw_block(declaration, g_small_font, RGB(54, 60, 50), 22);
  draw_right_block(L"Gary.Lee\n2026 年 7 月 15 日\nDeveloped by 钳工、GaryLee",
                   g_small_font, RGB(98, 105, 91), 0);

  g_about_max_scroll = std::max(0, content_y + g_about_scroll - viewport_bottom);
  g_about_scroll = std::clamp(g_about_scroll, 0, g_about_max_scroll);
  RestoreDC(dc, saved);

  if (g_about_max_scroll > 0) {
    const int track_top = viewport_top + 2;
    const int track_bottom = viewport_bottom - 2;
    const int thumb_height = std::max(36, (track_bottom - track_top) *
        (viewport_bottom - viewport_top) /
        (viewport_bottom - viewport_top + g_about_max_scroll));
    const int travel = std::max(1, track_bottom - track_top - thumb_height);
    const int thumb_top = track_top + travel * g_about_scroll /
        std::max(1, g_about_max_scroll);
    RECT thumb{card.right - 18, thumb_top, card.right - 12, thumb_top + thumb_height};
    const auto brush = CreateSolidBrush(RGB(157, 165, 151));
    FillRect(dc, &thumb, brush);
    DeleteObject(brush);
  }
  EndPaint(window, &paint);
}

LRESULT CALLBACK about_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
  case WM_PAINT:
    paint_about(window);
    return 0;
  case WM_ERASEBKGND:
    return 1;
  case WM_GETDLGCODE:
    return DLGC_WANTALLKEYS;
  case WM_KEYDOWN: {
    const int page = 420;
    if (wparam == VK_ESCAPE || wparam == VK_RETURN) {
      show_about(false);
      return 0;
    }
    const int previous = g_about_scroll;
    if (wparam == VK_UP) g_about_scroll -= 44;
    else if (wparam == VK_DOWN) g_about_scroll += 44;
    else if (wparam == VK_PRIOR) g_about_scroll -= page;
    else if (wparam == VK_NEXT) g_about_scroll += page;
    else if (wparam == VK_HOME) g_about_scroll = 0;
    else if (wparam == VK_END) g_about_scroll = g_about_max_scroll;
    g_about_scroll = std::clamp(g_about_scroll, 0, g_about_max_scroll);
    if (previous != g_about_scroll) InvalidateRect(window, nullptr, FALSE);
    return 0;
  }
  case WM_MOUSEWHEEL: {
    const int previous = g_about_scroll;
    g_about_scroll -= GET_WHEEL_DELTA_WPARAM(wparam) / WHEEL_DELTA * 66;
    g_about_scroll = std::clamp(g_about_scroll, 0, g_about_max_scroll);
    if (previous != g_about_scroll) InvalidateRect(window, nullptr, FALSE);
    return 0;
  }
  case WM_LBUTTONUP: {
    POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
    if (PtInRect(&g_about_close_rect, point)) show_about(false);
    return 0;
  }
  case WM_SETCURSOR: {
    POINT point{};
    GetCursorPos(&point);
    ScreenToClient(window, &point);
    if (PtInRect(&g_about_close_rect, point)) {
      SetCursor(LoadCursorW(nullptr, IDC_HAND));
      return TRUE;
    }
    break;
  }
  default:
    break;
  }
  return DefWindowProcW(window, message, wparam, lparam);
}

void destroy_back_buffer() {
  if (g_back_buffer_dc != nullptr && g_back_buffer_previous != nullptr) {
    SelectObject(g_back_buffer_dc, g_back_buffer_previous);
  }
  if (g_back_buffer_bitmap != nullptr) {
    DeleteObject(g_back_buffer_bitmap);
    g_back_buffer_bitmap = nullptr;
  }
  if (g_back_buffer_dc != nullptr) {
    DeleteDC(g_back_buffer_dc);
    g_back_buffer_dc = nullptr;
  }
  g_back_buffer_previous = nullptr;
  g_back_buffer_width = 0;
  g_back_buffer_height = 0;
}

bool ensure_back_buffer(HDC reference, int width, int height) {
  if (g_back_buffer_dc != nullptr && g_back_buffer_width == width &&
      g_back_buffer_height == height) {
    return true;
  }
  destroy_back_buffer();
  if (width <= 0 || height <= 0) {
    return false;
  }
  g_back_buffer_dc = CreateCompatibleDC(reference);
  g_back_buffer_bitmap = CreateCompatibleBitmap(reference, width, height);
  if (g_back_buffer_dc == nullptr || g_back_buffer_bitmap == nullptr) {
    destroy_back_buffer();
    return false;
  }
  g_back_buffer_previous = SelectObject(g_back_buffer_dc, g_back_buffer_bitmap);
  g_back_buffer_width = width;
  g_back_buffer_height = height;
  return true;
}

RECT lcd_paint_rect(HWND window) {
  RECT client{};
  GetClientRect(window, &client);
  const int screen_width = kLcdWidth * kLcdScale;
  const int screen_height = kLcdHeight * kLcdScale;
  const int screen_x = (client.right - screen_width) / 2;
  constexpr int screen_y = 92;
  return RECT{screen_x - 3, screen_y - 3,
              screen_x + screen_width + 3, screen_y + screen_height + 3};
}

RECT cpu_paint_rect(HWND window) {
  RECT client{};
  GetClientRect(window, &client);
  return RECT{38, 423, std::max(39L, client.right - 38), 507};
}

void invalidate_live_regions(HWND window) {
  auto lcd = lcd_paint_rect(window);
  InvalidateRect(window, &lcd, FALSE);
  if (g_cpu_visible) {
    auto cpu = cpu_paint_rect(window);
    InvalidateRect(window, &cpu, FALSE);
  }
}

void paint_button(const DRAWITEMSTRUCT &item) {
  const bool pressed = (item.itemState & ODS_SELECTED) != 0;
  const bool disabled = (item.itemState & ODS_DISABLED) != 0;
  const bool utility = item.CtlID >= kUtilityFiles && item.CtlID <= kUtilityAbout;
  bool function_key = false;
  const KeyButton *keyboard_button = nullptr;
  if (item.CtlID >= kKeyboardBase) {
    const auto index = static_cast<std::size_t>(item.CtlID - kKeyboardBase);
    if (index < g_key_buttons.size()) {
      keyboard_button = &g_key_buttons[index];
      function_key = keyboard_button->layout_row == 0;
    }
  }

  auto rect = item.rcItem;
  const COLORREF fill_color = pressed
      ? RGB(199, 205, 195)
      : utility ? RGB(221, 226, 216)
      : function_key ? RGB(229, 233, 225)
      : RGB(247, 248, 244);
  const COLORREF border_color = pressed ? RGB(83, 91, 79) : RGB(137, 145, 132);
  const auto fill = CreateSolidBrush(fill_color);
  const auto border = CreatePen(PS_SOLID, pressed ? 2 : 1, border_color);
  const auto old_brush = SelectObject(item.hDC, fill);
  const auto old_pen = SelectObject(item.hDC, border);
  RoundRect(item.hDC, rect.left, rect.top, rect.right, rect.bottom, 10, 10);
  SelectObject(item.hDC, old_pen);
  SelectObject(item.hDC, old_brush);
  DeleteObject(border);
  DeleteObject(fill);

  std::array<wchar_t, 64> label{};
  GetWindowTextW(item.hwndItem, label.data(), static_cast<int>(label.size()));
  if (pressed) {
    OffsetRect(&rect, 1, 1);
  }
  const auto old_mode = SetBkMode(item.hDC, TRANSPARENT);
  const auto old_color = SetTextColor(item.hDC, disabled ? RGB(142, 146, 139)
                                                         : RGB(34, 38, 32));
  const auto old_font = SelectObject(item.hDC, g_ui_font);
  if (keyboard_button != nullptr && g_diagnostics_visible &&
      !keyboard_button->diagnostic_label.empty()) {
    RECT main_rect = rect;
    main_rect.bottom = main_rect.top + (main_rect.bottom - main_rect.top) * 2 / 3;
    DrawTextW(item.hDC, label.data(), -1, &main_rect,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(item.hDC, g_small_font);
    SetTextColor(item.hDC, disabled ? RGB(142, 146, 139) : RGB(101, 108, 98));
    RECT address_rect = rect;
    address_rect.top = main_rect.bottom - 4;
    DrawTextW(item.hDC, keyboard_button->diagnostic_label.c_str(), -1, &address_rect,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
  } else {
    DrawTextW(item.hDC, label.data(), -1, &rect,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
  }
  SetTextColor(item.hDC, old_color);
  SetBkMode(item.hDC, old_mode);
  SelectObject(item.hDC, old_font);

  if ((item.itemState & ODS_FOCUS) != 0 && !disabled) {
    auto focus = item.rcItem;
    InflateRect(&focus, -4, -4);
    DrawFocusRect(item.hDC, &focus);
  }
}

void paint_window(HWND window) {
  PAINTSTRUCT paint{};
  const auto window_dc = BeginPaint(window, &paint);
  RECT client{};
  GetClientRect(window, &client);
  const bool buffered = ensure_back_buffer(window_dc, client.right, client.bottom);
  const auto dc = buffered ? g_back_buffer_dc : window_dc;
  const auto background = CreateSolidBrush(kWindowBackground);
  FillRect(dc, &client, background);
  DeleteObject(background);

  RECT title{0, 4, client.right, 38};
  draw_centered_text(dc, title, L"Dream9288T Preview2", g_title_font, RGB(20, 22, 20));

  const int panel_top = g_cpu_visible ? 508 : 423;
  const int panel_bottom = g_cpu_visible ? 869 : 784;
  const auto panel_shadow = CreateSolidBrush(RGB(211, 215, 207));
  const auto old_shadow_brush = SelectObject(dc, panel_shadow);
  const auto old_shadow_pen = SelectObject(dc, GetStockObject(NULL_PEN));
  RoundRect(dc, 31, panel_top + 4, client.right - 25, panel_bottom + 4, 18, 18);
  SelectObject(dc, old_shadow_pen);
  SelectObject(dc, old_shadow_brush);
  DeleteObject(panel_shadow);

  const auto keyboard_panel = CreateSolidBrush(kKeyboardPanelBackground);
  const auto keyboard_border = CreatePen(PS_SOLID, 1, RGB(173, 179, 168));
  const auto old_panel_brush = SelectObject(dc, keyboard_panel);
  const auto old_panel_pen = SelectObject(dc, keyboard_border);
  RoundRect(dc, 28, panel_top, client.right - 28, panel_bottom, 18, 18);
  SelectObject(dc, old_panel_pen);
  SelectObject(dc, old_panel_brush);
  DeleteObject(keyboard_border);
  DeleteObject(keyboard_panel);

  const int screen_width = kLcdWidth * kLcdScale;
  const int screen_height = kLcdHeight * kLcdScale;
  const int screen_x = (client.right - screen_width) / 2;
  const int screen_y = 92;
  RECT screen_border{screen_x - 2, screen_y - 2, screen_x + screen_width + 2,
                     screen_y + screen_height + 2};
  const auto border = CreateSolidBrush(RGB(30, 32, 29));
  FrameRect(dc, &screen_border, border);
  DeleteObject(border);

  std::array<std::uint32_t, kLcdWidth * kLcdHeight> pixels{};
  bool has_frame = false;
  double fps = 0.0;
  std::uint64_t firmware_frame = 0;
  double frame_interval_ms = 0.0;
  {
    std::lock_guard lock(g_frame_mutex);
    pixels = g_frame_pixels;
    has_frame = g_has_frame;
    fps = g_fps;
    firmware_frame = g_firmware_frame;
    if (!g_frame_intervals_ms.empty()) frame_interval_ms = g_frame_intervals_ms.back();
  }
  CpuTelemetry telemetry;
  {
    std::lock_guard lock(g_cpu_telemetry_mutex);
    telemetry = g_cpu_telemetry;
  }
  if (has_frame) {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = kLcdWidth;
    info.bmiHeader.biHeight = -kLcdHeight;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    SetStretchBltMode(dc, COLORONCOLOR);
    StretchDIBits(dc, screen_x, screen_y, screen_width, screen_height,
                  0, 0, kLcdWidth, kLcdHeight, pixels.data(), &info,
                  DIB_RGB_COLORS, SRCCOPY);
    if (!g_light_on) {
      BLENDFUNCTION blend{AC_SRC_OVER, 0, 145, 0};
      const auto shade_dc = CreateCompatibleDC(dc);
      const auto bitmap = CreateCompatibleBitmap(dc, screen_width, screen_height);
      const auto old = SelectObject(shade_dc, bitmap);
      const auto shade = CreateSolidBrush(RGB(40, 43, 39));
      RECT shade_rect{0, 0, screen_width, screen_height};
      FillRect(shade_dc, &shade_rect, shade);
      AlphaBlend(dc, screen_x, screen_y, screen_width, screen_height,
                 shade_dc, 0, 0, screen_width, screen_height, blend);
      DeleteObject(shade);
      SelectObject(shade_dc, old);
      DeleteObject(bitmap);
      DeleteDC(shade_dc);
    }
  } else {
    const auto lcd = CreateSolidBrush(RGB(25, 27, 24));
    RECT target{screen_x, screen_y, screen_x + screen_width, screen_y + screen_height};
    FillRect(dc, &target, lcd);
    DeleteObject(lcd);
    draw_centered_text(dc, target, L"正在启动电子词典…", g_ui_font, RGB(210, 214, 205));
  }

  if (g_cpu_visible) {
    RECT panel{40, 425, client.right - 40, 505};
    const auto fill = CreateSolidBrush(RGB(224, 227, 220));
    FillRect(dc, &panel, fill);
    DeleteObject(fill);
    const auto pen = CreatePen(PS_SOLID, 1, RGB(121, 127, 117));
    const auto old_pen = SelectObject(dc, pen);
    Rectangle(dc, panel.left, panel.top, panel.right, panel.bottom);
    RECT heading_rect{panel.left + 12, panel.top + 1, panel.right - 196, panel.top + 22};
    draw_centered_text(dc, heading_rect, L"EPSON S1C33L05  /  CORE TELEMETRY", g_small_font,
                       RGB(45, 49, 44), DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    const bool live_pulse = telemetry.valid && (telemetry.sequence & 0x04u) != 0;
    const auto live_brush = CreateSolidBrush(live_pulse ? RGB(66, 75, 63) : RGB(137, 143, 133));
    const auto old_live_brush = SelectObject(dc, live_brush);
    const auto old_live_pen = SelectObject(dc, GetStockObject(NULL_PEN));
    Ellipse(dc, panel.right - 151, panel.top + 7, panel.right - 143, panel.top + 15);
    SelectObject(dc, old_live_pen);
    SelectObject(dc, old_live_brush);
    DeleteObject(live_brush);
    std::wostringstream sequence_text;
    sequence_text << L"SEQ " << telemetry.sequence << L"  LIVE";
    RECT live_rect{panel.right - 137, panel.top + 1, panel.right - 10, panel.top + 22};
    draw_centered_text(dc, live_rect, sequence_text.str(), g_mono_font, RGB(55, 61, 53),
                       DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    RECT instruction_rect{panel.left + 1, panel.top + 22, panel.right - 1, panel.top + 48};
    const auto instruction_fill = CreateSolidBrush(RGB(61, 66, 59));
    FillRect(dc, &instruction_rect, instruction_fill);
    DeleteObject(instruction_fill);
    std::wostringstream instruction;
    instruction << std::uppercase << std::hex << std::setfill(L'0')
                << L"PC " << std::setw(8) << telemetry.pc
                << L"   OP " << std::setw(4) << telemetry.opcode << L"   "
                << (telemetry.valid ? telemetry.disasm : L"waiting for core data");
    RECT instruction_text{instruction_rect.left + 10, instruction_rect.top,
                          instruction_rect.right - 10, instruction_rect.bottom};
    draw_centered_text(dc, instruction_text, instruction.str(), g_mono_font,
                       RGB(235, 238, 231), DT_LEFT | DT_VCENTER | DT_SINGLELINE |
                                               DT_END_ELLIPSIS);

    const auto compact_number = [](std::uint64_t value) {
      std::wostringstream out;
      if (value >= 1000000000ull) {
        out << std::fixed << std::setprecision(1) << static_cast<double>(value) / 1000000000.0 << L"G";
      } else if (value >= 1000000ull) {
        out << std::fixed << std::setprecision(1) << static_cast<double>(value) / 1000000.0 << L"M";
      } else if (value >= 1000ull) {
        out << std::fixed << std::setprecision(1) << static_cast<double>(value) / 1000.0 << L"K";
      } else {
        out << value;
      }
      return out.str();
    };
    std::wostringstream lcdc_value;
    lcdc_value << std::fixed << std::setprecision(1)
               << static_cast<double>(telemetry.frame_millihz) / 1000.0 << L"Hz";
    const auto hex_register = [](std::uint32_t value) {
      std::wostringstream out;
      out << std::uppercase << std::hex << std::setw(8) << std::setfill(L'0') << value;
      return out.str();
    };
    const std::array<std::pair<std::wstring, std::wstring>, 6> metrics{{
        {L"STEP / S", compact_number(telemetry.steps_per_second)},
        {L"CYCLE / S", compact_number(telemetry.cycles_per_second)},
        {L"BUS / S", compact_number(telemetry.bus_per_second)},
        {L"LCDC", lcdc_value.str()},
        {L"R0", hex_register(telemetry.regs[0])},
        {L"R1", hex_register(telemetry.regs[1])},
    }};
    const int metrics_left = panel.left + 8;
    const int metrics_right = panel.right - 8;
    const int cell_width = std::max(1, (metrics_right - metrics_left) /
                                           static_cast<int>(metrics.size()));
    for (std::size_t index = 0; index < metrics.size(); ++index) {
      const int left = metrics_left + static_cast<int>(index) * cell_width;
      const int right = index + 1 == metrics.size() ? metrics_right : left + cell_width;
      if (index != 0) {
        MoveToEx(dc, left, panel.top + 52, nullptr);
        LineTo(dc, left, panel.bottom - 5);
      }
      if (index >= 4u && (telemetry.flags & (1u << (index - 4u + 8u))) != 0) {
        RECT changed{left + 2, panel.top + 50, right - 2, panel.bottom - 2};
        const auto changed_fill = CreateSolidBrush(RGB(210, 215, 205));
        FillRect(dc, &changed, changed_fill);
        DeleteObject(changed_fill);
      }
      RECT label_rect{left + 7, panel.top + 50, right - 7, panel.top + 64};
      RECT value_rect{left + 5, panel.top + 62, right - 5, panel.bottom - 3};
      draw_centered_text(dc, label_rect, metrics[index].first, g_small_font,
                         RGB(102, 108, 99));
      draw_centered_text(dc, value_rect, metrics[index].second, g_mono_font,
                         RGB(24, 28, 23), DT_CENTER | DT_VCENTER | DT_SINGLELINE |
                                                   DT_END_ELLIPSIS);
    }
    SelectObject(dc, old_pen);
    DeleteObject(pen);
  }

  if (buffered && paint.rcPaint.right > paint.rcPaint.left &&
      paint.rcPaint.bottom > paint.rcPaint.top) {
    BitBlt(window_dc, paint.rcPaint.left, paint.rcPaint.top,
           paint.rcPaint.right - paint.rcPaint.left,
           paint.rcPaint.bottom - paint.rcPaint.top,
           dc, paint.rcPaint.left, paint.rcPaint.top, SRCCOPY);
  }
  EndPaint(window, &paint);
}

void handle_keyboard_button(int id) {
  const auto index = id - kKeyboardBase;
  if (index < 0 || static_cast<std::size_t>(index) >= g_key_buttons.size()) {
    return;
  }
  const auto &button = g_key_buttons[static_cast<std::size_t>(index)];
  if (button.host_light) {
    g_light_on = !g_light_on;
    auto lcd = lcd_paint_rect(g_window);
    InvalidateRect(g_window, &lcd, FALSE);
  } else if (button.key6_bit >= 0) {
    send_key6(button.key6_bit, button.hold_ms);
  } else if (button.matrix_row >= 0 && button.matrix_column >= 0) {
    send_matrix_key(button.matrix_row, button.matrix_column, button.hold_ms);
  }
}

bool map_pc_key(WPARAM key, int &row, int &column) {
  struct Mapping { WPARAM key; int row; int column; };
  static constexpr Mapping mappings[] = {
      {'Q',1,1},{'W',2,1},{'E',3,1},{'R',4,1},{'T',5,1},{'Y',6,1},{'U',7,1},
      {'I',4,6},{'O',5,6},{'P',6,6},{'A',2,2},{'S',3,2},{'D',4,2},{'F',5,2},
      {'G',6,2},{'H',7,2},{'J',0,5},{'K',1,5},{'L',2,5},{'Z',3,3},{'X',4,3},
      {'C',5,3},{'V',6,3},{'B',7,3},{'N',4,5},{'M',5,5},
      {'1',1,0},{'2',2,0},{'3',3,0},{'4',4,0},{'5',5,0},{'6',6,0},{'7',7,0},
      {'8',0,6},{'9',1,6},{'0',2,6},
      {VK_NUMPAD1,1,0},{VK_NUMPAD2,2,0},{VK_NUMPAD3,3,0},{VK_NUMPAD4,4,0},
      {VK_NUMPAD5,5,0},{VK_NUMPAD6,6,0},{VK_NUMPAD7,7,0},{VK_NUMPAD8,0,6},
      {VK_NUMPAD9,1,6},{VK_NUMPAD0,2,6},
      {VK_SPACE,0,2},{VK_RETURN,5,4},{VK_BACK,1,4},{VK_DELETE,1,4},
      {VK_ESCAPE,4,4},{VK_LEFT,6,4},{VK_DOWN,7,4},{VK_RIGHT,7,7},{VK_UP,6,5},
      {VK_PRIOR,3,5},{VK_NEXT,7,5},
      {VK_F1,0,7},{VK_F2,1,7},{VK_F3,2,7},{VK_F4,3,7},
  };
  for (const auto &mapping : mappings) {
    if (mapping.key == key) {
      row = mapping.row;
      column = mapping.column;
      return true;
    }
  }
  return false;
}

bool handle_host_keyboard_message(const MSG &message) {
  if (message.message != WM_KEYDOWN && message.message != WM_SYSKEYDOWN) return false;
  if (g_about_visible) return false;
  if ((GetKeyState(VK_CONTROL) & 0x8000) != 0 || (GetKeyState(VK_MENU) & 0x8000) != 0) {
    return false;
  }
  int row = 0;
  int column = 0;
  const bool matrix = map_pc_key(message.wParam, row, column);
  const bool shift = message.wParam == VK_SHIFT || message.wParam == VK_LSHIFT ||
                     message.wParam == VK_RSHIFT;
  if (!matrix && !shift) return false;
  // Consume the message before IsDialogMessage can turn Enter/Space into a
  // click on whichever owner-drawn button currently has focus.  The first
  // keydown becomes the same scan-confirmed pulse as a visible key click.
  if ((message.lParam & (1ll << 30)) == 0) {
    if (matrix) send_matrix_key(row, column, 35);
    else send_key6(4, 35);
  }
  return true;
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
  case WM_CREATE:
    // CreateWindowEx sends WM_CREATE before it returns to wWinMain, so the
    // global handle must be established here before child controls and worker
    // threads are created.
    g_window = window;
    g_utility_buttons[0] = create_button(window, kUtilityFiles, L"文件管理");
    g_utility_buttons[1] = create_button(window, kUtilityDiagnostics, L"诊断");
    g_utility_buttons[2] = create_button(window, kUtilityCpu, L"CPU 监视");
    g_utility_buttons[3] = create_button(window, kUtilityAbout, L"关于");
    g_status_label = CreateWindowExW(0, L"STATIC", L"正在准备原生 Windows 程序…",
                                     WS_CHILD | WS_VISIBLE | SS_CENTER,
                                     0, 0, 100, 24, window, nullptr,
                                     GetModuleHandleW(nullptr), nullptr);
    g_credit_label = CreateWindowExW(0, L"STATIC", L"Developed by 钳工、GaryLee",
                                     WS_CHILD | WS_VISIBLE | SS_CENTER,
                                     0, 0, 100, 24, window, nullptr,
                                     GetModuleHandleW(nullptr), nullptr);
    SendMessageW(g_status_label, WM_SETFONT, reinterpret_cast<WPARAM>(g_small_font), TRUE);
    SendMessageW(g_credit_label, WM_SETFONT, reinterpret_cast<WPARAM>(g_small_font), TRUE);
    create_keyboard();
    g_about_overlay = CreateWindowExW(0, kAboutClass, L"",
                                      WS_CHILD | WS_CLIPSIBLINGS | WS_TABSTOP,
                                      0, 0, 1, 1, window, nullptr,
                                      GetModuleHandleW(nullptr), nullptr);
    SetTimer(window, kUiTimer, 250, nullptr);
    g_prepare_thread = std::thread(prepare_and_launch);
    return 0;
  case WM_SIZE:
    layout_controls(LOWORD(lparam), HIWORD(lparam));
    return 0;
  case WM_GETMINMAXINFO: {
    auto *info = reinterpret_cast<MINMAXINFO *>(lparam);
    info->ptMinTrackSize.x = 840;
    info->ptMinTrackSize.y = 800;
    return 0;
  }
  case WM_COMMAND:
    if (HIWORD(wparam) != BN_CLICKED) return 0;
    switch (LOWORD(wparam)) {
    case kUtilityFiles:
      launch_file_manager();
      return 0;
    case kUtilityDiagnostics:
      g_diagnostics_visible = !g_diagnostics_visible;
      SetWindowTextW(g_utility_buttons[1], g_diagnostics_visible ? L"关闭诊断" : L"诊断");
      update_status_controls();
      RedrawWindow(window, nullptr, nullptr,
                   RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
      return 0;
    case kUtilityCpu:
      g_cpu_visible = !g_cpu_visible;
      SetWindowTextW(g_utility_buttons[2], g_cpu_visible ? L"关闭监视" : L"CPU 监视");
      {
        RECT client{};
        GetClientRect(window, &client);
        layout_controls(client.right, client.bottom);
      }
      return 0;
    case kUtilityAbout:
      show_about(true);
      return 0;
    default:
      handle_keyboard_button(LOWORD(wparam));
      return 0;
    }
  case kFrameMessage:
    invalidate_live_regions(window);
    return 0;
  case kTelemetryMessage:
    if (g_cpu_visible) {
      auto cpu = cpu_paint_rect(window);
      InvalidateRect(window, &cpu, FALSE);
    }
    return 0;
  case kStatusMessage:
  case WM_TIMER:
    update_status_controls();
    return 0;
  case WM_CTLCOLORSTATIC: {
    const auto control_dc = reinterpret_cast<HDC>(wparam);
    const auto control = reinterpret_cast<HWND>(lparam);
    const auto background = (control == g_status_label || control == g_credit_label)
        ? kKeyboardPanelBackground : kWindowBackground;
    SetBkMode(control_dc, OPAQUE);
    SetBkColor(control_dc, background);
    SetDCBrushColor(control_dc, background);
    SetTextColor(control_dc, RGB(79, 84, 76));
    return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
  }
  case WM_DRAWITEM:
    if (const auto *item = reinterpret_cast<const DRAWITEMSTRUCT *>(lparam);
        item != nullptr && item->CtlType == ODT_BUTTON) {
      paint_button(*item);
      return TRUE;
    }
    return DefWindowProcW(window, message, wparam, lparam);
  case WM_PAINT:
    paint_window(window);
    return 0;
  case WM_ERASEBKGND:
    return 1;
  case WM_CLOSE:
    DestroyWindow(window);
    return 0;
  case WM_DESTROY:
    KillTimer(window, kUiTimer);
    destroy_back_buffer();
    g_window = nullptr;
    stop_file_manager();
    stop_emulator();
    if (g_prepare_thread.joinable()) {
      g_prepare_thread.join();
    }
    PostQuitMessage(0);
    return 0;
  default:
    return DefWindowProcW(window, message, wparam, lparam);
  }
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES};
  InitCommonControlsEx(&controls);

  g_instance_mutex = CreateMutexW(nullptr, FALSE, kSingleInstanceName);
  if (g_instance_mutex == nullptr || GetLastError() == ERROR_ALREADY_EXISTS) {
    if (const auto existing = FindWindowW(kWindowClass, nullptr); existing != nullptr) {
      ShowWindow(existing, SW_RESTORE);
      SetForegroundWindow(existing);
    }
    if (g_instance_mutex != nullptr) CloseHandle(g_instance_mutex);
    CoUninitialize();
    return 0;
  }

  std::array<wchar_t, 32768> module{};
  const auto module_length = GetModuleFileNameW(nullptr, module.data(),
                                                static_cast<DWORD>(module.size()));
  if (module_length == 0 || module_length >= module.size()) {
    CloseHandle(g_instance_mutex);
    CoUninitialize();
    return 1;
  }
  g_exe_directory = std::filesystem::path(module.data()).parent_path();

  g_ui_font = CreateFontW(-18, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                          DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
  g_title_font = CreateFontW(-25, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
  g_small_font = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
  g_mono_font = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                            FIXED_PITCH | FF_MODERN, L"Cascadia Mono");

  WNDCLASSEXW about_class{};
  about_class.cbSize = sizeof(about_class);
  about_class.style = CS_HREDRAW | CS_VREDRAW;
  about_class.lpfnWndProc = about_proc;
  about_class.hInstance = instance;
  about_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  about_class.hbrBackground = nullptr;
  about_class.lpszClassName = kAboutClass;
  if (!RegisterClassExW(&about_class)) {
    CloseHandle(g_instance_mutex);
    CoUninitialize();
    return 1;
  }

  WNDCLASSEXW files_class{};
  files_class.cbSize = sizeof(files_class);
  files_class.style = CS_HREDRAW | CS_VREDRAW;
  files_class.lpfnWndProc = files_proc;
  files_class.hInstance = instance;
  files_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  files_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
  files_class.lpszClassName = kFilesClass;
  if (!RegisterClassExW(&files_class)) {
    CloseHandle(g_instance_mutex);
    CoUninitialize();
    return 1;
  }

  WNDCLASSEXW window_class{};
  window_class.cbSize = sizeof(window_class);
  window_class.style = CS_HREDRAW | CS_VREDRAW;
  window_class.lpfnWndProc = window_proc;
  window_class.hInstance = instance;
  window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  window_class.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
  window_class.hbrBackground = nullptr;
  window_class.lpszClassName = kWindowClass;
  window_class.hIconSm = window_class.hIcon;
  if (!RegisterClassExW(&window_class)) {
    CloseHandle(g_instance_mutex);
    CoUninitialize();
    return 1;
  }

  RECT desired{0, 0, 1080, 880};
  AdjustWindowRectExForDpi(&desired, kMainWindowStyle, FALSE, 0, 96);
  g_window = CreateWindowExW(0, kWindowClass, kWindowTitle, kMainWindowStyle,
                             CW_USEDEFAULT, CW_USEDEFAULT,
                             desired.right - desired.left, desired.bottom - desired.top,
                             nullptr, nullptr, instance, nullptr);
  if (g_window == nullptr) {
    CloseHandle(g_instance_mutex);
    CoUninitialize();
    return 1;
  }
  // A packaged process can inherit SW_SHOWMINNOACTIVE/SW_SHOWDEFAULT from its
  // launcher.  The product contract is stronger: the first launch must always
  // present a usable native window immediately.
  (void)show;
  ShowWindow(g_window, SW_SHOWNORMAL);
  UpdateWindow(g_window);
  SetForegroundWindow(g_window);

  MSG message{};
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    if (handle_host_keyboard_message(message)) {
      continue;
    }
    if (!IsDialogMessageW(g_window, &message)) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
  }

  if (g_ui_font != nullptr) DeleteObject(g_ui_font);
  if (g_title_font != nullptr) DeleteObject(g_title_font);
  if (g_small_font != nullptr) DeleteObject(g_small_font);
  if (g_mono_font != nullptr) DeleteObject(g_mono_font);
  CloseHandle(g_instance_mutex);
  CoUninitialize();
  return static_cast<int>(message.wParam);
}
