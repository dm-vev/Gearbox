#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"

namespace gbx::hardware::abstract {

inline constexpr std::size_t kAes256KeySizeBytes = 32;
inline constexpr std::size_t kAesBlockSizeBytes = 16;
inline constexpr std::size_t kAesGcmStandardNonceBytes = 12;
inline constexpr std::size_t kAesGcmTagSizeBytes = 16;
inline constexpr std::size_t kSha256DigestSizeBytes = 32;
inline constexpr std::size_t kSha512DigestSizeBytes = 64;
inline constexpr std::size_t kEd25519SeedSizeBytes = 32;
inline constexpr std::size_t kEd25519PublicKeySizeBytes = 32;
inline constexpr std::size_t kEd25519PrivateKeySizeBytes = 64;
inline constexpr std::size_t kEd25519SignatureSizeBytes = 64;
inline constexpr std::size_t kX25519KeySizeBytes = 32;

enum class CryptoHashAlgorithm : std::uint8_t {
  Sha256 = 0,
  Sha512 = 1,
};

// Fixed-size zero-allocation streaming digest state (sufficient for SHA-256 and SHA-512 internal
// 128-byte block buffer + 8x64-bit chaining state + bit counters + hardware peripheral metadata).
struct alignas(8) CryptoStreamingHashState {
  CryptoHashAlgorithm algorithm{CryptoHashAlgorithm::Sha256};
  bool active{false};
  std::uint16_t reserved{0};
  std::uint32_t magic_guard{0};
  std::array<std::uint8_t, 248> opaque_context{};
};

struct HardwareCryptoCapabilities {
  bool hardware_aes256_accelerated{false};
  bool hardware_sha256_accelerated{false};
  bool hardware_sha512_accelerated{false};
  bool hardware_efuse_hmac_key_slots{false};
  bool hardware_bignum_accelerated{false};
  bool physical_trng_entropy_healthy{true};
};

// Constant-time memory comparison helper safe for AEAD tags, HMACs, and PIN digests.
[[nodiscard]] constexpr bool crypto_constant_time_equal(
    std::span<const std::uint8_t> left, std::span<const std::uint8_t> right) noexcept {
  if (left.size() != right.size()) {
    return false;
  }
  std::uint8_t diff = 0;
  for (std::size_t i = 0; i < left.size(); ++i) {
    diff = static_cast<std::uint8_t>(diff | (left[i] ^ right[i]));
  }
  return diff == 0U;
}

// Layer 1 (Abstract Hardware): Hardware Cryptographic Accelerator & True Random Number Generator
// providing symmetric AEAD/CTR encryption, cryptographic digests, HMAC, Ed25519 signatures, and
// X25519 key agreement.
class IHardwareCryptoEngine : public IHardwareComponent {
 public:
  [[nodiscard]] HardwareClass hardware_class() const noexcept final {
    return HardwareClass::CryptoAccelerator;
  }

  [[nodiscard]] virtual HardwareCryptoCapabilities capabilities() const noexcept = 0;

  // True Random Number Generator (RF/SAR thermal noise entropy source on ESP32-S3).
  [[nodiscard]] virtual foundation::Status fill_random_bytes(
      std::span<std::uint8_t> destination) noexcept = 0;
  [[nodiscard]] virtual foundation::Expected<std::uint32_t> random_u32() noexcept = 0;

  // AES-256-GCM Authenticated Encryption with Associated Data (AEAD).
  [[nodiscard]] virtual foundation::Status aes256_gcm_encrypt(
      std::span<const std::uint8_t, kAes256KeySizeBytes> key,
      std::span<const std::uint8_t> nonce,
      std::span<const std::uint8_t> associated_data,
      std::span<const std::uint8_t> plaintext,
      std::span<std::uint8_t> out_ciphertext,
      std::span<std::uint8_t, kAesGcmTagSizeBytes> out_auth_tag) noexcept = 0;

  // Constant-time tag verification; zeroes `out_plaintext` before returning AuthenticationFailed.
  [[nodiscard]] virtual foundation::Status aes256_gcm_decrypt(
      std::span<const std::uint8_t, kAes256KeySizeBytes> key,
      std::span<const std::uint8_t> nonce,
      std::span<const std::uint8_t> associated_data,
      std::span<const std::uint8_t> ciphertext,
      std::span<const std::uint8_t, kAesGcmTagSizeBytes> expected_auth_tag,
      std::span<std::uint8_t> out_plaintext) noexcept = 0;

  // AES-256-CTR symmetric stream cipher transform.
  [[nodiscard]] virtual foundation::Status aes256_ctr_transform(
      std::span<const std::uint8_t, kAes256KeySizeBytes> key,
      std::span<std::uint8_t, kAesBlockSizeBytes> inout_counter_block,
      std::span<const std::uint8_t> input,
      std::span<std::uint8_t> output) noexcept = 0;

  // One-shot & streaming SHA-256 / SHA-512 cryptographic digests.
  [[nodiscard]] virtual foundation::Status sha256(
      std::span<const std::uint8_t> message,
      std::span<std::uint8_t, kSha256DigestSizeBytes> out_digest) noexcept = 0;
  [[nodiscard]] virtual foundation::Status sha512(
      std::span<const std::uint8_t> message,
      std::span<std::uint8_t, kSha512DigestSizeBytes> out_digest) noexcept = 0;

  [[nodiscard]] virtual foundation::Status hash_initialize(
      CryptoStreamingHashState& state, CryptoHashAlgorithm algorithm) noexcept = 0;
  [[nodiscard]] virtual foundation::Status hash_update(
      CryptoStreamingHashState& state, std::span<const std::uint8_t> chunk) noexcept = 0;
  [[nodiscard]] virtual foundation::Status hash_finalize(
      CryptoStreamingHashState& state, std::span<std::uint8_t> out_digest) noexcept = 0;

  // HMAC-SHA256 / HMAC-SHA512 (keyed authentication, HKDF, PBKDF2, and eFuse hardware key slots).
  [[nodiscard]] virtual foundation::Status hmac_sha256(
      std::span<const std::uint8_t> key, std::span<const std::uint8_t> message,
      std::span<std::uint8_t, kSha256DigestSizeBytes> out_mac) noexcept = 0;
  [[nodiscard]] virtual foundation::Status hmac_sha512(
      std::span<const std::uint8_t> key, std::span<const std::uint8_t> message,
      std::span<std::uint8_t, kSha512DigestSizeBytes> out_mac) noexcept = 0;
  [[nodiscard]] virtual foundation::Status hmac_sha256_hardware_key_slot(
      std::uint8_t efuse_key_slot, std::span<const std::uint8_t> message,
      std::span<std::uint8_t, kSha256DigestSizeBytes> out_mac) noexcept = 0;

  // Ed25519 digital signatures (RFC 8032 keypair derivation, signing, and verification).
  [[nodiscard]] virtual foundation::Status ed25519_keypair_from_seed(
      std::span<const std::uint8_t, kEd25519SeedSizeBytes> seed,
      std::span<std::uint8_t, kEd25519PublicKeySizeBytes> out_public_key,
      std::span<std::uint8_t, kEd25519PrivateKeySizeBytes> out_private_key) noexcept = 0;
  [[nodiscard]] virtual foundation::Status ed25519_sign(
      std::span<const std::uint8_t, kEd25519PrivateKeySizeBytes> private_key,
      std::span<const std::uint8_t> message,
      std::span<std::uint8_t, kEd25519SignatureSizeBytes> out_signature) noexcept = 0;
  [[nodiscard]] virtual foundation::Status ed25519_verify(
      std::span<const std::uint8_t, kEd25519PublicKeySizeBytes> public_key,
      std::span<const std::uint8_t> message,
      std::span<const std::uint8_t, kEd25519SignatureSizeBytes> signature) noexcept = 0;

  // X25519 elliptic-curve Diffie-Hellman key agreement (RFC 7748).
  [[nodiscard]] virtual foundation::Status x25519_derive_public_key(
      std::span<const std::uint8_t, kX25519KeySizeBytes> private_scalar,
      std::span<std::uint8_t, kX25519KeySizeBytes> out_public_point) noexcept = 0;
  [[nodiscard]] virtual foundation::Status x25519_shared_secret(
      std::span<const std::uint8_t, kX25519KeySizeBytes> our_private_scalar,
      std::span<const std::uint8_t, kX25519KeySizeBytes> peer_public_point,
      std::span<std::uint8_t, kX25519KeySizeBytes> out_shared_secret) noexcept = 0;

  // Compiler-barrier-guarded memory zeroization for sensitive key buffers.
  virtual void secure_wipe_memory(std::span<std::uint8_t> sensitive_bytes) noexcept = 0;
};

}  // namespace gbx::hardware::abstract
