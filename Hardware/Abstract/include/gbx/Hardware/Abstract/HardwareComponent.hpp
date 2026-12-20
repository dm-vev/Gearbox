#pragma once

#include <cstdint>
#include <string_view>

#include "gbx/Foundation/Status.hpp"

namespace gbx::hardware::abstract {

enum class HardwareClass : std::uint16_t {
  BusController = 1,
  Display = 2,
  Keyboard = 3,
  Trackball = 4,
  TouchPanel = 5,
  LoraTransceiver = 6,
  BlockStorage = 7,
  AudioOutput = 8,
  AudioInput = 9,
  GnssReceiver = 10,
  BatteryFuelGauge = 11,
  UsbController = 12,
  CryptoAccelerator = 13,
  SerialPort = 14,
  PowerRail = 15,
  BatteryCharger = 16,
};

enum class HardwarePowerState : std::uint8_t {
  PoweredOff = 0,
  LowPowerStandby = 1,
  Active = 2,
};

struct HardwareHealthReport {
  bool operational{true};
  bool degraded{false};
  std::uint32_t recoverable_error_count{0};
  std::uint32_t fatal_error_count{0};
  std::int32_t last_error_status_raw{0};
};

// Base interface for every device and bus controller published inside a DeviceVariant's
// HardwareInventory.
class IHardwareComponent {
 public:
  virtual ~IHardwareComponent() = default;

  [[nodiscard]] virtual HardwareClass hardware_class() const noexcept = 0;
  [[nodiscard]] virtual std::string_view component_name() const noexcept = 0;
  [[nodiscard]] virtual foundation::Status initialize() noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_power_state(
      HardwarePowerState target_state) noexcept = 0;
  [[nodiscard]] virtual HardwarePowerState power_state() const noexcept = 0;

  [[nodiscard]] virtual HardwareHealthReport health_report() const noexcept {
    return HardwareHealthReport{};
  }
};

}  // namespace gbx::hardware::abstract
