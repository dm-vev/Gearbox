/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   SecureBuffer.hpp
 *
 * Layer 2 cryptographic primitives, vault, TOTP, and keystore API header for secure buffer.
 * Primary types: ScopedMemoryZeroizer, SecureBuffer.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::security {

// Guaranteed dead-store-resistant memory zeroization using volatile byte writes followed by
// compiler signal/memory barriers so neither LTO nor dead-store elimination can elide cleanup.
inline void secure_zero_memory(void* target_ptr, std::size_t byte_count) noexcept {
  if (target_ptr == nullptr || byte_count == 0U) {
    return;
  }
  volatile auto* volatile_bytes = static_cast<volatile std::uint8_t*>(target_ptr);
  for (std::size_t idx = 0U; idx < byte_count; ++idx) {
    volatile_bytes[idx] = 0U;
  }
  std::atomic_signal_fence(std::memory_order_seq_cst);
}

inline void secure_zero_bytes(std::span<std::uint8_t> target_bytes) noexcept {
  secure_zero_memory(target_bytes.data(), target_bytes.size());
}

// Constant-time byte-sequence comparison immune to early-exit and secret-length timing side
// channels. Iterates unconditionally over `lhs.size()` (`0 .. lhs.size() - 1`) using branchless
// clamped-index selection when `idx >= rhs.size()`, so execution time depends solely on
// `lhs.size()` and never leaks `min(lhs.size(), rhs.size())` for attacker-sized `rhs`.
// Returns true if and only if `lhs.size() == rhs.size()` and every byte matches.
[[nodiscard]] inline bool constant_time_equals(std::span<const std::uint8_t> lhs,
                                               std::span<const std::uint8_t> rhs) noexcept {
  const std::size_t lhs_len = lhs.size();
  const std::size_t rhs_len = rhs.size();
  volatile std::size_t diff_acc = lhs_len ^ rhs_len;

  const std::uint8_t dummy_byte = 0U;
  const std::uint8_t* const rhs_ptr = (rhs_len > 0U) ? rhs.data() : &dummy_byte;
  volatile std::uint8_t byte_diff = 0U;

  for (std::size_t idx = 0U; idx < lhs_len; ++idx) {
    const std::size_t in_range = static_cast<std::size_t>(idx < rhs_len);
    const std::size_t index_mask = 0U - in_range;
    const std::uint8_t rhs_val = static_cast<std::uint8_t>(
        rhs_ptr[idx & index_mask] & static_cast<std::uint8_t>(index_mask));
    byte_diff = static_cast<std::uint8_t>(byte_diff | (lhs[idx] ^ rhs_val));
  }
  std::atomic_signal_fence(std::memory_order_seq_cst);
  diff_acc = diff_acc | static_cast<std::size_t>(byte_diff);
  return diff_acc == 0U;
}

[[nodiscard]] inline bool constant_time_equals_text(std::string_view lhs,
                                                    std::string_view rhs) noexcept {
  const auto lhs_span =
      std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(lhs.data()), lhs.size()};
  const auto rhs_span =
      std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(rhs.data()), rhs.size()};
  return constant_time_equals(lhs_span, rhs_span);
}

// RAII scope guard guaranteeing zeroization of an external stack or scratch buffer on scope exit.
class ScopedMemoryZeroizer {
 public:
  explicit ScopedMemoryZeroizer(std::span<std::uint8_t> watched_region) noexcept
      : region_(watched_region) {}

  ScopedMemoryZeroizer(const ScopedMemoryZeroizer&) = delete;
  ScopedMemoryZeroizer& operator=(const ScopedMemoryZeroizer&) = delete;

  ScopedMemoryZeroizer(ScopedMemoryZeroizer&& other) noexcept
      : region_(std::exchange(other.region_, std::span<std::uint8_t>{})) {}

  ScopedMemoryZeroizer& operator=(ScopedMemoryZeroizer&& other) noexcept {
    if (this != &other) {
      secure_zero_bytes(region_);
      region_ = std::exchange(other.region_, std::span<std::uint8_t>{});
    }
    return *this;
  }

  ~ScopedMemoryZeroizer() noexcept { secure_zero_bytes(region_); }

 private:
  std::span<std::uint8_t> region_{};
};

// Move-only RAII fixed-capacity sensitive byte container (`SecureBuffer<Capacity>`).
// Prohibits implicit copying so secret keys, passphrases, TOTP seeds, and decrypted Vault secrets
// never proliferate across stack frames, and unconditionally scrubs both active and slack bytes on
// destruction, reset, or move-out.
template <std::size_t Capacity>
class SecureBuffer {
  static_assert(Capacity > 0U, "SecureBuffer Capacity must be greater than zero");

 public:
  static constexpr std::size_t kCapacityBytes = Capacity;

  SecureBuffer() noexcept = default;

  SecureBuffer(const SecureBuffer&) = delete;
  SecureBuffer& operator=(const SecureBuffer&) = delete;

  SecureBuffer(SecureBuffer&& other) noexcept : length_(other.length_) {
    if (length_ > 0U) {
      std::memcpy(storage_.data(), other.storage_.data(), length_);
    }
    other.zeroize();
  }

  SecureBuffer& operator=(SecureBuffer&& other) noexcept {
    if (this != &other) {
      zeroize();
      length_ = other.length_;
      if (length_ > 0U) {
        std::memcpy(storage_.data(), other.storage_.data(), length_);
      }
      other.zeroize();
    }
    return *this;
  }

  ~SecureBuffer() noexcept { zeroize(); }

  [[nodiscard]] static foundation::Expected<SecureBuffer> from_bytes(
      std::span<const std::uint8_t> source_bytes) noexcept {
    SecureBuffer out{};
    const foundation::Status st = out.assign(source_bytes);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return out;
  }

  [[nodiscard]] static foundation::Expected<SecureBuffer> from_text(
      std::string_view secret_utf8) noexcept {
    SecureBuffer out{};
    const foundation::Status st = out.assign_text(secret_utf8);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return out;
  }

  void zeroize() noexcept {
    secure_zero_memory(storage_.data(), Capacity);
    length_ = 0U;
  }

  void clear() noexcept { zeroize(); }

  [[nodiscard]] foundation::Status assign(std::span<const std::uint8_t> source_bytes) noexcept {
    zeroize();
    if (source_bytes.size() > Capacity) {
      return foundation::StatusCode::BufferTooSmall;
    }
    if (!source_bytes.empty()) {
      std::memcpy(storage_.data(), source_bytes.data(), source_bytes.size());
      length_ = source_bytes.size();
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status assign_text(std::string_view secret_utf8) noexcept {
    const auto raw_span = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(secret_utf8.data()), secret_utf8.size()};
    return assign(raw_span);
  }

  [[nodiscard]] foundation::Status append(std::span<const std::uint8_t> extra_bytes) noexcept {
    if (extra_bytes.size() > (Capacity - length_)) {
      return foundation::StatusCode::BufferTooSmall;
    }
    if (!extra_bytes.empty()) {
      std::memcpy(storage_.data() + length_, extra_bytes.data(), extra_bytes.size());
      length_ += extra_bytes.size();
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status append_byte(std::uint8_t single_byte) noexcept {
    if (length_ >= Capacity) {
      return foundation::StatusCode::BufferTooSmall;
    }
    storage_[length_++] = single_byte;
    return foundation::Status::ok();
  }

  // Resizes active region to `new_size` (zeroing any newly exposed or truncated bytes).
  [[nodiscard]] foundation::Status resize_zeroed(std::size_t new_size) noexcept {
    if (new_size > Capacity) {
      return foundation::StatusCode::BufferTooSmall;
    }
    if (new_size < length_) {
      secure_zero_memory(storage_.data() + new_size, length_ - new_size);
    } else if (new_size > length_) {
      secure_zero_memory(storage_.data() + length_, new_size - length_);
    }
    length_ = new_size;
    return foundation::Status::ok();
  }

  // Commits `written_bytes` populated through `writable_capacity_span()`, scrubbing any unused
  // trailing capacity `[written_bytes .. Capacity)` without touching `[0 .. written_bytes)`.
  [[nodiscard]] foundation::Status commit_written_length(std::size_t written_bytes) noexcept {
    if (written_bytes > Capacity) {
      zeroize();
      return foundation::StatusCode::BufferTooSmall;
    }
    if (written_bytes < Capacity) {
      secure_zero_memory(storage_.data() + written_bytes, Capacity - written_bytes);
    }
    length_ = written_bytes;
    return foundation::Status::ok();
  }

  // Explicit duplication when a second independent lifetime is intentionally required.
  [[nodiscard]] SecureBuffer clone() const noexcept {
    SecureBuffer duplicated{};
    if (length_ > 0U) {
      std::memcpy(duplicated.storage_.data(), storage_.data(), length_);
      duplicated.length_ = length_;
    }
    return duplicated;
  }

  [[nodiscard]] std::size_t size() const noexcept { return length_; }
  [[nodiscard]] static constexpr std::size_t capacity() noexcept { return Capacity; }
  [[nodiscard]] bool empty() const noexcept { return length_ == 0U; }

  [[nodiscard]] const std::uint8_t* data() const noexcept { return storage_.data(); }
  [[nodiscard]] std::uint8_t* writable_data() noexcept { return storage_.data(); }

  [[nodiscard]] std::span<const std::uint8_t> bytes() const noexcept {
    return std::span<const std::uint8_t>{storage_.data(), length_};
  }

  [[nodiscard]] std::span<std::uint8_t> writable_bytes() noexcept {
    return std::span<std::uint8_t>{storage_.data(), length_};
  }

  [[nodiscard]] std::span<std::uint8_t> writable_capacity_span() noexcept {
    return std::span<std::uint8_t>{storage_.data(), Capacity};
  }

  [[nodiscard]] std::string_view as_string_view() const noexcept {
    return std::string_view{reinterpret_cast<const char*>(storage_.data()), length_};
  }

  [[nodiscard]] bool is_all_zero() const noexcept {
    volatile std::uint8_t acc = 0U;
    for (std::size_t idx = 0U; idx < length_; ++idx) {
      acc = static_cast<std::uint8_t>(acc | storage_[idx]);
    }
    std::atomic_signal_fence(std::memory_order_seq_cst);
    return acc == 0U;
  }

  [[nodiscard]] bool constant_time_equals(std::span<const std::uint8_t> candidate) const noexcept {
    return ::gbx::api::security::constant_time_equals(bytes(), candidate);
  }

  template <std::size_t OtherCapacity>
  [[nodiscard]] bool constant_time_equals(
      const SecureBuffer<OtherCapacity>& candidate) const noexcept {
    return ::gbx::api::security::constant_time_equals(bytes(), candidate.bytes());
  }

 private:
  alignas(8) std::array<std::uint8_t, Capacity> storage_{};
  std::size_t length_{0U};
};

using SecureKey128 = SecureBuffer<16U>;
using SecureKey256 = SecureBuffer<32U>;
using SecureKey512 = SecureBuffer<64U>;
using SecureSecret256 = SecureBuffer<256U>;
using SecureSecret1024 = SecureBuffer<1024U>;
using SecureSecret4096 = SecureBuffer<4096U>;

}  // namespace gbx::api::security
