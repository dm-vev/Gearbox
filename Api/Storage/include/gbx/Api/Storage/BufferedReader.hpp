/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiStorage
 * File:   BufferedReader.hpp
 *
 * Layer 2 VFS file, directory, path, locking, and key-value storage API header for buffered reader.
 * Primary types: BufferedReader, InlineBufferedReader.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>

#include "gbx/Api/Storage/File.hpp"
#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::api::storage {

// Deterministic zero-heap buffered stream reader over an open `File` using a caller-supplied
// byte window. Coalesces small reads into SD/Flash cluster-sized VFS calls and provides
// `\n` / `\r\n` UTF-8 line parsing, `peek`, `skip`, and `read_exact`.
class BufferedReader {
 public:
  BufferedReader(const File& source_file, std::span<std::uint8_t> caller_buffer) noexcept
      : file_(&source_file), buffer_(caller_buffer) {}

  BufferedReader(const BufferedReader&) = delete;
  BufferedReader& operator=(const BufferedReader&) = delete;

  void reset_buffer_state() noexcept {
    read_pos_ = 0U;
    filled_len_ = 0U;
    eof_reached_ = false;
  }

  [[nodiscard]] constexpr std::size_t buffered_bytes() const noexcept {
    return (filled_len_ >= read_pos_) ? (filled_len_ - read_pos_) : 0U;
  }

  [[nodiscard]] constexpr std::size_t buffer_capacity() const noexcept { return buffer_.size(); }
  [[nodiscard]] constexpr bool reached_eof() const noexcept {
    return eof_reached_ && buffered_bytes() == 0U;
  }
  [[nodiscard]] constexpr std::uint64_t total_bytes_consumed() const noexcept {
    return total_consumed_;
  }

  // Returns a view of unread bytes in the internal window, refilling from `File` if empty.
  // An empty span indicates clean end-of-file.
  [[nodiscard]] foundation::Expected<std::span<const std::uint8_t>> peek() noexcept {
    if (file_ == nullptr || !file_->is_open() || buffer_.empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    if (buffered_bytes() == 0U) {
      const foundation::Status fill_st = refill_window();
      if (!fill_st.is_ok()) {
        return foundation::unexpected(fill_st);
      }
    }
    return std::span<const std::uint8_t>{buffer_.data() + read_pos_, buffered_bytes()};
  }

  // Advances the read cursor by up to `byte_count` bytes already inspected via `peek()`.
  void consume(std::size_t byte_count) noexcept {
    const std::size_t avail = buffered_bytes();
    const std::size_t step = (byte_count <= avail) ? byte_count : avail;
    read_pos_ += step;
    total_consumed_ += step;
    if (read_pos_ == filled_len_) {
      read_pos_ = 0U;
      filled_len_ = 0U;
    }
  }

  // Reads up to `destination.size()` bytes; bypasses intermediate buffer copy for large reads
  // while retrying `StatusCode::Interrupted` identically to buffered reads.
  [[nodiscard]] foundation::Expected<std::size_t> read(
      std::span<std::uint8_t> destination) noexcept {
    if (file_ == nullptr || !file_->is_open() || buffer_.empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    if (destination.empty()) {
      return std::size_t{0U};
    }

    const std::size_t avail = buffered_bytes();
    if (avail > 0U) {
      const std::size_t to_copy = (destination.size() < avail) ? destination.size() : avail;
      std::memcpy(destination.data(), buffer_.data() + read_pos_, to_copy);
      consume(to_copy);
      return to_copy;
    }

    if (destination.size() >= buffer_.size()) {
      for (;;) {
        const auto direct = file_->read(destination);
        if (!direct.has_value()) {
          if (direct.error().code() == foundation::StatusCode::Interrupted) {
            continue;
          }
          return foundation::unexpected(direct.error());
        }
        if (direct.value() == 0U) {
          eof_reached_ = true;
        }
        total_consumed_ += direct.value();
        return direct.value();
      }
    }

    const foundation::Status fill_st = refill_window();
    if (!fill_st.is_ok()) {
      return foundation::unexpected(fill_st);
    }
    const std::size_t newly_avail = buffered_bytes();
    if (newly_avail == 0U) {
      return std::size_t{0U};
    }
    const std::size_t to_copy =
        (destination.size() < newly_avail) ? destination.size() : newly_avail;
    std::memcpy(destination.data(), buffer_.data() + read_pos_, to_copy);
    consume(to_copy);
    return to_copy;
  }

  // Fills `destination` completely or fails with `StatusCode::MalformedPayload` on premature EOF.
  [[nodiscard]] foundation::Status read_exact(std::span<std::uint8_t> destination) noexcept {
    std::size_t offset = 0U;
    while (offset < destination.size()) {
      const auto chunk = read(destination.subspan(offset));
      if (!chunk.has_value()) {
        return chunk.error();
      }
      if (chunk.value() == 0U) {
        return foundation::StatusCode::MalformedPayload;
      }
      offset += chunk.value();
    }
    return foundation::Status::ok();
  }

  // Advances forward by `bytes_to_skip` bytes, validating `int64_t` seek bounds, preventing
  // seeks past EOF on regular files, and falling back to chunked draining on non-seekable streams.
  [[nodiscard]] foundation::Status skip(std::uint64_t bytes_to_skip) noexcept {
    if (file_ == nullptr || !file_->is_open() || buffer_.empty()) {
      return foundation::StatusCode::InvalidState;
    }
    if (bytes_to_skip == 0ULL) {
      return foundation::Status::ok();
    }
    const std::size_t avail = buffered_bytes();
    if (bytes_to_skip <= avail) {
      consume(static_cast<std::size_t>(bytes_to_skip));
      return foundation::Status::ok();
    }

    const std::uint64_t remaining_after_buf = bytes_to_skip - avail;
    static constexpr auto kMaxSignedSeek =
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    if (remaining_after_buf > kMaxSignedSeek) {
      return foundation::StatusCode::OutOfRange;
    }

    consume(avail);
    if (remaining_after_buf <= buffer_.size()) {
      return drain_forward_bytes(remaining_after_buf);
    }

    const auto current_pos = file_->tell();
    const auto attr = file_->attributes();
    if (current_pos.has_value() && attr.has_value() && attr.value().is_regular_file()) {
      const auto target_pos =
          foundation::checked_add<std::uint64_t>(current_pos.value(), remaining_after_buf);
      if (!target_pos.has_value() || target_pos.value() > attr.value().size_bytes) {
        return foundation::StatusCode::OutOfRange;
      }
      const auto seek_res = file_->seek(static_cast<std::int64_t>(remaining_after_buf),
                                        SeekOrigin::FromCurrent);
      if (!seek_res.has_value()) {
        return seek_res.error();
      }
      if (target_pos.value() == attr.value().size_bytes) {
        eof_reached_ = true;
      }
      total_consumed_ += remaining_after_buf;
      return foundation::Status::ok();
    }

    return drain_forward_bytes(remaining_after_buf);
  }

  // Discards unread bytes up to and including the next `'\n'` (or EOF), returning total discarded
  // bytes. Used both standalone and internally to recover cleanly from overlong lines.
  [[nodiscard]] foundation::Expected<std::uint64_t> discard_until_newline() noexcept {
    std::uint64_t discarded = 0ULL;
    for (;;) {
      const auto win_res = peek();
      if (!win_res.has_value()) {
        return foundation::unexpected(win_res.error());
      }
      const std::span<const std::uint8_t> win = win_res.value();
      if (win.empty()) {
        return discarded;
      }
      for (std::size_t idx = 0U; idx < win.size(); ++idx) {
        if (win[idx] == static_cast<std::uint8_t>('\n')) {
          consume(idx + 1U);
          discarded += idx + 1U;
          return discarded;
        }
      }
      const std::size_t step = win.size();
      consume(step);
      discarded += step;
    }
  }

  // Reads a single `\n` or `\r\n`-terminated line into `line_scratch`, stripping line endings
  // (including max-capacity `\r\n` lines split across buffer refills) and optionally validating
  // UTF-8 codepoints (Latin + Cyrillic safe).
  // Returns `kNullOpt` at clean EOF. On `StatusCode::BufferTooSmall`, drains the remainder of the
  // overlong line through `'\n'` so the cursor is never left stranded mid-line.
  [[nodiscard]] foundation::Expected<foundation::Optional<std::string_view>> read_line(
      std::span<char> line_scratch, bool verify_utf8 = true) noexcept {
    if (line_scratch.empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }

    std::size_t out_len = 0U;
    bool saw_any_bytes = false;
    bool pending_carriage_return = false;

    for (;;) {
      const auto win_res = peek();
      if (!win_res.has_value()) {
        return foundation::unexpected(win_res.error());
      }
      const std::span<const std::uint8_t> win = win_res.value();
      if (win.empty()) {
        if (!saw_any_bytes) {
          return foundation::Optional<std::string_view>{foundation::kNullOpt};
        }
        // Trailing '\r' at EOF is treated as line-ending padding and discarded.
        pending_carriage_return = false;
        break;
      }

      saw_any_bytes = true;

      if (pending_carriage_return) {
        pending_carriage_return = false;
        if (win[0] == static_cast<std::uint8_t>('\n')) {
          consume(1U);
          break;
        }
        if (out_len >= line_scratch.size()) {
          const auto drain = discard_until_newline();
          if (!drain.has_value()) {
            return foundation::unexpected(drain.error());
          }
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::BufferTooSmall});
        }
        line_scratch[out_len++] = '\r';
      }

      std::size_t newline_idx = win.size();
      for (std::size_t idx = 0U; idx < win.size(); ++idx) {
        if (win[idx] == static_cast<std::uint8_t>('\n')) {
          newline_idx = idx;
          break;
        }
      }

      if (newline_idx < win.size()) {
        std::size_t content_len = newline_idx;
        if (content_len > 0U && win[content_len - 1U] == static_cast<std::uint8_t>('\r')) {
          --content_len;
        }
        if (content_len > (line_scratch.size() - out_len)) {
          consume(newline_idx + 1U);
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::BufferTooSmall});
        }
        if (content_len > 0U) {
          std::memcpy(line_scratch.data() + out_len, win.data(), content_len);
          out_len += content_len;
        }
        consume(newline_idx + 1U);
        break;
      }

      std::size_t copy_count = win.size();
      if (copy_count > 0U && win[copy_count - 1U] == static_cast<std::uint8_t>('\r')) {
        pending_carriage_return = true;
        --copy_count;
      }

      if (copy_count > (line_scratch.size() - out_len)) {
        consume(win.size());
        const auto drain = discard_until_newline();
        if (!drain.has_value()) {
          return foundation::unexpected(drain.error());
        }
        return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
      }
      if (copy_count > 0U) {
        std::memcpy(line_scratch.data() + out_len, win.data(), copy_count);
        out_len += copy_count;
      }
      consume(win.size());
    }

    const std::string_view line_view{line_scratch.data(), out_len};
    if (verify_utf8 && !is_valid_utf8(line_view)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return foundation::Optional<std::string_view>{line_view};
  }

  // Convenience overload reading a line directly into a `foundation::StaticString<LineCapacity>`.
  // Returns `true` when a line was read (even if empty `""`), or `false` on clean EOF.
  template <std::size_t LineCapacity>
  [[nodiscard]] foundation::Expected<bool> read_line_into(
      foundation::StaticString<LineCapacity>& out_line, bool verify_utf8 = true) noexcept {
    out_line.clear();
    std::array<char, LineCapacity> temp{};
    const auto res = read_line(temp, verify_utf8);
    if (!res.has_value()) {
      return foundation::unexpected(res.error());
    }
    if (!res.value().has_value()) {
      return false;
    }
    if (!out_line.assign(res.value().value()) ||
        out_line.size() != res.value().value().size()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    return true;
  }

 private:
  [[nodiscard]] static constexpr bool is_valid_utf8(std::string_view text) noexcept {
    std::size_t pos = 0U;
    while (pos < text.size()) {
      const auto decoded = foundation::utf8::decode_one(text.substr(pos));
      if (!decoded.valid || decoded.byte_length == 0U) {
        return false;
      }
      pos += decoded.byte_length;
    }
    return true;
  }

  [[nodiscard]] foundation::Status drain_forward_bytes(std::uint64_t bytes_left) noexcept {
    std::uint64_t left = bytes_left;
    while (left > 0ULL) {
      const auto win = peek();
      if (!win.has_value()) {
        return win.error();
      }
      if (win.value().empty()) {
        return foundation::StatusCode::OutOfRange;
      }
      const std::size_t step =
          (left < win.value().size()) ? static_cast<std::size_t>(left) : win.value().size();
      consume(step);
      left -= step;
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status refill_window() noexcept {
    read_pos_ = 0U;
    filled_len_ = 0U;
    if (eof_reached_) {
      return foundation::Status::ok();
    }
    for (;;) {
      const auto res = file_->read(buffer_);
      if (!res.has_value()) {
        if (res.error().code() == foundation::StatusCode::Interrupted) {
          continue;
        }
        return res.error();
      }
      filled_len_ = res.value();
      if (filled_len_ == 0U) {
        eof_reached_ = true;
      }
      return foundation::Status::ok();
    }
  }

  const File* file_{nullptr};
  std::span<std::uint8_t> buffer_{};
  std::size_t read_pos_{0U};
  std::size_t filled_len_{0U};
  std::uint64_t total_consumed_{0ULL};
  bool eof_reached_{false};
};

// Owning stack/member buffered reader with inline fixed storage (zero heap allocation).
template <std::size_t BufferBytes = 1024U>
class InlineBufferedReader final : public BufferedReader {
  static_assert(BufferBytes >= 32U, "InlineBufferedReader BufferBytes must be >= 32");

 public:
  explicit InlineBufferedReader(const File& source_file) noexcept
      : BufferedReader(source_file, inline_storage_) {}

  InlineBufferedReader(const InlineBufferedReader&) = delete;
  InlineBufferedReader& operator=(const InlineBufferedReader&) = delete;

 private:
  alignas(8) std::array<std::uint8_t, BufferBytes> inline_storage_{};
};

}  // namespace gbx::api::storage
