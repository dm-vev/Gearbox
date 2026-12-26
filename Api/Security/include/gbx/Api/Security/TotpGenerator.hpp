/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   TotpGenerator.hpp
 *
 * Layer 2 cryptographic primitives, vault, TOTP, and keystore API header for totp generator.
 * Primary types: TotpAlgorithm, TotpClockHealth, TotpConfiguration, TotpCodeSample.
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

#include "gbx/Api/Security/HashDigest.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::security {

enum class TotpAlgorithm : std::uint8_t {
  Sha1 = 0,
  Sha256 = 1,
  Sha512 = 2,
};

// Wall-clock health diagnostic attached to every TOTP generation so the 2FA UI immediately warns
// the user when the ESP32-S3 RTC has not been synchronized via NTP or u-blox GPS PPS after cold
// battery removal.
enum class TotpClockHealth : std::uint8_t {
  SynchronizedAccurate = 0,
  WarningRtcUnsynced = 1,
  WarningDriftExceedsHalfWindow = 2,
  RejectedInvalidPreEpochClock = 3,
};

struct TotpConfiguration {
  static constexpr std::size_t kMaxIssuerBytes = 47U;
  static constexpr std::size_t kMaxAccountBytes = 63U;
  static constexpr std::uint8_t kMinDigits = 6U;
  static constexpr std::uint8_t kMaxDigits = 8U;
  static constexpr std::uint16_t kMinPeriodSeconds = 1U;
  static constexpr std::uint16_t kMaxPeriodSeconds = 3'600U;

  TotpAlgorithm algorithm{TotpAlgorithm::Sha1};
  std::uint8_t digits{6U};            // RFC 4226 / RFC 6238: 6, 7, or 8 decimal digits
  std::uint16_t period_seconds{30U};  // RFC 6238 time-step window (standard 30s; custom 1..3600s)
  bool is_hotp_counter_mode{false};
  std::uint64_t hotp_counter{0ULL};
  foundation::StaticString<kMaxIssuerBytes> issuer{};
  foundation::StaticString<kMaxAccountBytes> account_name{};

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if (digits < kMinDigits || digits > kMaxDigits) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (!is_hotp_counter_mode &&
        (period_seconds < kMinPeriodSeconds || period_seconds > kMaxPeriodSeconds)) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }
};

struct TotpCodeSample {
  std::uint32_t numeric_code{0U};
  std::uint8_t digits{6U};
  std::uint16_t period_seconds{30U};
  std::uint16_t remaining_seconds{0U};
  std::uint64_t step_counter{0ULL};
  TotpClockHealth clock_health{TotpClockHealth::SynchronizedAccurate};
  system::TimeSyncSource clock_source{system::TimeSyncSource::Unsynced};
  foundation::StaticString<11U> formatted_code{};  // Zero-padded e.g. "048291", "0482917", "04829173"

  [[nodiscard]] constexpr bool has_clock_warning() const noexcept {
    return clock_health != TotpClockHealth::SynchronizedAccurate;
  }
};

// Parsed representation of an `otpauth://totp/...` or `otpauth://hotp/...` provisioning URI.
// `decoded_secret` holds the URL-percent-decoded & Base32-decoded raw HMAC secret inside a
// zeroize-on-drop `SecureBuffer<64U>`, while `base32_secret_slice` retains a zero-copy view into
// the input URI (which `TotpGenerator::decode_base32_secret` also percent-decodes transparently).
struct ParsedOtpAuthUri {
  TotpConfiguration configuration{};
  std::string_view base32_secret_slice{};
  SecureBuffer<64U> decoded_secret{};
};

// RFC 6238 TOTP & RFC 4226 HOTP 2FA authenticator with inline percent-aware Base32 secret decoding,
// `otpauth://` URI parsing, 6/7/8-digit RFC 4226 dynamic truncation, cold-boot RTC plausibility
// guards, and countdown calculation.
class TotpGenerator {
 public:
  // Plausibility floor: 2024-01-01T00:00:00Z (`1704067200`). Any UTC timestamp below this
  // (including `1970-01-01` `1, 2, 3...` seconds ticking up after cold battery removal!) indicates
  // an uninitialized pre-plausible RTC epoch and is rejected with `RejectedInvalidPreEpochClock`.
  static constexpr std::int64_t kMinimumPlausibleUnixSeconds = 1'704'067'200LL;
  static constexpr std::size_t kMaxDecodedSecretBytes = 64U;
  static constexpr std::size_t kMaxPercentDecodedBase32Bytes = 128U;

  TotpGenerator() = delete;

  // Pure `constexpr` validator checking whether a URL query `secret=...` value (including `%3D`
  // padding, `%20` / `+` spaces, and `%2D` hyphens) decodes to a non-empty RFC 4648 Base32 secret.
  [[nodiscard]] static constexpr foundation::Status validate_base32_secret_syntax(
      std::string_view base32_or_percent_encoded) noexcept {
    std::size_t idx = 0U;
    std::uint8_t bits_in_accumulator = 0U;
    std::size_t produced_bytes = 0U;
    bool seen_padding = false;

    while (idx < base32_or_percent_encoded.size()) {
      char ch = base32_or_percent_encoded[idx];
      if (ch == '%') {
        if ((idx + 2U) >= base32_or_percent_encoded.size()) {
          return foundation::StatusCode::InvalidArgument;
        }
        const int hi = detail::decode_hex_nibble(base32_or_percent_encoded[idx + 1U]);
        const int lo = detail::decode_hex_nibble(base32_or_percent_encoded[idx + 2U]);
        if (hi < 0 || lo < 0) {
          return foundation::StatusCode::InvalidArgument;
        }
        ch = static_cast<char>((static_cast<unsigned>(hi) << 4U) | static_cast<unsigned>(lo));
        idx += 3U;
      } else if (ch == '+') {
        ch = ' ';
        ++idx;
      } else {
        ++idx;
      }

      if (ch == ' ' || ch == '-' || ch == '\t') {
        continue;
      }
      if (ch == '=') {
        seen_padding = true;
        continue;
      }
      if (seen_padding) {
        return foundation::StatusCode::InvalidArgument;
      }
      const bool valid_b32 =
          (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '2' && ch <= '7');
      if (!valid_b32) {
        return foundation::StatusCode::InvalidArgument;
      }
      bits_in_accumulator = static_cast<std::uint8_t>(bits_in_accumulator + 5U);
      if (bits_in_accumulator >= 8U) {
        bits_in_accumulator = static_cast<std::uint8_t>(bits_in_accumulator - 8U);
        ++produced_bytes;
        if (produced_bytes > kMaxDecodedSecretBytes) {
          return foundation::StatusCode::BufferTooSmall;
        }
      }
    }
    return (produced_bytes > 0U) ? foundation::Status::ok()
                                 : foundation::Status{foundation::StatusCode::InvalidArgument};
  }

  // Decodes an RFC 4648 Base32 shared secret (case-insensitive, tolerating spaces, hyphens,
  // optional `=` padding, and URL `%XX` percent-encoding such as `%3D` or `%20`) directly into
  // `out_raw_secret`, zeroizing `out_raw_secret` on error.
  [[nodiscard]] static foundation::Status decode_base32_secret(
      std::string_view base32_text, SecureBuffer<kMaxDecodedSecretBytes>& out_raw_secret) noexcept {
    out_raw_secret.zeroize();
    std::uint32_t bit_accumulator = 0U;
    std::uint8_t bits_in_accumulator = 0U;
    bool seen_padding = false;
    std::size_t idx = 0U;

    while (idx < base32_text.size()) {
      char ch = base32_text[idx];
      if (ch == '%') {
        if ((idx + 2U) >= base32_text.size()) {
          out_raw_secret.zeroize();
          return foundation::StatusCode::InvalidArgument;
        }
        const int hi = detail::decode_hex_nibble(base32_text[idx + 1U]);
        const int lo = detail::decode_hex_nibble(base32_text[idx + 2U]);
        if (hi < 0 || lo < 0) {
          out_raw_secret.zeroize();
          return foundation::StatusCode::InvalidArgument;
        }
        ch = static_cast<char>((static_cast<unsigned>(hi) << 4U) | static_cast<unsigned>(lo));
        idx += 3U;
      } else if (ch == '+') {
        ch = ' ';
        ++idx;
      } else {
        ++idx;
      }

      if (ch == ' ' || ch == '-' || ch == '\t') {
        continue;
      }
      if (ch == '=') {
        seen_padding = true;
        continue;
      }
      if (seen_padding) {
        out_raw_secret.zeroize();
        return foundation::StatusCode::InvalidArgument;
      }
      int quintet = -1;
      if (ch >= 'A' && ch <= 'Z') {
        quintet = ch - 'A';
      } else if (ch >= 'a' && ch <= 'z') {
        quintet = ch - 'a';
      } else if (ch >= '2' && ch <= '7') {
        quintet = 26 + (ch - '2');
      } else {
        out_raw_secret.zeroize();
        return foundation::StatusCode::InvalidArgument;
      }

      bit_accumulator = (bit_accumulator << 5U) | static_cast<std::uint32_t>(quintet);
      bits_in_accumulator = static_cast<std::uint8_t>(bits_in_accumulator + 5U);
      if (bits_in_accumulator >= 8U) {
        bits_in_accumulator = static_cast<std::uint8_t>(bits_in_accumulator - 8U);
        const auto next_byte =
            static_cast<std::uint8_t>((bit_accumulator >> bits_in_accumulator) & 0xFFU);
        const foundation::Status st = out_raw_secret.append_byte(next_byte);
        if (!st.is_ok()) {
          out_raw_secret.zeroize();
          return st;
        }
      }
    }

    if (out_raw_secret.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }

  // Parses `otpauth://totp/[Issuer:]Account?secret=...&issuer=...&algorithm=SHA256&digits=6&period=30`
  // or `otpauth://hotp/...&counter=0` with zero heap allocation and full URL `%XX` percent-decoding
  // across label, issuer, algorithm, and `secret` parameters (populating `out.decoded_secret`).
  [[nodiscard]] static foundation::Expected<ParsedOtpAuthUri> parse_otpauth_uri(
      std::string_view uri_text) noexcept {
    static constexpr std::string_view kTotpPrefix = "otpauth://totp/";
    static constexpr std::string_view kHotpPrefix = "otpauth://hotp/";

    ParsedOtpAuthUri out{};
    std::string_view remainder{};
    if (starts_with_ascii_ci(uri_text, kTotpPrefix)) {
      out.configuration.is_hotp_counter_mode = false;
      remainder = uri_text.substr(kTotpPrefix.size());
    } else if (starts_with_ascii_ci(uri_text, kHotpPrefix)) {
      out.configuration.is_hotp_counter_mode = true;
      remainder = uri_text.substr(kHotpPrefix.size());
    } else {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }

    const std::size_t query_pos = remainder.find('?');
    if (query_pos == std::string_view::npos) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }

    const std::string_view raw_label = remainder.substr(0U, query_pos);
    foundation::StaticString<127U> decoded_label{};
    if (!percent_decode_into(raw_label, decoded_label)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::string_view label_view = decoded_label.view();
    const std::size_t colon_pos = label_view.find(':');
    if (colon_pos != std::string_view::npos) {
      (void)out.configuration.issuer.assign(trim_ascii_spaces(label_view.substr(0U, colon_pos)));
      (void)out.configuration.account_name.assign(
          trim_ascii_spaces(label_view.substr(colon_pos + 1U)));
    } else {
      (void)out.configuration.account_name.assign(trim_ascii_spaces(label_view));
    }

    bool secret_present = false;
    bool counter_present = false;
    std::string_view query = remainder.substr(query_pos + 1U);
    while (!query.empty()) {
      const std::size_t amp = query.find('&');
      const std::string_view pair =
          (amp == std::string_view::npos) ? query : query.substr(0U, amp);
      query = (amp == std::string_view::npos) ? std::string_view{} : query.substr(amp + 1U);
      if (pair.empty()) {
        continue;
      }
      const std::size_t eq = pair.find('=');
      if (eq == std::string_view::npos) {
        continue;
      }
      const std::string_view param_key = pair.substr(0U, eq);
      const std::string_view param_val = pair.substr(eq + 1U);

      if (equals_ascii_ci(param_key, "secret")) {
        SecureBuffer<kMaxPercentDecodedBase32Bytes> percent_decoded_secret{};
        if (!percent_decode_into_secure_buffer(param_val, percent_decoded_secret)) {
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::InvalidArgument});
        }
        const foundation::Status sec_st =
            decode_base32_secret(percent_decoded_secret.as_string_view(), out.decoded_secret);
        percent_decoded_secret.zeroize();
        if (!sec_st.is_ok()) {
          out.decoded_secret.zeroize();
          return foundation::unexpected(sec_st);
        }
        out.base32_secret_slice = param_val;
        secret_present = true;
      } else if (equals_ascii_ci(param_key, "issuer")) {
        out.configuration.issuer.clear();
        if (!percent_decode_into(param_val, out.configuration.issuer)) {
          out.decoded_secret.zeroize();
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::InvalidArgument});
        }
      } else if (equals_ascii_ci(param_key, "algorithm")) {
        foundation::StaticString<15U> decoded_algo{};
        if (!percent_decode_into(param_val, decoded_algo)) {
          out.decoded_secret.zeroize();
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::InvalidArgument});
        }
        const std::string_view algo_sv = decoded_algo.view();
        if (equals_ascii_ci(algo_sv, "SHA1") || equals_ascii_ci(algo_sv, "SHA-1")) {
          out.configuration.algorithm = TotpAlgorithm::Sha1;
        } else if (equals_ascii_ci(algo_sv, "SHA256") || equals_ascii_ci(algo_sv, "SHA-256")) {
          out.configuration.algorithm = TotpAlgorithm::Sha256;
        } else if (equals_ascii_ci(algo_sv, "SHA512") || equals_ascii_ci(algo_sv, "SHA-512")) {
          out.configuration.algorithm = TotpAlgorithm::Sha512;
        } else {
          out.decoded_secret.zeroize();
          return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
        }
      } else if (equals_ascii_ci(param_key, "digits")) {
        std::uint64_t parsed_digits = 0ULL;
        if (!parse_unsigned_decimal(param_val, parsed_digits) ||
            parsed_digits < TotpConfiguration::kMinDigits ||
            parsed_digits > TotpConfiguration::kMaxDigits) {
          out.decoded_secret.zeroize();
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::InvalidArgument});
        }
        out.configuration.digits = static_cast<std::uint8_t>(parsed_digits);
      } else if (equals_ascii_ci(param_key, "period")) {
        std::uint64_t parsed_period = 0ULL;
        if (!parse_unsigned_decimal(param_val, parsed_period) ||
            parsed_period < TotpConfiguration::kMinPeriodSeconds ||
            parsed_period > TotpConfiguration::kMaxPeriodSeconds) {
          out.decoded_secret.zeroize();
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::InvalidArgument});
        }
        out.configuration.period_seconds = static_cast<std::uint16_t>(parsed_period);
      } else if (equals_ascii_ci(param_key, "counter")) {
        std::uint64_t parsed_counter = 0ULL;
        if (!parse_unsigned_decimal(param_val, parsed_counter)) {
          out.decoded_secret.zeroize();
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::InvalidArgument});
        }
        out.configuration.hotp_counter = parsed_counter;
        counter_present = true;
      }
    }

    if (!secret_present || out.decoded_secret.empty()) {
      out.decoded_secret.zeroize();
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (out.configuration.is_hotp_counter_mode && !counter_present) {
      out.decoded_secret.zeroize();
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const foundation::Status valid_st = out.configuration.validate();
    if (!valid_st.is_ok()) {
      out.decoded_secret.zeroize();
      return foundation::unexpected(valid_st);
    }
    return out;
  }

  // Evaluates wall-clock health and drift confidence against the TOTP period window.
  // Rejects any timestamp prior to `kMinimumPlausibleUnixSeconds` (`2024-01-01T00:00:00Z`),
  // catching ESP32-S3 cold-boot RTC counters ticking up from `1970-01-01` (`1, 2, 3...`).
  [[nodiscard]] static constexpr TotpClockHealth evaluate_clock_health(
      const system::UtcTimestamp& utc_now, std::uint16_t period_seconds = 30U) noexcept {
    if (period_seconds == 0U || utc_now.unix_seconds < kMinimumPlausibleUnixSeconds) {
      return TotpClockHealth::RejectedInvalidPreEpochClock;
    }
    if (!utc_now.is_synchronized()) {
      return TotpClockHealth::WarningRtcUnsynced;
    }
    const std::uint32_t half_window_ms = static_cast<std::uint32_t>(period_seconds) * 500U;
    if (utc_now.drift_ms >= half_window_ms) {
      return TotpClockHealth::WarningDriftExceedsHalfWindow;
    }
    return TotpClockHealth::SynchronizedAccurate;
  }

  // Remaining seconds `[1 .. period_seconds]` before the active TOTP code rolls over.
  [[nodiscard]] static constexpr std::uint16_t remaining_seconds(
      const system::UtcTimestamp& utc_now, std::uint16_t period_seconds = 30U) noexcept {
    if (period_seconds == 0U || utc_now.unix_seconds < 0LL) {
      return 0U;
    }
    const auto elapsed_in_step =
        static_cast<std::uint16_t>(static_cast<std::uint64_t>(utc_now.unix_seconds) %
                                   static_cast<std::uint64_t>(period_seconds));
    return static_cast<std::uint16_t>(period_seconds - elapsed_in_step);
  }

  [[nodiscard]] static constexpr std::uint64_t time_step_counter(
      const system::UtcTimestamp& utc_now, std::uint16_t period_seconds = 30U) noexcept {
    if (period_seconds == 0U || utc_now.unix_seconds <= 0LL) {
      return 0ULL;
    }
    return static_cast<std::uint64_t>(utc_now.unix_seconds) /
           static_cast<std::uint64_t>(period_seconds);
  }

  // RFC 4226 §5.4 dynamic truncation over a 20-byte (SHA-1), 32-byte (SHA-256), or 64-byte
  // (SHA-512) HMAC output digest for 6-, 7-, or 8-digit codes.
  [[nodiscard]] static constexpr foundation::Status try_dynamic_truncate(
      std::span<const std::uint8_t> hmac_digest, std::uint8_t digits,
      std::uint32_t& out_numeric_code) noexcept {
    if (hmac_digest.size() < 20U ||
        digits < TotpConfiguration::kMinDigits || digits > TotpConfiguration::kMaxDigits) {
      return foundation::StatusCode::InvalidArgument;
    }
    const std::size_t dynamic_offset =
        static_cast<std::size_t>(hmac_digest[hmac_digest.size() - 1U] & 0x0FU);
    if ((dynamic_offset + 4U) > hmac_digest.size()) {
      return foundation::StatusCode::OutOfRange;
    }
    const std::uint32_t binary_code =
        (foundation::read_big_endian_u32(hmac_digest.data() + dynamic_offset) & 0x7FFFFFFFU);
    const std::uint32_t modulus =
        (digits == 8U) ? 100'000'000U : ((digits == 7U) ? 10'000'000U : 1'000'000U);
    out_numeric_code = binary_code % modulus;
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<std::uint32_t> dynamic_truncate(
      std::span<const std::uint8_t> hmac_digest, std::uint8_t digits = 6U) noexcept {
    std::uint32_t code = 0U;
    const foundation::Status st = try_dynamic_truncate(hmac_digest, digits, code);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return code;
  }

  // Formats a numeric 6-, 7-, or 8-digit TOTP/HOTP code with leading zeros (e.g. `48291` ->
  // `"048291"` for 6 digits or `"0048291"` for 7 digits).
  static void format_zero_padded_code(
      std::uint32_t code_value, std::uint8_t digits,
      foundation::StaticString<11U>& out_formatted) noexcept {
    out_formatted.clear();
    const std::uint8_t clamped_digits =
        (digits < TotpConfiguration::kMinDigits)
            ? TotpConfiguration::kMinDigits
            : ((digits > TotpConfiguration::kMaxDigits) ? TotpConfiguration::kMaxDigits : digits);
    std::array<char, 8U> chars{};
    std::uint32_t rem = code_value;
    for (std::uint8_t idx = clamped_digits; idx > 0U; --idx) {
      chars[idx - 1U] = static_cast<char>('0' + (rem % 10U));
      rem /= 10U;
    }
    for (std::uint8_t idx = 0U; idx < clamped_digits; ++idx) {
      (void)out_formatted.append_char(chars[idx]);
    }
  }

  // Generates an RFC 4226 HOTP code for an explicit 64-bit moving factor `counter`.
  [[nodiscard]] static foundation::Expected<TotpCodeSample> generate_hotp(
      std::span<const std::uint8_t> raw_secret,
      std::uint64_t counter,
      TotpAlgorithm algorithm = TotpAlgorithm::Sha1,
      std::uint8_t digits = 6U) noexcept;

  // Generates an RFC 6238 TOTP code at `utc_now`, attaching `TotpClockHealth` warnings if the RTC
  // is unsynchronized (`TimeSyncSource::Unsynced`) or drifted, and rejecting pre-plausible
  // cold-boot timestamps (`unix_seconds < kMinimumPlausibleUnixSeconds`).
  [[nodiscard]] static foundation::Expected<TotpCodeSample> generate_totp_at(
      std::span<const std::uint8_t> raw_secret,
      const TotpConfiguration& configuration,
      const system::UtcTimestamp& utc_now) noexcept;

  // Queries `system::SystemClock::now_utc()` and computes the live TOTP sample + countdown.
  [[nodiscard]] static foundation::Expected<TotpCodeSample> generate_totp_now(
      std::span<const std::uint8_t> raw_secret,
      const TotpConfiguration& configuration = {}) noexcept {
    const auto now_res = system::SystemClock::now_utc();
    if (!now_res.has_value()) {
      return foundation::unexpected(now_res.error());
    }
    return generate_totp_at(raw_secret, configuration, now_res.value());
  }

 private:
  [[nodiscard]] static constexpr char ascii_lower(char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + ('a' - 'A')) : ch;
  }

  [[nodiscard]] static constexpr bool equals_ascii_ci(std::string_view lhs,
                                                      std::string_view rhs) noexcept {
    if (lhs.size() != rhs.size()) {
      return false;
    }
    for (std::size_t idx = 0U; idx < lhs.size(); ++idx) {
      if (ascii_lower(lhs[idx]) != ascii_lower(rhs[idx])) {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] static constexpr bool starts_with_ascii_ci(std::string_view text,
                                                           std::string_view prefix) noexcept {
    return text.size() >= prefix.size() && equals_ascii_ci(text.substr(0U, prefix.size()), prefix);
  }

  [[nodiscard]] static constexpr std::string_view trim_ascii_spaces(
      std::string_view input) noexcept {
    std::size_t first = 0U;
    while (first < input.size() && input[first] == ' ') {
      ++first;
    }
    std::size_t last = input.size();
    while (last > first && input[last - 1U] == ' ') {
      --last;
    }
    return input.substr(first, last - first);
  }

  [[nodiscard]] static constexpr bool parse_unsigned_decimal(std::string_view text,
                                                             std::uint64_t& out_val) noexcept {
    if (text.empty()) {
      return false;
    }
    std::uint64_t acc = 0ULL;
    for (const char ch : text) {
      if (ch < '0' || ch > '9') {
        return false;
      }
      const auto digit = static_cast<std::uint64_t>(ch - '0');
      if (acc > (0xFFFFFFFFFFFFFFFFULL - digit) / 10ULL) {
        return false;
      }
      acc = (acc * 10ULL) + digit;
    }
    out_val = acc;
    return true;
  }

  template <std::size_t MaxCap>
  [[nodiscard]] static bool percent_decode_into(
      std::string_view encoded, foundation::StaticString<MaxCap>& out_decoded) noexcept {
    out_decoded.clear();
    std::size_t idx = 0U;
    while (idx < encoded.size()) {
      if (encoded[idx] == '%') {
        if ((idx + 2U) >= encoded.size()) {
          return false;
        }
        const int hi = detail::decode_hex_nibble(encoded[idx + 1U]);
        const int lo = detail::decode_hex_nibble(encoded[idx + 2U]);
        if (hi < 0 || lo < 0) {
          return false;
        }
        const auto decoded_byte =
            static_cast<char>((static_cast<unsigned>(hi) << 4U) | static_cast<unsigned>(lo));
        if (!out_decoded.append_char(decoded_byte)) {
          return false;
        }
        idx += 3U;
      } else if (encoded[idx] == '+') {
        if (!out_decoded.append_char(' ')) {
          return false;
        }
        ++idx;
      } else {
        if (!out_decoded.append_char(encoded[idx])) {
          return false;
        }
        ++idx;
      }
    }
    return true;
  }

  template <std::size_t MaxCap>
  [[nodiscard]] static bool percent_decode_into_secure_buffer(
      std::string_view encoded, SecureBuffer<MaxCap>& out_decoded) noexcept {
    out_decoded.zeroize();
    std::size_t idx = 0U;
    while (idx < encoded.size()) {
      if (encoded[idx] == '%') {
        if ((idx + 2U) >= encoded.size()) {
          out_decoded.zeroize();
          return false;
        }
        const int hi = detail::decode_hex_nibble(encoded[idx + 1U]);
        const int lo = detail::decode_hex_nibble(encoded[idx + 2U]);
        if (hi < 0 || lo < 0) {
          out_decoded.zeroize();
          return false;
        }
        const auto decoded_byte =
            static_cast<std::uint8_t>((static_cast<unsigned>(hi) << 4U) |
                                      static_cast<unsigned>(lo));
        if (!out_decoded.append_byte(decoded_byte).is_ok()) {
          out_decoded.zeroize();
          return false;
        }
        idx += 3U;
      } else if (encoded[idx] == '+') {
        if (!out_decoded.append_byte(static_cast<std::uint8_t>(' ')).is_ok()) {
          out_decoded.zeroize();
          return false;
        }
        ++idx;
      } else {
        if (!out_decoded.append_byte(static_cast<std::uint8_t>(encoded[idx])).is_ok()) {
          out_decoded.zeroize();
          return false;
        }
        ++idx;
      }
    }
    return !out_decoded.empty();
  }
};

// RFC 4226 Appendix D test vector check on dynamic truncation (`0x50EF7F19 == 1357872921`:
// `872921` for 6 digits, `7872921` for 7 digits, `57872921` for 8 digits).
static_assert([]() constexpr {
  std::uint32_t code6 = 0U;
  std::uint32_t code7 = 0U;
  std::uint32_t code8 = 0U;
  const std::array<std::uint8_t, 20> kHmac{0x1FU, 0x86U, 0x98U, 0x69U, 0x0EU, 0x02U, 0xCAU,
                                           0x16U, 0x61U, 0x85U, 0x50U, 0xEFU, 0x7FU, 0x19U,
                                           0xDAU, 0x8EU, 0x94U, 0x5BU, 0x55U, 0x5AU};
  return TotpGenerator::try_dynamic_truncate(kHmac, 6U, code6).is_ok() && code6 == 872921U &&
         TotpGenerator::try_dynamic_truncate(kHmac, 7U, code7).is_ok() && code7 == 7872921U &&
         TotpGenerator::try_dynamic_truncate(kHmac, 8U, code8).is_ok() && code8 == 57872921U;
}());

// Custom RFC 6238 step periods (20s, 45s, 90s) and 7-digit configurations validate cleanly.
static_assert(TotpConfiguration{TotpAlgorithm::Sha256, 7U, 45U, false, 0ULL, {}, {}}
                  .validate()
                  .is_ok());

// Percent-encoded Base32 secrets (`%3D` padding and `%20` spaces) validate cleanly.
static_assert(
    TotpGenerator::validate_base32_secret_syntax("JBSWY3DPEHPK3PXP%20JBSW%3D%3D%3D%3D%3D%3D")
        .is_ok());

// Cold battery boot ticking up from 1970-01-01 (`unix_seconds == 15`) MUST be rejected!
static_assert(TotpGenerator::evaluate_clock_health(
                  system::UtcTimestamp::from_unix_seconds(15LL, system::TimeSyncSource::RtcBackup)) ==
              TotpClockHealth::RejectedInvalidPreEpochClock);

static_assert(TotpGenerator::evaluate_clock_health(
                  system::UtcTimestamp::from_unix_seconds(1'750'000'000LL,
                                                          system::TimeSyncSource::Unsynced)) ==
              TotpClockHealth::WarningRtcUnsynced);

static_assert(TotpGenerator::remaining_seconds(
                  system::UtcTimestamp::from_unix_seconds(1'750'000'000LL,
                                                          system::TimeSyncSource::Network),
                  30U) == 20U);

}  // namespace gbx::api::security
