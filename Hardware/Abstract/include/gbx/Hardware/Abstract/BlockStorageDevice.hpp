#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"

namespace gbx::hardware::abstract {

enum class BlockMediaKind : std::uint8_t {
  Unknown = 0,
  MmcCard = 1,
  SdStandardCapacityV1 = 2,
  SdStandardCapacityV2 = 3,
  SdhcOrSdxcBlockAddressed = 4,
  InternalSpiNorFlash = 5,
  VirtualDiskImage = 6,
};

struct BlockStorageGeometry {
  std::uint32_t block_size_bytes{512};
  std::uint64_t total_blocks{0};
  bool removable_media{false};
  bool read_only{false};
  std::uint32_t optimal_transfer_blocks{16};
  std::uint32_t erase_sector_blocks{128};
};

// Decoded CID (Card Identification) and CSD (Card-Specific Data) hardware metadata.
struct BlockCardIdentification {
  BlockMediaKind media_kind{BlockMediaKind::Unknown};
  std::uint8_t manufacturer_id{0};
  std::array<char, 3> oem_application_id{};
  std::array<char, 6> product_name{};
  std::uint8_t product_revision_bcd{0};
  std::uint32_t serial_number{0};
  std::uint16_t manufacturing_year{2000};
  std::uint8_t manufacturing_month{1};
  std::uint8_t csd_structure_version{0};
  std::uint32_t max_bus_clock_hz{25'000'000U};
  bool supports_high_speed_50mhz{false};
  bool supports_erase_trim{true};
};

struct BlockStorageStatistics {
  std::uint64_t blocks_read{0};
  std::uint64_t blocks_written{0};
  std::uint64_t blocks_erased{0};
  std::uint32_t crc_or_protocol_errors{0};
  std::uint32_t command_retries{0};
  std::uint32_t media_insertion_count{0};
  std::uint32_t media_removal_count{0};
};

// Layer 1 (Abstract Hardware): Virtual Block Storage API for removable microSD (FAT32/exFAT) and
// internal Flash partitions (LittleFS / Recovery / Flash XIP Cache).
// Exposes a monotonic `media_generation()` counter incremented on every physical SD insertion/swap
// so VirtualFileSystem BlockBufferCache immediately aborts stale dirty writes and prevents FAT32
// filesystem corruption on hot-swapped cards!
class IBlockStorageDevice : public IHardwareComponent {
 public:
  [[nodiscard]] HardwareClass hardware_class() const noexcept final {
    return HardwareClass::BlockStorage;
  }

  [[nodiscard]] virtual bool is_media_present() const noexcept = 0;
  [[nodiscard]] virtual bool is_write_protected() const noexcept = 0;

  // Monotonically increasing generation ID (0 = no media ever mounted; increments on every card
  // insertion or card re-identification after removal).
  [[nodiscard]] virtual std::uint32_t media_generation() const noexcept = 0;

  // Actively probes the slot / card status and returns the up-to-date `media_generation()`.
  [[nodiscard]] virtual foundation::Expected<std::uint32_t> probe_media() noexcept = 0;

  [[nodiscard]] virtual BlockStorageGeometry geometry() const noexcept = 0;
  [[nodiscard]] virtual foundation::Status read_card_identification(
      BlockCardIdentification& out_identification) const noexcept = 0;

  // Multi-block read, write, and erase/TRIM operations.
  [[nodiscard]] virtual foundation::Status read_blocks(
      std::uint64_t first_block, std::size_t block_count,
      std::span<std::uint8_t> destination) noexcept = 0;

  [[nodiscard]] virtual foundation::Status write_blocks(
      std::uint64_t first_block, std::size_t block_count,
      std::span<const std::uint8_t> source) noexcept = 0;

  [[nodiscard]] virtual foundation::Status erase_blocks(std::uint64_t first_block,
                                                        std::size_t block_count) noexcept = 0;

  [[nodiscard]] virtual foundation::Status flush() noexcept = 0;
  [[nodiscard]] virtual BlockStorageStatistics statistics() const noexcept = 0;
};

}  // namespace gbx::hardware::abstract
