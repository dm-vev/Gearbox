#pragma once

#include <cstddef>
#include <span>

#include "gbx/Foundation/FixedVector.hpp"
#include "gbx/Hardware/Abstract/AudioInputDevice.hpp"
#include "gbx/Hardware/Abstract/AudioOutputDevice.hpp"
#include "gbx/Hardware/Abstract/BatteryFuelGauge.hpp"
#include "gbx/Hardware/Abstract/ChargerController.hpp"
#include "gbx/Hardware/Abstract/GnssReceiver.hpp"
#include "gbx/Hardware/Abstract/PowerRailLatch.hpp"
#include "gbx/Hardware/Abstract/BlockStorageDevice.hpp"
#include "gbx/Hardware/Abstract/DisplayDevice.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"
#include "gbx/Hardware/Abstract/InputDevices.hpp"
#include "gbx/Hardware/Abstract/LoraTransceiver.hpp"

namespace gbx::devices {

// Typed, queryable HardwareList published by each DeviceVariant.
// Allows portable Kernel, VFS /dev/*, and Services to discover present hardware capabilities
// dynamically at boot (e.g. GNSS is present on T-Deck Plus, nullptr on T-Deck Standard)
// with zero #ifdef BOARD macros in portable code.
class HardwareInventory {
 public:
  static constexpr std::size_t kMaxComponents = 24;

  // Typed fast-access slots (nullable if a specific DeviceVariant lacks that peripheral).
  hardware::abstract::IDisplayDevice* primary_display{nullptr};
  hardware::abstract::IKeyboardDevice* primary_keyboard{nullptr};
  hardware::abstract::ITrackballDevice* primary_trackball{nullptr};
  hardware::abstract::ITouchPanelDevice* primary_touch_panel{nullptr};
  hardware::abstract::ILoraTransceiver* primary_lora_transceiver{nullptr};
  hardware::abstract::IBlockStorageDevice* removable_sd_storage{nullptr};
  hardware::abstract::IBlockStorageDevice* internal_flash_storage{nullptr};
  hardware::abstract::IAudioOutputDevice* audio_output{nullptr};
  hardware::abstract::IAudioInputDevice* audio_input{nullptr};
  hardware::abstract::IGnssReceiver* gnss_receiver{nullptr};
  hardware::abstract::IBatteryFuelGauge* battery_fuel_gauge{nullptr};

  bool register_component(hardware::abstract::IHardwareComponent& component) noexcept {
    return all_components_.push_back(&component);
  }

  [[nodiscard]] std::span<hardware::abstract::IHardwareComponent* const>
  components() const noexcept {
    return std::span<hardware::abstract::IHardwareComponent* const>{all_components_.data(),
                                                                    all_components_.size()};
  }

 private:
  foundation::FixedVector<hardware::abstract::IHardwareComponent*, kMaxComponents>
      all_components_{};
};

}  // namespace gbx::devices
