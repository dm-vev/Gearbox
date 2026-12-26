/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   SocketOptions.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for socket options.
 * Primary types: TcpNoDelay, KeepAliveConfig, ReuseAddress, ReceiveBufferBytes.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::networking {

// Disables Nagle's algorithm (`TCP_NODELAY`) for interactive Terminal SSH, WebSocket push, and AI
// token streaming.
struct TcpNoDelay {
  bool enabled{true};
  [[nodiscard]] constexpr bool operator==(const TcpNoDelay&) const noexcept = default;
};

// Transport-level TCP keep-alive probe cadence (conserved by default to minimize Wi-Fi TX bursts).
struct KeepAliveConfig {
  bool enabled{false};
  foundation::Duration idle_before_first_probe{foundation::Duration::from_seconds(60)};
  foundation::Duration probe_interval{foundation::Duration::from_seconds(15)};
  std::uint8_t max_unanswered_probes{3U};

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if (!enabled) {
      return foundation::Status::ok();
    }
    if (idle_before_first_probe <= foundation::Duration::zero() ||
        probe_interval <= foundation::Duration::zero() || max_unanswered_probes == 0U) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] constexpr bool operator==(const KeepAliveConfig&) const noexcept = default;
};

struct ReuseAddress {
  bool enabled{true};
  [[nodiscard]] constexpr bool operator==(const ReuseAddress&) const noexcept = default;
};

struct ReceiveBufferBytes {
  static constexpr std::uint32_t kMinBytes = 1'024U;
  static constexpr std::uint32_t kDefaultBytes = 8'192U;
  static constexpr std::uint32_t kMaxBytes = 65'536U;  // Bounded for 8 MB PSRAM / SRAM TCP pools

  std::uint32_t bytes{kDefaultBytes};

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    return (bytes >= kMinBytes && bytes <= kMaxBytes)
               ? foundation::Status::ok()
               : foundation::Status{foundation::StatusCode::OutOfRange};
  }

  [[nodiscard]] constexpr bool operator==(const ReceiveBufferBytes&) const noexcept = default;
};

struct SendBufferBytes {
  static constexpr std::uint32_t kMinBytes = 1'024U;
  static constexpr std::uint32_t kDefaultBytes = 8'192U;
  static constexpr std::uint32_t kMaxBytes = 65'536U;

  std::uint32_t bytes{kDefaultBytes};

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    return (bytes >= kMinBytes && bytes <= kMaxBytes)
               ? foundation::Status::ok()
               : foundation::Status{foundation::StatusCode::OutOfRange};
  }

  [[nodiscard]] constexpr bool operator==(const SendBufferBytes&) const noexcept = default;
};

struct ConnectTimeout {
  foundation::Duration timeout{foundation::Duration::from_seconds(10)};

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    return (timeout > foundation::Duration::zero())
               ? foundation::Status::ok()
               : foundation::Status{foundation::StatusCode::InvalidArgument};
  }

  [[nodiscard]] constexpr bool operator==(const ConnectTimeout&) const noexcept = default;
};

struct IoTimeout {
  foundation::Duration read_timeout{foundation::Duration::from_seconds(30)};
  foundation::Duration write_timeout{foundation::Duration::from_seconds(30)};

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    return (read_timeout > foundation::Duration::zero() &&
            write_timeout > foundation::Duration::zero())
               ? foundation::Status::ok()
               : foundation::Status{foundation::StatusCode::InvalidArgument};
  }

  [[nodiscard]] constexpr bool operator==(const IoTimeout&) const noexcept = default;
};

// Fluent configuration builder aggregating strongly-typed TCP/UDP socket tuning parameters.
class SocketOptions {
 public:
  constexpr SocketOptions() noexcept = default;

  // Low-latency preset for Terminal SSH, WebSocket `gearbox-bridge` push, and interactive AI chat.
  [[nodiscard]] static constexpr SocketOptions interactive_low_latency() noexcept {
    SocketOptions opts{};
    opts.tcp_no_delay(TcpNoDelay{true})
        .keep_alive(KeepAliveConfig{true, foundation::Duration::from_seconds(30),
                                    foundation::Duration::from_seconds(10), 3U})
        .connect_timeout(ConnectTimeout{foundation::Duration::from_seconds(8)})
        .io_timeout(IoTimeout{foundation::Duration::from_seconds(45),
                              foundation::Duration::from_seconds(20)});
    return opts;
  }

  // High-throughput window preset for WebDAV / HTTP / SFTP microSD file transfers and map downloads.
  [[nodiscard]] static constexpr SocketOptions bulk_sd_transfer() noexcept {
    SocketOptions opts{};
    opts.tcp_no_delay(TcpNoDelay{false})
        .receive_buffer(ReceiveBufferBytes{32'768U})
        .send_buffer(SendBufferBytes{32'768U})
        .io_timeout(IoTimeout{foundation::Duration::from_seconds(60),
                              foundation::Duration::from_seconds(60)});
    return opts;
  }

  constexpr SocketOptions& tcp_no_delay(TcpNoDelay option) noexcept {
    no_delay_ = option;
    return *this;
  }

  constexpr SocketOptions& keep_alive(KeepAliveConfig option) noexcept {
    keep_alive_ = option;
    return *this;
  }

  constexpr SocketOptions& reuse_address(ReuseAddress option) noexcept {
    reuse_addr_ = option;
    return *this;
  }

  constexpr SocketOptions& receive_buffer(ReceiveBufferBytes option) noexcept {
    rx_buffer_ = option;
    return *this;
  }

  constexpr SocketOptions& send_buffer(SendBufferBytes option) noexcept {
    tx_buffer_ = option;
    return *this;
  }

  constexpr SocketOptions& connect_timeout(ConnectTimeout option) noexcept {
    connect_timeout_ = option;
    return *this;
  }

  constexpr SocketOptions& io_timeout(IoTimeout option) noexcept {
    io_timeout_ = option;
    return *this;
  }

  [[nodiscard]] constexpr TcpNoDelay tcp_no_delay() const noexcept { return no_delay_; }
  [[nodiscard]] constexpr const KeepAliveConfig& keep_alive() const noexcept {
    return keep_alive_;
  }
  [[nodiscard]] constexpr ReuseAddress reuse_address() const noexcept { return reuse_addr_; }
  [[nodiscard]] constexpr ReceiveBufferBytes receive_buffer() const noexcept { return rx_buffer_; }
  [[nodiscard]] constexpr SendBufferBytes send_buffer() const noexcept { return tx_buffer_; }
  [[nodiscard]] constexpr ConnectTimeout connect_timeout() const noexcept {
    return connect_timeout_;
  }
  [[nodiscard]] constexpr const IoTimeout& io_timeout() const noexcept { return io_timeout_; }

  [[nodiscard]] constexpr foundation::Status validate() const noexcept {
    if (const auto st = keep_alive_.validate(); !st.is_ok()) {
      return st;
    }
    if (const auto st = rx_buffer_.validate(); !st.is_ok()) {
      return st;
    }
    if (const auto st = tx_buffer_.validate(); !st.is_ok()) {
      return st;
    }
    if (const auto st = connect_timeout_.validate(); !st.is_ok()) {
      return st;
    }
    return io_timeout_.validate();
  }

  [[nodiscard]] constexpr bool operator==(const SocketOptions&) const noexcept = default;

 private:
  TcpNoDelay no_delay_{};
  KeepAliveConfig keep_alive_{};
  ReuseAddress reuse_addr_{};
  ReceiveBufferBytes rx_buffer_{};
  SendBufferBytes tx_buffer_{};
  ConnectTimeout connect_timeout_{};
  IoTimeout io_timeout_{};
};

static_assert(SocketOptions::interactive_low_latency().validate().is_ok());
static_assert(SocketOptions::bulk_sd_transfer().validate().is_ok());
static_assert(!SocketOptions{}.receive_buffer(ReceiveBufferBytes{512U}).validate().is_ok());

}  // namespace gbx::api::networking
