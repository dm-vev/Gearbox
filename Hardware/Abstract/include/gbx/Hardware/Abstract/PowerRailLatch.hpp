#pragma once

#include <cstdint>

#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"

namespace gbx::hardware::abstract {

enum class BoardWakeSourceBit : std::uint32_t {
  None = 0U,
  Ext0SingleGpio = 1U << 0,
  Ext1GpioBitmask = 1U << 1,
  RtcScheduledTimer = 1U << 2,
  UsbVbusInsertion = 1U << 3,
};
using BoardWakeSourceMask = foundation::Flags<BoardWakeSourceBit>;

struct BoardWakeupMaskConfig {
  BoardWakeSourceMask enabled_sources{};
  std::uint8_t ext0_gpio_pin{0};
  bool ext0_active_high{false};
  std::uint64_t ext1_gpio_bitmask{0};
  bool ext1_wake_on_any_high{false};
  std::uint64_t rtc_timer_wakeup_microseconds{0};
};

// Controls the master peripheral power rail latch (e.g. T-Deck GPIO 10 BOARD_POWERON),
// RTC pad hold during Light Sleep, EXT0/EXT1 deep-sleep wake masks, and clean board power-off.
class IPowerRailLatch : public IHardwareComponent {
 public:
  [[nodiscard]] HardwareClass hardware_class() const noexcept final {
    return HardwareClass::PowerRail;
  }

  [[nodiscard]] virtual foundation::Status set_peripheral_rail_hold(bool hold_on) noexcept = 0;
  [[nodiscard]] virtual bool is_peripheral_rail_held() const noexcept = 0;

  [[nodiscard]] virtual foundation::Status configure_wakeup_mask(
      const BoardWakeupMaskConfig& wake_config) noexcept = 0;
  [[nodiscard]] virtual BoardWakeupMaskConfig wakeup_mask_configuration() const noexcept = 0;

  [[nodiscard]] virtual BoardWakeSourceMask latched_wake_sources() const noexcept = 0;
  [[nodiscard]] virtual std::uint64_t latched_ext1_gpio_bitmask() const noexcept = 0;

  // Arms configured EXT0/EXT1 wake sources, unlatches peripheral 3.3V LDO rail, and powers down.
  [[nodiscard]] virtual foundation::Status release_rail_and_power_off() noexcept = 0;
};

}  // namespace gbx::hardware::abstract
