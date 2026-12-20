#pragma once

#include <string_view>

#include "gbx/Devices/HardwareInventory.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Architecture/ArchitectureRealization.hpp"

namespace gbx::devices {

// Top-level convergence point:
//   DeviceVariant = ArchitectureRealization (SoC) + HardwareInventory (wired HardwareList).
// Portable Kernel::Core boots strictly against IDeviceVariant without knowing the concrete PCB.
class IDeviceVariant {
 public:
  virtual ~IDeviceVariant() = default;

  [[nodiscard]] virtual std::string_view device_name() const noexcept = 0;
  [[nodiscard]] virtual std::string_view device_revision() const noexcept = 0;

  [[nodiscard]] virtual kernel::architecture::IArchitectureRealization&
  architecture_realization() noexcept = 0;

  [[nodiscard]] virtual HardwareInventory& hardware_inventory() noexcept = 0;
  [[nodiscard]] virtual const HardwareInventory& hardware_inventory() const noexcept = 0;

  // Latches board power rails, initializes bus arbiters, and populates HardwareInventory.
  [[nodiscard]] virtual foundation::Status initialize_board() noexcept = 0;
};

}  // namespace gbx::devices
