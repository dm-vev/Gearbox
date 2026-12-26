/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   DigitalSignature.hpp
 *
 * Layer 2 cryptographic primitives, vault, TOTP, and keystore API header for digital signature.
 * Primary types: Ed25519PublicKey, Ed25519Signature, Ed25519KeyPair, X25519PublicKey.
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

#include "gbx/Api/Security/HashDigest.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::security {

// RFC 8032 Ed25519 32-byte compressed Edwards-curve public verification key.
struct Ed25519PublicKey {
  static constexpr std::size_t kByteLength = 32U;
  static constexpr std::size_t kHexLength = 64U;

  std::array<std::uint8_t, kByteLength> bytes{};

  [[nodiscard]] static constexpr foundation::Status try_parse_hex(
      std::string_view hex_text, Ed25519PublicKey& out_key) noexcept {
    return detail::parse_hex_exact<kByteLength>(hex_text, out_key.bytes);
  }

  [[nodiscard]] static foundation::Expected<Ed25519PublicKey> parse_hex(
      std::string_view hex_text) noexcept {
    Ed25519PublicKey out{};
    const foundation::Status st = try_parse_hex(hex_text, out);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return out;
  }

  [[nodiscard]] constexpr std::span<const std::uint8_t, kByteLength> span() const noexcept {
    return std::span<const std::uint8_t, kByteLength>{bytes};
  }

  [[nodiscard]] foundation::StaticString<kHexLength> to_hex_lower() const noexcept {
    foundation::StaticString<kHexLength> out{};
    detail::encode_hex_bytes<kByteLength>(bytes, false, out);
    return out;
  }

  [[nodiscard]] constexpr bool is_zero() const noexcept {
    for (const std::uint8_t b : bytes) {
      if (b != 0U) {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] constexpr auto operator<=>(const Ed25519PublicKey&) const noexcept = default;
};

// RFC 8032 Ed25519 64-byte (`R || S`) deterministic Schnorr signature.
struct Ed25519Signature {
  static constexpr std::size_t kByteLength = 64U;
  static constexpr std::size_t kHexLength = 128U;

  std::array<std::uint8_t, kByteLength> bytes{};

  [[nodiscard]] static foundation::Expected<Ed25519Signature> parse_hex(
      std::string_view hex_text) noexcept {
    Ed25519Signature sig{};
    const foundation::Status st = detail::parse_hex_exact<kByteLength>(hex_text, sig.bytes);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return sig;
  }

  [[nodiscard]] constexpr std::span<const std::uint8_t, kByteLength> span() const noexcept {
    return std::span<const std::uint8_t, kByteLength>{bytes};
  }

  [[nodiscard]] foundation::StaticString<kHexLength> to_hex_lower() const noexcept {
    foundation::StaticString<kHexLength> out{};
    detail::encode_hex_bytes<kByteLength>(bytes, false, out);
    return out;
  }

  [[nodiscard]] bool constant_time_equals(const Ed25519Signature& other) const noexcept {
    return ::gbx::api::security::constant_time_equals(bytes, other.bytes);
  }
};

// Move-only Ed25519 signing keypair holding its 32-byte private seed inside `SecureKey256`.
struct Ed25519KeyPair {
  Ed25519PublicKey public_key{};
  SecureKey256 private_seed{};
};

// RFC 7748 Curve25519 32-byte Montgomery u-coordinate public key for X25519 ECDH key agreement
// (used across LoRa MeshCore/Meshtastic PKC direct messages, SSH kex, and companion bridge links).
struct X25519PublicKey {
  static constexpr std::size_t kByteLength = 32U;
  static constexpr std::size_t kHexLength = 64U;

  std::array<std::uint8_t, kByteLength> bytes{};

  [[nodiscard]] static foundation::Expected<X25519PublicKey> parse_hex(
      std::string_view hex_text) noexcept {
    X25519PublicKey pub{};
    const foundation::Status st = detail::parse_hex_exact<kByteLength>(hex_text, pub.bytes);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return pub;
  }

  [[nodiscard]] constexpr std::span<const std::uint8_t, kByteLength> span() const noexcept {
    return std::span<const std::uint8_t, kByteLength>{bytes};
  }

  [[nodiscard]] foundation::StaticString<kHexLength> to_hex_lower() const noexcept {
    foundation::StaticString<kHexLength> out{};
    detail::encode_hex_bytes<kByteLength>(bytes, false, out);
    return out;
  }

  [[nodiscard]] constexpr bool is_zero() const noexcept {
    for (const std::uint8_t b : bytes) {
      if (b != 0U) {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] constexpr auto operator<=>(const X25519PublicKey&) const noexcept = default;
};

struct X25519KeyPair {
  X25519PublicKey public_key{};
  SecureKey256 private_scalar{};
};

// RFC 8032 Ed25519 signing and strict cofactor-checked signature verification operations.
// Used for `.gbx` / `.gbdl` package verification, OTA manifest authentication, SSH Ed25519 keys,
// and MeshCore node identity signatures.
class Ed25519 {
 public:
  static constexpr std::size_t kSeedBytes = 32U;
  static constexpr std::size_t kPublicKeyBytes = Ed25519PublicKey::kByteLength;
  static constexpr std::size_t kSignatureBytes = Ed25519Signature::kByteLength;

  Ed25519() = delete;

  [[nodiscard]] static foundation::Expected<Ed25519KeyPair> generate_keypair() noexcept;

  [[nodiscard]] static foundation::Expected<Ed25519PublicKey> derive_public_key_from_seed(
      std::span<const std::uint8_t> private_seed) noexcept;

  [[nodiscard]] static foundation::Expected<Ed25519Signature> sign(
      std::span<const std::uint8_t> private_seed,
      std::span<const std::uint8_t> message) noexcept;

  // Rejects non-canonical `S >= L` and small-order points, returning
  // `StatusCode::SignatureVerificationFailed` on any tampering.
  [[nodiscard]] static foundation::Status verify(
      const Ed25519PublicKey& public_key,
      std::span<const std::uint8_t> message,
      const Ed25519Signature& signature) noexcept;
};

// RFC 7748 X25519 Elliptic-Curve Diffie-Hellman key agreement.
// Automatically clamps scalars and rejects low-order peer public keys whose shared output reduces
// to the all-zero point (`StatusCode::CryptographicError`).
class X25519 {
 public:
  static constexpr std::size_t kScalarBytes = 32U;
  static constexpr std::size_t kSharedSecretBytes = 32U;

  X25519() = delete;

  [[nodiscard]] static foundation::Expected<X25519KeyPair> generate_keypair() noexcept;

  [[nodiscard]] static foundation::Expected<X25519PublicKey> derive_public_key(
      std::span<const std::uint8_t> private_scalar) noexcept;

  [[nodiscard]] static foundation::Expected<SecureKey256> diffie_hellman(
      std::span<const std::uint8_t> local_private_scalar,
      const X25519PublicKey& peer_public_key) noexcept;
};

}  // namespace gbx::api::security
