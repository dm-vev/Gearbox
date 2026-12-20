#pragma once

#include "gbx/Devices/DeviceVariant.hpp"
#include "gbx/Kernel/Architecture/Realizations/EspressifEsp32S3/EspressifEsp32S3Realization.hpp"

namespace gbx::devices::lilygo_tdeck_standard {

// Sibling Device Variant demonstrating zero-#ifdef board variation:
// Same EspressifEsp32S3Realization + IPS 320x240 + SX1262 + QWERTY, but gnss_receiver == nullptr.
class LilygoTDeckStandardDevice final : public IDeviceVariant {
 public:
  [[nodiscard]] std::string_view device_name() const noexcept override {
    return "LilyGO T-Deck (Standard)";
  }
  [[nodiscard]] std::string_view device_revision() const noexcept override { return "Std-v1"; }

  [[nodiscard]] kernel::architecture::IArchitectureRealization&
  architecture_realization() noexcept override {
    return soc_;
  }
  [[nodiscard]] HardwareInventory& hardware_inventory() noexcept override { return inventory_; }
  [[nodiscard]] const HardwareInventory& hardware_inventory() const noexcept override {
    return inventory_;
  }

  [[nodiscard]] foundation::Status initialize_board() noexcept override;

 private:
  kernel::architecture::realizations::esp32s3::EspressifEsp32S3Realization soc_{};
  HardwareInventory inventory_{};
};

}  // namespace gbx::devices::lilygo_tdeck_standard
