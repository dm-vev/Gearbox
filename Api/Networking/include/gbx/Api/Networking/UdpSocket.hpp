/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   UdpSocket.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for udp socket.
 * Primary types: UdpDatagramInfo, UdpSocket.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include "gbx/Api/Networking/Ipv4Address.hpp"
#include "gbx/Api/Networking/Ipv6Address.hpp"
#include "gbx/Api/Networking/SocketEndpoint.hpp"
#include "gbx/Api/Networking/SocketOptions.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::networking {

struct UdpDatagramInfo {
  std::size_t bytes_received{0U};
  SocketEndpoint sender_endpoint{};
  bool payload_truncated{false};
};

// Move-only RAII UDP datagram socket supporting unicast, LAN broadcast, and mDNS / local discovery
// multicast group memberships (used by NTP sync, mDNS `gearbox-bridge.local` discovery, DNS, and
// Host Simulator virtual radio pipes).
class UdpSocket {
 public:
  UdpSocket() noexcept = default;
  explicit UdpSocket(system::DescriptorHandle socket_handle) noexcept
      : socket_handle_(std::move(socket_handle)) {}

  UdpSocket(const UdpSocket&) = delete;
  UdpSocket& operator=(const UdpSocket&) = delete;
  UdpSocket(UdpSocket&&) noexcept = default;
  UdpSocket& operator=(UdpSocket&&) noexcept = default;
  ~UdpSocket() noexcept = default;

  [[nodiscard]] static foundation::Expected<UdpSocket> bind(
      const SocketEndpoint& local_bind_endpoint,
      const SocketOptions& options = {}) noexcept;

  // Binds an ephemeral local UDP port (`0.0.0.0:0` or `[::]:0`) for outbound client transactions.
  [[nodiscard]] static foundation::Expected<UdpSocket> bind_ephemeral(
      IpFamily family = IpFamily::V4,
      const SocketOptions& options = {}) noexcept {
    return bind(SocketEndpoint{IpAddress::any(family), 0U}, options);
  }

  [[nodiscard]] bool is_open() const noexcept { return socket_handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_open(); }

  [[nodiscard]] system::BorrowedHandle wait_handle() const noexcept {
    return socket_handle_.borrow();
  }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return socket_handle_.borrow(); }

  foundation::Status close() noexcept { return socket_handle_.reset(); }

  [[nodiscard]] foundation::Expected<SocketEndpoint> local_endpoint() const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> send_to(
      std::span<const std::uint8_t> datagram_payload,
      const SocketEndpoint& destination_endpoint,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<UdpDatagramInfo> receive_from(
      std::span<std::uint8_t> receive_buffer,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<UdpDatagramInfo> try_receive_from(
      std::span<std::uint8_t> receive_buffer) const noexcept {
    return receive_from(receive_buffer, foundation::Deadline::immediate());
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<UdpDatagramInfo>> async_receive_from(
      std::span<std::uint8_t> receive_buffer,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_open()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    for (;;) {
      const auto res = try_receive_from(receive_buffer);
      if (res.has_value() || res.error().code() != foundation::StatusCode::WouldBlock) {
        co_return res;
      }
      const auto ready = co_await system::async_wait_handle_once(
          socket_handle_.borrow(), system::SignalMask::channel_readable_or_closed(), deadline,
          executor);
      if (!ready.has_value()) {
        co_return foundation::unexpected(ready.error());
      }
    }
  }

  // Takes `destination_endpoint` by owning value so temporary `SocketEndpoint{...}` arguments
  // never dangle across lazy `Task` suspension (`datagram_payload` is caller-pinned I/O memory
  // that must remain valid until `co_await` completes).
  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_send_to(
      std::span<const std::uint8_t> datagram_payload,
      SocketEndpoint destination_endpoint,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_open()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    for (;;) {
      const auto res = send_to(datagram_payload, destination_endpoint,
                               foundation::Deadline::immediate());
      if (res.has_value() || res.error().code() != foundation::StatusCode::WouldBlock) {
        co_return res;
      }
      const system::SignalMask writable_mask =
          system::WaitSignal::Writable | system::WaitSignal::Error;
      const auto ready = co_await system::async_wait_handle_once(
          socket_handle_.borrow(), writable_mask, deadline, executor);
      if (!ready.has_value()) {
        co_return foundation::unexpected(ready.error());
      }
    }
  }

  // IGMPv2/v3 multicast group join (e.g. `Ipv4Address::mdns_multicast()` `224.0.0.251`).
  [[nodiscard]] foundation::Status join_multicast_v4(
      Ipv4Address multicast_group,
      Ipv4Address local_interface_address = Ipv4Address::any()) const noexcept;

  [[nodiscard]] foundation::Status leave_multicast_v4(
      Ipv4Address multicast_group,
      Ipv4Address local_interface_address = Ipv4Address::any()) const noexcept;

  // MLDv2 IPv6 multicast group join/leave (`ff02::fb` mDNSv6, etc.).
  [[nodiscard]] foundation::Status join_multicast_v6(
      const Ipv6Address& multicast_group, std::uint32_t interface_index = 0U) const noexcept;

  [[nodiscard]] foundation::Status leave_multicast_v6(
      const Ipv6Address& multicast_group, std::uint32_t interface_index = 0U) const noexcept;

  [[nodiscard]] foundation::Status set_multicast_ttl(std::uint8_t hop_limit) const noexcept;
  [[nodiscard]] foundation::Status set_broadcast_enabled(bool enabled) const noexcept;

 private:
  system::DescriptorHandle socket_handle_{};
};

}  // namespace gbx::api::networking
