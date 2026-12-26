/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   TcpStream.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for tcp stream.
 * Primary types: TcpStream.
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

#include "gbx/Api/Networking/SocketEndpoint.hpp"
#include "gbx/Api/Networking/SocketOptions.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/ScatterBuffer.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::networking {

// Move-only RAII connected TCP byte-stream socket.
// Backed by a `system::DescriptorHandle` supporting non-blocking `WaitSet` multiplexing
// (`wait_handle()`) as well as C++20 stackless coroutine suspension (`async_read` / `async_write_all`).
class TcpStream {
 public:
  TcpStream() noexcept = default;

  TcpStream(system::DescriptorHandle socket_handle, SocketEndpoint connected_peer) noexcept
      : socket_handle_(std::move(socket_handle)), cached_peer_(connected_peer) {}

  TcpStream(const TcpStream&) = delete;
  TcpStream& operator=(const TcpStream&) = delete;
  TcpStream(TcpStream&&) noexcept = default;
  TcpStream& operator=(TcpStream&&) noexcept = default;
  ~TcpStream() noexcept = default;

  [[nodiscard]] static foundation::Expected<TcpStream> connect(
      const SocketEndpoint& remote_endpoint,
      const SocketOptions& options = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Takes `remote_endpoint` (~24 B) and `options` (~64 B) by owning value so default `= {}` or
  // temporary endpoint arguments never dangle across lazy `Task` suspension.
  [[nodiscard]] static coroutines::Task<foundation::Expected<TcpStream>> async_connect(
      SocketEndpoint remote_endpoint,
      SocketOptions options = {},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static TcpStream adopt(system::DescriptorHandle socket_handle,
                                       SocketEndpoint known_peer = {}) noexcept {
    return TcpStream{std::move(socket_handle), known_peer};
  }

  [[nodiscard]] bool is_open() const noexcept { return socket_handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_open(); }

  // Direct WaitSet handle access (`WaitSet::attach(stream.wait_handle(), key, ...)`).
  [[nodiscard]] system::BorrowedHandle wait_handle() const noexcept {
    return socket_handle_.borrow();
  }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return socket_handle_.borrow(); }
  [[nodiscard]] system::DescriptorHandle release_handle() noexcept {
    return std::move(socket_handle_);
  }

  foundation::Status close() noexcept { return socket_handle_.reset(); }

  // Half-closes the outbound TCP direction (transmitting `FIN`) while keeping inbound reads open.
  [[nodiscard]] foundation::Status shutdown_write() const noexcept;

  [[nodiscard]] foundation::Status apply_options(const SocketOptions& options) const noexcept;

  [[nodiscard]] foundation::Expected<SocketEndpoint> local_endpoint() const noexcept;
  [[nodiscard]] foundation::Expected<SocketEndpoint> peer_endpoint() const noexcept;

  // --- Synchronous Stream I/O (`0` returned from `read` denotes clean peer EOF) ---

  [[nodiscard]] foundation::Expected<std::size_t> read(
      std::span<std::uint8_t> destination,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-blocking readiness try-read returning `StatusCode::WouldBlock` when RX window is empty.
  [[nodiscard]] foundation::Expected<std::size_t> try_read(
      std::span<std::uint8_t> destination) const noexcept {
    return read(destination, foundation::Deadline::immediate());
  }

  [[nodiscard]] foundation::Expected<std::size_t> write(
      std::span<const std::uint8_t> source,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> try_write(
      std::span<const std::uint8_t> source) const noexcept {
    return write(source, foundation::Deadline::immediate());
  }

  [[nodiscard]] foundation::Expected<std::size_t> write_vectored(
      std::span<const foundation::ConstScatterBuffer> segments,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status write_all(
      std::span<const std::uint8_t> source,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    std::size_t written = 0U;
    while (written < source.size()) {
      const auto res = write(source.subspan(written), deadline);
      if (!res.has_value()) {
        if (res.error().code() == foundation::StatusCode::Interrupted) {
          continue;
        }
        return res.error();
      }
      if (res.value() == 0U) {
        return foundation::StatusCode::PeerClosed;
      }
      written += res.value();
    }
    return foundation::Status::ok();
  }

  // --- Asynchronous C++20 Coroutine Stream I/O ---

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_read(
      std::span<std::uint8_t> destination,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_open()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    for (;;) {
      const auto res = try_read(destination);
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

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_write(
      std::span<const std::uint8_t> source,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_open()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    for (;;) {
      const auto res = try_write(source);
      if (res.has_value() || res.error().code() != foundation::StatusCode::WouldBlock) {
        co_return res;
      }
      const system::SignalMask writable_mask =
          system::WaitSignal::Writable | system::WaitSignal::PeerClosed | system::WaitSignal::Error;
      const auto ready = co_await system::async_wait_handle_once(
          socket_handle_.borrow(), writable_mask, deadline, executor);
      if (!ready.has_value()) {
        co_return foundation::unexpected(ready.error());
      }
    }
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_write_all(
      std::span<const std::uint8_t> source,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    std::size_t written = 0U;
    while (written < source.size()) {
      const auto res = co_await async_write(source.subspan(written), executor, deadline);
      if (!res.has_value()) {
        if (res.error().code() == foundation::StatusCode::Interrupted) {
          continue;
        }
        co_return res.error();
      }
      if (res.value() == 0U) {
        co_return foundation::Status{foundation::StatusCode::PeerClosed};
      }
      written += res.value();
    }
    co_return foundation::Status::ok();
  }

 private:
  system::DescriptorHandle socket_handle_{};
  SocketEndpoint cached_peer_{};
};

}  // namespace gbx::api::networking
