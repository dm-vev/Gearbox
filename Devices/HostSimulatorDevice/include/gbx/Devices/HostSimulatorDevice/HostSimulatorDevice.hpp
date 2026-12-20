#pragma once

#include "gbx/Devices/DeviceVariant.hpp"
#include "gbx/Hardware/Realizations/Virtual/HostVirtualPeripherals.hpp"
#include "gbx/Kernel/Architecture/Realizations/HostPosixSoC/HostPosixRealization.hpp"

namespace gbx::devices::host_simulator {

// Linux Host Simulator Device Variant:
//   HostPosixRealization (SoC) + Virtual Display/LoRa-UDP/Storage/Input HardwareInventory.
class HostSimulatorDevice final : public IDeviceVariant {
 public:
  [[nodiscard]] std::string_view device_name() const noexcept override {
    return "Gearbox6 Host Simulator";
  }
  [[nodiscard]] std::string_view device_revision() const noexcept override { return "Host-v1"; }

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
  kernel::architecture::realizations::host::HostPosixRealization soc_{};
  hardware::realizations::virtual_hw::VirtualRgb565Display display_{};
  hardware::realizations::virtual_hw::VirtualUdpLoraTransceiver lora_{};
  hardware::realizations::virtual_hw::VirtualFileBlockStorage sd_storage_{};
  hardware::realizations::virtual_hw::VirtualFileBlockStorage flash_storage_{};
  HardwareInventory inventory_{};
};

}  // namespace gbx::devices::host_simulator
