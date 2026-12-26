/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiStorage
 * File:   BufferedWriter.hpp
 *
 * Layer 2 VFS file, directory, path, locking, and key-value storage API header for buffered writer.
 * Primary types: BufferedWriter, InlineBufferedWriter.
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
#include <span>
#include <string_view>

#include "gbx/Api/Storage/File.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::storage {

// Deterministic zero-heap buffered stream writer coalescing fine-grained writes into SD/Flash
// block-friendly batches with explicit `flush()` and RAII error-checked `commit()`.
class BufferedWriter {
 public:
  BufferedWriter(const File& target_file, std::span<std::uint8_t> caller_buffer) noexcept
      : file_(&target_file), buffer_(caller_buffer) {}

  BufferedWriter(const BufferedWriter&) = delete;
  BufferedWriter& operator=(const BufferedWriter&) = delete;

  // Best-effort flush on destruction unless `discard_unflushed()` was called; production callers
  // should always check `flush()` or `commit()` explicitly to handle SD full / media-pull errors!
  ~BufferedWriter() noexcept {
    if (!aborted_ && pending_bytes_ > 0U && sticky_error_.is_ok()) {
      (void)flush();
    }
  }

  [[nodiscard]] constexpr std::size_t pending_bytes() const noexcept { return pending_bytes_; }
  [[nodiscard]] constexpr std::size_t buffer_capacity() const noexcept { return buffer_.size(); }
  [[nodiscard]] constexpr std::size_t available_space() const noexcept {
    return (pending_bytes_ <= buffer_.size()) ? (buffer_.size() - pending_bytes_) : 0U;
  }
  [[nodiscard]] constexpr std::uint64_t total_bytes_flushed() const noexcept {
    return total_flushed_;
  }
  [[nodiscard]] constexpr foundation::Status last_error() const noexcept { return sticky_error_; }
  [[nodiscard]] constexpr bool is_ok() const noexcept { return sticky_error_.is_ok(); }

  [[nodiscard]] foundation::Status write(std::span<const std::uint8_t> data) noexcept {
    if (file_ == nullptr || !file_->is_open() || buffer_.empty() || aborted_) {
      return foundation::StatusCode::InvalidState;
    }
    if (!sticky_error_.is_ok()) {
      return sticky_error_;
    }
    if (data.empty()) {
      return foundation::Status::ok();
    }

    if (data.size() <= available_space()) {
      std::memcpy(buffer_.data() + pending_bytes_, data.data(), data.size());
      pending_bytes_ += data.size();
      committed_ = false;
      return foundation::Status::ok();
    }

    const std::size_t space = available_space();
    if (space > 0U) {
      std::memcpy(buffer_.data() + pending_bytes_, data.data(), space);
      pending_bytes_ += space;
      data = data.subspan(space);
    }

    const foundation::Status flush_st = flush();
    if (!flush_st.is_ok()) {
      return flush_st;
    }

    if (data.size() >= buffer_.size()) {
      const foundation::Status direct_st = file_->write_all(data);
      if (!direct_st.is_ok()) {
        sticky_error_ = direct_st;
        return direct_st;
      }
      total_flushed_ += data.size();
      committed_ = false;
      return foundation::Status::ok();
    }

    std::memcpy(buffer_.data(), data.data(), data.size());
    pending_bytes_ = data.size();
    committed_ = false;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status write_byte(std::uint8_t value) noexcept {
    return write(std::span<const std::uint8_t>{&value, 1U});
  }

  [[nodiscard]] foundation::Status write_text(std::string_view utf8_text) noexcept {
    const auto raw = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(utf8_text.data()), utf8_text.size()};
    return write(raw);
  }

  [[nodiscard]] foundation::Status write_line(std::string_view utf8_line) noexcept {
    const foundation::Status st = write_text(utf8_line);
    return st.is_ok() ? write_byte(static_cast<std::uint8_t>('\n')) : st;
  }

  [[nodiscard]] foundation::Status write_u16_le(std::uint16_t value) noexcept {
    std::uint8_t encoded[2]{};
    foundation::write_little_endian_u16(encoded, value);
    return write(encoded);
  }

  [[nodiscard]] foundation::Status write_u32_le(std::uint32_t value) noexcept {
    std::uint8_t encoded[4]{};
    foundation::write_little_endian_u32(encoded, value);
    return write(encoded);
  }

  [[nodiscard]] foundation::Status write_u64_le(std::uint64_t value) noexcept {
    std::uint8_t encoded[8]{};
    foundation::write_little_endian_u64(encoded, value);
    return write(encoded);
  }

  // Drains all buffered bytes into the underlying `File`.
  [[nodiscard]] foundation::Status flush() noexcept {
    if (file_ == nullptr || !file_->is_open() || aborted_) {
      return foundation::StatusCode::InvalidState;
    }
    if (!sticky_error_.is_ok()) {
      return sticky_error_;
    }
    if (pending_bytes_ == 0U) {
      return foundation::Status::ok();
    }

    const auto to_write = std::span<const std::uint8_t>{buffer_.data(), pending_bytes_};
    const foundation::Status st = file_->write_all(to_write);
    if (!st.is_ok()) {
      sticky_error_ = st;
      return st;
    }
    total_flushed_ += pending_bytes_;
    pending_bytes_ = 0U;
    return foundation::Status::ok();
  }

  // Flushes buffered bytes and optionally forces a `File::sync_data()` hardware barrier.
  [[nodiscard]] foundation::Status commit(bool sync_to_media = true) noexcept {
    const foundation::Status flush_st = flush();
    if (!flush_st.is_ok()) {
      return flush_st;
    }
    if (sync_to_media) {
      const foundation::Status sync_st = file_->sync_data();
      if (!sync_st.is_ok()) {
        sticky_error_ = sync_st;
        return sync_st;
      }
    }
    committed_ = true;
    return foundation::Status::ok();
  }

  [[nodiscard]] constexpr bool is_committed() const noexcept {
    return committed_ && pending_bytes_ == 0U && sticky_error_.is_ok();
  }

  // Cancels any unflushed bytes in memory so the destructor performs no further I/O.
  void discard_unflushed() noexcept {
    pending_bytes_ = 0U;
    aborted_ = true;
  }

 private:
  const File* file_{nullptr};
  std::span<std::uint8_t> buffer_{};
  std::size_t pending_bytes_{0U};
  std::uint64_t total_flushed_{0ULL};
  foundation::Status sticky_error_{foundation::Status::ok()};
  bool committed_{true};
  bool aborted_{false};
};

// Owning stack/member buffered writer with inline fixed storage (zero heap allocation).
template <std::size_t BufferBytes = 1024U>
class InlineBufferedWriter final : public BufferedWriter {
  static_assert(BufferBytes >= 32U, "InlineBufferedWriter BufferBytes must be >= 32");

 public:
  explicit InlineBufferedWriter(const File& target_file) noexcept
      : BufferedWriter(target_file, inline_storage_) {}

  InlineBufferedWriter(const InlineBufferedWriter&) = delete;
  InlineBufferedWriter& operator=(const InlineBufferedWriter&) = delete;

 private:
  alignas(8) std::array<std::uint8_t, BufferBytes> inline_storage_{};
};

}  // namespace gbx::api::storage
