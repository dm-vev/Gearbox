/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   TcpListener.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for tcp listener.
 * Primary types: AcceptedTcpPeer, TcpListener.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstdint>
#include <utility>

#include "gbx/Api/Networking/SocketEndpoint.hpp"
#include "gbx/Api/Networking/SocketOptions.hpp"
#include "gbx/Api/Networking/TcpStream.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::networking {

struct AcceptedTcpPeer {
  TcpStream stream{};
  SocketEndpoint peer_endpoint{};
};

// Move-only RAII passive TCP server socket used by Gearbox6's on-demand local WebDAV, HTTP file
// browser, and SFTP file-transfer daemons.
class TcpListener {
 public:
  static constexpr std::uint16_t kDefaultBacklog = 8U;
  static constexpr std::uint16_t kMaxBacklog = 32U;

  TcpListener() noexcept = default;
  explicit TcpListener(system::DescriptorHandle listener_handle) noexcept
      : listener_handle_(std::move(listener_handle)) {}

  TcpListener(const TcpListener&) = delete;
  TcpListener& operator=(const TcpListener&) = delete;
  TcpListener(TcpListener&&) noexcept = default;
  TcpListener& operator=(TcpListener&&) noexcept = default;
  ~TcpListener() noexcept = default;

  [[nodiscard]] static foundation::Expected<TcpListener> bind_listen(
      const SocketEndpoint& local_bind_endpoint,
      std::uint16_t listen_backlog = kDefaultBacklog,
      const SocketOptions& options = {}) noexcept;

  [[nodiscard]] bool is_listening() const noexcept { return listener_handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_listening(); }

  [[nodiscard]] system::BorrowedHandle wait_handle() const noexcept {
    return listener_handle_.borrow();
  }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept {
    return listener_handle_.borrow();
  }

  foundation::Status close() noexcept { return listener_handle_.reset(); }

  [[nodiscard]] foundation::Expected<SocketEndpoint> local_endpoint() const noexcept;

  [[nodiscard]] foundation::Expected<AcceptedTcpPeer> accept(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<AcceptedTcpPeer> try_accept() const noexcept {
    return accept(foundation::Deadline::immediate());
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<AcceptedTcpPeer>> async_accept(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_listening()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    for (;;) {
      auto accepted = try_accept();
      if (accepted.has_value() || accepted.error().code() != foundation::StatusCode::WouldBlock) {
        co_return accepted;
      }
      const auto ready = co_await system::async_wait_handle_once(
          listener_handle_.borrow(), system::SignalMask::channel_readable_or_closed(), deadline,
          executor);
      if (!ready.has_value()) {
        co_return foundation::unexpected(ready.error());
      }
    }
  }

 private:
  system::DescriptorHandle listener_handle_{};
};

}  // namespace gbx::api::networking
