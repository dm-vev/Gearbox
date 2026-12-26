/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiHardwareIo
 * File:   UsbOperatingMode.hpp
 *
 * Layer 2 GPIO, I2C, serial UART, and USB mode control API header for usb operating mode.
 * Primary types: UsbCMode, UsbHostLinkState, UsbTransitionReason, UsbConnectionStatus.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstdint>
#include <string_view>

#include "gbx/Foundation/Time.hpp"

namespace gbx::api::hardware_io {

// ESP32-S3 native USB-C D+/D- PHY operating personality on LilyGO T-Deck Plus.
enum class UsbCMode : std::uint8_t {
  ChargingOnly = 0,          // D+/D- isolated (zero attack surface on untrusted public chargers)
  SdCardMassStorage = 1,     // USB MSC block export of microSD after safe OS `/sd` unmount
  SerialDebugConsole = 2,    // USB CDC-ACM serial terminal
  CompositeConsoleJtag = 3,  // Native USB Serial + JTAG hardware debug composite
};

enum class UsbHostLinkState : std::uint8_t {
  CableDisconnected = 0,
  VbusPowerOnly = 1,
  BusResetPending = 2,
  Enumerating = 3,
  ConfiguredActive = 4,
  BusSuspended = 5,
  HostEjectedStorage = 6,
};

enum class UsbTransitionReason : std::uint8_t {
  BootDefault = 0,
  UserRequestedSwitch = 1,
  CableAttached = 2,
  CableDisconnectedAutoReclaim = 3,
  HostEjectedMassStorage = 4,
  EmergencyChargingOnlyLockdown = 5,
  SessionPolicyVetoFallback = 6,
};

[[nodiscard]] constexpr std::string_view usb_mode_name(UsbCMode mode) noexcept {
  switch (mode) {
    case UsbCMode::ChargingOnly:
      return "ChargingOnly";
    case UsbCMode::SdCardMassStorage:
      return "SdCardMassStorage";
    case UsbCMode::SerialDebugConsole:
      return "SerialDebugConsole";
    case UsbCMode::CompositeConsoleJtag:
      return "CompositeConsoleJtag";
  }
  return "Unknown";
}

// Snapshot of USB-C VBUS 5V power detection, USB host enumeration state, and Mass Storage activity.
struct UsbConnectionStatus {
  UsbCMode active_mode{UsbCMode::ChargingOnly};
  UsbHostLinkState link_state{UsbHostLinkState::CableDisconnected};
  bool vbus_present{false};
  bool sd_card_exclusively_owned_by_host{false};
  bool host_write_in_progress{false};
  std::uint16_t negotiated_bus_current_ma{0U};
  std::uint64_t msc_blocks_read{0ULL};
  std::uint64_t msc_blocks_written{0ULL};
  foundation::MonotonicTime last_activity_time{};

  [[nodiscard]] constexpr bool is_enumerated_by_pc() const noexcept {
    return link_state == UsbHostLinkState::ConfiguredActive ||
           link_state == UsbHostLinkState::BusSuspended;
  }

  // True ONLY when the host PC has explicitly issued SCSI START STOP UNIT (Eject) or the physical
  // USB-C cable has been disconnected and all pending block writes have drained.
  // `UsbHostLinkState::BusSuspended` is NEVER safe to reclaim `/sd` because an idle/sleeping PC
  // still holds the FAT32/exFAT filesystem mounted with dirty metadata cached in host RAM.
  [[nodiscard]] constexpr bool is_safe_to_reclaim_sd_for_os() const noexcept {
    if (active_mode != UsbCMode::SdCardMassStorage) {
      return true;
    }
    return !host_write_in_progress &&
           (link_state == UsbHostLinkState::HostEjectedStorage ||
            link_state == UsbHostLinkState::CableDisconnected);
  }

  [[nodiscard]] constexpr bool operator==(const UsbConnectionStatus&) const noexcept = default;
};

static_assert(usb_mode_name(UsbCMode::ChargingOnly) == "ChargingOnly");
static_assert(!UsbConnectionStatus{UsbCMode::SdCardMassStorage, UsbHostLinkState::BusSuspended,
                                   true, true, false, 500U, 0ULL, 0ULL, {}}
                   .is_safe_to_reclaim_sd_for_os());
static_assert(!UsbConnectionStatus{UsbCMode::SdCardMassStorage, UsbHostLinkState::ConfiguredActive,
                                   true, true, false, 500U, 0ULL, 0ULL, {}}
                   .is_safe_to_reclaim_sd_for_os());
static_assert(UsbConnectionStatus{UsbCMode::SdCardMassStorage, UsbHostLinkState::HostEjectedStorage,
                                  true, false, false, 500U, 0ULL, 0ULL, {}}
                  .is_safe_to_reclaim_sd_for_os());
static_assert(UsbConnectionStatus{UsbCMode::SdCardMassStorage, UsbHostLinkState::CableDisconnected,
                                  false, false, false, 0U, 0ULL, 0ULL, {}}
                  .is_safe_to_reclaim_sd_for_os());

}  // namespace gbx::api::hardware_io
