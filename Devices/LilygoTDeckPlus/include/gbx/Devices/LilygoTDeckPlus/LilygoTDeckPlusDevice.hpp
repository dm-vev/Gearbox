#pragma once

#include <cstdint>

#include "gbx/Devices/DeviceVariant.hpp"
#include "gbx/Hardware/Controllers/Buses/Spi4WireDisplayBus.hpp"
#include "gbx/Hardware/Controllers/Navigation/UbloxGnssController.hpp"
#include "gbx/Hardware/Controllers/Storage/SdSpiBlockController.hpp"
#include "gbx/Hardware/Realizations/Display/Ips28_320x240_St7789Display.hpp"
#include "gbx/Hardware/Realizations/Input/TDeckInputRealizations.hpp"
#include "gbx/Hardware/Realizations/Radio/Sx1262TcxoRfModule.hpp"
#include "gbx/Kernel/Architecture/Realizations/EspressifEsp32S3/EspressifEsp32S3Realization.hpp"

namespace gbx::devices::lilygo_tdeck_plus {

// Board-level pinout localized exclusively inside the LilygoTDeckPlus DeviceVariant.
struct TDeckPlusPinAssignment {
  static constexpr std::uint8_t kPeripheralPowerOnGpio = 10;
  static constexpr std::uint8_t kSpiSckGpio = 40;
  static constexpr std::uint8_t kSpiMosiGpio = 41;
  static constexpr std::uint8_t kSpiMisoGpio = 38;
  static constexpr std::uint8_t kDisplayCsGpio = 12;
  static constexpr std::uint8_t kDisplayDcGpio = 11;
  static constexpr std::uint8_t kDisplayBacklightGpio = 42;
  static constexpr std::uint8_t kMicroSdCsGpio = 39;
  static constexpr std::uint8_t kLoraCsGpio = 9;
  static constexpr std::uint8_t kLoraBusyGpio = 13;
  static constexpr std::uint8_t kLoraResetGpio = 17;
  static constexpr std::uint8_t kLoraDio1IrqGpio = 45;
  static constexpr std::uint8_t kI2cSdaGpio = 18;
  static constexpr std::uint8_t kI2cSclGpio = 8;
  static constexpr std::uint8_t kTouchIrqGpio = 16;
  static constexpr std::uint8_t kTrackballUpGpio = 3;
  static constexpr std::uint8_t kTrackballDownGpio = 15;
  static constexpr std::uint8_t kTrackballLeftGpio = 1;
  static constexpr std::uint8_t kTrackballRightGpio = 2;
  static constexpr std::uint8_t kTrackballClickGpio = 0;
  static constexpr std::uint8_t kGnssUartRxGpio = 44;
  static constexpr std::uint8_t kGnssUartTxGpio = 43;
  static constexpr std::uint8_t kI2sBclkGpio = 7;
  static constexpr std::uint8_t kI2sLrclkGpio = 5;
  static constexpr std::uint8_t kI2sDoutGpio = 6;
  static constexpr std::uint8_t kBatteryAdcGpio = 4;
};

// Primary Target Device Variant:
//   EspressifEsp32S3Realization (SoC) + LilyGO T-Deck Plus HardwareInventory (including u-blox GNSS).
class LilygoTDeckPlusDevice final : public IDeviceVariant {
 public:
  [[nodiscard]] std::string_view device_name() const noexcept override {
    return "LilyGO T-Deck Plus";
  }
  [[nodiscard]] std::string_view device_revision() const noexcept override { return "Plus-v1"; }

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

}  // namespace gbx::devices::lilygo_tdeck_plus
