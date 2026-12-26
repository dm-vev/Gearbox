/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   KeyDerivation.hpp
 *
 * Layer 2 cryptographic primitives, vault, TOTP, and keystore API header for key derivation.
 * Primary types: HkdfSha256, Pbkdf2HmacSha256, Argon2idParameters, Argon2idKeyDeriver.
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

#include "gbx/Api/Security/HmacAuthenticator.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::security {

// RFC 5869 HKDF-SHA-256 Extract-and-Expand key derivation function.
// Implemented inline over `HmacSha256` with intermediate block zeroization.
class HkdfSha256 {
 public:
  static constexpr std::size_t kHashBytes = Sha256::kDigestBytes;
  static constexpr std::size_t kMaxOutputBytes = 255U * kHashBytes;

  HkdfSha256() = delete;

  [[nodiscard]] static foundation::Status extract(
      std::span<const std::uint8_t> salt,
      std::span<const std::uint8_t> input_key_material,
      SecureKey256& out_pseudorandom_key) noexcept {
    static constexpr std::array<std::uint8_t, kHashBytes> kZeroSalt{};
    const std::span<const std::uint8_t> effective_salt =
        salt.empty() ? std::span<const std::uint8_t>{kZeroSalt} : salt;
    const auto digest = HmacSha256::compute(effective_salt, input_key_material);
    if (!digest.has_value()) {
      out_pseudorandom_key.zeroize();
      return digest.error();
    }
    return out_pseudorandom_key.assign(digest.value().bytes);
  }

  [[nodiscard]] static foundation::Status expand(
      std::span<const std::uint8_t> pseudorandom_key,
      std::span<const std::uint8_t> context_info,
      std::span<std::uint8_t> out_derived_key) noexcept {
    if (pseudorandom_key.size() < kHashBytes || out_derived_key.empty() ||
        out_derived_key.size() > kMaxOutputBytes) {
      secure_zero_bytes(out_derived_key);
      return foundation::StatusCode::InvalidArgument;
    }

    std::array<std::uint8_t, kHashBytes> previous_block{};
    ScopedMemoryZeroizer block_guard{previous_block};
    std::size_t written = 0U;
    std::uint8_t block_index = 1U;

    while (written < out_derived_key.size()) {
      HmacSha256 mac{};
      foundation::Status st = mac.initialize(pseudorandom_key);
      if (!st.is_ok()) {
        secure_zero_bytes(out_derived_key);
        return st;
      }
      if (block_index > 1U) {
        st = mac.update(previous_block);
        if (!st.is_ok()) {
          secure_zero_bytes(out_derived_key);
          return st;
        }
      }
      if (!context_info.empty()) {
        st = mac.update(context_info);
        if (!st.is_ok()) {
          secure_zero_bytes(out_derived_key);
          return st;
        }
      }
      st = mac.update(std::span<const std::uint8_t>{&block_index, 1U});
      if (!st.is_ok()) {
        secure_zero_bytes(out_derived_key);
        return st;
      }
      const auto digest = mac.finalize();
      if (!digest.has_value()) {
        secure_zero_bytes(out_derived_key);
        return digest.error();
      }
      previous_block = digest.value().bytes;

      const std::size_t remaining = out_derived_key.size() - written;
      const std::size_t copy_len = (remaining < kHashBytes) ? remaining : kHashBytes;
      std::memcpy(out_derived_key.data() + written, previous_block.data(), copy_len);
      written += copy_len;
      ++block_index;
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Status derive_key(
      std::span<const std::uint8_t> salt,
      std::span<const std::uint8_t> input_key_material,
      std::string_view domain_separation_label,
      std::span<std::uint8_t> out_derived_key) noexcept {
    SecureKey256 prk{};
    const foundation::Status ext_st = extract(salt, input_key_material, prk);
    if (!ext_st.is_ok()) {
      secure_zero_bytes(out_derived_key);
      return ext_st;
    }
    const auto info_span = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(domain_separation_label.data()),
        domain_separation_label.size()};
    return expand(prk.bytes(), info_span, out_derived_key);
  }
};

// RFC 8018 PBKDF2-HMAC-SHA-256 key derivation (for KeePass / Wi-Fi WPA2 compatibility and legacy
// backup archives).
class Pbkdf2HmacSha256 {
 public:
  static constexpr std::uint32_t kMinimumRecommendedIterations = 10'000U;
  static constexpr std::uint32_t kMaximumIterationsOnTarget = 2'000'000U;

  Pbkdf2HmacSha256() = delete;

  [[nodiscard]] static foundation::Status derive_key(
      std::span<const std::uint8_t> passphrase,
      std::span<const std::uint8_t> salt,
      std::uint32_t iterations,
      std::span<std::uint8_t> out_derived_key) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Status> async_derive_key(
      std::span<const std::uint8_t> passphrase,
      std::span<const std::uint8_t> salt,
      std::uint32_t iterations,
      std::span<std::uint8_t> out_derived_key,
      coroutines::IAsyncExecutor* executor = nullptr) noexcept;
};

// RFC 9106 Argon2id memory-hard key derivation parameters explicitly budgeted for LilyGO T-Deck
// Plus (ESP32-S3 dual-core 240 MHz + 8 MB octal PSRAM, reserving ceiling headroom so KDF scratch
// memory never starves running World1 apps).
struct Argon2idParameters {
  static constexpr std::uint32_t kMinSaltBytes = 16U;
  static constexpr std::uint32_t kDefaultPsramCeilingKiB = 4'096U;   // 4 MiB of 8 MiB PSRAM
  static constexpr std::uint32_t kAbsolutePsramCeilingKiB = 5'120U;  // 5 MiB hard ceiling
  static constexpr std::uint8_t kMaxParallelismLanes = 4U;

  std::uint32_t memory_kib{2'048U};  // 2 MiB PSRAM arena (~200 ms on dual-core 240 MHz LX7)
  std::uint32_t iterations{3U};
  std::uint8_t parallelism{2U};      // Matches dual-core Xtensa LX7 SMP workers
  std::uint8_t argon2_version{0x13U};

  // Responsive lock-screen & quick Vault unlock profile (2 MiB PSRAM, 3 passes, 2 lanes).
  [[nodiscard]] static constexpr Argon2idParameters tdeck_interactive_unlock() noexcept {
    return Argon2idParameters{2'048U, 3U, 2U, 0x13U};
  }

  // Maximum-hardness master Vault / `.kdbx` v4 export profile (4 MiB PSRAM, 4 passes, 2 lanes).
  [[nodiscard]] static constexpr Argon2idParameters tdeck_high_security_vault() noexcept {
    return Argon2idParameters{4'096U, 4U, 2U, 0x13U};
  }

  // Fast host unit-test profile (64 KiB, 2 passes, 1 lane).
  [[nodiscard]] static constexpr Argon2idParameters fast_unit_test_profile() noexcept {
    return Argon2idParameters{64U, 2U, 1U, 0x13U};
  }

  [[nodiscard]] constexpr std::size_t required_psram_bytes() const noexcept {
    return static_cast<std::size_t>(memory_kib) * 1024U;
  }

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if (argon2_version != 0x13U) {
      return foundation::StatusCode::NotSupported;
    }
    if (parallelism == 0U || parallelism > kMaxParallelismLanes || iterations == 0U) {
      return foundation::StatusCode::InvalidArgument;
    }
    const std::uint32_t min_kib = 8U * static_cast<std::uint32_t>(parallelism);
    if (memory_kib < min_kib) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (memory_kib > kAbsolutePsramCeilingKiB) {
      return foundation::StatusCode::QuotaExceeded;
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] constexpr bool operator==(const Argon2idParameters&) const noexcept = default;
};

// Client executing memory-hard Argon2id derivation inside a dedicated scrubbed PSRAM KDF arena
// managed by the Security service (zeroing the entire multi-megabyte scratch arena immediately
// upon completion or cancellation).
class Argon2idKeyDeriver {
 public:
  Argon2idKeyDeriver() = delete;

  [[nodiscard]] static foundation::Status derive_key(
      const Argon2idParameters& parameters,
      std::span<const std::uint8_t> passphrase,
      std::span<const std::uint8_t> salt,
      std::span<std::uint8_t> out_derived_key,
      std::span<const std::uint8_t> optional_associated_data = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static foundation::Expected<SecureKey256> derive_key_256(
      const Argon2idParameters& parameters,
      std::span<const std::uint8_t> passphrase,
      std::span<const std::uint8_t> salt,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    SecureKey256 derived{};
    const foundation::Status resize_st = derived.resize_zeroed(32U);
    if (!resize_st.is_ok()) {
      return foundation::unexpected(resize_st);
    }
    const foundation::Status st =
        derive_key(parameters, passphrase, salt, derived.writable_bytes(), {}, deadline);
    if (!st.is_ok()) {
      derived.zeroize();
      return foundation::unexpected(st);
    }
    return derived;
  }

  [[nodiscard]] static coroutines::Task<foundation::Status> async_derive_key(
      Argon2idParameters parameters,
      std::span<const std::uint8_t> passphrase,
      std::span<const std::uint8_t> salt,
      std::span<std::uint8_t> out_derived_key,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;
};

static_assert(Argon2idParameters::tdeck_interactive_unlock().validate().is_ok());
static_assert(Argon2idParameters::tdeck_high_security_vault().validate().is_ok());
static_assert(Argon2idParameters{65'536U, 3U, 2U, 0x13U}.validate().code() ==
              foundation::StatusCode::QuotaExceeded);

}  // namespace gbx::api::security
