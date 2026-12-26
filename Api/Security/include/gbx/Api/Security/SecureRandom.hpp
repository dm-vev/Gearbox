/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   SecureRandom.hpp
 *
 * Layer 2 cryptographic primitives, vault, TOTP, and keystore API header for secure random.
 * Primary types: EntropySourceState, EntropyHealthSnapshot, PassphraseFormat, PasswordCharacterClass.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::security {

// Operational state of the hardware TRNG + ChaCha20-DRBG conditioner inside World0/Security.
enum class EntropySourceState : std::uint8_t {
  HealthyHardwareTrng = 0,
  ConditionedJitterPool = 1,
  StartupSelfTestPending = 2,
  ContinuousHealthTestFault = 3,
};

struct EntropyHealthSnapshot {
  EntropySourceState state{EntropySourceState::StartupSelfTestPending};
  std::uint32_t reseed_generation{0U};
  std::uint64_t bytes_dispensed_since_reseed{0ULL};
  std::uint32_t repetition_count_failures{0U};
  std::uint32_t adaptive_proportion_failures{0U};
  bool rf_thermal_noise_active{false};

  [[nodiscard]] constexpr bool is_cryptographically_healthy() const noexcept {
    return state == EntropySourceState::HealthyHardwareTrng ||
           state == EntropySourceState::ConditionedJitterPool;
  }
};

// Output encoding mode for human-transcribable passphrases and one-time pairing tokens.
enum class PassphraseFormat : std::uint8_t {
  HexLower = 0,
  HexUpper = 1,
  DicewareHyphenated = 2,
  Base32Upper = 3,
};

// Character classes selectable for Vault login password generation.
enum class PasswordCharacterClass : std::uint32_t {
  None = 0U,
  LowercaseAscii = (1U << 0),
  UppercaseAscii = (1U << 1),
  DecimalDigits = (1U << 2),
  Symbols = (1U << 3),
};

using PasswordCharacterClasses = foundation::Flags<PasswordCharacterClass>;

[[nodiscard]] constexpr PasswordCharacterClasses operator|(
    PasswordCharacterClass lhs, PasswordCharacterClass rhs) noexcept {
  return PasswordCharacterClasses{lhs} | PasswordCharacterClasses{rhs};
}

// Configurable character-class password policy for Vault credential generation on T-Deck Plus.
struct PasswordGeneratorPolicy {
  static constexpr std::size_t kMinLength = 4U;
  static constexpr std::size_t kDefaultLength = 20U;
  static constexpr std::size_t kMaxLength = 128U;

  std::size_t length{kDefaultLength};
  PasswordCharacterClasses allowed_classes{PasswordCharacterClass::LowercaseAscii |
                                           PasswordCharacterClass::UppercaseAscii |
                                           PasswordCharacterClass::DecimalDigits |
                                           PasswordCharacterClass::Symbols};
  // Guarantees at least one uniformly sampled character from every enabled class followed by an
  // unbiased CSPRNG Fisher-Yates shuffle.
  bool require_each_enabled_class{true};
  // Excludes visually confusable glyphs (`0`, `O`, `o`, `1`, `l`, `I`, `|`) for error-free human
  // transcription from the 320x240 display.
  bool exclude_ambiguous_lookalikes{false};

  [[nodiscard]] static constexpr PasswordGeneratorPolicy strong_vault_default(
      std::size_t target_length = kDefaultLength) noexcept {
    return PasswordGeneratorPolicy{
        target_length,
        PasswordCharacterClass::LowercaseAscii | PasswordCharacterClass::UppercaseAscii |
            PasswordCharacterClass::DecimalDigits | PasswordCharacterClass::Symbols,
        true,
        false,
    };
  }

  [[nodiscard]] static constexpr PasswordGeneratorPolicy human_transcribable_tdeck(
      std::size_t target_length = 16U) noexcept {
    return PasswordGeneratorPolicy{
        target_length,
        PasswordCharacterClass::LowercaseAscii | PasswordCharacterClass::UppercaseAscii |
            PasswordCharacterClass::DecimalDigits,
        true,
        true,
    };
  }

  [[nodiscard]] static constexpr PasswordGeneratorPolicy alphanumeric_only(
      std::size_t target_length = kDefaultLength) noexcept {
    return PasswordGeneratorPolicy{
        target_length,
        PasswordCharacterClass::LowercaseAscii | PasswordCharacterClass::UppercaseAscii |
            PasswordCharacterClass::DecimalDigits,
        true,
        false,
    };
  }

  [[nodiscard]] static constexpr PasswordGeneratorPolicy numeric_pin(
      std::size_t pin_digits = 6U) noexcept {
    return PasswordGeneratorPolicy{
        pin_digits,
        PasswordCharacterClasses{PasswordCharacterClass::DecimalDigits},
        true,
        false,
    };
  }

  [[nodiscard]] constexpr std::size_t enabled_class_count() const noexcept {
    std::size_t count = 0U;
    if (allowed_classes.has(PasswordCharacterClass::LowercaseAscii)) {
      ++count;
    }
    if (allowed_classes.has(PasswordCharacterClass::UppercaseAscii)) {
      ++count;
    }
    if (allowed_classes.has(PasswordCharacterClass::DecimalDigits)) {
      ++count;
    }
    if (allowed_classes.has(PasswordCharacterClass::Symbols)) {
      ++count;
    }
    return count;
  }

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    const std::size_t classes = enabled_class_count();
    if (classes == 0U) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (length < kMinLength || length > kMaxLength) {
      return foundation::StatusCode::OutOfRange;
    }
    if (require_each_enabled_class && length < classes) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }
};

// Hardware-TRNG-backed cryptographically secure pseudorandom number generator (CSPRNG).
class SecureRandom {
 public:
  SecureRandom() = delete;

  // Fills `destination` with conditioned cryptographic entropy from the Security random gate.
  [[nodiscard]] static foundation::Status fill_bytes(
      std::span<std::uint8_t> destination) noexcept;

  // Generates a zeroize-on-drop `SecureBuffer<Capacity>` populated with `byte_count` random bytes.
  template <std::size_t Capacity>
  [[nodiscard]] static foundation::Expected<SecureBuffer<Capacity>> generate_buffer(
      std::size_t byte_count = Capacity) noexcept {
    SecureBuffer<Capacity> secret{};
    const foundation::Status resize_st = secret.resize_zeroed(byte_count);
    if (!resize_st.is_ok()) {
      return foundation::unexpected(resize_st);
    }
    const foundation::Status fill_st = fill_bytes(secret.writable_bytes());
    if (!fill_st.is_ok()) {
      secret.zeroize();
      return foundation::unexpected(fill_st);
    }
    return secret;
  }

  [[nodiscard]] static foundation::Expected<std::uint32_t> random_u32() noexcept {
    std::array<std::uint8_t, 4U> raw_bytes{};
    ScopedMemoryZeroizer guard{raw_bytes};
    const foundation::Status st = fill_bytes(raw_bytes);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return foundation::read_little_endian_u32(raw_bytes.data());
  }

  [[nodiscard]] static foundation::Expected<std::uint64_t> random_u64() noexcept {
    std::array<std::uint8_t, 8U> raw_bytes{};
    ScopedMemoryZeroizer guard{raw_bytes};
    const foundation::Status st = fill_bytes(raw_bytes);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return foundation::read_little_endian_u64(raw_bytes.data());
  }

  // Uniform random integer in `[0, upper_bound)` using Lemire/OpenBSD rejection sampling to
  // eliminate modulo bias completely. Rejects `upper_bound == 0` with `StatusCode::InvalidArgument`.
  [[nodiscard]] static foundation::Expected<std::uint32_t> random_uniform(
      std::uint32_t upper_bound) noexcept {
    if (upper_bound == 0U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (upper_bound == 1U) {
      return 0U;
    }

    const std::uint32_t threshold = (0U - upper_bound) % upper_bound;
    for (;;) {
      const auto sample = random_u32();
      if (!sample.has_value()) {
        return foundation::unexpected(sample.error());
      }
      if (sample.value() >= threshold) {
        return sample.value() % upper_bound;
      }
    }
  }

  // Generates a configurable character-class Vault password directly into `out_password` using
  // unbiased CSPRNG sampling and an in-place Fisher-Yates shuffle (zero heap allocation).
  template <std::size_t Capacity>
  [[nodiscard]] static foundation::Status generate_password(
      const PasswordGeneratorPolicy& policy,
      SecureBuffer<Capacity>& out_password) noexcept {
    out_password.zeroize();
    const foundation::Status valid_st = policy.validate();
    if (!valid_st.is_ok()) {
      return valid_st;
    }
    if (policy.length > Capacity) {
      return foundation::StatusCode::BufferTooSmall;
    }

    static constexpr std::string_view kLowerFull = "abcdefghijklmnopqrstuvwxyz";
    static constexpr std::string_view kLowerUnambiguous = "abcdefghijkmnopqrstuvwxyz";
    static constexpr std::string_view kUpperFull = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    static constexpr std::string_view kUpperUnambiguous = "ABCDEFGHJKLMNPQRSTUVWXYZ";
    static constexpr std::string_view kDigitsFull = "0123456789";
    static constexpr std::string_view kDigitsUnambiguous = "23456789";
    static constexpr std::string_view kSymbolsSet = "!@#$%^&*()-_=+[]{};:,.<>?";

    const std::string_view lower_set =
        policy.exclude_ambiguous_lookalikes ? kLowerUnambiguous : kLowerFull;
    const std::string_view upper_set =
        policy.exclude_ambiguous_lookalikes ? kUpperUnambiguous : kUpperFull;
    const std::string_view digit_set =
        policy.exclude_ambiguous_lookalikes ? kDigitsUnambiguous : kDigitsFull;

    std::array<std::uint8_t, 96U> combined_alphabet{};
    ScopedMemoryZeroizer alphabet_guard{combined_alphabet};
    std::size_t combined_len = 0U;

    const auto append_class_set = [&](std::string_view chars) noexcept {
      for (const char ch : chars) {
        combined_alphabet[combined_len++] = static_cast<std::uint8_t>(ch);
      }
    };

    const foundation::Status resize_st = out_password.resize_zeroed(policy.length);
    if (!resize_st.is_ok()) {
      return resize_st;
    }
    std::span<std::uint8_t> dst = out_password.writable_bytes();
    std::size_t pos = 0U;

    const auto sample_from_set = [&](std::string_view chars,
                                     std::uint8_t& out_char) noexcept -> foundation::Status {
      const auto idx = random_uniform(static_cast<std::uint32_t>(chars.size()));
      if (!idx.has_value()) {
        return idx.error();
      }
      out_char = static_cast<std::uint8_t>(chars[idx.value()]);
      return foundation::Status::ok();
    };

    if (policy.allowed_classes.has(PasswordCharacterClass::LowercaseAscii)) {
      append_class_set(lower_set);
      if (policy.require_each_enabled_class) {
        if (const foundation::Status st = sample_from_set(lower_set, dst[pos++]); !st.is_ok()) {
          out_password.zeroize();
          return st;
        }
      }
    }
    if (policy.allowed_classes.has(PasswordCharacterClass::UppercaseAscii)) {
      append_class_set(upper_set);
      if (policy.require_each_enabled_class) {
        if (const foundation::Status st = sample_from_set(upper_set, dst[pos++]); !st.is_ok()) {
          out_password.zeroize();
          return st;
        }
      }
    }
    if (policy.allowed_classes.has(PasswordCharacterClass::DecimalDigits)) {
      append_class_set(digit_set);
      if (policy.require_each_enabled_class) {
        if (const foundation::Status st = sample_from_set(digit_set, dst[pos++]); !st.is_ok()) {
          out_password.zeroize();
          return st;
        }
      }
    }
    if (policy.allowed_classes.has(PasswordCharacterClass::Symbols)) {
      append_class_set(kSymbolsSet);
      if (policy.require_each_enabled_class) {
        if (const foundation::Status st = sample_from_set(kSymbolsSet, dst[pos++]); !st.is_ok()) {
          out_password.zeroize();
          return st;
        }
      }
    }

    if (combined_len == 0U) {
      out_password.zeroize();
      return foundation::StatusCode::InvalidArgument;
    }

    while (pos < policy.length) {
      const auto pick = random_uniform(static_cast<std::uint32_t>(combined_len));
      if (!pick.has_value()) {
        out_password.zeroize();
        return pick.error();
      }
      dst[pos++] = combined_alphabet[pick.value()];
    }

    // Unbiased in-place Fisher-Yates shuffle so mandatory per-class characters never cluster at
    // predictable prefix positions.
    for (std::size_t idx = policy.length - 1U; idx > 0U; --idx) {
      const auto swap_pos = random_uniform(static_cast<std::uint32_t>(idx + 1U));
      if (!swap_pos.has_value()) {
        out_password.zeroize();
        return swap_pos.error();
      }
      std::swap(dst[idx], dst[swap_pos.value()]);
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<SecureBuffer<PasswordGeneratorPolicy::kMaxLength>>
  generate_password(const PasswordGeneratorPolicy& policy =
                        PasswordGeneratorPolicy::strong_vault_default()) noexcept {
    SecureBuffer<PasswordGeneratorPolicy::kMaxLength> out{};
    const foundation::Status st = generate_password(policy, out);
    if (!st.is_ok()) {
      out.zeroize();
      return foundation::unexpected(st);
    }
    return out;
  }

  // Generates either a hyphenated Diceware-style word passphrase (`word_or_byte_count` words,
  // 4..10 words) or a hex/Base32 secret (`word_or_byte_count` raw entropy bytes, 8..64 bytes)
  // directly into `out_passphrase` without exposing secret characters on uncontrolled heap memory.
  [[nodiscard]] static foundation::Status generate_passphrase_diceware_or_hex(
      PassphraseFormat format, std::size_t word_or_byte_count,
      SecureBuffer<128U>& out_passphrase) noexcept;

  [[nodiscard]] static foundation::Expected<SecureBuffer<128U>> generate_passphrase_diceware_or_hex(
      PassphraseFormat format = PassphraseFormat::DicewareHyphenated,
      std::size_t word_or_byte_count = 6U) noexcept {
    SecureBuffer<128U> out{};
    const foundation::Status st =
        generate_passphrase_diceware_or_hex(format, word_or_byte_count, out);
    if (!st.is_ok()) {
      out.zeroize();
      return foundation::unexpected(st);
    }
    return out;
  }

  [[nodiscard]] static foundation::Expected<EntropyHealthSnapshot> query_entropy_health() noexcept;
};

static_assert(PasswordGeneratorPolicy::strong_vault_default(24U).validate().is_ok());
static_assert(PasswordGeneratorPolicy::human_transcribable_tdeck(16U).validate().is_ok());
static_assert(PasswordGeneratorPolicy::numeric_pin(6U).validate().is_ok());
static_assert(!PasswordGeneratorPolicy{4U, PasswordCharacterClasses{}, true, false}
                   .validate()
                   .is_ok());

}  // namespace gbx::api::security
