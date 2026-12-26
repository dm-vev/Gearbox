/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   AeadCipher.hpp
 *
 * Layer 2 cryptographic primitives, vault, TOTP, and keystore API header for aead cipher.
 * Primary types: AeadAlgorithm, AeadNonce96, AeadTag128, Aes256Gcm.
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

#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/Security/SecureRandom.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::security {

enum class AeadAlgorithm : std::uint8_t {
  Aes256Gcm = 0,
  ChaCha20Poly1305 = 1,
};

// 96-bit (12-byte) Initialization Vector / Nonce shared by NIST AES-256-GCM and RFC 8439
// ChaCha20-Poly1305.
struct AeadNonce96 {
  static constexpr std::size_t kByteLength = 12U;
  std::array<std::uint8_t, kByteLength> bytes{};

  [[nodiscard]] static foundation::Expected<AeadNonce96> generate_random() noexcept {
    AeadNonce96 nonce{};
    const foundation::Status st = SecureRandom::fill_bytes(nonce.bytes);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return nonce;
  }

  [[nodiscard]] constexpr std::span<const std::uint8_t, kByteLength> span() const noexcept {
    return std::span<const std::uint8_t, kByteLength>{bytes};
  }

  [[nodiscard]] constexpr bool operator==(const AeadNonce96&) const noexcept = default;
};

// 128-bit (16-byte) AEAD authentication tag verified in constant time before releasing plaintext.
struct AeadTag128 {
  static constexpr std::size_t kByteLength = 16U;
  std::array<std::uint8_t, kByteLength> bytes{};

  [[nodiscard]] constexpr std::span<const std::uint8_t, kByteLength> span() const noexcept {
    return std::span<const std::uint8_t, kByteLength>{bytes};
  }

  [[nodiscard]] bool constant_time_equals(const AeadTag128& other) const noexcept {
    return ::gbx::api::security::constant_time_equals(bytes, other.bytes);
  }
};

// Hardware-accelerated AES-256-GCM authenticated encryption & decryption.
// SECURITY INVARIANT: `decrypt` and `decrypt_combined` unconditionally zeroize `out_plaintext`
// BEFORE returning whenever authentication tag verification or input validation fails!
class Aes256Gcm {
 public:
  static constexpr std::size_t kKeyBytes = 32U;
  static constexpr std::size_t kNonceBytes = AeadNonce96::kByteLength;
  static constexpr std::size_t kTagBytes = AeadTag128::kByteLength;

  Aes256Gcm() = delete;

  [[nodiscard]] static foundation::Status encrypt(
      std::span<const std::uint8_t> key_bytes,
      const AeadNonce96& nonce,
      std::span<const std::uint8_t> associated_data,
      std::span<const std::uint8_t> plaintext,
      std::span<std::uint8_t> out_ciphertext,
      AeadTag128& out_tag) noexcept {
    if (key_bytes.size() != kKeyBytes) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (out_ciphertext.size() < plaintext.size()) {
      return foundation::StatusCode::BufferTooSmall;
    }
    return encrypt_impl(key_bytes, nonce, associated_data, plaintext,
                        out_ciphertext.first(plaintext.size()), out_tag);
  }

  [[nodiscard]] static foundation::Status decrypt(
      std::span<const std::uint8_t> key_bytes,
      const AeadNonce96& nonce,
      std::span<const std::uint8_t> associated_data,
      std::span<const std::uint8_t> ciphertext,
      const AeadTag128& expected_tag,
      std::span<std::uint8_t> out_plaintext) noexcept {
    if (key_bytes.size() != kKeyBytes) {
      secure_zero_bytes(out_plaintext);
      return foundation::StatusCode::InvalidArgument;
    }
    if (out_plaintext.size() < ciphertext.size()) {
      secure_zero_bytes(out_plaintext);
      return foundation::StatusCode::BufferTooSmall;
    }
    const foundation::Status st =
        decrypt_impl(key_bytes, nonce, associated_data, ciphertext, expected_tag,
                     out_plaintext.first(ciphertext.size()));
    if (!st.is_ok()) {
      secure_zero_bytes(out_plaintext);
      return st;
    }
    return foundation::Status::ok();
  }

  // Seals `plaintext` into `out_ciphertext_with_tag` (`plaintext.size() + 16` bytes: `ct || tag`).
  [[nodiscard]] static foundation::Expected<std::size_t> encrypt_combined(
      std::span<const std::uint8_t> key_bytes,
      const AeadNonce96& nonce,
      std::span<const std::uint8_t> associated_data,
      std::span<const std::uint8_t> plaintext,
      std::span<std::uint8_t> out_ciphertext_with_tag) noexcept {
    if (out_ciphertext_with_tag.size() < (plaintext.size() + kTagBytes)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    AeadTag128 tag{};
    const foundation::Status st =
        encrypt(key_bytes, nonce, associated_data, plaintext,
                out_ciphertext_with_tag.first(plaintext.size()), tag);
    if (!st.is_ok()) {
      secure_zero_bytes(out_ciphertext_with_tag);
      return foundation::unexpected(st);
    }
    std::memcpy(out_ciphertext_with_tag.data() + plaintext.size(), tag.bytes.data(), kTagBytes);
    return plaintext.size() + kTagBytes;
  }

  // Opens `ciphertext_with_tag` (`ct || 16-byte tag`), immediately zeroizing `out_plaintext` on
  // any authentication tag mismatch.
  [[nodiscard]] static foundation::Expected<std::size_t> decrypt_combined(
      std::span<const std::uint8_t> key_bytes,
      const AeadNonce96& nonce,
      std::span<const std::uint8_t> associated_data,
      std::span<const std::uint8_t> ciphertext_with_tag,
      std::span<std::uint8_t> out_plaintext) noexcept {
    if (ciphertext_with_tag.size() < kTagBytes) {
      secure_zero_bytes(out_plaintext);
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::size_t ct_len = ciphertext_with_tag.size() - kTagBytes;
    if (out_plaintext.size() < ct_len) {
      secure_zero_bytes(out_plaintext);
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    AeadTag128 expected_tag{};
    std::memcpy(expected_tag.bytes.data(), ciphertext_with_tag.data() + ct_len, kTagBytes);
    const foundation::Status st =
        decrypt(key_bytes, nonce, associated_data, ciphertext_with_tag.first(ct_len),
                expected_tag, out_plaintext.first(ct_len));
    if (!st.is_ok()) {
      secure_zero_bytes(out_plaintext);
      return foundation::unexpected(st);
    }
    return ct_len;
  }

 private:
  [[nodiscard]] static foundation::Status encrypt_impl(
      std::span<const std::uint8_t> key_bytes, const AeadNonce96& nonce,
      std::span<const std::uint8_t> associated_data, std::span<const std::uint8_t> plaintext,
      std::span<std::uint8_t> out_ciphertext, AeadTag128& out_tag) noexcept;

  [[nodiscard]] static foundation::Status decrypt_impl(
      std::span<const std::uint8_t> key_bytes, const AeadNonce96& nonce,
      std::span<const std::uint8_t> associated_data, std::span<const std::uint8_t> ciphertext,
      const AeadTag128& expected_tag, std::span<std::uint8_t> out_plaintext) noexcept;
};

// RFC 8439 ChaCha20-Poly1305 constant-time software AEAD cipher (fast on dual-core Xtensa LX7
// without AES peripheral contention; also used by KeePass `.kdbx` v4 and Mesh / Wire protocols).
// SECURITY INVARIANT: `decrypt` and `decrypt_combined` unconditionally zeroize `out_plaintext`
// BEFORE returning whenever Poly1305 MAC verification fails!
class ChaCha20Poly1305 {
 public:
  static constexpr std::size_t kKeyBytes = 32U;
  static constexpr std::size_t kNonceBytes = AeadNonce96::kByteLength;
  static constexpr std::size_t kTagBytes = AeadTag128::kByteLength;

  ChaCha20Poly1305() = delete;

  [[nodiscard]] static foundation::Status encrypt(
      std::span<const std::uint8_t> key_bytes,
      const AeadNonce96& nonce,
      std::span<const std::uint8_t> associated_data,
      std::span<const std::uint8_t> plaintext,
      std::span<std::uint8_t> out_ciphertext,
      AeadTag128& out_tag) noexcept {
    if (key_bytes.size() != kKeyBytes) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (out_ciphertext.size() < plaintext.size()) {
      return foundation::StatusCode::BufferTooSmall;
    }
    return encrypt_impl(key_bytes, nonce, associated_data, plaintext,
                        out_ciphertext.first(plaintext.size()), out_tag);
  }

  [[nodiscard]] static foundation::Status decrypt(
      std::span<const std::uint8_t> key_bytes,
      const AeadNonce96& nonce,
      std::span<const std::uint8_t> associated_data,
      std::span<const std::uint8_t> ciphertext,
      const AeadTag128& expected_tag,
      std::span<std::uint8_t> out_plaintext) noexcept {
    if (key_bytes.size() != kKeyBytes) {
      secure_zero_bytes(out_plaintext);
      return foundation::StatusCode::InvalidArgument;
    }
    if (out_plaintext.size() < ciphertext.size()) {
      secure_zero_bytes(out_plaintext);
      return foundation::StatusCode::BufferTooSmall;
    }
    const foundation::Status st =
        decrypt_impl(key_bytes, nonce, associated_data, ciphertext, expected_tag,
                     out_plaintext.first(ciphertext.size()));
    if (!st.is_ok()) {
      secure_zero_bytes(out_plaintext);
      return st;
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<std::size_t> encrypt_combined(
      std::span<const std::uint8_t> key_bytes,
      const AeadNonce96& nonce,
      std::span<const std::uint8_t> associated_data,
      std::span<const std::uint8_t> plaintext,
      std::span<std::uint8_t> out_ciphertext_with_tag) noexcept {
    if (out_ciphertext_with_tag.size() < (plaintext.size() + kTagBytes)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    AeadTag128 tag{};
    const foundation::Status st =
        encrypt(key_bytes, nonce, associated_data, plaintext,
                out_ciphertext_with_tag.first(plaintext.size()), tag);
    if (!st.is_ok()) {
      secure_zero_bytes(out_ciphertext_with_tag);
      return foundation::unexpected(st);
    }
    std::memcpy(out_ciphertext_with_tag.data() + plaintext.size(), tag.bytes.data(), kTagBytes);
    return plaintext.size() + kTagBytes;
  }

  [[nodiscard]] static foundation::Expected<std::size_t> decrypt_combined(
      std::span<const std::uint8_t> key_bytes,
      const AeadNonce96& nonce,
      std::span<const std::uint8_t> associated_data,
      std::span<const std::uint8_t> ciphertext_with_tag,
      std::span<std::uint8_t> out_plaintext) noexcept {
    if (ciphertext_with_tag.size() < kTagBytes) {
      secure_zero_bytes(out_plaintext);
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::size_t ct_len = ciphertext_with_tag.size() - kTagBytes;
    if (out_plaintext.size() < ct_len) {
      secure_zero_bytes(out_plaintext);
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    AeadTag128 expected_tag{};
    std::memcpy(expected_tag.bytes.data(), ciphertext_with_tag.data() + ct_len, kTagBytes);
    const foundation::Status st =
        decrypt(key_bytes, nonce, associated_data, ciphertext_with_tag.first(ct_len),
                expected_tag, out_plaintext.first(ct_len));
    if (!st.is_ok()) {
      secure_zero_bytes(out_plaintext);
      return foundation::unexpected(st);
    }
    return ct_len;
  }

 private:
  [[nodiscard]] static foundation::Status encrypt_impl(
      std::span<const std::uint8_t> key_bytes, const AeadNonce96& nonce,
      std::span<const std::uint8_t> associated_data, std::span<const std::uint8_t> plaintext,
      std::span<std::uint8_t> out_ciphertext, AeadTag128& out_tag) noexcept;

  [[nodiscard]] static foundation::Status decrypt_impl(
      std::span<const std::uint8_t> key_bytes, const AeadNonce96& nonce,
      std::span<const std::uint8_t> associated_data, std::span<const std::uint8_t> ciphertext,
      const AeadTag128& expected_tag, std::span<std::uint8_t> out_plaintext) noexcept;
};

}  // namespace gbx::api::security
