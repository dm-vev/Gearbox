/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Abstract
 * Module: GbxHardwareAbstract
 * File:   BlockStorageDevice.hpp
 *
 * Abstract block storage contract for removable media and internal flash partitions.
 * Exposes a monotonic media_generation() counter so filesystem caches reject stale
 * dirty writes across hot-swap events. Zero heap allocation; non-ISR context.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"

namespace gbx::hardware::abstract
{

/// @brief Detected physical or virtual block media classification.
enum class BlockMediaKind : std::uint8_t
{
    Unknown = 0,
    MmcCard = 1,
    SdStandardCapacityV1 = 2,
    SdStandardCapacityV2 = 3,
    SdhcOrSdxcBlockAddressed = 4,
    InternalSpiNorFlash = 5,
    VirtualDiskImage = 6,
};

/// @brief Logical block addressing geometry and transfer alignment hints.
struct BlockStorageGeometry
{
    std::uint32_t block_size_bytes{512};
    std::uint64_t total_blocks{0};
    bool removable_media{false};
    bool read_only{false};
    std::uint32_t optimal_transfer_blocks{16};
    std::uint32_t erase_sector_blocks{128};
};

/// @brief Decoded card identification (CID) and card-specific data (CSD) metadata.
struct BlockCardIdentification
{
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

/// @brief Cumulative I/O, error, and media hot-swap counters.
struct BlockStorageStatistics
{
    std::uint64_t blocks_read{0};
    std::uint64_t blocks_written{0};
    std::uint64_t blocks_erased{0};
    std::uint32_t crc_or_protocol_errors{0};
    std::uint32_t command_retries{0};
    std::uint32_t media_insertion_count{0};
    std::uint32_t media_removal_count{0};
};

/// @brief Abstract hardware contract for sector-addressed storage devices.
/// @note Exposes monotonic media_generation() to invalidate stale cached writes after hot-swap.
class IBlockStorageDevice : public IHardwareComponent
{
public:
    [[nodiscard]] HardwareClass hardware_class() const noexcept final
    {
        return HardwareClass::BlockStorage;
    }

    /// @brief Returns true if physical or virtual media is currently mounted in the slot.
    [[nodiscard]] virtual bool is_media_present() const noexcept = 0;

    /// @brief Returns true if media or the slot switch enforces read-only access.
    [[nodiscard]] virtual bool is_write_protected() const noexcept = 0;

    /// @brief Returns the monotonically increasing generation ID (0 = no media ever mounted).
    [[nodiscard]] virtual std::uint32_t media_generation() const noexcept = 0;

    /// @brief Actively probes slot/card status and returns the updated media generation ID.
    [[nodiscard]] virtual foundation::Expected<std::uint32_t> probe_media() noexcept = 0;

    /// @brief Returns sector size, capacity, and erase alignment metadata.
    [[nodiscard]] virtual BlockStorageGeometry geometry() const noexcept = 0;

    /// @brief Copies decoded CID/CSD identification into out_identification.
    [[nodiscard]] virtual foundation::Status
    read_card_identification(BlockCardIdentification& out_identification) const noexcept = 0;

    /// @brief Reads block_count contiguous blocks starting at first_block into destination.
    [[nodiscard]] virtual foundation::Status
    read_blocks(std::uint64_t first_block, std::size_t block_count,
                std::span<std::uint8_t> destination) noexcept = 0;

    /// @brief Writes block_count contiguous blocks starting at first_block from source.
    [[nodiscard]] virtual foundation::Status
    write_blocks(std::uint64_t first_block, std::size_t block_count,
                 std::span<const std::uint8_t> source) noexcept = 0;

    /// @brief Erases or trims block_count contiguous blocks starting at first_block.
    [[nodiscard]] virtual foundation::Status erase_blocks(std::uint64_t first_block,
                                                          std::size_t block_count) noexcept = 0;

    /// @brief Flushes any buffered device writes to persistent media.
    [[nodiscard]] virtual foundation::Status flush() noexcept = 0;

    /// @brief Returns cumulative block I/O and error counters.
    [[nodiscard]] virtual BlockStorageStatistics statistics() const noexcept = 0;
};

} // namespace gbx::hardware::abstract
