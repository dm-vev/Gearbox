/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiHardwareIo
 * File:   SerialMonitorSession.hpp
 *
 * Layer 2 GPIO, I2C, serial UART, and USB mode control API header for serial monitor session.
 * Primary types: SerialStreamDirection, SerialInspectorMode, TimestampedSerialChunk, SerialHexAsciiFormatter.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/HardwareIo/SerialPort.hpp"
#include "gbx/Api/Storage/BufferedWriter.hpp"
#include "gbx/Api/Storage/Directory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/Storage/SystemDirectories.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::hardware_io {

enum class SerialStreamDirection : std::uint8_t {
  RxTargetToHost = 0,
  TxHostToTarget = 1,
  SessionAnnotation = 2,
};

enum class SerialInspectorMode : std::uint8_t {
  TerminalUtf8 = 0,
  CompactHexAscii8Byte = 1,
  RawHexStream = 2,
};

struct TimestampedSerialChunk {
  static constexpr std::size_t kMaxChunkBytes = 128U;

  foundation::MonotonicTime monotonic_time{};
  std::uint64_t elapsed_milliseconds{0ULL};
  SerialStreamDirection direction{SerialStreamDirection::RxTargetToHost};
  std::uint16_t byte_count{0U};
  std::array<std::uint8_t, kMaxChunkBytes> data{};

  [[nodiscard]] std::span<const std::uint8_t> bytes() const noexcept {
    const std::size_t n = (byte_count <= kMaxChunkBytes) ? byte_count : kMaxChunkBytes;
    return std::span<const std::uint8_t>{data.data(), n};
  }
};

// Formats 8-byte hex + printable ASCII inspection rows (`0040: 41 54 2B 47 4D 52 0D 0A |AT+GMR..|`)
// sized strictly to fit 42 columns on the T-Deck Plus 320x240 monospace terminal grid, plus
// compact space-delimited `RawHexStream` lines.
class SerialHexAsciiFormatter {
 public:
  static constexpr std::size_t kBytesPerRow = 8U;
  static constexpr std::size_t kMaxFormattedRowChars = 47U;
  static constexpr std::size_t kRawHexBytesPerLine = 16U;

  SerialHexAsciiFormatter() = delete;

  [[nodiscard]] static foundation::StaticString<kMaxFormattedRowChars> format_row(
      std::uint32_t byte_offset, std::span<const std::uint8_t> row_bytes) noexcept {
    foundation::StaticString<kMaxFormattedRowChars> line{};
    (void)line.append_hex(byte_offset & 0xFFFFU, 4U);
    (void)line.append(": ");

    const std::size_t count =
        (row_bytes.size() < kBytesPerRow) ? row_bytes.size() : kBytesPerRow;
    for (std::size_t idx = 0U; idx < kBytesPerRow; ++idx) {
      if (idx < count) {
        (void)line.append_hex(row_bytes[idx], 2U);
        (void)line.append_char(' ');
      } else {
        (void)line.append("   ");
      }
    }

    (void)line.append_char('|');
    for (std::size_t idx = 0U; idx < count; ++idx) {
      const std::uint8_t b = row_bytes[idx];
      const char printable = (b >= 0x20U && b <= 0x7EU) ? static_cast<char>(b) : '.';
      (void)line.append_char(printable);
    }
    (void)line.append_char('|');
    return line;
  }

  [[nodiscard]] static constexpr std::size_t format_raw_hex_into(
      std::span<const std::uint8_t> raw_bytes, std::span<char> out_chars) noexcept {
    constexpr std::string_view kHex = "0123456789ABCDEF";
    const std::size_t count =
        (raw_bytes.size() < kRawHexBytesPerLine) ? raw_bytes.size() : kRawHexBytesPerLine;
    std::size_t pos = 0U;
    for (std::size_t idx = 0U; idx < count; ++idx) {
      const std::size_t needed = (idx > 0U) ? 3U : 2U;
      if (pos + needed > out_chars.size()) {
        break;
      }
      if (idx > 0U) {
        out_chars[pos++] = ' ';
      }
      const std::uint8_t b = raw_bytes[idx];
      out_chars[pos++] = kHex[(b >> 4U) & 0x0FU];
      out_chars[pos++] = kHex[b & 0x0FU];
    }
    return pos;
  }

  [[nodiscard]] static foundation::StaticString<kRawHexBytesPerLine * 3U> format_raw_hex_slice(
      std::span<const std::uint8_t> raw_bytes) noexcept {
    std::array<char, kRawHexBytesPerLine * 3U> scratch{};
    const std::size_t n = format_raw_hex_into(raw_bytes, scratch);
    foundation::StaticString<kRawHexBytesPerLine * 3U> out{};
    if (n > 0U) {
      (void)out.assign(std::string_view{scratch.data(), n});
    }
    return out;
  }
};

// Higher-level UART capture, TX echo, hex/ASCII framing inspector, and sector-buffered microSD
// session logger writing timestamped field captures to `/sd/downloads/serial_*.log`.
// Coalesces SD log writes through `storage::BufferedWriter` (4 x 512 B = 2048 B buffer) so
// 921,600..2,000,000 baud bursts never thrash the T-Deck Plus shared SPI bus or overrun UART FIFOs.
class SerialMonitorSession {
 public:
  static constexpr std::size_t kSdLogBufferBytes = 2048U;

  SerialMonitorSession() noexcept = default;

  explicit SerialMonitorSession(SerialPort exclusive_port,
                                foundation::MonotonicTime started_at = {}) noexcept
      : port_(std::move(exclusive_port)),
        session_start_(started_at),
        inspector_mode_(SerialInspectorMode::TerminalUtf8) {}

  SerialMonitorSession(const SerialMonitorSession&) = delete;
  SerialMonitorSession& operator=(const SerialMonitorSession&) = delete;

  SerialMonitorSession(SerialMonitorSession&& other) noexcept
      : port_(std::move(other.port_)),
        session_start_(other.session_start_),
        inspector_mode_(other.inspector_mode_),
        log_path_(other.log_path_),
        logged_bytes_(std::exchange(other.logged_bytes_, 0ULL)),
        hex_byte_offset_(std::exchange(other.hex_byte_offset_, 0U)),
        log_line_open_(std::exchange(other.log_line_open_, false)),
        has_last_direction_(std::exchange(other.has_last_direction_, false)),
        last_direction_(other.last_direction_) {
    adopt_moved_log_stream(std::move(other));
  }

  SerialMonitorSession& operator=(SerialMonitorSession&& other) noexcept {
    if (this != &other) {
      (void)stop_sd_log();
      port_ = std::move(other.port_);
      session_start_ = other.session_start_;
      inspector_mode_ = other.inspector_mode_;
      log_path_ = other.log_path_;
      logged_bytes_ = std::exchange(other.logged_bytes_, 0ULL);
      hex_byte_offset_ = std::exchange(other.hex_byte_offset_, 0U);
      log_line_open_ = std::exchange(other.log_line_open_, false);
      has_last_direction_ = std::exchange(other.has_last_direction_, false);
      last_direction_ = other.last_direction_;
      adopt_moved_log_stream(std::move(other));
    }
    return *this;
  }

  ~SerialMonitorSession() noexcept { (void)stop_sd_log(); }

  // Small-stack (`< 256 B`) in-place initializer opening the UART directly into caller-owned
  // `out_session` without returning a ~2.4 KB `Expected<SerialMonitorSession>` by value on stack.
  [[nodiscard]] static foundation::Status open_into(
      SerialMonitorSession& out_session,
      const SerialLineConfig& config = SerialLineConfig::standard_115200_8n1(),
      SerialPortIndex port_index = SerialPortIndex{1U}) noexcept {
    (void)out_session.close();
    auto port_res = SerialPort::open(config, port_index);
    if (!port_res.has_value()) {
      return port_res.error();
    }
    out_session.attach_port_in_place(std::move(port_res.value()),
                                     system::SystemClock::now_monotonic());
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Status open_path_into(
      SerialMonitorSession& out_session,
      const storage::Path& uart_device_path,
      const SerialLineConfig& config = SerialLineConfig::standard_115200_8n1()) noexcept {
    (void)out_session.close();
    auto port_res = SerialPort::open_path(uart_device_path, config);
    if (!port_res.has_value()) {
      return port_res.error();
    }
    out_session.attach_port_in_place(std::move(port_res.value()),
                                     system::SystemClock::now_monotonic());
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status reconfigure(const SerialLineConfig& new_config) noexcept {
    return port_.configure(new_config);
  }

  foundation::Status close() noexcept {
    const foundation::Status log_st = stop_sd_log();
    const foundation::Status port_st = port_.close();
    log_path_.clear();
    logged_bytes_ = 0ULL;
    hex_byte_offset_ = 0U;
    log_line_open_ = false;
    has_last_direction_ = false;
    return log_st.is_ok() ? port_st : log_st;
  }

  // Prefer `open_into()` on ESP32-S3 16 KB thread stacks to avoid returning a ~2.4 KB session by
  // value across call frames.
  [[nodiscard]] static foundation::Expected<SerialMonitorSession> create(
      const SerialLineConfig& config = SerialLineConfig::standard_115200_8n1(),
      SerialPortIndex port_index = SerialPortIndex{1U}) noexcept {
    auto port_res = SerialPort::open(config, port_index);
    if (!port_res.has_value()) {
      return foundation::unexpected(port_res.error());
    }
    return SerialMonitorSession{std::move(port_res.value()), system::SystemClock::now_monotonic()};
  }

  [[nodiscard]] bool is_active() const noexcept { return port_.is_open(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }

  [[nodiscard]] SerialPort& port() noexcept { return port_; }
  [[nodiscard]] const SerialPort& port() const noexcept { return port_; }

  [[nodiscard]] SerialInspectorMode inspector_mode() const noexcept { return inspector_mode_; }
  void set_inspector_mode(SerialInspectorMode mode) noexcept { inspector_mode_ = mode; }

  [[nodiscard]] bool is_logging_to_sd() const noexcept { return log_file_.is_open(); }
  [[nodiscard]] const storage::Path& active_log_path() const noexcept { return log_path_; }
  [[nodiscard]] std::uint64_t total_logged_bytes() const noexcept { return logged_bytes_; }
  [[nodiscard]] std::size_t pending_buffered_log_bytes() const noexcept {
    return log_writer_.has_value() ? log_writer_->pending_bytes() : 0U;
  }

  // Opens `/sd/downloads/serial_<unix_sec>.log` and writes a session header banner.
  [[nodiscard]] foundation::Expected<storage::Path> start_sd_log(
      std::string_view tag_slug = "capture") noexcept {
    std::uint64_t stamp = session_start_.milliseconds();
    if (const auto utc = system::SystemClock::now_utc();
        utc.has_value() && utc.value().unix_seconds > 0) {
      stamp = static_cast<std::uint64_t>(utc.value().unix_seconds);
    }

    foundation::StaticString<63> filename{};
    (void)filename.append("serial_");
    if (!tag_slug.empty()) {
      for (const char ch : tag_slug) {
        const bool safe = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                          (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
        if (safe) {
          (void)filename.append_char(ch);
        }
      }
      (void)filename.append_char('_');
    }
    (void)filename.append_unsigned(stamp);
    (void)filename.append(".log");

    const auto full_path = storage::SystemDirectories::resolve_subpath(
        storage::StandardDirectory::Downloads, filename.view());
    if (!full_path.has_value()) {
      return foundation::unexpected(full_path.error());
    }
    const foundation::Status open_st = start_sd_log_at_path(full_path.value());
    if (!open_st.is_ok()) {
      return foundation::unexpected(open_st);
    }
    return full_path.value();
  }

  [[nodiscard]] foundation::Status start_sd_log_at_path(const storage::Path& target_path) noexcept {
    (void)stop_sd_log();
    const storage::Path parent_dir = target_path.parent();
    if (!parent_dir.empty()) {
      const foundation::Status mkdir_st =
          storage::Directory::create_directories_recursive(parent_dir);
      if (!mkdir_st.is_ok()) {
        return mkdir_st;
      }
    }
    auto opened = storage::File::open(target_path, storage::OpenOptions::append_create());
    if (!opened.has_value()) {
      return opened.error();
    }
    log_file_ = std::move(opened.value());
    log_path_ = target_path;
    log_writer_.emplace(log_file_, std::span<std::uint8_t>{log_write_arena_});
    hex_byte_offset_ = 0U;
    log_line_open_ = false;
    has_last_direction_ = false;

    foundation::StaticString<127> banner{};
    (void)banner.append("# Gearbox6 Serial Monitor — ");
    (void)banner.append_unsigned(port_.config().baud_rate());
    (void)banner.append_char(' ');
    (void)banner.append(port_.config().framing_code().view());
    (void)banner.append_char('\n');
    return write_raw_to_log(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(banner.c_str()), banner.size()});
  }

  foundation::Status stop_sd_log() noexcept {
    if (!log_file_.is_open()) {
      log_writer_.reset();
      return foundation::Status::ok();
    }
    foundation::Status flush_st = foundation::Status::ok();
    if (log_writer_.has_value()) {
      flush_st = log_writer_->commit(true);
      log_writer_.reset();
    } else {
      flush_st = log_file_.sync_data();
    }
    log_line_open_ = false;
    has_last_direction_ = false;
    const foundation::Status close_st = log_file_.close();
    return flush_st.is_ok() ? close_st : flush_st;
  }

  [[nodiscard]] foundation::Status flush_sd_log() const noexcept {
    if (!log_file_.is_open()) {
      return foundation::Status::ok();
    }
    if (log_writer_.has_value()) {
      return log_writer_->commit(true);
    }
    return log_file_.sync_data();
  }

  // Awaits the next inbound RX chunk from the target UART (applying RX CR/CRLF translation if
  // configured on `port_`) and records it into the sector-buffered `/sd` log if logging is active.
  [[nodiscard]] coroutines::Task<foundation::Expected<TimestampedSerialChunk>> async_read_chunk(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    TimestampedSerialChunk chunk{};
    const auto res = co_await port_.async_read(chunk.data, executor, deadline);
    if (!res.has_value()) {
      co_return foundation::unexpected(res.error());
    }
    chunk.monotonic_time = system::SystemClock::now_monotonic();
    const foundation::Duration delta = chunk.monotonic_time - session_start_;
    chunk.elapsed_milliseconds =
        delta.milliseconds() > 0 ? static_cast<std::uint64_t>(delta.milliseconds()) : 0ULL;
    chunk.direction = SerialStreamDirection::RxTargetToHost;
    chunk.byte_count = static_cast<std::uint16_t>(res.value());

    if (log_file_.is_open() && chunk.byte_count > 0U) {
      (void)append_framed_log_record(chunk);
    }
    co_return chunk;
  }

  // Sends outbound TX text of arbitrary length to the target UART and mirrors the full payload
  // (never truncating at 128 bytes!) into the buffered SD log.
  [[nodiscard]] foundation::Status send_text(std::string_view text) noexcept {
    const foundation::Status tx_st = port_.write_line_translated(text);
    if (!tx_st.is_ok()) {
      return tx_st;
    }
    if (log_file_.is_open() && !text.empty()) {
      const foundation::MonotonicTime now = system::SystemClock::now_monotonic();
      const foundation::Duration delta = now - session_start_;
      const std::uint64_t elapsed_ms =
          delta.milliseconds() > 0 ? static_cast<std::uint64_t>(delta.milliseconds()) : 0ULL;
      const auto full_bytes = std::span<const std::uint8_t>{
          reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
      return append_framed_log_span(SerialStreamDirection::TxHostToTarget, elapsed_ms, full_bytes);
    }
    return foundation::Status::ok();
  }

  // Sends raw binary bytes without line-ending mutation and logs them faithfully when SD log is on.
  [[nodiscard]] foundation::Status send_bytes(std::span<const std::uint8_t> raw_bytes) noexcept {
    const foundation::Status tx_st = port_.write_all(raw_bytes);
    if (!tx_st.is_ok()) {
      return tx_st;
    }
    if (log_file_.is_open() && !raw_bytes.empty()) {
      const foundation::MonotonicTime now = system::SystemClock::now_monotonic();
      const foundation::Duration delta = now - session_start_;
      const std::uint64_t elapsed_ms =
          delta.milliseconds() > 0 ? static_cast<std::uint64_t>(delta.milliseconds()) : 0ULL;
      return append_framed_log_span(SerialStreamDirection::TxHostToTarget, elapsed_ms, raw_bytes);
    }
    return foundation::Status::ok();
  }

 private:
  void attach_port_in_place(SerialPort exclusive_port,
                            foundation::MonotonicTime started_at) noexcept {
    port_ = std::move(exclusive_port);
    session_start_ = started_at;
    inspector_mode_ = SerialInspectorMode::TerminalUtf8;
    logged_bytes_ = 0ULL;
    hex_byte_offset_ = 0U;
    log_line_open_ = false;
    has_last_direction_ = false;
  }

  void adopt_moved_log_stream(SerialMonitorSession&& other) noexcept {
    std::size_t pending_count = 0U;
    if (other.log_writer_.has_value()) {
      pending_count = other.log_writer_->pending_bytes();
      other.log_writer_->discard_unflushed();
      other.log_writer_.reset();
    }
    log_file_ = std::move(other.log_file_);
    other.log_path_.clear();
    if (log_file_.is_open()) {
      log_writer_.emplace(log_file_, std::span<std::uint8_t>{log_write_arena_});
      if (pending_count > 0U && pending_count <= other.log_write_arena_.size()) {
        (void)log_writer_->write(
            std::span<const std::uint8_t>{other.log_write_arena_.data(), pending_count});
      }
    }
  }

  [[nodiscard]] static constexpr std::string_view direction_tag(
      SerialStreamDirection direction) noexcept {
    switch (direction) {
      case SerialStreamDirection::RxTargetToHost:
        return "RX] ";
      case SerialStreamDirection::TxHostToTarget:
        return "TX] ";
      case SerialStreamDirection::SessionAnnotation:
        return "NOTE] ";
    }
    return "RX] ";
  }

  [[nodiscard]] foundation::Status write_timestamp_prefix(
      SerialStreamDirection direction, std::uint64_t elapsed_ms) noexcept {
    foundation::StaticString<47> prefix{};
    (void)prefix.append_char('[');
    (void)prefix.append_unsigned(elapsed_ms);
    (void)prefix.append("ms ");
    (void)prefix.append(direction_tag(direction));
    return write_raw_to_log(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(prefix.c_str()), prefix.size()});
  }

  [[nodiscard]] foundation::Status append_framed_log_record(
      const TimestampedSerialChunk& chunk) noexcept {
    return append_framed_log_span(chunk.direction, chunk.elapsed_milliseconds, chunk.bytes());
  }

  [[nodiscard]] foundation::Status append_framed_log_span(
      SerialStreamDirection direction, std::uint64_t elapsed_ms,
      std::span<const std::uint8_t> payload) noexcept {
    if (payload.empty()) {
      return foundation::Status::ok();
    }

    if (inspector_mode_ == SerialInspectorMode::CompactHexAscii8Byte) {
      if (log_line_open_) {
        const std::uint8_t nl = static_cast<std::uint8_t>('\n');
        if (const auto st = write_raw_to_log(std::span<const std::uint8_t>{&nl, 1U}); !st.is_ok()) {
          return st;
        }
        log_line_open_ = false;
      }
      std::size_t off = 0U;
      while (off < payload.size()) {
        if (const auto st = write_timestamp_prefix(direction, elapsed_ms); !st.is_ok()) {
          return st;
        }
        const std::size_t row_len =
            (payload.size() - off < SerialHexAsciiFormatter::kBytesPerRow)
                ? (payload.size() - off)
                : SerialHexAsciiFormatter::kBytesPerRow;
        auto row = SerialHexAsciiFormatter::format_row(hex_byte_offset_,
                                                       payload.subspan(off, row_len));
        (void)row.append_char('\n');
        if (const auto st = write_raw_to_log(std::span<const std::uint8_t>{
                reinterpret_cast<const std::uint8_t*>(row.c_str()), row.size()});
            !st.is_ok()) {
          return st;
        }
        hex_byte_offset_ += static_cast<std::uint32_t>(row_len);
        off += row_len;
      }
      has_last_direction_ = true;
      last_direction_ = direction;
      return foundation::Status::ok();
    }

    if (inspector_mode_ == SerialInspectorMode::RawHexStream) {
      if (log_line_open_) {
        const std::uint8_t nl = static_cast<std::uint8_t>('\n');
        if (const auto st = write_raw_to_log(std::span<const std::uint8_t>{&nl, 1U}); !st.is_ok()) {
          return st;
        }
        log_line_open_ = false;
      }
      std::size_t off = 0U;
      while (off < payload.size()) {
        if (const auto st = write_timestamp_prefix(direction, elapsed_ms); !st.is_ok()) {
          return st;
        }
        const std::size_t slice_len =
            (payload.size() - off < SerialHexAsciiFormatter::kRawHexBytesPerLine)
                ? (payload.size() - off)
                : SerialHexAsciiFormatter::kRawHexBytesPerLine;
        auto hex_line =
            SerialHexAsciiFormatter::format_raw_hex_slice(payload.subspan(off, slice_len));
        (void)hex_line.append_char('\n');
        if (const auto st = write_raw_to_log(std::span<const std::uint8_t>{
                reinterpret_cast<const std::uint8_t*>(hex_line.c_str()), hex_line.size()});
            !st.is_ok()) {
          return st;
        }
        off += slice_len;
      }
      has_last_direction_ = true;
      last_direction_ = direction;
      return foundation::Status::ok();
    }

    // `SerialInspectorMode::TerminalUtf8`:
    //   - When `LineEndingMode::RawBinary` is active, write exact uncorrupted raw bytes with ZERO
    //     spurious `'\n'` injection.
    //   - When line-oriented text mode is active, emit `[elapsed_ms RX/TX] ` only at natural line
    //     boundaries or direction switches without injecting synthetic `'\n'` after partial chunks.
    if (port_.config().line_ending_mode() == LineEndingMode::RawBinary) {
      log_line_open_ = false;
      has_last_direction_ = true;
      last_direction_ = direction;
      return write_raw_to_log(payload);
    }

    if (log_line_open_ && has_last_direction_ && last_direction_ != direction) {
      const std::uint8_t nl = static_cast<std::uint8_t>('\n');
      if (const auto st = write_raw_to_log(std::span<const std::uint8_t>{&nl, 1U}); !st.is_ok()) {
        return st;
      }
      log_line_open_ = false;
    }

    std::size_t cursor = 0U;
    while (cursor < payload.size()) {
      if (!log_line_open_) {
        if (const auto st = write_timestamp_prefix(direction, elapsed_ms); !st.is_ok()) {
          return st;
        }
        log_line_open_ = true;
      }
      std::size_t nl_pos = cursor;
      while (nl_pos < payload.size() && payload[nl_pos] != static_cast<std::uint8_t>('\n')) {
        ++nl_pos;
      }
      if (nl_pos < payload.size()) {
        const std::size_t seg_len = (nl_pos - cursor) + 1U;
        if (const auto st = write_raw_to_log(payload.subspan(cursor, seg_len)); !st.is_ok()) {
          return st;
        }
        log_line_open_ = false;
        cursor += seg_len;
      } else {
        if (const auto st = write_raw_to_log(payload.subspan(cursor)); !st.is_ok()) {
          return st;
        }
        cursor = payload.size();
      }
    }
    has_last_direction_ = true;
    last_direction_ = direction;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status write_raw_to_log(
      std::span<const std::uint8_t> raw) noexcept {
    if (raw.empty()) {
      return foundation::Status::ok();
    }
    const foundation::Status st =
        log_writer_.has_value() ? log_writer_->write(raw) : log_file_.write_all(raw);
    if (st.is_ok()) {
      logged_bytes_ += raw.size();
    }
    return st;
  }

  SerialPort port_{};
  foundation::MonotonicTime session_start_{};
  SerialInspectorMode inspector_mode_{SerialInspectorMode::TerminalUtf8};
  storage::File log_file_{};
  storage::Path log_path_{};
  alignas(8) std::array<std::uint8_t, kSdLogBufferBytes> log_write_arena_{};
  mutable foundation::Optional<storage::BufferedWriter> log_writer_{};
  std::uint64_t logged_bytes_{0ULL};
  std::uint32_t hex_byte_offset_{0U};
  bool log_line_open_{false};
  bool has_last_direction_{false};
  SerialStreamDirection last_direction_{SerialStreamDirection::RxTargetToHost};
};

static_assert([]() constexpr {
  std::array<char, 16U> scratch{};
  const std::size_t n = SerialHexAsciiFormatter::format_raw_hex_into(
      std::array<std::uint8_t, 3U>{0x41U, 0x54U, 0x0AU}, scratch);
  return n == 8U && std::string_view{scratch.data(), n} == "41 54 0A";
}());

}  // namespace gbx::api::hardware_io
