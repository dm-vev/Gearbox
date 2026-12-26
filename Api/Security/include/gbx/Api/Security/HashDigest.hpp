/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   HashDigest.hpp
 *
 * Layer 2 cryptographic primitives, vault, TOTP, and keystore API header for hash digest.
 * Primary types: Sha256DigestValue, Sha512DigestValue, Sha256, Sha512.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/ScatterBuffer.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Uuid.hpp"

namespace gbx::api::security {

namespace detail {

[[nodiscard]] constexpr int decode_hex_nibble(char ch) noexcept {
  if (ch >= '0' && ch <= '9') {
    return ch - '0';
  }
  if (ch >= 'a' && ch <= 'f') {
    return 10 + (ch - 'a');
  }
  if (ch >= 'A' && ch <= 'F') {
    return 10 + (ch - 'A');
  }
  return -1;
}

template <std::size_t ByteCount>
inline void encode_hex_bytes(const std::array<std::uint8_t, ByteCount>& bytes, bool uppercase,
                             foundation::StaticString<ByteCount * 2U>& out_hex) noexcept {
  static constexpr char kLower[] = "0123456789abcdef";
  static constexpr char kUpper[] = "0123456789ABCDEF";
  const char* alphabet = uppercase ? kUpper : kLower;
  out_hex.clear();
  for (std::size_t idx = 0U; idx < ByteCount; ++idx) {
    const std::uint8_t val = bytes[idx];
    (void)out_hex.append_char(alphabet[(val >> 4U) & 0x0FU]);
    (void)out_hex.append_char(alphabet[val & 0x0FU]);
  }
}

template <std::size_t ByteCount>
[[nodiscard]] constexpr foundation::Status parse_hex_exact(
    std::string_view hex_text, std::array<std::uint8_t, ByteCount>& out_bytes) noexcept {
  if (hex_text.size() != (ByteCount * 2U)) {
    return foundation::StatusCode::InvalidArgument;
  }
  for (std::size_t idx = 0U; idx < ByteCount; ++idx) {
    const int hi = decode_hex_nibble(hex_text[idx * 2U]);
    const int lo = decode_hex_nibble(hex_text[(idx * 2U) + 1U]);
    if (hi < 0 || lo < 0) {
      return foundation::StatusCode::InvalidArgument;
    }
    out_bytes[idx] = static_cast<std::uint8_t>((static_cast<unsigned>(hi) << 4U) |
                                               static_cast<unsigned>(lo));
  }
  return foundation::Status::ok();
}

}  // namespace detail

// Fixed 256-bit (32-byte) cryptographic digest value with hex codecs and constant-time equality.
struct Sha256DigestValue {
  static constexpr std::size_t kByteLength = 32U;
  static constexpr std::size_t kHexLength = 64U;

  std::array<std::uint8_t, kByteLength> bytes{};

  [[nodiscard]] static constexpr Sha256DigestValue from_foundation(
      const foundation::Sha256Digest& digest) noexcept {
    return Sha256DigestValue{digest.bytes};
  }

  [[nodiscard]] constexpr foundation::Sha256Digest to_foundation() const noexcept {
    return foundation::Sha256Digest{bytes};
  }

  [[nodiscard]] static constexpr foundation::Status try_parse_hex(
      std::string_view hex_text, Sha256DigestValue& out_digest) noexcept {
    return detail::parse_hex_exact<kByteLength>(hex_text, out_digest.bytes);
  }

  [[nodiscard]] static foundation::Expected<Sha256DigestValue> parse_hex(
      std::string_view hex_text) noexcept {
    Sha256DigestValue parsed{};
    const foundation::Status st = try_parse_hex(hex_text, parsed);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return parsed;
  }

  [[nodiscard]] constexpr std::span<const std::uint8_t, kByteLength> span() const noexcept {
    return std::span<const std::uint8_t, kByteLength>{bytes};
  }

  [[nodiscard]] foundation::StaticString<kHexLength> to_hex_lower() const noexcept {
    foundation::StaticString<kHexLength> formatted{};
    detail::encode_hex_bytes<kByteLength>(bytes, false, formatted);
    return formatted;
  }

  [[nodiscard]] foundation::StaticString<kHexLength> to_hex_upper() const noexcept {
    foundation::StaticString<kHexLength> formatted{};
    detail::encode_hex_bytes<kByteLength>(bytes, true, formatted);
    return formatted;
  }

  [[nodiscard]] bool constant_time_equals(const Sha256DigestValue& other) const noexcept {
    return ::gbx::api::security::constant_time_equals(bytes, other.bytes);
  }

  [[nodiscard]] constexpr bool is_zero() const noexcept {
    for (const std::uint8_t b : bytes) {
      if (b != 0U) {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] constexpr auto operator<=>(const Sha256DigestValue&) const noexcept = default;
};

// Fixed 512-bit (64-byte) cryptographic digest value with hex codecs and constant-time equality.
struct Sha512DigestValue {
  static constexpr std::size_t kByteLength = 64U;
  static constexpr std::size_t kHexLength = 128U;

  std::array<std::uint8_t, kByteLength> bytes{};

  [[nodiscard]] static constexpr foundation::Status try_parse_hex(
      std::string_view hex_text, Sha512DigestValue& out_digest) noexcept {
    return detail::parse_hex_exact<kByteLength>(hex_text, out_digest.bytes);
  }

  [[nodiscard]] static foundation::Expected<Sha512DigestValue> parse_hex(
      std::string_view hex_text) noexcept {
    Sha512DigestValue parsed{};
    const foundation::Status st = try_parse_hex(hex_text, parsed);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return parsed;
  }

  [[nodiscard]] constexpr std::span<const std::uint8_t, kByteLength> span() const noexcept {
    return std::span<const std::uint8_t, kByteLength>{bytes};
  }

  [[nodiscard]] foundation::StaticString<kHexLength> to_hex_lower() const noexcept {
    foundation::StaticString<kHexLength> formatted{};
    detail::encode_hex_bytes<kByteLength>(bytes, false, formatted);
    return formatted;
  }

  [[nodiscard]] foundation::StaticString<kHexLength> to_hex_upper() const noexcept {
    foundation::StaticString<kHexLength> formatted{};
    detail::encode_hex_bytes<kByteLength>(bytes, true, formatted);
    return formatted;
  }

  [[nodiscard]] bool constant_time_equals(const Sha512DigestValue& other) const noexcept {
    return ::gbx::api::security::constant_time_equals(bytes, other.bytes);
  }

  [[nodiscard]] constexpr bool is_zero() const noexcept {
    for (const std::uint8_t b : bytes) {
      if (b != 0U) {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] constexpr auto operator<=>(const Sha512DigestValue&) const noexcept = default;
};

// Streaming and one-shot FIPS 180-4 SHA-256 digest builder (hardware-accelerated on ESP32-S3 when
// threshold permits; zeroizes internal block state on destruction).
class Sha256 {
 public:
  static constexpr std::size_t kBlockBytes = 64U;
  static constexpr std::size_t kDigestBytes = 32U;

  Sha256() noexcept { reset(); }
  Sha256(const Sha256&) = delete;
  Sha256& operator=(const Sha256&) = delete;

  Sha256(Sha256&& other) noexcept
      : state_words_(other.state_words_),
        block_buffer_(other.block_buffer_),
        total_bytes_(other.total_bytes_),
        buffered_bytes_(other.buffered_bytes_),
        finalized_(other.finalized_) {
    other.zeroize_internal();
  }

  Sha256& operator=(Sha256&& other) noexcept {
    if (this != &other) {
      zeroize_internal();
      state_words_ = other.state_words_;
      block_buffer_ = other.block_buffer_;
      total_bytes_ = other.total_bytes_;
      buffered_bytes_ = other.buffered_bytes_;
      finalized_ = other.finalized_;
      other.zeroize_internal();
    }
    return *this;
  }

  ~Sha256() noexcept { zeroize_internal(); }

  void reset() noexcept;

  [[nodiscard]] foundation::Status update(std::span<const std::uint8_t> chunk) noexcept;

  [[nodiscard]] foundation::Status update_text(std::string_view text) noexcept {
    const auto raw_span = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
    return update(raw_span);
  }

  [[nodiscard]] foundation::Expected<Sha256DigestValue> finalize() noexcept;

  [[nodiscard]] static foundation::Expected<Sha256DigestValue> compute(
      std::span<const std::uint8_t> message) noexcept {
    Sha256 hasher{};
    const foundation::Status st = hasher.update(message);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return hasher.finalize();
  }

  [[nodiscard]] static foundation::Expected<Sha256DigestValue> compute_text(
      std::string_view text) noexcept {
    const auto raw_span = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
    return compute(raw_span);
  }

  [[nodiscard]] static foundation::Expected<Sha256DigestValue> compute_vectored(
      std::span<const foundation::ConstScatterBuffer> segments) noexcept {
    Sha256 hasher{};
    for (const auto& seg : segments) {
      if (seg.length > 0U && seg.data == nullptr) {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::InvalidArgument});
      }
      if (seg.length > 0U) {
        const foundation::Status st =
            hasher.update(std::span<const std::uint8_t>{seg.data, seg.length});
        if (!st.is_ok()) {
          return foundation::unexpected(st);
        }
      }
    }
    return hasher.finalize();
  }

 private:
  void zeroize_internal() noexcept {
    secure_zero_memory(state_words_.data(), sizeof(state_words_));
    secure_zero_memory(block_buffer_.data(), sizeof(block_buffer_));
    total_bytes_ = 0ULL;
    buffered_bytes_ = 0U;
    finalized_ = true;
  }

  std::array<std::uint32_t, 8U> state_words_{};
  std::array<std::uint8_t, kBlockBytes> block_buffer_{};
  std::uint64_t total_bytes_{0ULL};
  std::uint8_t buffered_bytes_{0U};
  bool finalized_{false};
};

// Streaming and one-shot FIPS 180-4 SHA-512 digest builder (required by Ed25519 and RFC 6238 TOTP).
class Sha512 {
 public:
  static constexpr std::size_t kBlockBytes = 128U;
  static constexpr std::size_t kDigestBytes = 64U;

  Sha512() noexcept { reset(); }
  Sha512(const Sha512&) = delete;
  Sha512& operator=(const Sha512&) = delete;

  Sha512(Sha512&& other) noexcept
      : state_words_(other.state_words_),
        block_buffer_(other.block_buffer_),
        total_bytes_low_(other.total_bytes_low_),
        total_bytes_high_(other.total_bytes_high_),
        buffered_bytes_(other.buffered_bytes_),
        finalized_(other.finalized_) {
    other.zeroize_internal();
  }

  Sha512& operator=(Sha512&& other) noexcept {
    if (this != &other) {
      zeroize_internal();
      state_words_ = other.state_words_;
      block_buffer_ = other.block_buffer_;
      total_bytes_low_ = other.total_bytes_low_;
      total_bytes_high_ = other.total_bytes_high_;
      buffered_bytes_ = other.buffered_bytes_;
      finalized_ = other.finalized_;
      other.zeroize_internal();
    }
    return *this;
  }

  ~Sha512() noexcept { zeroize_internal(); }

  void reset() noexcept;

  [[nodiscard]] foundation::Status update(std::span<const std::uint8_t> chunk) noexcept;

  [[nodiscard]] foundation::Status update_text(std::string_view text) noexcept {
    const auto raw_span = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
    return update(raw_span);
  }

  [[nodiscard]] foundation::Expected<Sha512DigestValue> finalize() noexcept;

  [[nodiscard]] static foundation::Expected<Sha512DigestValue> compute(
      std::span<const std::uint8_t> message) noexcept {
    Sha512 hasher{};
    const foundation::Status st = hasher.update(message);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return hasher.finalize();
  }

  [[nodiscard]] static foundation::Expected<Sha512DigestValue> compute_text(
      std::string_view text) noexcept {
    const auto raw_span = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
    return compute(raw_span);
  }

 private:
  void zeroize_internal() noexcept {
    secure_zero_memory(state_words_.data(), sizeof(state_words_));
    secure_zero_memory(block_buffer_.data(), sizeof(block_buffer_));
    total_bytes_low_ = 0ULL;
    total_bytes_high_ = 0ULL;
    buffered_bytes_ = 0U;
    finalized_ = true;
  }

  std::array<std::uint64_t, 8U> state_words_{};
  std::array<std::uint8_t, kBlockBytes> block_buffer_{};
  std::uint64_t total_bytes_low_{0ULL};
  std::uint64_t total_bytes_high_{0ULL};
  std::uint8_t buffered_bytes_{0U};
  bool finalized_{false};
};

static_assert([]() constexpr {
  Sha256DigestValue parsed{};
  return Sha256DigestValue::try_parse_hex(
             "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", parsed)
             .is_ok() &&
         parsed.bytes[0] == 0xE3U && parsed.bytes[31] == 0x55U;
}());
static_assert([]() constexpr {
  Sha256DigestValue parsed{};
  return !Sha256DigestValue::try_parse_hex("not-hex", parsed).is_ok();
}());

}  // namespace gbx::api::security
