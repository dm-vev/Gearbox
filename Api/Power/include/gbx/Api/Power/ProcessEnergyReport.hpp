/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiPower
 * File:   ProcessEnergyReport.hpp
 *
 * Layer 2 battery, charger, communication profile, and wake-lock API header for process energy report.
 * Primary types: HardwareEnergyWeights, ProcessEnergyEntry, SystemEnergySummary, ProcessEnergyReportClient.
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
#include <utility>

#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::power {

inline constexpr std::string_view kEnergyReportServiceName = "gbx.power.energy_report";
inline constexpr ipc::ProtocolId kEnergyReportProtocol =
    ipc::protocol_id_from_name(kEnergyReportServiceName);

// Reference LilyGO T-Deck Plus subsystem current & power model (in microamperes and milliwatts at
// nominal 3.8 V single-cell LiPo) used to attribute battery drain deterministically across World1
// applications and background daemons (`meshd`, `syncd`, `gpsd`, `audiod`).
struct HardwareEnergyWeights {
  static constexpr std::uint32_t kNominalPackVoltageMv = 3800U;

  std::uint32_t nominal_pack_voltage_mv{kNominalPackVoltageMv};
  std::uint32_t cpu_active_ua{42'000U};          // ~42 mA (~160 mW) per active Xtensa LX7 @ 240 MHz
  std::uint32_t wifi_hold_ua{115'000U};          // ~115 mA (~437 mW) 2.4 GHz Wi-Fi station hold
  std::uint32_t lora_tx_ua{118'000U};            // ~118 mA (~448 mW) Semtech SX1262 +22 dBm TX
  std::uint32_t gnss_active_ua{29'000U};         // ~29 mA (~110 mW) u-blox GNSS fix / track (`gpsd`)
  std::uint32_t i2s_audio_playback_ua{38'000U};  // ~38 mA (~144 mW) I2S speaker playback (`audiod`)
  std::uint32_t i2s_audio_capture_ua{16'000U};   // ~16 mA (~61 mW) I2S microphone capture (`audiod`)
  std::uint32_t wake_lock_overhead_ua{14'000U};  // ~14 mA (~53 mW) prevented Light Sleep penalty
  std::uint32_t spi_energy_nwh_per_kb{45U};      // Nano-watt-hour equivalent per KB SPI DMA

  [[nodiscard]] constexpr std::uint32_t microamps_to_milliwatts(
      std::uint32_t current_ua) const noexcept {
    const std::uint64_t scaled =
        (static_cast<std::uint64_t>(current_ua) * nominal_pack_voltage_mv) + 500'000ULL;
    return static_cast<std::uint32_t>(scaled / 1'000'000ULL);
  }

  [[nodiscard]] constexpr std::uint32_t cpu_active_mw() const noexcept {
    return microamps_to_milliwatts(cpu_active_ua);
  }
  [[nodiscard]] constexpr std::uint32_t wifi_hold_mw() const noexcept {
    return microamps_to_milliwatts(wifi_hold_ua);
  }
  [[nodiscard]] constexpr std::uint32_t lora_tx_mw() const noexcept {
    return microamps_to_milliwatts(lora_tx_ua);
  }
  [[nodiscard]] constexpr std::uint32_t gnss_active_mw() const noexcept {
    return microamps_to_milliwatts(gnss_active_ua);
  }
  [[nodiscard]] constexpr std::uint32_t i2s_audio_playback_mw() const noexcept {
    return microamps_to_milliwatts(i2s_audio_playback_ua);
  }
  [[nodiscard]] constexpr std::uint32_t i2s_audio_capture_mw() const noexcept {
    return microamps_to_milliwatts(i2s_audio_capture_ua);
  }
  [[nodiscard]] constexpr std::uint32_t wake_lock_overhead_mw() const noexcept {
    return microamps_to_milliwatts(wake_lock_overhead_ua);
  }
};

// Per-application / per-daemon battery drain attribution record covering CPU, SPI DMA, Wi-Fi bursts,
// LoRa TX airtime, manual GNSS sessions (`gpsd`/Maps), I2S Audio playback & capture (`audiod`/Voice),
// and WakeLock Light-Sleep inhibition.
struct ProcessEnergyEntry {
  system::ProcessId process_id{};
  foundation::StaticString<31U> app_or_service_id{};
  bool is_background_daemon{false};

  // Raw subsystem resource counters accumulated over the active accounting window.
  foundation::Duration cpu_time{foundation::Duration::zero()};
  std::uint64_t spi_bytes{0ULL};
  std::uint64_t wifi_hold_ms{0ULL};
  std::uint64_t lora_tx_airtime_ms{0ULL};
  std::uint64_t gnss_active_ms{0ULL};
  std::uint64_t i2s_audio_playback_ms{0ULL};
  std::uint64_t i2s_audio_capture_ms{0ULL};
  std::uint64_t wake_lock_ms{0ULL};
  std::uint32_t wakeup_count{0U};

  // Attributed energy consumption in microamp-hours (`1000 uAh = 1.0 mAh`), microwatt-hours
  // (`1000 uWh = 1.0 mWh`), and `[0, 1000]` permille share of total drain.
  std::uint32_t estimated_microamp_hours{0U};
  std::uint32_t estimated_microwatt_hours{0U};
  std::uint16_t estimated_mah_share_permille{0U};

  [[nodiscard]] constexpr foundation::Duration gnss_active_duration() const noexcept {
    return foundation::Duration::from_milliseconds(static_cast<std::int64_t>(gnss_active_ms));
  }

  [[nodiscard]] constexpr foundation::Duration i2s_audio_playback_duration() const noexcept {
    return foundation::Duration::from_milliseconds(
        static_cast<std::int64_t>(i2s_audio_playback_ms));
  }

  [[nodiscard]] constexpr foundation::Duration i2s_audio_capture_duration() const noexcept {
    return foundation::Duration::from_milliseconds(
        static_cast<std::int64_t>(i2s_audio_capture_ms));
  }

  [[nodiscard]] constexpr foundation::Duration total_i2s_audio_duration() const noexcept {
    return foundation::Duration::from_milliseconds(
        static_cast<std::int64_t>(i2s_audio_playback_ms + i2s_audio_capture_ms));
  }

  [[nodiscard]] constexpr std::uint32_t estimated_mah_whole() const noexcept {
    return estimated_microamp_hours / 1000U;
  }

  [[nodiscard]] constexpr std::uint32_t estimated_mah_tenths() const noexcept {
    return (estimated_microamp_hours + 50U) / 100U;
  }

  [[nodiscard]] constexpr std::uint32_t estimated_mwh_whole() const noexcept {
    return estimated_microwatt_hours / 1000U;
  }

  [[nodiscard]] constexpr std::uint32_t average_power_mw(
      foundation::Duration accounting_window) const noexcept {
    const std::int64_t window_ms = accounting_window.milliseconds();
    if (window_ms <= 0 || estimated_microwatt_hours == 0U) {
      return 0U;
    }
    const std::uint64_t avg_mw =
        (static_cast<std::uint64_t>(estimated_microwatt_hours) * 3600ULL) /
        static_cast<std::uint64_t>(window_ms);
    return (avg_mw > 0xFFFF'FFFFULL) ? 0xFFFF'FFFFU : static_cast<std::uint32_t>(avg_mw);
  }

  // Full deterministic integer attribution formula including GNSS and I2S Audio playback/capture.
  [[nodiscard]] static constexpr std::uint32_t compute_estimated_microamp_hours_full(
      foundation::Duration active_cpu_time, std::uint64_t transferred_spi_bytes,
      std::uint64_t held_wifi_ms, std::uint64_t tx_lora_ms, std::uint64_t active_gnss_ms,
      std::uint64_t playback_i2s_ms, std::uint64_t capture_i2s_ms,
      std::uint64_t held_wake_lock_ms,
      const HardwareEnergyWeights& weights = HardwareEnergyWeights{}) noexcept {
    constexpr std::uint64_t kMsPerHour = 3'600'000ULL;
    const std::uint64_t cpu_ms =
        (active_cpu_time.milliseconds() > 0)
            ? static_cast<std::uint64_t>(active_cpu_time.milliseconds())
            : 0ULL;

    const std::uint64_t cpu_uah = (cpu_ms * weights.cpu_active_ua) / kMsPerHour;
    const std::uint64_t wifi_uah = (held_wifi_ms * weights.wifi_hold_ua) / kMsPerHour;
    const std::uint64_t lora_uah = (tx_lora_ms * weights.lora_tx_ua) / kMsPerHour;
    const std::uint64_t gnss_uah = (active_gnss_ms * weights.gnss_active_ua) / kMsPerHour;
    const std::uint64_t audio_out_uah =
        (playback_i2s_ms * weights.i2s_audio_playback_ua) / kMsPerHour;
    const std::uint64_t audio_in_uah =
        (capture_i2s_ms * weights.i2s_audio_capture_ua) / kMsPerHour;
    const std::uint64_t lock_uah =
        (held_wake_lock_ms * weights.wake_lock_overhead_ua) / kMsPerHour;
    // 1 MB SPI DMA @ 20 MHz takes ~400 ms @ ~27 mA -> ~3 uAh per MB.
    const std::uint64_t spi_uah =
        ((transferred_spi_bytes / 1024ULL) * weights.spi_energy_nwh_per_kb) / 15'000ULL;

    const std::uint64_t total_uah = cpu_uah + wifi_uah + lora_uah + gnss_uah + audio_out_uah +
                                    audio_in_uah + lock_uah + spi_uah;
    return (total_uah > 0xFFFF'FFFFULL) ? 0xFFFF'FFFFU : static_cast<std::uint32_t>(total_uah);
  }

  // Backward-compatible 5-counter overload delegating to `compute_estimated_microamp_hours_full`.
  [[nodiscard]] static constexpr std::uint32_t compute_estimated_microamp_hours(
      foundation::Duration active_cpu_time, std::uint64_t transferred_spi_bytes,
      std::uint64_t held_wifi_ms, std::uint64_t tx_lora_ms, std::uint64_t held_wake_lock_ms,
      const HardwareEnergyWeights& weights = HardwareEnergyWeights{}) noexcept {
    return compute_estimated_microamp_hours_full(
        active_cpu_time, transferred_spi_bytes, held_wifi_ms, tx_lora_ms, 0ULL, 0ULL, 0ULL,
        held_wake_lock_ms, weights);
  }

  [[nodiscard]] static constexpr std::uint32_t compute_estimated_microwatt_hours(
      std::uint32_t microamp_hours,
      const HardwareEnergyWeights& weights = HardwareEnergyWeights{}) noexcept {
    const std::uint64_t uwh =
        (static_cast<std::uint64_t>(microamp_hours) * weights.nominal_pack_voltage_mv + 500ULL) /
        1000ULL;
    return (uwh > 0xFFFF'FFFFULL) ? 0xFFFF'FFFFU : static_cast<std::uint32_t>(uwh);
  }

  constexpr void recompute_attribution(
      const HardwareEnergyWeights& weights = HardwareEnergyWeights{}) noexcept {
    estimated_microamp_hours = compute_estimated_microamp_hours_full(
        cpu_time, spi_bytes, wifi_hold_ms, lora_tx_airtime_ms, gnss_active_ms,
        i2s_audio_playback_ms, i2s_audio_capture_ms, wake_lock_ms, weights);
    estimated_microwatt_hours =
        compute_estimated_microwatt_hours(estimated_microamp_hours, weights);
  }

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_u32(process_id.raw());
    (void)writer.write_string(app_or_service_id.view());
    (void)writer.write_bool(is_background_daemon);
    (void)writer.write_duration(cpu_time);
    (void)writer.write_u64(spi_bytes);
    (void)writer.write_u64(wifi_hold_ms);
    (void)writer.write_u64(lora_tx_airtime_ms);
    (void)writer.write_u64(gnss_active_ms);
    (void)writer.write_u64(i2s_audio_playback_ms);
    (void)writer.write_u64(i2s_audio_capture_ms);
    (void)writer.write_u64(wake_lock_ms);
    (void)writer.write_u32(wakeup_count);
    (void)writer.write_u32(estimated_microamp_hours);
    (void)writer.write_u32(estimated_microwatt_hours);
    return writer.write_u16(estimated_mah_share_permille);
  }

  [[nodiscard]] static foundation::Expected<ProcessEnergyEntry> decode(
      ipc::MessageReader& reader) noexcept {
    const auto pid = reader.read_u32();
    const auto id_sv = reader.read_string(31U);
    const auto bg = reader.read_bool();
    const auto cpu = reader.read_duration();
    const auto spi = reader.read_u64();
    const auto wifi = reader.read_u64();
    const auto lora = reader.read_u64();
    const auto gnss = reader.read_u64();
    const auto aud_out = reader.read_u64();
    const auto aud_in = reader.read_u64();
    const auto wl = reader.read_u64();
    const auto wakes = reader.read_u32();
    const auto uah = reader.read_u32();
    const auto uwh = reader.read_u32();
    const auto share = reader.read_u16();
    if (!pid.has_value() || !id_sv.has_value() || !bg.has_value() || !cpu.has_value() ||
        !spi.has_value() || !wifi.has_value() || !lora.has_value() || !gnss.has_value() ||
        !aud_out.has_value() || !aud_in.has_value() || !wl.has_value() || !wakes.has_value() ||
        !uah.has_value() || !uwh.has_value() || !share.has_value()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    ProcessEnergyEntry out{};
    out.process_id = system::ProcessId{pid.value()};
    (void)out.app_or_service_id.assign(id_sv.value());
    out.is_background_daemon = bg.value();
    out.cpu_time = cpu.value();
    out.spi_bytes = spi.value();
    out.wifi_hold_ms = wifi.value();
    out.lora_tx_airtime_ms = lora.value();
    out.gnss_active_ms = gnss.value();
    out.i2s_audio_playback_ms = aud_out.value();
    out.i2s_audio_capture_ms = aud_in.value();
    out.wake_lock_ms = wl.value();
    out.wakeup_count = wakes.value();
    out.estimated_microamp_hours = uah.value();
    out.estimated_microwatt_hours = uwh.value();
    out.estimated_mah_share_permille = share.value();
    return out;
  }
};

// Whole-system energy window summary pairing active app attribution with sleep residency.
struct SystemEnergySummary {
  foundation::Duration accounting_window{foundation::Duration::zero()};
  foundation::Duration light_sleep_residency{foundation::Duration::zero()};
  foundation::Duration active_awake_residency{foundation::Duration::zero()};
  std::uint32_t total_estimated_microamp_hours{0U};
  std::uint32_t total_estimated_microwatt_hours{0U};
  std::uint32_t display_backlight_microamp_hours{0U};
  std::uint32_t lora_background_rx_microamp_hours{0U};
  std::uint32_t gnss_navigation_microamp_hours{0U};
  std::uint32_t i2s_audio_microamp_hours{0U};

  [[nodiscard]] constexpr std::uint16_t light_sleep_residency_permille() const noexcept {
    const std::int64_t window_ms = accounting_window.milliseconds();
    const std::int64_t sleep_ms = light_sleep_residency.milliseconds();
    if (window_ms <= 0 || sleep_ms <= 0) {
      return 0U;
    }
    const std::int64_t permille = (sleep_ms * 1000LL) / window_ms;
    return static_cast<std::uint16_t>(permille <= 1000LL ? permille : 1000LL);
  }

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_duration(accounting_window);
    (void)writer.write_duration(light_sleep_residency);
    (void)writer.write_duration(active_awake_residency);
    (void)writer.write_u32(total_estimated_microamp_hours);
    (void)writer.write_u32(total_estimated_microwatt_hours);
    (void)writer.write_u32(display_backlight_microamp_hours);
    (void)writer.write_u32(lora_background_rx_microamp_hours);
    (void)writer.write_u32(gnss_navigation_microamp_hours);
    return writer.write_u32(i2s_audio_microamp_hours);
  }

  [[nodiscard]] static foundation::Expected<SystemEnergySummary> decode(
      ipc::MessageReader& reader) noexcept {
    const auto win = reader.read_duration();
    const auto slp = reader.read_duration();
    const auto awk = reader.read_duration();
    const auto tot_uah = reader.read_u32();
    const auto tot_uwh = reader.read_u32();
    const auto disp = reader.read_u32();
    const auto lora = reader.read_u32();
    const auto gnss = reader.read_u32();
    const auto audio = reader.read_u32();
    if (!win.has_value() || !slp.has_value() || !awk.has_value() || !tot_uah.has_value() ||
        !tot_uwh.has_value() || !disp.has_value() || !lora.has_value() || !gnss.has_value() ||
        !audio.has_value()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return SystemEnergySummary{
        win.value(),  slp.value(),  awk.value(),  tot_uah.value(), tot_uwh.value(),
        disp.value(), lora.value(), gnss.value(), audio.value(),
    };
  }
};

// Client querying per-application and system-wide battery drain attribution reports.
// All `async_*` operations suspend non-blockingly on `WaitSet` / `EventLoop` via `ipc::RpcClient`.
class ProcessEnergyReportClient {
 public:
  static constexpr ipc::MethodOrdinal kMethodQuerySystemSummary = 1U;
  static constexpr ipc::MethodOrdinal kMethodEnumerateConsumersPage = 2U;
  static constexpr ipc::MethodOrdinal kMethodQueryProcess = 3U;
  static constexpr ipc::MethodOrdinal kMethodResetAccountingWindow = 4U;
  static constexpr std::size_t kMaxConsumersPerRpcPage = 8U;

  ProcessEnergyReportClient() noexcept = default;
  explicit ProcessEnergyReportClient(system::DescriptorHandle endpoint_handle) noexcept
      : rpc_(std::move(endpoint_handle), kEnergyReportProtocol) {}
  explicit ProcessEnergyReportClient(ipc::RpcClient rpc_client) noexcept
      : rpc_(std::move(rpc_client)) {}

  ProcessEnergyReportClient(const ProcessEnergyReportClient&) = delete;
  ProcessEnergyReportClient& operator=(const ProcessEnergyReportClient&) = delete;
  ProcessEnergyReportClient(ProcessEnergyReportClient&&) noexcept = default;
  ProcessEnergyReportClient& operator=(ProcessEnergyReportClient&&) noexcept = default;
  ~ProcessEnergyReportClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<ProcessEnergyReportClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<ProcessEnergyReportClient>>
  async_connect(coroutines::IAsyncExecutor* executor = nullptr,
                foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto dir = ipc::ServiceDirectory::connect(foundation::Deadline::immediate());
    if (!dir.has_value()) {
      co_return foundation::unexpected(dir.error());
    }
    auto handle_res = co_await dir.value().async_connect_service(
        kEnergyReportServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!handle_res.has_value()) {
      co_return foundation::unexpected(handle_res.error());
    }
    co_return ProcessEnergyReportClient{std::move(handle_res).value()};
  }

  [[nodiscard]] static ProcessEnergyReportClient adopt(
      system::DescriptorHandle endpoint_handle) noexcept {
    return ProcessEnergyReportClient{std::move(endpoint_handle)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  [[nodiscard]] foundation::Expected<SystemEnergySummary> query_system_summary(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<SystemEnergySummary>>
  async_query_system_summary(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    ipc::InlineMessageWriter<16U> req{};
    ipc::InlineMessageReceiveBuffer<128U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status st =
        co_await rpc_.async_call(kMethodQuerySystemSummary, req, rep, deadline, executor);
    if (!st.is_ok()) {
      co_return foundation::unexpected(st);
    }
    co_return SystemEnergySummary::decode(rep);
  }

  // Populates `out_entries` sorted descending by `estimated_microamp_hours` and returns count.
  [[nodiscard]] foundation::Expected<std::size_t> enumerate_consumers(
      std::span<ProcessEnergyEntry> out_entries,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_enumerate_consumers(
      std::span<ProcessEnergyEntry> out_entries,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_connected()) {
      co_return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    if (out_entries.empty()) {
      co_return std::size_t{0U};
    }

    std::size_t total_written = 0U;
    std::uint32_t offset = 0U;
    while (total_written < out_entries.size()) {
      const std::size_t remaining = out_entries.size() - total_written;
      const std::size_t page_cap =
          (remaining < kMaxConsumersPerRpcPage) ? remaining : kMaxConsumersPerRpcPage;

      ipc::InlineMessageWriter<32U> req{};
      (void)req.write_u32(offset);
      (void)req.write_u32(static_cast<std::uint32_t>(page_cap));

      ipc::InlineMessageReceiveBuffer<1280U> rep_buf{};
      ipc::MessageReader rep = rep_buf.prepare_reader();
      const foundation::Status st =
          co_await rpc_.async_call(kMethodEnumerateConsumersPage, req, rep, deadline, executor);
      if (!st.is_ok()) {
        co_return foundation::unexpected(st);
      }

      const auto page_count = rep.read_u32();
      const auto has_more = rep.read_bool();
      if (!page_count.has_value() || !has_more.has_value() || page_count.value() > page_cap) {
        co_return foundation::unexpected(
            foundation::Status{foundation::StatusCode::MalformedPayload});
      }
      for (std::uint32_t i = 0U; i < page_count.value(); ++i) {
        auto decoded = ProcessEnergyEntry::decode(rep);
        if (!decoded.has_value()) {
          co_return foundation::unexpected(decoded.error());
        }
        out_entries[total_written++] = decoded.value();
      }
      if (page_count.value() == 0U || !has_more.value()) {
        break;
      }
      offset += page_count.value();
    }
    co_return total_written;
  }

  [[nodiscard]] foundation::Expected<ProcessEnergyEntry> query_process(
      system::ProcessId target_process,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<ProcessEnergyEntry>> async_query_process(
      system::ProcessId target_process,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!target_process.is_valid()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    ipc::InlineMessageWriter<16U> req{};
    (void)req.write_u32(target_process.raw());

    ipc::InlineMessageReceiveBuffer<256U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status st =
        co_await rpc_.async_call(kMethodQueryProcess, req, rep, deadline, executor);
    if (!st.is_ok()) {
      co_return foundation::unexpected(st);
    }
    co_return ProcessEnergyEntry::decode(rep);
  }

  // Resets cumulative energy counters (e.g. upon full 100% charger unplug).
  [[nodiscard]] foundation::Status reset_accounting_window(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_reset_accounting_window(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    ipc::InlineMessageWriter<16U> req{};
    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(kMethodResetAccountingWindow, req, rep, deadline, executor);
  }

 private:
  ipc::RpcClient rpc_{};
};

static_assert(ProcessEnergyEntry::compute_estimated_microamp_hours(
                  foundation::Duration::from_seconds(3600), 0ULL, 0ULL, 0ULL, 0ULL) == 42'000U);
static_assert(ProcessEnergyEntry::compute_estimated_microamp_hours_full(
                  foundation::Duration::zero(), 0ULL, 0ULL, 0ULL, 3'600'000ULL, 3'600'000ULL,
                  3'600'000ULL, 0ULL) == (29'000U + 38'000U + 16'000U));
static_assert(HardwareEnergyWeights{}.gnss_active_mw() == 110U);
static_assert(HardwareEnergyWeights{}.i2s_audio_playback_mw() == 144U);

}  // namespace gbx::api::power
