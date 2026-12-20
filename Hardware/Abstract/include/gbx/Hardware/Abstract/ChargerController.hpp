#pragma once

#include <cstdint>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"

namespace gbx::hardware::abstract {

enum class BatteryChargePhase : std::uint8_t {
  NotCharging = 0,
  TricklePrecharge = 1,
  FastConstantCurrent = 2,
  ConstantVoltageTaper = 3,
  ChargeComplete = 4,
  ThermalOrSafetyFault = 5,
};

struct ChargerTelemetry {
  BatteryChargePhase phase{BatteryChargePhase::NotCharging};
  bool vbus_power_good{false};
  bool charging_enabled{true};
  std::uint16_t configured_charge_current_ma{500};
  std::uint16_t configured_input_limit_ma{500};
  std::uint16_t termination_voltage_mv{4200};
};

class IChargerController : public IHardwareComponent {
 public:
  [[nodiscard]] HardwareClass hardware_class() const noexcept final {
    return HardwareClass::BatteryCharger;
  }

  [[nodiscard]] virtual foundation::Expected<ChargerTelemetry> read_telemetry() noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_charging_enabled(bool enabled) noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_charge_current_limit_ma(
      std::uint16_t current_ma) noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_input_current_limit_ma(
      std::uint16_t current_ma) noexcept = 0;
};

}  // namespace gbx::hardware::abstract
