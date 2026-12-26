/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiHardwareIo
 * File:   HardwareDiagnosticsClient.hpp
 *
 * Layer 2 GPIO, I2C, serial UART, and USB mode control API header for hardware diagnostics client.
 * Primary types: SharedSpiDevice, SpiDeviceContentionMetrics, SharedSpiContentionReport, SiliconThermalStatus.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::hardware_io {

// On LilyGO T-Deck Plus, the ST7789 320x240 TFT, microSD card slot, and Semtech SX1262 LoRa
// transceiver share a single physical SPI host arbitrated by World0 with LoRa DIO1 preemption.
enum class SharedSpiDevice : std::uint8_t {
  DisplaySt7789 = 0,
  StorageMicroSd = 1,
  RadioSx1262LoRa = 2,
};

[[nodiscard]] constexpr std::string_view shared_spi_device_name(SharedSpiDevice dev) noexcept {
  switch (dev) {
    case SharedSpiDevice::DisplaySt7789:
      return "ST7789 Display";
    case SharedSpiDevice::StorageMicroSd:
      return "MicroSD Slot";
    case SharedSpiDevice::RadioSx1262LoRa:
      return "SX1262 LoRa Radio";
  }
  return "Unknown";
}

struct SpiDeviceContentionMetrics {
  SharedSpiDevice device{SharedSpiDevice::DisplaySt7789};
  std::uint64_t completed_transactions{0ULL};
  std::uint64_t transferred_bytes{0ULL};
  std::uint64_t active_bus_time_us{0ULL};
  std::uint64_t lock_wait_time_us{0ULL};
  std::uint32_t peak_lock_wait_us{0U};
  std::uint32_t lora_irq_preemptions{0U};
  std::uint32_t bus_timeout_or_crc_faults{0U};
};

struct SharedSpiContentionReport {
  static constexpr std::size_t kDeviceCount = 3U;

  std::array<SpiDeviceContentionMetrics, kDeviceCount> devices{};
  foundation::Duration measurement_window{};
  std::uint16_t overall_bus_busy_permille{0U};
  std::uint16_t contention_stall_permille{0U};

  [[nodiscard]] constexpr const SpiDeviceContentionMetrics& for_device(
      SharedSpiDevice target) const noexcept {
    const auto idx = static_cast<std::size_t>(target);
    return devices[idx < kDeviceCount ? idx : 0U];
  }
};

struct SiliconThermalStatus {
  std::int16_t current_deci_celsius{250};  // e.g. 415 -> 41.5 C
  std::int16_t session_peak_deci_celsius{250};
  std::int16_t throttle_threshold_deci_celsius{800};
  bool cpu_frequency_throttled{false};

  [[nodiscard]] constexpr std::int16_t whole_celsius() const noexcept {
    return static_cast<std::int16_t>(current_deci_celsius / 10);
  }
};

struct MemorySubsystemHealth {
  std::uint32_t external_psram_bytes{8U * 1024U * 1024U};
  std::uint32_t internal_flash_bytes{16U * 1024U * 1024U};
  std::uint16_t psram_clock_mhz{80U};
  std::uint16_t flash_clock_mhz{80U};
  std::uint32_t mmu_window_remaps{0U};
  std::uint32_t xip_demand_faults{0U};
  std::uint32_t flash_io_retry_count{0U};
  std::uint32_t config_partition_max_erase_count{0U};
  bool psram_boot_self_test_ok{true};
  bool dual_ota_slots_consistent{true};
};

struct HardwareDiagnosticsSnapshot {
  foundation::MonotonicTime captured_at{};
  SharedSpiContentionReport spi_bus{};
  SiliconThermalStatus silicon_thermal{};
  MemorySubsystemHealth memory_health{};
};

// Telemetry client reporting shared SPI bus contention (ST7789 vs microSD vs SX1262),
// ESP32-S3 die temperature, and 8 MB PSRAM / 16 MB Flash health for Terminal & System Settings.
class HardwareDiagnosticsClient {
 public:
  static constexpr std::string_view kServiceName = "gbx.hardware_io.diagnostics";

  HardwareDiagnosticsClient() noexcept = default;
  explicit HardwareDiagnosticsClient(ipc::RpcClient rpc_connection) noexcept
      : rpc_(std::move(rpc_connection)) {}

  HardwareDiagnosticsClient(const HardwareDiagnosticsClient&) = delete;
  HardwareDiagnosticsClient& operator=(const HardwareDiagnosticsClient&) = delete;
  HardwareDiagnosticsClient(HardwareDiagnosticsClient&&) noexcept = default;
  HardwareDiagnosticsClient& operator=(HardwareDiagnosticsClient&&) noexcept = default;
  ~HardwareDiagnosticsClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<HardwareDiagnosticsClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<HardwareDiagnosticsClient>>
  async_connect(
      const ipc::ServiceDirectory& directory,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto ep = co_await directory.async_connect_service(
        kServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!ep.has_value()) {
      co_return foundation::unexpected(ep.error());
    }
    co_return HardwareDiagnosticsClient{
        ipc::RpcClient{std::move(ep.value()), ipc::protocol_id_from_name(kServiceName)}};
  }

  [[nodiscard]] static coroutines::Task<foundation::Expected<HardwareDiagnosticsClient>>
  async_connect(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  [[nodiscard]] foundation::Expected<HardwareDiagnosticsSnapshot> query_snapshot(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Non-blocking WaitSet-backed coroutine querying diagnostics telemetry without blocking EventLoop.
  [[nodiscard]] coroutines::Task<foundation::Expected<HardwareDiagnosticsSnapshot>>
  async_query_snapshot(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<SharedSpiContentionReport> query_spi_contention(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<SiliconThermalStatus> query_silicon_thermal(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<MemorySubsystemHealth> query_memory_health(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status reset_spi_counters(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

 private:
  ipc::RpcClient rpc_{};
};

}  // namespace gbx::api::hardware_io
