#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/BlockStorageDevice.hpp"
#include "gbx/Hardware/Abstract/Buses.hpp"

namespace gbx::hardware::controllers {

struct SdSpiClockConfiguration {
  std::uint32_t identification_clock_hz{400'000U};  // Mandatory <= 400 kHz for CMD0/CMD8/ACMD41
  std::uint32_t standard_transfer_clock_hz{20'000'000U};
  std::uint32_t high_speed_transfer_clock_hz{25'000'000U};
  bool attempt_cmd6_high_speed_switch{true};
};

// Layer 2 (Controller Driver): SDv1 / SDv2 / SDHC / SDXC SPI-mode block storage controller.
// Features:
//  - Monotonic `media_generation()` counter incremented on every card insertion or CID/status swap
//    detection so FAT32/exFAT VirtualFileSystem never writes stale dirty sectors to a swapped card;
//  - 80-clock unselected power-up + <=400 kHz identification (`CMD0`, `CMD8`, `ACMD41`, `CMD58`)
//    followed by automatic switch to 20-25 MHz operational SPI clock (`CMD6` High-Speed check);
//  - Full 16-byte `CID` (`CMD10`) and `CSD` v1/v2 (`CMD9`) decoding with CRC-7 / CRC-16-CCITT;
//  - Multi-block streaming `CMD18` + `CMD12` reads and `ACMD23` + `CMD25` writes with cooperative
//    SPI bus yield between 512-byte sectors whenever `higher_priority_waiter_pending()` is true
//    (preventing large SD file loads from starving incoming SX1262 LoRa packets!);
//  - Hardware `CMD32`/`CMD33`/`CMD38` erase/TRIM support.
class SdSpiBlockController final : public abstract::IBlockStorageDevice {
 public:
  static constexpr std::uint32_t kSdSectorSizeBytes = 512U;

  explicit SdSpiBlockController(
      abstract::ISpiDeviceChannel& spi_channel,
      abstract::IGpioPin* card_detect_pin = nullptr,
      abstract::IGpioPin* write_protect_pin = nullptr,
      const SdSpiClockConfiguration& clock_config = SdSpiClockConfiguration{}) noexcept
      : spi_channel_(spi_channel),
        card_detect_pin_(card_detect_pin),
        write_protect_pin_(write_protect_pin),
        clock_config_(clock_config) {}

  [[nodiscard]] static constexpr std::uint8_t compute_sd_crc7(
      std::span<const std::uint8_t> command_bytes) noexcept {
    std::uint8_t crc = 0;
    for (const std::uint8_t byte_val : command_bytes) {
      std::uint8_t data = byte_val;
      for (int bit = 0; bit < 8; ++bit) {
        crc = static_cast<std::uint8_t>(crc << 1U);
        if (((data ^ crc) & 0x80U) != 0U) {
          crc ^= 0x09U;
        }
        data = static_cast<std::uint8_t>(data << 1U);
      }
    }
    return static_cast<std::uint8_t>((crc & 0x7FU) << 1U | 1U);
  }

  [[nodiscard]] static constexpr std::uint16_t compute_sd_crc16_ccitt(
      std::span<const std::uint8_t> data_bytes) noexcept {
    std::uint16_t crc = 0;
    for (const std::uint8_t byte_val : data_bytes) {
      crc = static_cast<std::uint16_t>((crc >> 8U) | (crc << 8U));
      crc ^= byte_val;
      crc ^= static_cast<std::uint16_t>((crc & 0xFFU) >> 4U);
      crc ^= static_cast<std::uint16_t>((crc << 8U) << 4U);
      crc ^= static_cast<std::uint16_t>(((crc & 0xFFU) << 4U) << 1U);
    }
    return crc;
  }

  [[nodiscard]] std::string_view component_name() const noexcept override {
    return "SDHC/SDXC SPI Block Controller";
  }
  [[nodiscard]] foundation::Status initialize() noexcept override;
  [[nodiscard]] foundation::Status set_power_state(
      abstract::HardwarePowerState target_state) noexcept override;
  [[nodiscard]] abstract::HardwarePowerState power_state() const noexcept override {
    return power_state_;
  }

  [[nodiscard]] bool is_media_present() const noexcept override {
    return media_present_.load(std::memory_order_acquire);
  }
  [[nodiscard]] bool is_write_protected() const noexcept override;
  [[nodiscard]] std::uint32_t media_generation() const noexcept override {
    return media_generation_.load(std::memory_order_acquire);
  }
  [[nodiscard]] foundation::Expected<std::uint32_t> probe_media() noexcept override;

  [[nodiscard]] abstract::BlockStorageGeometry geometry() const noexcept override {
    return geometry_;
  }
  [[nodiscard]] foundation::Status read_card_identification(
      abstract::BlockCardIdentification& out_identification) const noexcept override;

  [[nodiscard]] foundation::Status read_blocks(
      std::uint64_t first_block, std::size_t block_count,
      std::span<std::uint8_t> destination) noexcept override;
  [[nodiscard]] foundation::Status write_blocks(
      std::uint64_t first_block, std::size_t block_count,
      std::span<const std::uint8_t> source) noexcept override;
  [[nodiscard]] foundation::Status erase_blocks(std::uint64_t first_block,
                                                std::size_t block_count) noexcept override;
  [[nodiscard]] foundation::Status flush() noexcept override;
  [[nodiscard]] abstract::BlockStorageStatistics statistics() const noexcept override {
    return stats_;
  }

  [[nodiscard]] std::uint32_t active_spi_clock_hz() const noexcept { return active_clock_hz_; }

 private:
  abstract::ISpiDeviceChannel& spi_channel_;
  abstract::IGpioPin* card_detect_pin_{nullptr};
  abstract::IGpioPin* write_protect_pin_{nullptr};
  SdSpiClockConfiguration clock_config_{};
  abstract::BlockStorageGeometry geometry_{kSdSectorSizeBytes, 0, true, false, 16, 128};
  abstract::BlockCardIdentification card_id_{};
  abstract::BlockStorageStatistics stats_{};
  abstract::HardwarePowerState power_state_{abstract::HardwarePowerState::PoweredOff};
  std::uint32_t active_clock_hz_{400'000U};
  std::uint32_t last_seen_serial_number_{0};
  std::atomic<std::uint32_t> media_generation_{0};
  std::atomic<bool> media_present_{false};
  bool high_capacity_block_addressed_{false};
};

}  // namespace gbx::hardware::controllers
