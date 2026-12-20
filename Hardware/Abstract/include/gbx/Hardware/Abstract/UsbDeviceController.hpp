#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Hardware/Abstract/BlockStorageDevice.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"

namespace gbx::hardware::abstract {

enum class UsbDeviceMode : std::uint8_t {
  Disabled = 0,
  ChargingOnly = 1,
  CdcAcmSerial = 2,
  MassStorageBlockBridge = 3,
  CompositeConsoleMassStorage = 4,
};

enum class UsbLinkState : std::uint8_t {
  DetachedNoVbus = 0,
  VbusPresentUnattached = 1,
  AttachedDefault = 2,
  Addressed = 3,
  ConfiguredActive = 4,
  BusSuspended = 5,
};

struct UsbMassStorageLunBinding {
  IBlockStorageDevice* backing_storage{nullptr};
  bool read_only{false};
  std::uint32_t expected_media_generation{0};
};

struct UsbControllerStatistics {
  std::uint32_t vbus_insertion_events{0};
  std::uint32_t bus_reset_events{0};
  std::uint32_t suspend_events{0};
  std::uint64_t cdc_rx_bytes{0};
  std::uint64_t cdc_tx_bytes{0};
  std::uint64_t mass_storage_blocks_read{0};
  std::uint64_t mass_storage_blocks_written{0};
  std::uint32_t endpoint_stall_or_protocol_errors{0};
};

using UsbVbusChangeCallback = void (*)(void* context, bool vbus_present) noexcept;

// Layer 1 (Abstract Hardware): Native USB-OTG / USB-Serial-JTAG Device Controller supporting
// VBUS sense, USB Mass Storage Class (SD card bridge in Recovery / file transfer after VFS unmount),
// and USB CDC-ACM virtual serial console / diagnostic bridge.
class IUsbDeviceController : public IHardwareComponent {
 public:
  [[nodiscard]] HardwareClass hardware_class() const noexcept final {
    return HardwareClass::UsbController;
  }

  [[nodiscard]] virtual bool is_vbus_present() const noexcept = 0;
  [[nodiscard]] virtual UsbLinkState link_state() const noexcept = 0;
  [[nodiscard]] virtual UsbDeviceMode active_mode() const noexcept = 0;

  [[nodiscard]] virtual foundation::Status configure_mode(
      UsbDeviceMode mode, const UsbMassStorageLunBinding* mass_storage_lun = nullptr) noexcept = 0;

  // Services pending SCSI commands when operating in MassStorageBlockBridge / Composite mode.
  [[nodiscard]] virtual foundation::Status poll_mass_storage_io() noexcept = 0;
  [[nodiscard]] virtual bool was_mass_storage_ejected_by_host() const noexcept = 0;

  // USB CDC-ACM virtual serial stream operations.
  [[nodiscard]] virtual bool is_cdc_terminal_connected() const noexcept = 0;
  [[nodiscard]] virtual std::uint32_t cdc_host_baud_rate() const noexcept = 0;
  [[nodiscard]] virtual foundation::Expected<std::size_t> cdc_write(
      std::span<const std::uint8_t> data, foundation::Duration timeout) noexcept = 0;
  [[nodiscard]] virtual foundation::Expected<std::size_t> cdc_read(
      std::span<std::uint8_t> out_buffer, foundation::Duration timeout) noexcept = 0;
  [[nodiscard]] virtual foundation::Status cdc_flush(foundation::Duration timeout) noexcept = 0;

  [[nodiscard]] virtual foundation::Status register_vbus_callback(
      UsbVbusChangeCallback callback, void* callback_context) noexcept = 0;

  [[nodiscard]] virtual UsbControllerStatistics statistics() const noexcept = 0;
};

}  // namespace gbx::hardware::abstract
