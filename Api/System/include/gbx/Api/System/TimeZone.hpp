/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   TimeZone.hpp
 *
 * Layer 2 process, thread, clock, event loop, and shared-memory API header for time zone.
 * Primary types: CivilWeekday, UtcOffsetSign, TimeZoneOffset, ParsedIso8601DateTime.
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
#include <limits>
#include <span>
#include <string_view>

#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::system {

// Civil day-of-week numbering matching Howard Hinnant's proleptic Gregorian calendar (`0 = Sunday`).
enum class CivilWeekday : std::uint8_t {
  Sunday = 0,
  Monday = 1,
  Tuesday = 2,
  Wednesday = 3,
  Thursday = 4,
  Friday = 5,
  Saturday = 6,
};

enum class UtcOffsetSign : std::int8_t {
  NegativeWest = -1,
  PositiveEast = 1,
};

// Standard UTC offset plus active Daylight Saving Time delta in seconds.
struct TimeZoneOffset {
  static constexpr std::int32_t kMinValidOffsetSeconds = -18 * 3600;
  static constexpr std::int32_t kMaxValidOffsetSeconds = 18 * 3600;
  static constexpr std::int32_t kInvalidOffsetSentinel = 0x3FFFFFFF;

  std::int32_t utc_offset_seconds{0};
  std::int32_t dst_offset_seconds{0};
  bool is_dst_active{false};

  [[nodiscard]] static constexpr TimeZoneOffset utc() noexcept {
    return TimeZoneOffset{0, 0, false};
  }

  [[nodiscard]] static constexpr TimeZoneOffset from_seconds(
      std::int32_t standard_offset_seconds, std::int32_t daylight_delta_seconds = 0,
      bool daylight_active = false) noexcept {
    return TimeZoneOffset{standard_offset_seconds, daylight_delta_seconds, daylight_active};
  }

  [[nodiscard]] static constexpr foundation::Status try_make_hm(
      UtcOffsetSign sign, std::uint8_t hours, std::uint8_t minutes, std::uint8_t seconds,
      TimeZoneOffset& out_offset) noexcept {
    if (hours > 18U || minutes >= 60U || seconds >= 60U) {
      return foundation::StatusCode::OutOfRange;
    }
    const std::int32_t magnitude = (static_cast<std::int32_t>(hours) * 3600) +
                                   (static_cast<std::int32_t>(minutes) * 60) +
                                   static_cast<std::int32_t>(seconds);
    if (magnitude > kMaxValidOffsetSeconds) {
      return foundation::StatusCode::OutOfRange;
    }
    const std::int32_t signed_sec = (sign == UtcOffsetSign::NegativeWest) ? -magnitude : magnitude;
    out_offset = TimeZoneOffset{signed_sec, 0, false};
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<TimeZoneOffset> make_checked_hm(
      UtcOffsetSign sign, std::uint8_t hours, std::uint8_t minutes = 0,
      std::uint8_t seconds = 0) noexcept {
    TimeZoneOffset out{};
    const foundation::Status st = try_make_hm(sign, hours, minutes, seconds, out);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return out;
  }

  [[nodiscard]] static constexpr foundation::Status try_from_hours_minutes(
      std::int8_t signed_hours, std::int8_t signed_minutes, TimeZoneOffset& out_offset) noexcept {
    if (signed_hours < -18 || signed_hours > 18 || signed_minutes <= -60 || signed_minutes >= 60) {
      return foundation::StatusCode::OutOfRange;
    }
    if (signed_hours > 0 && signed_minutes < 0) {
      return foundation::StatusCode::InvalidArgument;
    }
    const bool is_negative = (signed_hours < 0) || (signed_hours == 0 && signed_minutes < 0);
    const std::uint8_t abs_hours =
        (signed_hours < 0) ? static_cast<std::uint8_t>(-static_cast<std::int32_t>(signed_hours))
                           : static_cast<std::uint8_t>(signed_hours);
    const std::uint8_t abs_minutes =
        (signed_minutes < 0)
            ? static_cast<std::uint8_t>(-static_cast<std::int32_t>(signed_minutes))
            : static_cast<std::uint8_t>(signed_minutes);
    return try_make_hm(is_negative ? UtcOffsetSign::NegativeWest : UtcOffsetSign::PositiveEast,
                       abs_hours, abs_minutes, 0U, out_offset);
  }

  // Checked hours/minutes constructor supporting negative sub-hour offsets (`(0, -30)` -> `-00:30`)
  // as well as `(-5, 30)` and `(-5, -30)` -> `-05:30`, while rejecting `|minutes| >= 60` or `> 18h`.
  [[nodiscard]] static foundation::Expected<TimeZoneOffset> from_hours_minutes_checked(
      std::int8_t signed_hours, std::int8_t signed_minutes = 0) noexcept {
    TimeZoneOffset out{};
    const foundation::Status st = try_from_hours_minutes(signed_hours, signed_minutes, out);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return out;
  }

  // Pure `constexpr` factory; returns an invalid sentinel (`is_valid() == false`) if
  // `|signed_minutes| >= 60` or total offset exceeds `[-18:00, +18:00]`.
  [[nodiscard]] static constexpr TimeZoneOffset from_hours_minutes(
      std::int8_t signed_hours, std::int8_t signed_minutes = 0) noexcept {
    TimeZoneOffset out{};
    if (!try_from_hours_minutes(signed_hours, signed_minutes, out).is_ok()) {
      return TimeZoneOffset{kInvalidOffsetSentinel, 0, false};
    }
    return out;
  }

  // Overflow-safe total offset in seconds (widened to `int64_t` and saturated to `int32_t`).
  [[nodiscard]] constexpr std::int32_t total_offset_seconds() const noexcept {
    const std::int64_t sum =
        static_cast<std::int64_t>(utc_offset_seconds) +
        (is_dst_active ? static_cast<std::int64_t>(dst_offset_seconds) : 0LL);
    if (sum > static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max())) {
      return std::numeric_limits<std::int32_t>::max();
    }
    if (sum < static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::min())) {
      return std::numeric_limits<std::int32_t>::min();
    }
    return static_cast<std::int32_t>(sum);
  }

  [[nodiscard]] constexpr std::int32_t total_offset_minutes() const noexcept {
    return total_offset_seconds() / 60;
  }

  [[nodiscard]] constexpr foundation::Duration as_duration() const noexcept {
    return foundation::Duration::from_seconds(total_offset_seconds());
  }

  [[nodiscard]] constexpr bool is_valid() const noexcept {
    const std::int64_t sum =
        static_cast<std::int64_t>(utc_offset_seconds) +
        (is_dst_active ? static_cast<std::int64_t>(dst_offset_seconds) : 0LL);
    return sum >= static_cast<std::int64_t>(kMinValidOffsetSeconds) &&
           sum <= static_cast<std::int64_t>(kMaxValidOffsetSeconds);
  }

  // Pure `constexpr` ISO-8601 / RFC-3339 offset formatter into `out_buffer`.
  [[nodiscard]] constexpr foundation::Status try_format_iso8601_into(
      std::span<char> out_buffer, std::size_t& out_written) const noexcept {
    out_written = 0U;
    const std::int32_t total = total_offset_seconds();
    if (total == 0) {
      if (out_buffer.empty()) {
        return foundation::StatusCode::BufferTooSmall;
      }
      out_buffer[0] = 'Z';
      out_written = 1U;
      return foundation::Status::ok();
    }

    const bool negative = total < 0;
    // Unsigned two's-complement magnitude avoids signed negation UB on `INT32_MIN`.
    std::uint32_t abs_sec = negative ? (0U - static_cast<std::uint32_t>(total))
                                     : static_cast<std::uint32_t>(total);
    if (abs_sec > 359'999U) {
      abs_sec = 359'999U;
    }

    const std::uint32_t hours = abs_sec / 3600U;
    const std::uint32_t minutes = (abs_sec % 3600U) / 60U;
    const std::uint32_t seconds = abs_sec % 60U;
    const std::size_t needed = (seconds != 0U) ? 9U : 6U;
    if (out_buffer.size() < needed) {
      return foundation::StatusCode::BufferTooSmall;
    }

    std::size_t pos = 0U;
    out_buffer[pos++] = negative ? '-' : '+';
    out_buffer[pos++] = static_cast<char>('0' + (hours / 10U));
    out_buffer[pos++] = static_cast<char>('0' + (hours % 10U));
    out_buffer[pos++] = ':';
    out_buffer[pos++] = static_cast<char>('0' + (minutes / 10U));
    out_buffer[pos++] = static_cast<char>('0' + (minutes % 10U));
    if (seconds != 0U) {
      out_buffer[pos++] = ':';
      out_buffer[pos++] = static_cast<char>('0' + (seconds / 10U));
      out_buffer[pos++] = static_cast<char>('0' + (seconds % 10U));
    }
    out_written = pos;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Expected<std::size_t> format_iso8601_into(
      std::span<char> out_buffer) const noexcept {
    std::size_t written = 0U;
    const foundation::Status st = try_format_iso8601_into(out_buffer, written);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return written;
  }

  // Formats as ISO-8601 / RFC-3339 suffix (`"Z"`, `"+03:00"`, `"-00:30"`).
  [[nodiscard]] foundation::StaticString<16> format_iso8601() const noexcept {
    std::array<char, 16> scratch{};
    foundation::StaticString<16> out{};
    std::size_t written = 0U;
    if (try_format_iso8601_into(scratch, written).is_ok()) {
      (void)out.assign(std::string_view{scratch.data(), written});
    }
    return out;
  }

  // Pure `constexpr` parser for ISO-8601 / RFC-3339 timezone designators (`"Z"`, `"z"`, `"±HH:MM"`,
  // `"±HHMM"`, `"±HH"`, `"±HH:MM:SS"`, `"±HHMMSS"`).
  [[nodiscard]] static constexpr foundation::Status try_parse_iso8601(
      std::string_view text, TimeZoneOffset& out_offset) noexcept {
    if (text.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (text.size() == 1U && (text[0] == 'Z' || text[0] == 'z')) {
      out_offset = utc();
      return foundation::Status::ok();
    }
    if (text[0] != '+' && text[0] != '-') {
      return foundation::StatusCode::MalformedPayload;
    }
    const UtcOffsetSign sign =
        (text[0] == '-') ? UtcOffsetSign::NegativeWest : UtcOffsetSign::PositiveEast;
    const auto parse_pair = [](std::string_view s, std::size_t idx,
                               std::uint8_t& out_val) constexpr noexcept -> bool {
      if (idx + 2U > s.size()) {
        return false;
      }
      const char c0 = s[idx];
      const char c1 = s[idx + 1U];
      if (c0 < '0' || c0 > '9' || c1 < '0' || c1 > '9') {
        return false;
      }
      out_val = static_cast<std::uint8_t>(((c0 - '0') * 10) + (c1 - '0'));
      return true;
    };

    std::uint8_t hh = 0U;
    std::uint8_t mm = 0U;
    std::uint8_t ss = 0U;

    if (!parse_pair(text, 1U, hh)) {
      return foundation::StatusCode::MalformedPayload;
    }
    if (text.size() == 3U) {
      return try_make_hm(sign, hh, 0U, 0U, out_offset);
    }
    if (text.size() == 5U) {
      if (!parse_pair(text, 3U, mm)) {
        return foundation::StatusCode::MalformedPayload;
      }
      return try_make_hm(sign, hh, mm, 0U, out_offset);
    }
    if (text.size() == 6U && text[3] == ':') {
      if (!parse_pair(text, 4U, mm)) {
        return foundation::StatusCode::MalformedPayload;
      }
      return try_make_hm(sign, hh, mm, 0U, out_offset);
    }
    if (text.size() == 7U) {
      if (!parse_pair(text, 3U, mm) || !parse_pair(text, 5U, ss)) {
        return foundation::StatusCode::MalformedPayload;
      }
      return try_make_hm(sign, hh, mm, ss, out_offset);
    }
    if (text.size() == 9U && text[3] == ':' && text[6] == ':') {
      if (!parse_pair(text, 4U, mm) || !parse_pair(text, 7U, ss)) {
        return foundation::StatusCode::MalformedPayload;
      }
      return try_make_hm(sign, hh, mm, ss, out_offset);
    }
    return foundation::StatusCode::MalformedPayload;
  }

  [[nodiscard]] static foundation::Expected<TimeZoneOffset> parse_iso8601(
      std::string_view text) noexcept {
    TimeZoneOffset out{};
    const foundation::Status st = try_parse_iso8601(text, out);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return out;
  }

  [[nodiscard]] constexpr bool operator==(const TimeZoneOffset&) const noexcept = default;
};

struct ParsedIso8601DateTime;

// Broken-down proleptic Gregorian date-time with UB-free `constexpr` Howard Hinnant
// `days_from_civil` / `civil_from_days` conversions and RFC-3339 / ISO-8601 parsing & formatting.
struct CivilDateTime {
  static constexpr std::int64_t kSecondsPerDay = 86'400LL;
  static constexpr std::int64_t kMinEpochDays = -784'353'015'833LL;  // INT32_MIN-01-01
  static constexpr std::int64_t kMaxEpochDays = 784'351'576'776LL;   // INT32_MAX-12-31
  static constexpr std::int64_t kMinLocalSeconds = kMinEpochDays * kSecondsPerDay;
  static constexpr std::int64_t kMaxLocalSeconds =
      (kMaxEpochDays * kSecondsPerDay) + (kSecondsPerDay - 1LL);

  std::int32_t year{1970};
  std::uint8_t month{1};      // 1..12
  std::uint8_t day{1};        // 1..31
  std::uint8_t hour{0};       // 0..23
  std::uint8_t minute{0};     // 0..59
  std::uint8_t second{0};     // 0..59
  std::uint32_t nanosecond{0};
  std::uint8_t weekday{4};    // 0 = Sunday .. 6 = Saturday (1970-01-01 = Thursday = 4)
  std::uint16_t yearday{1};   // 1..366 (Jan 1 = 1)

  [[nodiscard]] static constexpr bool is_leap_year(std::int32_t target_year) noexcept {
    return ((target_year % 4) == 0) && (((target_year % 100) != 0) || ((target_year % 400) == 0));
  }

  [[nodiscard]] static constexpr std::uint8_t days_in_month(std::int32_t target_year,
                                                            std::uint8_t target_month) noexcept {
    constexpr std::uint8_t kMonthLengths[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (target_month < 1U || target_month > 12U) {
      return 0U;
    }
    if (target_month == 2U && is_leap_year(target_year)) {
      return 29U;
    }
    return kMonthLengths[target_month - 1U];
  }

  // Howard Hinnant `days_from_civil`: returns signed days relative to Unix epoch 1970-01-01.
  [[nodiscard]] static constexpr std::int64_t days_from_civil(
      std::int32_t civil_year, std::uint8_t civil_month, std::uint8_t civil_day) noexcept {
    const std::int64_t shifted_year =
        static_cast<std::int64_t>(civil_year) - (civil_month <= 2U ? 1LL : 0LL);
    const std::int64_t era =
        (shifted_year >= 0 ? shifted_year : shifted_year - 399LL) / 400LL;
    const auto year_of_era = static_cast<std::uint32_t>(shifted_year - (era * 400LL));
    const std::uint32_t march_month =
        (civil_month > 2U) ? (static_cast<std::uint32_t>(civil_month) - 3U)
                           : (static_cast<std::uint32_t>(civil_month) + 9U);
    const std::uint32_t march_doy =
        ((153U * march_month + 2U) / 5U) + static_cast<std::uint32_t>(civil_day) - 1U;
    const std::uint32_t day_of_era =
        (year_of_era * 365U) + (year_of_era / 4U) - (year_of_era / 100U) + march_doy;
    return (era * 146097LL) + static_cast<std::int64_t>(day_of_era) - 719468LL;
  }

  [[nodiscard]] static constexpr std::uint8_t weekday_from_days(std::int64_t epoch_days) noexcept {
    return static_cast<std::uint8_t>(
        epoch_days >= -4LL ? ((epoch_days + 4LL) % 7LL) : (((epoch_days + 5LL) % 7LL) + 6LL));
  }

  [[nodiscard]] static constexpr std::uint16_t yearday_from_civil(
      std::int32_t civil_year, std::uint8_t civil_month, std::uint8_t civil_day) noexcept {
    constexpr std::uint16_t kCumulativeDaysCommon[12] = {
        0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334,
    };
    if (civil_month < 1U || civil_month > 12U || civil_day < 1U) {
      return 0U;
    }
    std::uint16_t ordinal =
        static_cast<std::uint16_t>(kCumulativeDaysCommon[civil_month - 1U] + civil_day);
    if (civil_month > 2U && is_leap_year(civil_year)) {
      ++ordinal;
    }
    return ordinal;
  }

  // Howard Hinnant `civil_from_days`: saturates `epoch_days` to `int32_t` year bounds so even
  // extreme inputs never trigger signed overflow UB.
  [[nodiscard]] static constexpr CivilDateTime civil_from_days(std::int64_t epoch_days) noexcept {
    std::int64_t clamped_days = epoch_days;
    if (clamped_days < kMinEpochDays) {
      clamped_days = kMinEpochDays;
    } else if (clamped_days > kMaxEpochDays) {
      clamped_days = kMaxEpochDays;
    }

    const std::int64_t shifted = clamped_days + 719468LL;
    const std::int64_t era =
        (shifted >= 0 ? shifted : shifted - 146096LL) / 146097LL;
    const auto day_of_era = static_cast<std::uint32_t>(shifted - (era * 146097LL));
    const std::uint32_t year_of_era =
        (day_of_era - (day_of_era / 1460U) + (day_of_era / 36524U) - (day_of_era / 146096U)) /
        365U;
    const std::int64_t march_year = static_cast<std::int64_t>(year_of_era) + (era * 400LL);
    const std::uint32_t march_doy =
        day_of_era - ((365U * year_of_era) + (year_of_era / 4U) - (year_of_era / 100U));
    const std::uint32_t march_month = ((5U * march_doy) + 2U) / 153U;
    const auto computed_day =
        static_cast<std::uint8_t>(march_doy - (((153U * march_month) + 2U) / 5U) + 1U);
    const auto computed_month =
        static_cast<std::uint8_t>(march_month < 10U ? (march_month + 3U) : (march_month - 9U));
    const auto computed_year =
        static_cast<std::int32_t>(march_year + (computed_month <= 2U ? 1LL : 0LL));

    CivilDateTime result{};
    result.year = computed_year;
    result.month = computed_month;
    result.day = computed_day;
    result.weekday = weekday_from_days(clamped_days);
    result.yearday = yearday_from_civil(computed_year, computed_month, computed_day);
    return result;
  }

  // Converts a UTC timestamp into local broken-down civil time using `offset`, saturating cleanly
  // at `int32_t` proleptic Gregorian year limits without signed overflow UB when `utc` is saturated.
  [[nodiscard]] static constexpr CivilDateTime from_utc(
      const UtcTimestamp& utc, TimeZoneOffset offset = TimeZoneOffset::utc()) noexcept {
    const std::int64_t off_sec = static_cast<std::int64_t>(offset.total_offset_seconds());
    std::int64_t local_seconds = 0LL;
    if (off_sec >= 0LL) {
      if (utc.unix_seconds > kMaxLocalSeconds - off_sec) {
        local_seconds = kMaxLocalSeconds;
      } else if (utc.unix_seconds < kMinLocalSeconds - off_sec) {
        local_seconds = kMinLocalSeconds;
      } else {
        local_seconds = utc.unix_seconds + off_sec;
      }
    } else {
      if (utc.unix_seconds < kMinLocalSeconds - off_sec) {
        local_seconds = kMinLocalSeconds;
      } else if (utc.unix_seconds > kMaxLocalSeconds - off_sec) {
        local_seconds = kMaxLocalSeconds;
      } else {
        local_seconds = utc.unix_seconds + off_sec;
      }
    }

    std::int64_t epoch_days = local_seconds / kSecondsPerDay;
    std::int64_t seconds_of_day = local_seconds % kSecondsPerDay;
    if (seconds_of_day < 0) {
      --epoch_days;
      seconds_of_day += kSecondsPerDay;
    }

    CivilDateTime dt = civil_from_days(epoch_days);
    dt.hour = static_cast<std::uint8_t>(seconds_of_day / 3600LL);
    dt.minute = static_cast<std::uint8_t>((seconds_of_day % 3600LL) / 60LL);
    dt.second = static_cast<std::uint8_t>(seconds_of_day % 60LL);
    dt.nanosecond = (utc.nanoseconds < 1'000'000'000U) ? utc.nanoseconds : 999'999'999U;
    return dt;
  }

  [[nodiscard]] static constexpr foundation::Status try_make_checked(
      std::int32_t civil_year, std::uint8_t civil_month, std::uint8_t civil_day,
      std::uint8_t civil_hour, std::uint8_t civil_minute, std::uint8_t civil_second,
      std::uint32_t civil_nanosecond, CivilDateTime& out_dt) noexcept {
    const std::uint8_t max_day = days_in_month(civil_year, civil_month);
    if (max_day == 0U || civil_day < 1U || civil_day > max_day || civil_hour > 23U ||
        civil_minute > 59U || civil_second > 59U || civil_nanosecond >= 1'000'000'000U) {
      return foundation::StatusCode::OutOfRange;
    }
    const std::int64_t epoch_days = days_from_civil(civil_year, civil_month, civil_day);
    out_dt = CivilDateTime{};
    out_dt.year = civil_year;
    out_dt.month = civil_month;
    out_dt.day = civil_day;
    out_dt.hour = civil_hour;
    out_dt.minute = civil_minute;
    out_dt.second = civil_second;
    out_dt.nanosecond = civil_nanosecond;
    out_dt.weekday = weekday_from_days(epoch_days);
    out_dt.yearday = yearday_from_civil(civil_year, civil_month, civil_day);
    return foundation::Status::ok();
  }

  // Constructs and normalizes weekday/yearday for an explicit Y-M-D H:M:S tuple.
  [[nodiscard]] static foundation::Expected<CivilDateTime> make_checked(
      std::int32_t civil_year, std::uint8_t civil_month, std::uint8_t civil_day,
      std::uint8_t civil_hour = 0, std::uint8_t civil_minute = 0, std::uint8_t civil_second = 0,
      std::uint32_t civil_nanosecond = 0) noexcept {
    CivilDateTime dt{};
    const foundation::Status st = try_make_checked(civil_year, civil_month, civil_day, civil_hour,
                                                   civil_minute, civil_second, civil_nanosecond,
                                                   dt);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return dt;
  }

  [[nodiscard]] constexpr bool is_valid() const noexcept {
    const std::uint8_t max_day = days_in_month(year, month);
    return max_day != 0U && day >= 1U && day <= max_day && hour <= 23U && minute <= 59U &&
           second <= 59U && nanosecond < 1'000'000'000U;
  }

  [[nodiscard]] constexpr CivilWeekday civil_weekday() const noexcept {
    return static_cast<CivilWeekday>(weekday % 7U);
  }

  // Converts this local civil date-time back to a UTC timestamp given `offset`.
  [[nodiscard]] constexpr UtcTimestamp to_utc(
      TimeZoneOffset offset = TimeZoneOffset::utc(),
      TimeSyncSource source = TimeSyncSource::Manual) const noexcept {
    const std::int64_t epoch_days = days_from_civil(year, month, day);
    const std::int64_t local_seconds =
        (epoch_days * kSecondsPerDay) + (static_cast<std::int64_t>(hour) * 3600LL) +
        (static_cast<std::int64_t>(minute) * 60LL) + static_cast<std::int64_t>(second);
    const std::int64_t utc_seconds =
        local_seconds - static_cast<std::int64_t>(offset.total_offset_seconds());
    const std::uint32_t norm_ns = (nanosecond < 1'000'000'000U) ? nanosecond : 999'999'999U;
    return UtcTimestamp{utc_seconds, norm_ns, source, 0U};
  }

  // Pure `constexpr` UB-free ISO-8601 / RFC-3339 formatter into `out_buffer`.
  // Uses 4-digit zero-padded `YYYY` (or `-YYYY`) when `|year| <= 9999`, and ISO-8601 expanded
  // signed years (`+YYYYY...` / `-YYYYY...`, up to 10 digits) when `|year| > 9999` (including
  // `INT32_MIN` without signed negation UB or silent 4-digit truncation).
  [[nodiscard]] constexpr foundation::Status try_format_iso8601_into(
      std::span<char> out_buffer, std::size_t& out_written,
      TimeZoneOffset offset = TimeZoneOffset::utc(),
      bool include_nanoseconds = false) const noexcept {
    out_written = 0U;
    std::array<char, 48> tmp{};
    std::size_t pos = 0U;

    const bool negative_year = (year < 0);
    const std::uint32_t abs_year = negative_year ? (0U - static_cast<std::uint32_t>(year))
                                                 : static_cast<std::uint32_t>(year);
    if (abs_year <= 9999U) {
      if (negative_year) {
        tmp[pos++] = '-';
      }
      tmp[pos++] = static_cast<char>('0' + ((abs_year / 1000U) % 10U));
      tmp[pos++] = static_cast<char>('0' + ((abs_year / 100U) % 10U));
      tmp[pos++] = static_cast<char>('0' + ((abs_year / 10U) % 10U));
      tmp[pos++] = static_cast<char>('0' + (abs_year % 10U));
    } else {
      tmp[pos++] = negative_year ? '-' : '+';
      std::array<char, 10> rev_digits{};
      std::size_t digit_count = 0U;
      std::uint32_t rem = abs_year;
      while (rem > 0U) {
        rev_digits[digit_count++] = static_cast<char>('0' + (rem % 10U));
        rem /= 10U;
      }
      while (digit_count > 0U) {
        tmp[pos++] = rev_digits[--digit_count];
      }
    }

    const auto append_two = [&tmp, &pos](std::uint32_t val) constexpr noexcept {
      tmp[pos++] = static_cast<char>('0' + ((val / 10U) % 10U));
      tmp[pos++] = static_cast<char>('0' + (val % 10U));
    };

    tmp[pos++] = '-';
    append_two(month);
    tmp[pos++] = '-';
    append_two(day);
    tmp[pos++] = 'T';
    append_two(hour);
    tmp[pos++] = ':';
    append_two(minute);
    tmp[pos++] = ':';
    append_two(second);

    if (include_nanoseconds) {
      tmp[pos++] = '.';
      std::uint32_t ns = (nanosecond < 1'000'000'000U) ? nanosecond : 999'999'999U;
      for (std::size_t idx = 9U; idx > 0U; --idx) {
        tmp[pos + idx - 1U] = static_cast<char>('0' + (ns % 10U));
        ns /= 10U;
      }
      pos += 9U;
    }

    std::size_t off_written = 0U;
    const foundation::Status off_st = offset.try_format_iso8601_into(
        std::span<char>{tmp.data() + pos, tmp.size() - pos}, off_written);
    if (!off_st.is_ok()) {
      return off_st;
    }
    pos += off_written;

    if (out_buffer.size() < pos) {
      return foundation::StatusCode::BufferTooSmall;
    }
    for (std::size_t i = 0U; i < pos; ++i) {
      out_buffer[i] = tmp[i];
    }
    out_written = pos;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Expected<std::size_t> format_iso8601_into(
      std::span<char> out_buffer, TimeZoneOffset offset = TimeZoneOffset::utc(),
      bool include_nanoseconds = false) const noexcept {
    std::size_t written = 0U;
    const foundation::Status st =
        try_format_iso8601_into(out_buffer, written, offset, include_nanoseconds);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return written;
  }

  // Formats as ISO-8601 / RFC-3339 `YYYY-MM-DDTHH:MM:SS[.nnnnnnnnn]` + timezone suffix.
  [[nodiscard]] foundation::StaticString<48> format_iso8601(
      TimeZoneOffset offset = TimeZoneOffset::utc(),
      bool include_nanoseconds = false) const noexcept {
    std::array<char, 48> scratch{};
    foundation::StaticString<48> out{};
    std::size_t written = 0U;
    if (try_format_iso8601_into(scratch, written, offset, include_nanoseconds).is_ok()) {
      (void)out.assign(std::string_view{scratch.data(), written});
    }
    return out;
  }

  [[nodiscard]] static constexpr foundation::Status try_parse_local_iso8601(
      std::string_view text, CivilDateTime& out_dt) noexcept;

  [[nodiscard]] static foundation::Expected<CivilDateTime> parse_local_iso8601(
      std::string_view text) noexcept;

  [[nodiscard]] static constexpr foundation::Status try_parse_iso8601(
      std::string_view text, ParsedIso8601DateTime& out_parsed,
      TimeSyncSource source = TimeSyncSource::Manual) noexcept;

  // Parses a full RFC-3339 / ISO-8601 timestamp with timezone designator (`Z` or `±HH:MM`...).
  [[nodiscard]] static foundation::Expected<ParsedIso8601DateTime> parse_iso8601(
      std::string_view text, TimeSyncSource source = TimeSyncSource::Manual) noexcept;

  [[nodiscard]] constexpr std::strong_ordering operator<=>(
      const CivilDateTime& other) const noexcept {
    if (const auto cmp = (year <=> other.year); cmp != 0) return cmp;
    if (const auto cmp = (month <=> other.month); cmp != 0) return cmp;
    if (const auto cmp = (day <=> other.day); cmp != 0) return cmp;
    if (const auto cmp = (hour <=> other.hour); cmp != 0) return cmp;
    if (const auto cmp = (minute <=> other.minute); cmp != 0) return cmp;
    if (const auto cmp = (second <=> other.second); cmp != 0) return cmp;
    return nanosecond <=> other.nanosecond;
  }

  [[nodiscard]] constexpr bool operator==(const CivilDateTime& other) const noexcept {
    return (*this <=> other) == 0;
  }
};

struct ParsedIso8601DateTime {
  CivilDateTime local_datetime{};
  TimeZoneOffset offset{TimeZoneOffset::utc()};
  UtcTimestamp utc_timestamp{};
};

namespace detail {

[[nodiscard]] constexpr foundation::Status parse_iso8601_prefix(
    std::string_view text, CivilDateTime& out_dt, std::size_t& out_consumed) noexcept {
  if (text.size() < 19U) {
    return foundation::StatusCode::MalformedPayload;
  }

  std::size_t cursor = 0U;
  bool has_sign = false;
  bool negative_year = false;
  if (text[0] == '+' || text[0] == '-') {
    has_sign = true;
    negative_year = (text[0] == '-');
    cursor = 1U;
  }

  std::uint64_t raw_year = 0ULL;
  std::size_t year_digits = 0U;
  while (cursor < text.size() && text[cursor] >= '0' && text[cursor] <= '9') {
    if (year_digits >= 10U) {
      return foundation::StatusCode::OutOfRange;
    }
    raw_year = (raw_year * 10ULL) + static_cast<std::uint64_t>(text[cursor] - '0');
    ++cursor;
    ++year_digits;
  }

  if ((!has_sign && year_digits != 4U) || (has_sign && year_digits < 4U)) {
    return foundation::StatusCode::MalformedPayload;
  }

  std::int32_t parsed_year = 0;
  if (negative_year) {
    constexpr std::uint64_t kMaxNegMag = 2'147'483'648ULL;
    if (raw_year > kMaxNegMag) {
      return foundation::StatusCode::OutOfRange;
    }
    parsed_year = (raw_year == kMaxNegMag) ? std::numeric_limits<std::int32_t>::min()
                                           : -static_cast<std::int32_t>(raw_year);
  } else {
    if (raw_year > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())) {
      return foundation::StatusCode::OutOfRange;
    }
    parsed_year = static_cast<std::int32_t>(raw_year);
  }

  const auto read_two = [&text](std::size_t idx, std::uint8_t& out) constexpr noexcept -> bool {
    if (idx + 2U > text.size()) {
      return false;
    }
    const char c0 = text[idx];
    const char c1 = text[idx + 1U];
    if (c0 < '0' || c0 > '9' || c1 < '0' || c1 > '9') {
      return false;
    }
    out = static_cast<std::uint8_t>(((c0 - '0') * 10) + (c1 - '0'));
    return true;
  };

  if (cursor + 15U > text.size() || text[cursor] != '-' || text[cursor + 3U] != '-') {
    return foundation::StatusCode::MalformedPayload;
  }
  const char sep = text[cursor + 6U];
  if ((sep != 'T' && sep != 't' && sep != ' ') || text[cursor + 9U] != ':' ||
      text[cursor + 12U] != ':') {
    return foundation::StatusCode::MalformedPayload;
  }

  std::uint8_t mm = 0U;
  std::uint8_t dd = 0U;
  std::uint8_t hh = 0U;
  std::uint8_t min = 0U;
  std::uint8_t sec = 0U;
  if (!read_two(cursor + 1U, mm) || !read_two(cursor + 4U, dd) || !read_two(cursor + 7U, hh) ||
      !read_two(cursor + 10U, min) || !read_two(cursor + 13U, sec)) {
    return foundation::StatusCode::MalformedPayload;
  }
  cursor += 15U;

  std::uint32_t nanos = 0U;
  if (cursor < text.size() && (text[cursor] == '.' || text[cursor] == ',')) {
    ++cursor;
    std::size_t frac_digits = 0U;
    std::uint32_t scale = 100'000'000U;
    while (cursor < text.size() && text[cursor] >= '0' && text[cursor] <= '9') {
      if (scale > 0U) {
        nanos += static_cast<std::uint32_t>(text[cursor] - '0') * scale;
        scale /= 10U;
      }
      ++cursor;
      ++frac_digits;
    }
    if (frac_digits == 0U) {
      return foundation::StatusCode::MalformedPayload;
    }
  }

  out_consumed = cursor;
  return CivilDateTime::try_make_checked(parsed_year, mm, dd, hh, min, sec, nanos, out_dt);
}

[[nodiscard]] constexpr bool test_constexpr_iso8601_roundtrip() noexcept {
  ParsedIso8601DateTime p1{};
  if (!CivilDateTime::try_parse_iso8601("2026-12-20T11:19:46+03:00", p1).is_ok()) {
    return false;
  }
  if (p1.local_datetime.year != 2026 || p1.local_datetime.hour != 11 ||
      p1.offset.total_offset_seconds() != 3 * 3600) {
    return false;
  }

  ParsedIso8601DateTime p_neg_subhour{};
  if (!CivilDateTime::try_parse_iso8601("1970-01-01T00:00:00-00:30", p_neg_subhour).is_ok()) {
    return false;
  }
  if (p_neg_subhour.offset.total_offset_seconds() != -1800 ||
      p_neg_subhour.utc_timestamp.unix_seconds != 1800) {
    return false;
  }

  ParsedIso8601DateTime p_nano{};
  if (!CivilDateTime::try_parse_iso8601("2026-12-20T08:19:46.123456789Z", p_nano).is_ok()) {
    return false;
  }
  if (p_nano.utc_timestamp.nanoseconds != 123'456'789U) {
    return false;
  }

  ParsedIso8601DateTime p_invalid{};
  if (CivilDateTime::try_parse_iso8601("2025-02-29T00:00:00Z", p_invalid).is_ok()) {
    return false;
  }

  // Verify INT32_MIN year formatting and parsing without UB or 4-digit truncation.
  CivilDateTime min_year_dt{};
  min_year_dt.year = std::numeric_limits<std::int32_t>::min();
  min_year_dt.month = 1;
  min_year_dt.day = 1;
  std::array<char, 48> buf{};
  std::size_t written = 0U;
  if (!min_year_dt.try_format_iso8601_into(buf, written, TimeZoneOffset::from_hours_minutes(0, -30))
           .is_ok()) {
    return false;
  }
  const std::string_view formatted{buf.data(), written};
  if (formatted != "-2147483648-01-01T00:00:00-00:30") {
    return false;
  }
  ParsedIso8601DateTime p_min_year{};
  if (!CivilDateTime::try_parse_iso8601(formatted, p_min_year).is_ok()) {
    return false;
  }
  return p_min_year.local_datetime.year == std::numeric_limits<std::int32_t>::min();
}

}  // namespace detail

constexpr foundation::Status CivilDateTime::try_parse_local_iso8601(
    std::string_view text, CivilDateTime& out_dt) noexcept {
  std::size_t consumed = 0U;
  const foundation::Status st = detail::parse_iso8601_prefix(text, out_dt, consumed);
  if (!st.is_ok()) {
    return st;
  }
  if (consumed != text.size()) {
    return foundation::StatusCode::MalformedPayload;
  }
  return foundation::Status::ok();
}

inline foundation::Expected<CivilDateTime> CivilDateTime::parse_local_iso8601(
    std::string_view text) noexcept {
  CivilDateTime dt{};
  const foundation::Status st = try_parse_local_iso8601(text, dt);
  if (!st.is_ok()) {
    return foundation::unexpected(st);
  }
  return dt;
}

constexpr foundation::Status CivilDateTime::try_parse_iso8601(
    std::string_view text, ParsedIso8601DateTime& out_parsed, TimeSyncSource source) noexcept {
  std::size_t consumed = 0U;
  CivilDateTime dt{};
  const foundation::Status st = detail::parse_iso8601_prefix(text, dt, consumed);
  if (!st.is_ok()) {
    return st;
  }
  if (consumed >= text.size()) {
    return foundation::StatusCode::MalformedPayload;
  }
  TimeZoneOffset off{};
  const foundation::Status off_st = TimeZoneOffset::try_parse_iso8601(text.substr(consumed), off);
  if (!off_st.is_ok()) {
    return off_st;
  }
  out_parsed.local_datetime = dt;
  out_parsed.offset = off;
  out_parsed.utc_timestamp = dt.to_utc(off, source);
  return foundation::Status::ok();
}

inline foundation::Expected<ParsedIso8601DateTime> CivilDateTime::parse_iso8601(
    std::string_view text, TimeSyncSource source) noexcept {
  ParsedIso8601DateTime parsed{};
  const foundation::Status st = try_parse_iso8601(text, parsed, source);
  if (!st.is_ok()) {
    return foundation::unexpected(st);
  }
  return parsed;
}

// Named user-space and kernel timezone configuration (`"UTC"`, `"Europe/Moscow"`, `"UTC+03:00"`).
class TimeZone {
 public:
  static constexpr std::size_t kMaxIdentifierBytes = 31;

  TimeZone() noexcept { identifier_.assign("UTC"); }

  TimeZone(std::string_view zone_identifier, TimeZoneOffset zone_offset) noexcept
      : offset_(zone_offset) {
    if (!zone_identifier.empty()) {
      identifier_.assign(zone_identifier);
    } else {
      identifier_.assign("UTC");
    }
  }

  [[nodiscard]] static TimeZone utc() noexcept { return TimeZone{"UTC", TimeZoneOffset::utc()}; }

  [[nodiscard]] static foundation::Expected<TimeZone> from_fixed_offset(
      std::string_view zone_identifier, TimeZoneOffset zone_offset) noexcept {
    if (!zone_offset.is_valid()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    return TimeZone{zone_identifier, zone_offset};
  }

  [[nodiscard]] static foundation::Expected<UtcTimestamp> parse_iso8601_utc(
      std::string_view iso8601_text, TimeSyncSource source = TimeSyncSource::Manual) noexcept {
    const auto parsed = CivilDateTime::parse_iso8601(iso8601_text, source);
    if (!parsed.has_value()) {
      return foundation::unexpected(parsed.error());
    }
    return parsed.value().utc_timestamp;
  }

  // Queries the active kernel-wide timezone configuration via the System Call Gate.
  [[nodiscard]] static foundation::Expected<TimeZone> current() noexcept;

  // Updates the active kernel-wide timezone configuration (requires `ClockSet` capability).
  [[nodiscard]] static foundation::Status set_current(const TimeZone& new_zone) noexcept;

  [[nodiscard]] std::string_view identifier() const noexcept { return identifier_.view(); }
  [[nodiscard]] constexpr TimeZoneOffset offset() const noexcept { return offset_; }

  [[nodiscard]] constexpr CivilDateTime to_local(const UtcTimestamp& utc_timestamp) const noexcept {
    return CivilDateTime::from_utc(utc_timestamp, offset_);
  }

  [[nodiscard]] constexpr UtcTimestamp to_utc(
      const CivilDateTime& local_datetime,
      TimeSyncSource source = TimeSyncSource::Manual) const noexcept {
    return local_datetime.to_utc(offset_, source);
  }

 private:
  TimeZoneOffset offset_{};
  foundation::StaticString<kMaxIdentifierBytes> identifier_{};
};

// Compile-time verification of proleptic Gregorian calendar, negative sub-hour offsets,
// signed-overflow saturation (`INT64_MAX`/`INT64_MIN`/`INT32_MIN`), and RFC-3339 round-trips.
static_assert(CivilDateTime::days_from_civil(1970, 1, 1) == 0);
static_assert(CivilDateTime::days_from_civil(1969, 12, 31) == -1);
static_assert(CivilDateTime::days_from_civil(2000, 2, 29) == 11016);
static_assert(CivilDateTime::days_from_civil(std::numeric_limits<std::int32_t>::min(), 1, 1) ==
              CivilDateTime::kMinEpochDays);
static_assert(CivilDateTime::days_from_civil(std::numeric_limits<std::int32_t>::max(), 12, 31) ==
              CivilDateTime::kMaxEpochDays);
static_assert(CivilDateTime::civil_from_days(0).year == 1970);
static_assert(CivilDateTime::civil_from_days(0).month == 1);
static_assert(CivilDateTime::civil_from_days(0).day == 1);
static_assert(CivilDateTime::civil_from_days(0).weekday == 4);
static_assert(CivilDateTime::civil_from_days(0).yearday == 1);
static_assert(CivilDateTime::civil_from_days(11016).year == 2000);
static_assert(CivilDateTime::civil_from_days(11016).month == 2);
static_assert(CivilDateTime::civil_from_days(11016).day == 29);
static_assert(CivilDateTime::civil_from_days(11016).yearday == 60);
static_assert(TimeZoneOffset::from_hours_minutes(0, -30).total_offset_seconds() == -1800);
static_assert(TimeZoneOffset::from_hours_minutes(-5, 30).total_offset_seconds() == -19800);
static_assert(TimeZoneOffset::from_hours_minutes(-5, -30).total_offset_seconds() == -19800);
static_assert(!TimeZoneOffset::from_hours_minutes(0, 60).is_valid());
static_assert(TimeZoneOffset{std::numeric_limits<std::int32_t>::max(), 3600, true}
                  .total_offset_seconds() == std::numeric_limits<std::int32_t>::max());
static_assert(
    CivilDateTime::from_utc(UtcTimestamp::from_unix_seconds(std::numeric_limits<std::int64_t>::max()),
                            TimeZoneOffset::from_hours_minutes(18))
        .year == std::numeric_limits<std::int32_t>::max());
static_assert(
    CivilDateTime::from_utc(UtcTimestamp::from_unix_seconds(std::numeric_limits<std::int64_t>::min()),
                            TimeZoneOffset::from_hours_minutes(-18))
        .year == std::numeric_limits<std::int32_t>::min());
static_assert(
    CivilDateTime::from_utc(UtcTimestamp::from_unix_seconds(0),
                            TimeZoneOffset::from_hours_minutes(3))
        .hour == 3);
static_assert(
    CivilDateTime::from_utc(UtcTimestamp::from_unix_seconds(0),
                            TimeZoneOffset::from_hours_minutes(-3))
        .year == 1969);
static_assert(detail::test_constexpr_iso8601_roundtrip());

}  // namespace gbx::api::system
