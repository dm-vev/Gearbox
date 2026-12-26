/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiStorage
 * File:   File.hpp
 *
 * Layer 2 VFS file, directory, path, locking, and key-value storage API header for file.
 * Primary types: SeekOrigin, DeviceControlDirection, DeviceControlCommand, File.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

#include "gbx/Api/Storage/AdvisoryFileLock.hpp"
#include "gbx/Api/Storage/FileAttributes.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/ScatterBuffer.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::storage {

enum class SeekOrigin : std::uint8_t {
  FromStart = 0,
  FromCurrent = 1,
  FromEnd = 2,
  NextData = 3,
  NextHole = 4,
};

enum class DeviceControlDirection : std::uint8_t {
  None = 0,
  ReadFromDevice = 1,
  WriteToDevice = 2,
  ReadWrite = 3,
};

// Type-safe 32-bit structured `device_control` command word:
//   bits [31:30] : transfer direction
//   bits [29:16] : payload byte size (`0..16383`)
//   bits [15:8]  : device domain
//   bits [7:0]   : domain-local command code
class DeviceControlCommand {
 public:
  static constexpr std::uint32_t kMaxPayloadBytes = 0x3FFFU;

  constexpr DeviceControlCommand() noexcept = default;
  constexpr explicit DeviceControlCommand(std::uint32_t raw_word) noexcept : raw_(raw_word) {}

  [[nodiscard]] static constexpr DeviceControlCommand make(
      std::uint8_t domain, std::uint8_t command_code, DeviceControlDirection direction,
      std::size_t payload_bytes) noexcept {
    return DeviceControlCommand{
        ((static_cast<std::uint32_t>(direction) & 0x3U) << 30U) |
        ((static_cast<std::uint32_t>(payload_bytes) & kMaxPayloadBytes) << 16U) |
        (static_cast<std::uint32_t>(domain) << 8U) |
        static_cast<std::uint32_t>(command_code)};
  }

  [[nodiscard]] static constexpr DeviceControlCommand no_payload(
      std::uint8_t domain, std::uint8_t command_code) noexcept {
    return make(domain, command_code, DeviceControlDirection::None, 0U);
  }

  template <typename PayloadType>
  requires(std::is_trivially_copyable_v<PayloadType> && sizeof(PayloadType) <= kMaxPayloadBytes)
  [[nodiscard]] static constexpr DeviceControlCommand for_read(
      std::uint8_t domain, std::uint8_t command_code) noexcept {
    return make(domain, command_code, DeviceControlDirection::ReadFromDevice, sizeof(PayloadType));
  }

  template <typename PayloadType>
  requires(std::is_trivially_copyable_v<PayloadType> && sizeof(PayloadType) <= kMaxPayloadBytes)
  [[nodiscard]] static constexpr DeviceControlCommand for_write(
      std::uint8_t domain, std::uint8_t command_code) noexcept {
    return make(domain, command_code, DeviceControlDirection::WriteToDevice, sizeof(PayloadType));
  }

  template <typename PayloadType>
  requires(std::is_trivially_copyable_v<PayloadType> && sizeof(PayloadType) <= kMaxPayloadBytes)
  [[nodiscard]] static constexpr DeviceControlCommand for_read_write(
      std::uint8_t domain, std::uint8_t command_code) noexcept {
    return make(domain, command_code, DeviceControlDirection::ReadWrite, sizeof(PayloadType));
  }

  [[nodiscard]] constexpr std::uint32_t raw() const noexcept { return raw_; }

  [[nodiscard]] constexpr DeviceControlDirection direction() const noexcept {
    return static_cast<DeviceControlDirection>((raw_ >> 30U) & 0x3U);
  }

  [[nodiscard]] constexpr std::uint32_t encoded_size_bytes() const noexcept {
    return (raw_ >> 16U) & kMaxPayloadBytes;
  }

  [[nodiscard]] constexpr std::uint8_t domain() const noexcept {
    return static_cast<std::uint8_t>((raw_ >> 8U) & 0xFFU);
  }

  [[nodiscard]] constexpr std::uint8_t code() const noexcept {
    return static_cast<std::uint8_t>(raw_ & 0xFFU);
  }

  [[nodiscard]] constexpr bool operator==(const DeviceControlCommand&) const noexcept = default;

 private:
  std::uint32_t raw_{0U};
};

class File;

// Move-only RAII handle to an open VFS file, character/block device node, or virtual service file.
class File {
 public:
  struct TempAtomicFile;

  File() noexcept = default;
  explicit File(system::DescriptorHandle file_handle) noexcept
      : handle_(std::move(file_handle)) {}

  File(const File&) = delete;
  File& operator=(const File&) = delete;
  File(File&&) noexcept = default;
  File& operator=(File&&) noexcept = default;
  ~File() noexcept = default;

  [[nodiscard]] static foundation::Expected<File> open(
      const Path& file_path,
      const OpenOptions& options = OpenOptions::read_only()) noexcept;

  [[nodiscard]] static foundation::Expected<File> open(
      std::string_view raw_utf8_path,
      const OpenOptions& options = OpenOptions::read_only()) noexcept {
    const auto parsed = Path::parse_normalized(raw_utf8_path);
    if (!parsed.has_value()) {
      return foundation::unexpected(parsed.error());
    }
    return open(parsed.value(), options);
  }

  // Builds a UTF-8 codepoint-safe sibling temporary path `.<truncated_stem>.<nonce>.gbxtmp`
  // guaranteed to stay `<= Path::kMaxComponentBytes` (`63`B) even on ~28-char Cyrillic filenames.
  [[nodiscard]] static foundation::Expected<Path> build_temp_atomic_path(
      const Path& target_final_path, std::uint64_t nonce) noexcept {
    return Path::make_atomic_temp_sibling(target_final_path, nonce);
  }

  // Creates an exclusive sibling temporary file (`.<stem>.<nonce>.gbxtmp`, truncated on a clean
  // UTF-8 codepoint boundary to `<= 63` bytes) in the same mount directory as `target_final_path`.
  [[nodiscard]] static foundation::Expected<TempAtomicFile> create_temp_atomic(
      const Path& target_final_path,
      PermissionMask permissions = PermissionMask::default_file()) noexcept;

  [[nodiscard]] static foundation::Expected<FileAttributes> stat_path(
      const Path& target_path, bool follow_symlinks = true) noexcept;

  [[nodiscard]] static File adopt(system::DescriptorHandle raw_file_handle) noexcept {
    return File{std::move(raw_file_handle)};
  }

  [[nodiscard]] bool is_open() const noexcept { return handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_open(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return handle_.borrow(); }
  [[nodiscard]] system::DescriptorHandle release_handle() noexcept { return std::move(handle_); }

  foundation::Status close() noexcept { return handle_.reset(); }

  // --- Synchronous sequential, positional, and scatter-gather I/O ---

  [[nodiscard]] foundation::Expected<std::size_t> read(
      std::span<std::uint8_t> destination) const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> write(
      std::span<const std::uint8_t> source) const noexcept;

  [[nodiscard]] foundation::Status write_all(
      std::span<const std::uint8_t> source) const noexcept {
    std::size_t total_written = 0U;
    while (total_written < source.size()) {
      const auto res = write(source.subspan(total_written));
      if (!res.has_value()) {
        if (res.error().code() == foundation::StatusCode::Interrupted) {
          continue;
        }
        return res.error();
      }
      if (res.value() == 0U) {
        return foundation::StatusCode::InputOutputError;
      }
      total_written += res.value();
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Expected<std::size_t> read_at(
      std::uint64_t offset_bytes, std::span<std::uint8_t> destination) const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> write_at(
      std::uint64_t offset_bytes, std::span<const std::uint8_t> source) const noexcept;

  [[nodiscard]] foundation::Status write_all_at(
      std::uint64_t offset_bytes, std::span<const std::uint8_t> source) const noexcept {
    std::size_t total_written = 0U;
    while (total_written < source.size()) {
      const auto res = write_at(offset_bytes + total_written, source.subspan(total_written));
      if (!res.has_value()) {
        if (res.error().code() == foundation::StatusCode::Interrupted) {
          continue;
        }
        return res.error();
      }
      if (res.value() == 0U) {
        return foundation::StatusCode::InputOutputError;
      }
      total_written += res.value();
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Expected<std::size_t> read_vectored(
      std::span<const foundation::ScatterBuffer> segments) const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> write_vectored(
      std::span<const foundation::ConstScatterBuffer> segments) const noexcept;

  // --- Positioning, metadata, sizing, durability, and advisory locking ---

  [[nodiscard]] foundation::Expected<std::uint64_t> seek(
      std::int64_t offset_delta, SeekOrigin origin = SeekOrigin::FromStart) const noexcept;

  [[nodiscard]] foundation::Expected<std::uint64_t> tell() const noexcept {
    return seek(0LL, SeekOrigin::FromCurrent);
  }

  [[nodiscard]] foundation::Expected<FileAttributes> attributes() const noexcept;

  [[nodiscard]] foundation::Status set_attributes(
      const AttributeUpdateRequest& request) const noexcept;

  [[nodiscard]] foundation::Status truncate(std::uint64_t new_size_bytes) const noexcept;

  [[nodiscard]] foundation::Status sync_data() const noexcept;

  [[nodiscard]] foundation::Status sync_all() const noexcept;

  [[nodiscard]] foundation::Expected<ScopedFileLock> lock(
      LockMode mode, FileLockRange byte_range = FileLockRange::entire_file(),
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    return ScopedFileLock::acquire(handle_.borrow(), mode, byte_range, deadline);
  }

  [[nodiscard]] foundation::Expected<ScopedFileLock> try_lock(
      LockMode mode, FileLockRange byte_range = FileLockRange::entire_file()) const noexcept {
    return ScopedFileLock::try_acquire(handle_.borrow(), mode, byte_range);
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<ScopedFileLock>> async_lock(
      LockMode mode, FileLockRange byte_range = FileLockRange::entire_file(),
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr) const noexcept {
    return ScopedFileLock::async_acquire(handle_.borrow(), mode, byte_range, deadline, executor);
  }

  // --- Structured DeviceControl (`/dev/*` and `ResourceServer` nodes) ---

  [[nodiscard]] foundation::Expected<std::size_t> device_control(
      DeviceControlCommand command,
      std::span<const std::uint8_t> input_bytes = {},
      std::span<std::uint8_t> output_bytes = {}) const noexcept;

  template <typename ResponseStruct>
  requires(std::is_trivially_copyable_v<ResponseStruct>)
  [[nodiscard]] foundation::Expected<ResponseStruct> device_control_read(
      std::uint8_t domain, std::uint8_t command_code) const noexcept {
    ResponseStruct out{};
    const auto cmd = DeviceControlCommand::for_read<ResponseStruct>(domain, command_code);
    const auto out_span =
        std::span<std::uint8_t>{reinterpret_cast<std::uint8_t*>(&out), sizeof(ResponseStruct)};
    const auto res = device_control(cmd, {}, out_span);
    if (!res.has_value()) {
      return foundation::unexpected(res.error());
    }
    if (res.value() < sizeof(ResponseStruct)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return out;
  }

  template <typename RequestStruct>
  requires(std::is_trivially_copyable_v<RequestStruct>)
  [[nodiscard]] foundation::Status device_control_write(
      std::uint8_t domain, std::uint8_t command_code, const RequestStruct& payload) const noexcept {
    const auto cmd = DeviceControlCommand::for_write<RequestStruct>(domain, command_code);
    const auto in_span = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(&payload), sizeof(RequestStruct)};
    const auto res = device_control(cmd, in_span, {});
    return res.has_value() ? foundation::Status::ok() : res.error();
  }

  // --- Asynchronous WaitSet-driven C++20 stackless coroutine I/O & durability ---

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_read(
      std::span<std::uint8_t> destination,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_open()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    for (;;) {
      const auto res = read(destination);
      if (res.has_value()) {
        co_return res;
      }
      if (res.error().code() == foundation::StatusCode::Interrupted) {
        continue;
      }
      if (res.error().code() != foundation::StatusCode::WouldBlock) {
        co_return res;
      }
      const auto ready = co_await system::async_wait_handle_once(
          handle_.borrow(), system::SignalMask::channel_readable_or_closed(), deadline, executor);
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
      const auto res = write(source);
      if (res.has_value()) {
        co_return res;
      }
      if (res.error().code() == foundation::StatusCode::Interrupted) {
        continue;
      }
      if (res.error().code() != foundation::StatusCode::WouldBlock) {
        co_return res;
      }
      const system::SignalMask mask =
          system::WaitSignal::Writable | system::WaitSignal::PeerClosed | system::WaitSignal::Error;
      const auto ready =
          co_await system::async_wait_handle_once(handle_.borrow(), mask, deadline, executor);
      if (!ready.has_value()) {
        co_return foundation::unexpected(ready.error());
      }
    }
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_write_all(
      std::span<const std::uint8_t> source,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_open()) {
      co_return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    std::size_t written = 0U;
    while (written < source.size()) {
      const auto chunk = co_await async_write(source.subspan(written), executor, deadline);
      if (!chunk.has_value()) {
        co_return chunk.error();
      }
      if (chunk.value() == 0U) {
        co_return foundation::Status{foundation::StatusCode::InputOutputError};
      }
      written += chunk.value();
    }
    co_return foundation::Status::ok();
  }

  // Non-blocking flush initiation awaiting `WaitSignal::Writable | User0 | Error` on `WaitSet`
  // while dirty BlockBufferCache sectors drain to SPI microSD or internal LittleFS flash.
  [[nodiscard]] coroutines::Task<foundation::Status> async_sync_data(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    co_return co_await async_sync_impl(/*include_metadata=*/false, executor, deadline);
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_sync_all(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    co_return co_await async_sync_impl(/*include_metadata=*/true, executor, deadline);
  }

 private:
  [[nodiscard]] static foundation::Status try_sync_nonblocking_raw(
      system::BorrowedHandle open_file, bool include_metadata) noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_sync_impl(
      bool include_metadata, coroutines::IAsyncExecutor* executor,
      foundation::Deadline deadline) const noexcept {
    if (!is_open()) {
      co_return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    const system::SignalMask sync_complete_mask =
        system::WaitSignal::Writable | system::WaitSignal::User0 | system::WaitSignal::Error |
        system::WaitSignal::PeerClosed;
    for (;;) {
      const foundation::Status st = try_sync_nonblocking_raw(handle_.borrow(), include_metadata);
      if (st.is_ok()) {
        co_return st;
      }
      if (st.code() == foundation::StatusCode::Interrupted) {
        continue;
      }
      if (st.code() != foundation::StatusCode::WouldBlock &&
          st.code() != foundation::StatusCode::Busy) {
        co_return st;
      }
      const auto ready = co_await system::async_wait_handle_once(
          handle_.borrow(), sync_complete_mask, deadline, executor);
      if (!ready.has_value()) {
        co_return ready.error();
      }
    }
  }

  system::DescriptorHandle handle_{};
};

struct File::TempAtomicFile {
  File file{};
  Path temporary_path{};
  Path target_path{};
};

static_assert(DeviceControlCommand::for_read<std::uint64_t>(0x0AU, 0x01U).domain() == 0x0AU);
static_assert(DeviceControlCommand::for_read<std::uint64_t>(0x0AU, 0x01U).code() == 0x01U);
static_assert(DeviceControlCommand::for_read<std::uint64_t>(0x0AU, 0x01U).encoded_size_bytes() ==
              8U);

}  // namespace gbx::api::storage
