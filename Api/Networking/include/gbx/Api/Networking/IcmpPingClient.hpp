/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   IcmpPingClient.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for icmp ping client.
 * Primary types: IcmpEchoOutcome, IcmpWireChecksum, IcmpPingOptions, IcmpPingSample.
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

#include "gbx/Api/Networking/IpAddress.hpp"
#include "gbx/Api/Networking/NetworkingError.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::networking {

// Per-probe diagnostic outcome for ICMPv4 (RFC 792) and ICMPv6 (RFC 4443) Echo Request probes.
enum class IcmpEchoOutcome : std::uint8_t {
  EchoReplyReceived = 0,
  TimedOut = 1,
  DestinationNetworkUnreachable = 2,
  DestinationHostUnreachable = 3,
  DestinationProtocolOrPortUnreachable = 4,
  PacketFilteredAdministratively = 5,
  TimeToLiveExceeded = 6,
  ParameterProblem = 7,
};

[[nodiscard]] constexpr std::string_view icmp_echo_outcome_name(IcmpEchoOutcome outcome) noexcept {
  switch (outcome) {
    case IcmpEchoOutcome::EchoReplyReceived:
      return "EchoReplyReceived";
    case IcmpEchoOutcome::TimedOut:
      return "TimedOut";
    case IcmpEchoOutcome::DestinationNetworkUnreachable:
      return "DestinationNetworkUnreachable";
    case IcmpEchoOutcome::DestinationHostUnreachable:
      return "DestinationHostUnreachable";
    case IcmpEchoOutcome::DestinationProtocolOrPortUnreachable:
      return "DestinationProtocolOrPortUnreachable";
    case IcmpEchoOutcome::PacketFilteredAdministratively:
      return "PacketFilteredAdministratively";
    case IcmpEchoOutcome::TimeToLiveExceeded:
      return "TimeToLiveExceeded";
    case IcmpEchoOutcome::ParameterProblem:
      return "ParameterProblem";
  }
  return "Unknown";
}

// Pure `constexpr` RFC 1071 16-bit ones'-complement Internet Checksum calculator for ICMPv4 Echo
// wire packet framing and deterministic Host verification tests.
class IcmpWireChecksum {
 public:
  IcmpWireChecksum() = delete;

  [[nodiscard]] static constexpr std::uint16_t compute(
      std::span<const std::uint8_t> packet_bytes) noexcept {
    std::uint32_t sum = 0U;
    std::size_t idx = 0U;
    while ((idx + 1U) < packet_bytes.size()) {
      const auto word = static_cast<std::uint16_t>(
          (static_cast<std::uint16_t>(packet_bytes[idx]) << 8U) | packet_bytes[idx + 1U]);
      sum += word;
      idx += 2U;
    }
    if (idx < packet_bytes.size()) {
      sum += static_cast<std::uint32_t>(packet_bytes[idx]) << 8U;
    }
    while ((sum >> 16U) != 0U) {
      sum = (sum & 0xFFFFU) + (sum >> 16U);
    }
    return static_cast<std::uint16_t>(~sum & 0xFFFFU);
  }

  [[nodiscard]] static constexpr bool verify(
      std::span<const std::uint8_t> packet_with_checksum) noexcept {
    return packet_with_checksum.size() >= 8U && compute(packet_with_checksum) == 0U;
  }
};

struct IcmpPingOptions {
  static constexpr std::uint16_t kDefaultPayloadBytes = 56U;
  static constexpr std::uint16_t kMaxPayloadBytes = 1'400U;
  static constexpr std::uint16_t kMaxProbeCount = 64U;

  std::uint16_t payload_bytes{kDefaultPayloadBytes};
  std::uint8_t hop_limit_or_ttl{64U};
  std::uint16_t probe_count{4U};
  foundation::Duration per_probe_timeout{foundation::Duration::from_seconds(2)};
  foundation::Duration probe_interval{foundation::Duration::from_seconds(1)};
  bool dont_fragment{false};

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if (payload_bytes > kMaxPayloadBytes || hop_limit_or_ttl == 0U ||
        probe_count == 0U || probe_count > kMaxProbeCount) {
      return foundation::StatusCode::OutOfRange;
    }
    if (per_probe_timeout <= foundation::Duration::zero() ||
        probe_interval < foundation::Duration::zero()) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }
};

struct IcmpPingSample {
  IcmpEchoOutcome outcome{IcmpEchoOutcome::TimedOut};
  IpAddress target_address{};
  IpAddress responder_address{};
  std::uint16_t identifier{0U};
  std::uint16_t sequence_number{0U};
  std::uint8_t reply_ttl_or_hop_limit{0U};
  std::uint16_t payload_bytes{0U};
  foundation::Duration round_trip_time{foundation::Duration::zero()};

  [[nodiscard]] constexpr bool is_reply() const noexcept {
    return outcome == IcmpEchoOutcome::EchoReplyReceived;
  }
};

// Pure `constexpr` zero-float running RTT, jitter (RFC 3550 1/16 EWMA), and packet-loss accumulator
// for Local Shell `ping` summaries (`PRODUCT_VISION.md` §6.4) and link health diagnostics.
struct IcmpPingStatistics {
  std::uint32_t probes_transmitted{0U};
  std::uint32_t replies_received{0U};
  foundation::Duration min_rtt{foundation::Duration::zero()};
  foundation::Duration max_rtt{foundation::Duration::zero()};
  foundation::Duration cumulative_rtt{foundation::Duration::zero()};
  foundation::Duration ewma_jitter{foundation::Duration::zero()};

  constexpr void record_sample(const IcmpPingSample& sample) noexcept {
    ++probes_transmitted;
    if (!sample.is_reply()) {
      return;
    }
    const foundation::Duration rtt =
        (sample.round_trip_time >= foundation::Duration::zero())
            ? sample.round_trip_time
            : foundation::Duration::zero();
    if (replies_received == 0U) {
      min_rtt = rtt;
      max_rtt = rtt;
    } else {
      const foundation::Duration prev_avg = average_rtt();
      const std::int64_t abs_diff_ns =
          (rtt.nanoseconds() >= prev_avg.nanoseconds())
              ? (rtt.nanoseconds() - prev_avg.nanoseconds())
              : (prev_avg.nanoseconds() - rtt.nanoseconds());
      const std::int64_t next_jitter_ns =
          ewma_jitter.nanoseconds() + ((abs_diff_ns - ewma_jitter.nanoseconds()) / 16LL);
      ewma_jitter = foundation::Duration::from_nanoseconds(next_jitter_ns);

      if (rtt < min_rtt) {
        min_rtt = rtt;
      }
      if (rtt > max_rtt) {
        max_rtt = rtt;
      }
    }
    cumulative_rtt = foundation::Duration::from_nanoseconds(
        cumulative_rtt.nanoseconds() + rtt.nanoseconds());
    ++replies_received;
  }

  [[nodiscard]] constexpr std::uint32_t packets_lost() const noexcept {
    return (probes_transmitted >= replies_received) ? (probes_transmitted - replies_received) : 0U;
  }

  // Packet loss in permille (`0..1000`, e.g. `250` == `25.0%` loss).
  [[nodiscard]] constexpr std::uint16_t packet_loss_permille() const noexcept {
    if (probes_transmitted == 0U) {
      return 0U;
    }
    const std::uint64_t lost = packets_lost();
    return static_cast<std::uint16_t>((lost * 1'000ULL) / probes_transmitted);
  }

  [[nodiscard]] constexpr foundation::Duration average_rtt() const noexcept {
    if (replies_received == 0U) {
      return foundation::Duration::zero();
    }
    return foundation::Duration::from_nanoseconds(
        cumulative_rtt.nanoseconds() / static_cast<std::int64_t>(replies_received));
  }
};

// Capability-gated ICMPv4 / ICMPv6 Echo diagnostic client (`PRODUCT_VISION.md` §6.4 Local Shell
// `ping`). Mediated through `NetworkManagerService` (`gbx.env.network_manager`) so World1 `.gbx`
// applications can measure ICMP reachability, TTL/hop-limit, and microsecond RTT without holding
// raw `SOCK_RAW` IP-spoofing privileges.
class IcmpPingClient {
 public:
  static constexpr std::string_view kServiceName = kNetworkManagerServiceName;

  IcmpPingClient() noexcept = default;
  explicit IcmpPingClient(system::DescriptorHandle ping_endpoint) noexcept
      : endpoint_(std::move(ping_endpoint)) {}

  IcmpPingClient(const IcmpPingClient&) = delete;
  IcmpPingClient& operator=(const IcmpPingClient&) = delete;
  IcmpPingClient(IcmpPingClient&&) noexcept = default;
  IcmpPingClient& operator=(IcmpPingClient&&) noexcept = default;
  ~IcmpPingClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<IcmpPingClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static IcmpPingClient adopt(system::DescriptorHandle ping_endpoint) noexcept {
    return IcmpPingClient{std::move(ping_endpoint)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return endpoint_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return endpoint_.borrow(); }

  // Transmits a single ICMPv4 or ICMPv6 Echo Request to `target` and waits up to
  // `options.per_probe_timeout` (bounded by `deadline`) for the matching Echo Reply or ICMP error.
  [[nodiscard]] foundation::Expected<IcmpPingSample> ping_once(
      IpAddress target,
      std::uint16_t sequence_number = 1U,
      const IcmpPingOptions& options = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Takes `target`, `sequence_number`, and `options` (~32 B) by owning value so default `= {}`
  // temporaries never dangle across lazy `Task` suspension.
  [[nodiscard]] coroutines::Task<foundation::Expected<IcmpPingSample>> async_ping_once(
      IpAddress target,
      std::uint16_t sequence_number = 1U,
      IcmpPingOptions options = {},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Resolves `host_or_ip` (DNS, `.local` mDNS, or literal IP) and executes a single ICMP Echo probe.
  [[nodiscard]] foundation::Expected<IcmpPingSample> ping_host_once(
      std::string_view host_or_ip,
      std::uint16_t sequence_number = 1U,
      const IcmpPingOptions& options = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-coroutine thin wrapper eagerly capturing `host_or_ip` and `options` before suspension.
  [[nodiscard]] coroutines::Task<foundation::Expected<IcmpPingSample>> async_ping_host_once(
      std::string_view host_or_ip,
      std::uint16_t sequence_number = 1U,
      const IcmpPingOptions& options = {},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    auto pending = begin_async_ping_host_once(host_or_ip, sequence_number, options, deadline);
    return complete_async_ping_once(std::move(pending), executor, deadline);
  }

  // Executes `options.probe_count` sequential ICMP Echo probes, recording individual samples into
  // `out_samples` (up to `out_samples.size()`) and returning aggregate `IcmpPingStatistics`.
  [[nodiscard]] foundation::Expected<IcmpPingStatistics> ping_sequence(
      IpAddress target,
      const IcmpPingOptions& options = {},
      std::span<IcmpPingSample> out_samples = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<IcmpPingStatistics>> async_ping_sequence(
      IpAddress target,
      IcmpPingOptions options = {},
      std::span<IcmpPingSample> out_samples = {},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

 private:
  [[nodiscard]] foundation::Expected<system::DescriptorHandle> begin_async_ping_host_once(
      std::string_view host_or_ip,
      std::uint16_t sequence_number,
      const IcmpPingOptions& options,
      foundation::Deadline deadline) const noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<IcmpPingSample>>
  complete_async_ping_once(foundation::Expected<system::DescriptorHandle> pending_probe,
                           coroutines::IAsyncExecutor* executor,
                           foundation::Deadline deadline) noexcept;

  system::DescriptorHandle endpoint_{};
};

// Verify RFC 1071 checksum over a standard 8-byte ICMPv4 Echo Request header (`Type=8, Code=0, ID=1, Seq=1`).
static_assert([]() constexpr {
  std::array<std::uint8_t, 8U> icmp_hdr{8U, 0U, 0U, 0U, 0U, 1U, 0U, 1U};
  const std::uint16_t csum = IcmpWireChecksum::compute(icmp_hdr);
  foundation::write_big_endian_u16(icmp_hdr.data() + 2U, csum);
  return csum == 0xF7FDU && IcmpWireChecksum::verify(icmp_hdr);
}());

static_assert([]() constexpr {
  IcmpPingStatistics stats{};
  const IpAddress target{Ipv4Address{1U, 1U, 1U, 1U}};
  stats.record_sample(IcmpPingSample{IcmpEchoOutcome::EchoReplyReceived, target, target, 1U, 1U,
                                     57U, 56U, foundation::Duration::from_milliseconds(12)});
  stats.record_sample(IcmpPingSample{IcmpEchoOutcome::EchoReplyReceived, target, target, 1U, 2U,
                                     57U, 56U, foundation::Duration::from_milliseconds(20)});
  stats.record_sample(IcmpPingSample{IcmpEchoOutcome::TimedOut, target, {}, 1U, 3U, 0U, 56U,
                                     foundation::Duration::zero()});
  stats.record_sample(IcmpPingSample{IcmpEchoOutcome::EchoReplyReceived, target, target, 1U, 4U,
                                     57U, 56U, foundation::Duration::from_milliseconds(16)});
  return stats.probes_transmitted == 4U && stats.replies_received == 3U &&
         stats.packets_lost() == 1U && stats.packet_loss_permille() == 250U &&
         stats.min_rtt == foundation::Duration::from_milliseconds(12) &&
         stats.max_rtt == foundation::Duration::from_milliseconds(20) &&
         stats.average_rtt() == foundation::Duration::from_milliseconds(16);
}());

static_assert(IcmpPingOptions{}.validate().is_ok());

}  // namespace gbx::api::networking
