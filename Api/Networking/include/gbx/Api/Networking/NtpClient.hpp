/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   NtpClient.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for ntp client.
 * Primary types: NtpLeapIndicator, NtpAssociationMode, NtpTimestamp64, NtpParsedResponse.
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

#include "gbx/Api/Networking/NetworkingError.hpp"
#include "gbx/Api/Networking/SocketEndpoint.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::networking {

// RFC 5905 §7.3 two-bit Leap Indicator (`LI`).
enum class NtpLeapIndicator : std::uint8_t {
  NoWarning = 0,
  LastMinuteHas61Seconds = 1,
  LastMinuteHas59Seconds = 2,
  AlarmClockNotSynchronized = 3,
};

// RFC 5905 §7.3 three-bit association mode (`Mode`).
enum class NtpAssociationMode : std::uint8_t {
  Reserved = 0,
  SymmetricActive = 1,
  SymmetricPassive = 2,
  Client = 3,
  Server = 4,
  Broadcast = 5,
  ControlMessage = 6,
  PrivateUse = 7,
};

// RFC 5905 64-bit unsigned fixed-point NTP timestamp (32-bit seconds relative to prime epoch
// `1900-01-01T00:00:00Z` + 32-bit fractional seconds in units of `2^-32` s).
// Handles RFC 4330 §3 / NTP Era 1 rollover (`2036-02-07T06:28:16Z`) deterministically using a
// `2024-01-01` plausibility pivot so Gearbox6 devices remain immune to 2036 wrap-around.
struct NtpTimestamp64 {
  // Seconds between NTP Era 0 (`1900-01-01T00:00:00Z`) and Unix Epoch (`1970-01-01T00:00:00Z`).
  static constexpr std::uint64_t kNtpToUnixEpochOffsetSeconds = 2'208'988'800ULL;
  // NTP Era 0 seconds value at `2024-01-01T00:00:00Z` (`1704067200 + 2208988800 == 3913056000`).
  // Any valid synchronized wall-clock `seconds < kEra0Pivot2024Seconds` belongs to NTP Era 1
  // (`2036-02-07 .. 2104+`, adding `2^32 == 4'294'967'296` seconds).
  static constexpr std::uint32_t kEra0Pivot2024Seconds = 3'913'056'000U;
  static constexpr std::uint64_t kNtpEraSpanSeconds = 4'294'967'296ULL;

  std::uint32_t seconds{0U};
  std::uint32_t fraction{0U};

  [[nodiscard]] constexpr bool is_zero() const noexcept {
    return seconds == 0U && fraction == 0U;
  }

  [[nodiscard]] constexpr system::UtcTimestamp to_utc_timestamp(
      std::uint32_t estimated_drift_ms = 0U) const noexcept {
    const std::uint64_t full_ntp_seconds =
        (seconds >= kEra0Pivot2024Seconds)
            ? static_cast<std::uint64_t>(seconds)
            : (static_cast<std::uint64_t>(seconds) + kNtpEraSpanSeconds);
    const auto unix_sec =
        static_cast<std::int64_t>(full_ntp_seconds - kNtpToUnixEpochOffsetSeconds);
    const auto nanos = static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(fraction) * 1'000'000'000ULL) >> 32U);
    return system::UtcTimestamp{
        unix_sec,
        nanos,
        system::TimeSyncSource::Network,
        estimated_drift_ms,
    };
  }

  [[nodiscard]] static constexpr NtpTimestamp64 from_utc_timestamp(
      const system::UtcTimestamp& utc) noexcept {
    if (utc.unix_seconds < 0LL) {
      return NtpTimestamp64{};
    }
    const std::uint64_t total_ntp_sec =
        static_cast<std::uint64_t>(utc.unix_seconds) + kNtpToUnixEpochOffsetSeconds;
    const auto clamped_ns = (utc.nanoseconds < 1'000'000'000U) ? utc.nanoseconds : 999'999'999U;
    const auto frac =
        static_cast<std::uint32_t>((static_cast<std::uint64_t>(clamped_ns) << 32U) /
                                   1'000'000'000ULL);
    return NtpTimestamp64{
        static_cast<std::uint32_t>(total_ntp_sec & 0xFFFF'FFFFULL),
        frac,
    };
  }

  [[nodiscard]] constexpr bool operator==(const NtpTimestamp64&) const noexcept = default;
};

struct NtpParsedResponse {
  NtpLeapIndicator leap_indicator{NtpLeapIndicator::NoWarning};
  std::uint8_t version{4U};
  NtpAssociationMode mode{NtpAssociationMode::Server};
  std::uint8_t stratum{0U};
  std::int8_t poll_log2_seconds{0};
  std::int8_t precision_log2_seconds{0};
  foundation::Duration root_delay{foundation::Duration::zero()};
  foundation::Duration root_dispersion{foundation::Duration::zero()};
  std::array<char, 4U> reference_id_ascii{};
  NtpTimestamp64 reference_timestamp{};
  NtpTimestamp64 origin_timestamp{};
  NtpTimestamp64 receive_timestamp{};
  NtpTimestamp64 transmit_timestamp{};

  [[nodiscard]] constexpr std::string_view kiss_or_ref_code() const noexcept {
    std::size_t len = 0U;
    while (len < 4U && reference_id_ascii[len] != '\0') {
      ++len;
    }
    return std::string_view{reference_id_ascii.data(), len};
  }
};

struct NtpRoundTripEstimate {
  system::UtcTimestamp synchronized_utc{};
  foundation::Duration clock_offset{foundation::Duration::zero()};
  foundation::Duration round_trip_delay{foundation::Duration::zero()};
  foundation::Duration root_dispersion{foundation::Duration::zero()};
};

// Pure `constexpr` RFC 5905 / RFC 4330 48-byte SNTPv4 wire codec, anti-spoofing origin-cookie
// validator, Kiss-o'-Death detector, and four-timestamp clock offset calculator.
class NtpWireCodec {
 public:
  static constexpr std::size_t kPacketBytes = 48U;
  static constexpr std::uint16_t kDefaultUdpPort = 123U;

  NtpWireCodec() = delete;

  // Encodes a 48-byte SNTPv4 client request (`LI=0, VN=4, Mode=3`) carrying a random 64-bit
  // `client_transmit_cookie` in the Transmit Timestamp field (`bytes 40..47`) per RFC 5905 §7.3
  // to prevent off-path UDP response spoofing and linkability tracking.
  [[nodiscard]] static constexpr foundation::Status encode_client_request(
      NtpTimestamp64 client_transmit_cookie,
      std::span<std::uint8_t> out_packet) noexcept {
    if (out_packet.size() < kPacketBytes) {
      return foundation::StatusCode::BufferTooSmall;
    }
    if (client_transmit_cookie.is_zero()) {
      return foundation::StatusCode::InvalidArgument;
    }
    for (std::size_t idx = 0U; idx < kPacketBytes; ++idx) {
      out_packet[idx] = 0U;
    }
    // LI = 0 (2 bits), VN = 4 (3 bits -> 0x20), Mode = 3 Client (3 bits -> 0x03) => 0x23.
    out_packet[0] = 0x23U;
    foundation::write_big_endian_u32(out_packet.data() + 40U, client_transmit_cookie.seconds);
    foundation::write_big_endian_u32(out_packet.data() + 44U, client_transmit_cookie.fraction);
    return foundation::Status::ok();
  }

  // Decodes and validates a 48-byte SNTPv4/v3 server reply against `expected_client_cookie`.
  [[nodiscard]] static constexpr foundation::Status decode_server_response(
      std::span<const std::uint8_t> raw_packet,
      NtpTimestamp64 expected_client_cookie,
      NtpParsedResponse& out_response,
      NetworkingError* out_specific_error = nullptr) noexcept {
    const auto fail_ntp = [&](NetworkingError reason) constexpr noexcept {
      if (out_specific_error != nullptr) {
        *out_specific_error = reason;
      }
      return make_networking_status(reason);
    };

    if (raw_packet.size() < kPacketBytes) {
      return foundation::StatusCode::BufferTooSmall;
    }

    const std::uint8_t b0 = raw_packet[0];
    const auto li = static_cast<NtpLeapIndicator>((b0 >> 6U) & 0x03U);
    const auto vn = static_cast<std::uint8_t>((b0 >> 3U) & 0x07U);
    const auto mode = static_cast<NtpAssociationMode>(b0 & 0x07U);
    const std::uint8_t stratum = raw_packet[1];

    if (vn < 3U || vn > 4U || mode != NtpAssociationMode::Server) {
      return foundation::StatusCode::ProtocolError;
    }

    std::array<char, 4U> ref_ascii{
        static_cast<char>(raw_packet[12]),
        static_cast<char>(raw_packet[13]),
        static_cast<char>(raw_packet[14]),
        static_cast<char>(raw_packet[15]),
    };

    const NtpTimestamp64 ref_ts{foundation::read_big_endian_u32(raw_packet.data() + 16U),
                                foundation::read_big_endian_u32(raw_packet.data() + 20U)};
    const NtpTimestamp64 orig_ts{foundation::read_big_endian_u32(raw_packet.data() + 24U),
                                 foundation::read_big_endian_u32(raw_packet.data() + 28U)};
    const NtpTimestamp64 recv_ts{foundation::read_big_endian_u32(raw_packet.data() + 32U),
                                 foundation::read_big_endian_u32(raw_packet.data() + 36U)};
    const NtpTimestamp64 tx_ts{foundation::read_big_endian_u32(raw_packet.data() + 40U),
                               foundation::read_big_endian_u32(raw_packet.data() + 44U)};

    // Verify anti-spoofing origin timestamp cookie BEFORE trusting Kiss-o'-Death or clock data!
    if (!expected_client_cookie.is_zero() && orig_ts != expected_client_cookie) {
      return fail_ntp(NetworkingError::NtpOriginTimestampMismatch);
    }

    // Stratum 0 is an RFC 5905 §7.4 Kiss-o'-Death (`RATE`, `DENY`, `RSTR`) packet.
    if (stratum == 0U) {
      out_response.reference_id_ascii = ref_ascii;
      out_response.stratum = 0U;
      return fail_ntp(NetworkingError::NtpKissOfDeath);
    }

    if (li == NtpLeapIndicator::AlarmClockNotSynchronized || stratum > 15U || tx_ts.is_zero()) {
      return fail_ntp(NetworkingError::NtpUnsynchronizedStratum);
    }

    const std::uint32_t raw_root_delay = foundation::read_big_endian_u32(raw_packet.data() + 4U);
    const std::uint32_t raw_root_disp = foundation::read_big_endian_u32(raw_packet.data() + 8U);

    out_response = NtpParsedResponse{
        li,
        vn,
        mode,
        stratum,
        static_cast<std::int8_t>(raw_packet[2]),
        static_cast<std::int8_t>(raw_packet[3]),
        ntp_short_32_to_duration(raw_root_delay),
        ntp_short_32_to_duration(raw_root_disp),
        ref_ascii,
        ref_ts,
        orig_ts,
        recv_ts,
        tx_ts,
    };
    return foundation::Status::ok();
  }

  // Computes RFC 5905 §8 clock offset `theta = ((T2 - T1) + (T3 - T4)) / 2`, round-trip delay
  // `delta = max(0, (T4 - T1) - (T3 - T2))`, and synchronized `UtcTimestamp` (`TimeSyncSource::Network`).
  [[nodiscard]] static constexpr foundation::Status compute_round_trip_estimate(
      const system::UtcTimestamp& t1_client_send_utc,
      const NtpParsedResponse& server_reply,
      const system::UtcTimestamp& t4_client_receive_utc,
      NtpRoundTripEstimate& out_estimate,
      foundation::Duration max_acceptable_dispersion =
          foundation::Duration::from_seconds(2)) noexcept {
    if (server_reply.root_dispersion > max_acceptable_dispersion) {
      return make_networking_status(NetworkingError::NtpDispersionTooHigh);
    }
    const system::UtcTimestamp t2_server_rx = server_reply.receive_timestamp.to_utc_timestamp();
    const system::UtcTimestamp t3_server_tx = server_reply.transmit_timestamp.to_utc_timestamp();

    const foundation::Duration leg_up = t2_server_rx - t1_client_send_utc;
    const foundation::Duration leg_down = t3_server_tx - t4_client_receive_utc;
    const foundation::Duration client_elapsed = t4_client_receive_utc - t1_client_send_utc;
    const foundation::Duration server_processing = t3_server_tx - t2_server_rx;

    const std::int64_t theta_ns = (leg_up.nanoseconds() / 2LL) + (leg_down.nanoseconds() / 2LL);
    std::int64_t delta_ns = client_elapsed.nanoseconds() - server_processing.nanoseconds();
    if (delta_ns < 0LL) {
      delta_ns = 0LL;
    }

    const foundation::Duration offset = foundation::Duration::from_nanoseconds(theta_ns);
    const foundation::Duration rtt = foundation::Duration::from_nanoseconds(delta_ns);

    const std::int64_t raw_uncertainty_ms =
        ((delta_ns / 2LL) + server_reply.root_dispersion.nanoseconds()) / 1'000'000LL;
    const auto drift_ms = (raw_uncertainty_ms <= 0LL)
                              ? 1U
                              : ((raw_uncertainty_ms > 0xFFFF'FFFFLL)
                                     ? 0xFFFF'FFFFU
                                     : static_cast<std::uint32_t>(raw_uncertainty_ms));

    system::UtcTimestamp synced = t4_client_receive_utc.add(offset);
    synced.sync_source = system::TimeSyncSource::Network;
    synced.drift_ms = drift_ms;

    out_estimate = NtpRoundTripEstimate{
        synced,
        offset,
        rtt,
        server_reply.root_dispersion,
    };
    return foundation::Status::ok();
  }

 private:
  // RFC 5905 32-bit NTP Short Format: 16-bit unsigned seconds + 16-bit fractional seconds.
  [[nodiscard]] static constexpr foundation::Duration ntp_short_32_to_duration(
      std::uint32_t short_fixed_16_16) noexcept {
    const std::uint64_t sec = (short_fixed_16_16 >> 16U) & 0xFFFFULL;
    const std::uint64_t frac = short_fixed_16_16 & 0xFFFFULL;
    const std::uint64_t total_ns =
        (sec * 1'000'000'000ULL) + ((frac * 1'000'000'000ULL) >> 16U);
    return foundation::Duration::from_nanoseconds(static_cast<std::int64_t>(total_ns));
  }
};

struct NtpSyncConfiguration {
  static constexpr std::size_t kMaxServers = 3U;
  static constexpr std::size_t kMaxServerHostBytes = 95U;

  using ServerHostString = foundation::StaticString<kMaxServerHostBytes>;

  std::uint8_t server_count{3U};
  std::array<ServerHostString, kMaxServers> servers{
      ServerHostString{"time.cloudflare.com"},
      ServerHostString{"pool.ntp.org"},
      ServerHostString{"time.google.com"},
  };
  std::uint16_t udp_port{NtpWireCodec::kDefaultUdpPort};
  foundation::Duration per_server_timeout{foundation::Duration::from_seconds(3)};
  foundation::Duration max_acceptable_dispersion{foundation::Duration::from_milliseconds(1'500)};
  bool acquire_wifi_burst_if_needed{true};

  [[nodiscard]] std::span<const ServerHostString> configured_servers() const noexcept {
    const std::size_t bounded =
        (server_count <= kMaxServers) ? static_cast<std::size_t>(server_count) : kMaxServers;
    return std::span<const ServerHostString>{servers.data(), bounded};
  }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (server_count == 0U || server_count > kMaxServers || udp_port == 0U) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (per_server_timeout <= foundation::Duration::zero() ||
        max_acceptable_dispersion <= foundation::Duration::zero()) {
      return foundation::StatusCode::InvalidArgument;
    }
    for (const auto& host : configured_servers()) {
      if (host.empty()) {
        return foundation::StatusCode::InvalidArgument;
      }
    }
    return foundation::Status::ok();
  }
};

struct NtpSyncSample {
  system::UtcTimestamp synchronized_utc{};  // `sync_source == system::TimeSyncSource::Network`
  foundation::Duration clock_offset{foundation::Duration::zero()};
  foundation::Duration round_trip_delay{foundation::Duration::zero()};
  foundation::Duration root_dispersion{foundation::Duration::zero()};
  SocketEndpoint responder_endpoint{};
  std::uint8_t stratum{0U};
  foundation::StaticString<7U> reference_id{};
  bool applied_to_system_clock{false};
};

// Client to `NetworkManagerService`'s SNTPv4 / NTPv4 clock synchronization facility
// (`PRODUCT_VISION.md` §6.6). Synchronizes the ESP32-S3 UTC wall clock (`TimeSyncSource::Network`)
// during a Wi-Fi burst so RFC 6238 TOTP 2FA codes and TLS 1.3 X.509 certificate validity checks
// operate accurately after cold battery removal when u-blox GPS PPS is unavailable indoors.
class NtpClient {
 public:
  static constexpr std::string_view kServiceName = kNetworkManagerServiceName;

  NtpClient() noexcept = default;
  explicit NtpClient(system::DescriptorHandle ntp_endpoint) noexcept
      : endpoint_(std::move(ntp_endpoint)) {}

  NtpClient(const NtpClient&) = delete;
  NtpClient& operator=(const NtpClient&) = delete;
  NtpClient(NtpClient&&) noexcept = default;
  NtpClient& operator=(NtpClient&&) noexcept = default;
  ~NtpClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<NtpClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static NtpClient adopt(system::DescriptorHandle ntp_endpoint) noexcept {
    return NtpClient{std::move(ntp_endpoint)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return endpoint_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return endpoint_.borrow(); }

  // Probes configured NTP servers and returns the measured `NtpSyncSample` without mutating
  // `system::SystemClock`.
  [[nodiscard]] foundation::Expected<NtpSyncSample> query_time(
      const NtpSyncConfiguration& configuration = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<NtpSyncSample>> async_query_time(
      const NtpSyncConfiguration& configuration = {},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    auto pending = begin_async_ntp_operation(configuration, false, deadline);
    return complete_async_ntp_operation(std::move(pending), executor, deadline);
  }

  // Synchronizes the kernel UTC wall clock (`system::SystemClock` with `TimeSyncSource::Network`)
  // inside `NetworkManagerService` and returns the committed `NtpSyncSample`.
  [[nodiscard]] foundation::Expected<NtpSyncSample> sync_system_clock(
      const NtpSyncConfiguration& configuration = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<NtpSyncSample>> async_sync_system_clock(
      const NtpSyncConfiguration& configuration = {},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    auto pending = begin_async_ntp_operation(configuration, true, deadline);
    return complete_async_ntp_operation(std::move(pending), executor, deadline);
  }

 private:
  [[nodiscard]] foundation::Expected<system::DescriptorHandle> begin_async_ntp_operation(
      const NtpSyncConfiguration& configuration,
      bool commit_to_system_clock,
      foundation::Deadline deadline) const noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<NtpSyncSample>>
  complete_async_ntp_operation(foundation::Expected<system::DescriptorHandle> pending_operation,
                               coroutines::IAsyncExecutor* executor,
                               foundation::Deadline deadline) noexcept;

  system::DescriptorHandle endpoint_{};
};

// Verify Era-0 (2026) and post-2036 Era-1 (2038) NTP timestamp round-trips.
static_assert([]() constexpr {
  const auto utc_2026 =
      system::UtcTimestamp::from_unix_seconds(1'797'760'000LL, system::TimeSyncSource::Network);
  const NtpTimestamp64 ntp_2026 = NtpTimestamp64::from_utc_timestamp(utc_2026);
  const system::UtcTimestamp back_2026 = ntp_2026.to_utc_timestamp();

  // Post-2036 rollover timestamp (`2038-03-01` = Unix 2'151'014'400, which wraps 32-bit NTP Era 0!).
  const auto utc_2038 =
      system::UtcTimestamp::from_unix_seconds(2'151'014'400LL, system::TimeSyncSource::Network);
  const NtpTimestamp64 ntp_2038 = NtpTimestamp64::from_utc_timestamp(utc_2038);
  const system::UtcTimestamp back_2038 = ntp_2038.to_utc_timestamp();

  return back_2026.unix_seconds == 1'797'760'000LL &&
         back_2026.sync_source == system::TimeSyncSource::Network &&
         back_2038.unix_seconds == 2'151'014'400LL;
}());

// Verify RFC 5905 48-byte request/response wire validation, origin-cookie anti-spoofing, and offset math.
static_assert([]() constexpr {
  const NtpTimestamp64 kCookie{0xCAFE'BABEU, 0x1234'5678U};
  std::array<std::uint8_t, NtpWireCodec::kPacketBytes> req{};
  if (!NtpWireCodec::encode_client_request(kCookie, req).is_ok() || req[0] != 0x23U) {
    return false;
  }

  // Construct synthetic Stratum-1 server reply where client clock is 10 seconds behind UTC:
  // T1 = 1'750'000'000, T2 = 1'750'000'010, T3 = 1'750'000'010, T4 = 1'750'000'000.
  std::array<std::uint8_t, NtpWireCodec::kPacketBytes> resp{};
  resp[0] = 0x24U;  // LI=0, VN=4, Mode=4 (Server)
  resp[1] = 1U;     // Stratum 1
  resp[12] = 'G';
  resp[13] = 'P';
  resp[14] = 'S';
  foundation::write_big_endian_u32(resp.data() + 24U, kCookie.seconds);
  foundation::write_big_endian_u32(resp.data() + 28U, kCookie.fraction);

  const NtpTimestamp64 server_ts = NtpTimestamp64::from_utc_timestamp(
      system::UtcTimestamp::from_unix_seconds(1'750'000'010LL));
  foundation::write_big_endian_u32(resp.data() + 32U, server_ts.seconds);
  foundation::write_big_endian_u32(resp.data() + 40U, server_ts.seconds);

  NtpParsedResponse parsed{};
  if (!NtpWireCodec::decode_server_response(resp, kCookie, parsed).is_ok()) {
    return false;
  }

  // Spoofed cookie must fail with NtpOriginTimestampMismatch:
  NetworkingError err = NetworkingError::DnsNxDomain;
  if (!try_extract_networking_error(
          NtpWireCodec::decode_server_response(resp, NtpTimestamp64{1U, 2U}, parsed), err) ||
      err != NetworkingError::NtpOriginTimestampMismatch) {
    return false;
  }

  NtpRoundTripEstimate est{};
  const auto t1 = system::UtcTimestamp::from_unix_seconds(1'750'000'000LL,
                                                          system::TimeSyncSource::Unsynced);
  const auto t4 = system::UtcTimestamp::from_unix_seconds(1'750'000'000LL,
                                                          system::TimeSyncSource::Unsynced);
  return NtpWireCodec::compute_round_trip_estimate(t1, parsed, t4, est).is_ok() &&
         est.synchronized_utc.unix_seconds == 1'750'000'010LL &&
         est.synchronized_utc.sync_source == system::TimeSyncSource::Network;
}());

}  // namespace gbx::api::networking
