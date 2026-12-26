/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Controllers
 * Module: GbxHardwareControllers
 * File:   SdSpiBlockController.hpp
 *
 * SDv1/SDv2/SDHC/SDXC SPI-mode block storage controller with monotonic
 * media_generation() hot-swap tracking, CID/CSD decoding, CRC-7/CRC-16-CCITT
 * helpers, and cooperative SPI bus yielding between sectors. Zero heap allocation.
 */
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

namespace gbx::hardware::controllers
{

/// @brief Identification, standard, and high-speed SPI clock settings for SD cards.
struct SdSpiClockConfiguration
{
    std::uint32_t identification_clock_hz{400'000U}; // Mandatory <= 400 kHz for CMD0/CMD8/ACMD41
    std::uint32_t standard_transfer_clock_hz{20'000'000U};
    std::uint32_t high_speed_transfer_clock_hz{25'000'000U};
    bool attempt_cmd6_high_speed_switch{true};
};

/// @brief SDv1 / SDv2 / SDHC / SDXC SPI-mode block storage controller.
/// @note Yields between 512-byte sectors when higher_priority_waiter_pending() is true.
class SdSpiBlockController final : public abstract::IBlockStorageDevice
{
public:
    static constexpr std::uint32_t kSdSectorSizeBytes = 512U;

    explicit SdSpiBlockController(
        abstract::ISpiDeviceChannel& spi_channel, abstract::IGpioPin* card_detect_pin = nullptr,
        abstract::IGpioPin* write_protect_pin = nullptr,
        const SdSpiClockConfiguration& clock_config = SdSpiClockConfiguration{}) noexcept
        : spi_channel_(spi_channel)
        , card_detect_pin_(card_detect_pin)
        , write_protect_pin_(write_protect_pin)
        , clock_config_(clock_config)
    {
    }

    [[nodiscard]] static constexpr std::uint8_t
    compute_sd_crc7(std::span<const std::uint8_t> command_bytes) noexcept
    {
        std::uint8_t crc = 0;
        for (const std::uint8_t byte_val : command_bytes)
        {
            std::uint8_t data = byte_val;
            for (int bit = 0; bit < 8; ++bit)
            {
                crc = static_cast<std::uint8_t>(crc << 1U);
                if (((data ^ crc) & 0x80U) != 0U)
                {
                    crc ^= 0x09U;
                }
                data = static_cast<std::uint8_t>(data << 1U);
            }
        }
        return static_cast<std::uint8_t>((crc & 0x7FU) << 1U | 1U);
    }

    [[nodiscard]] static constexpr std::uint16_t
    compute_sd_crc16_ccitt(std::span<const std::uint8_t> data_bytes) noexcept
    {
        std::uint16_t crc = 0;
        for (const std::uint8_t byte_val : data_bytes)
        {
            crc = static_cast<std::uint16_t>((crc >> 8U) | (crc << 8U));
            crc ^= byte_val;
            crc ^= static_cast<std::uint16_t>((crc & 0xFFU) >> 4U);
            crc ^= static_cast<std::uint16_t>((crc << 8U) << 4U);
            crc ^= static_cast<std::uint16_t>(((crc & 0xFFU) << 4U) << 1U);
        }
        return crc;
    }

    [[nodiscard]] std::string_view component_name() const noexcept override
    {
        return "SDHC/SDXC SPI Block Controller";
    }
    [[nodiscard]] foundation::Status initialize() noexcept override;
    [[nodiscard]] foundation::Status
    set_power_state(abstract::HardwarePowerState target_state) noexcept override;
    [[nodiscard]] abstract::HardwarePowerState power_state() const noexcept override
    {
        return power_state_;
    }

    [[nodiscard]] bool is_media_present() const noexcept override
    {
        return media_present_.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool is_write_protected() const noexcept override;
    [[nodiscard]] std::uint32_t media_generation() const noexcept override
    {
        return media_generation_.load(std::memory_order_acquire);
    }
    [[nodiscard]] foundation::Expected<std::uint32_t> probe_media() noexcept override;

    [[nodiscard]] abstract::BlockStorageGeometry geometry() const noexcept override
    {
        return geometry_;
    }
    [[nodiscard]] foundation::Status read_card_identification(
        abstract::BlockCardIdentification& out_identification) const noexcept override;

    [[nodiscard]] foundation::Status
    read_blocks(std::uint64_t first_block, std::size_t block_count,
                std::span<std::uint8_t> destination) noexcept override;
    [[nodiscard]] foundation::Status
    write_blocks(std::uint64_t first_block, std::size_t block_count,
                 std::span<const std::uint8_t> source) noexcept override;
    [[nodiscard]] foundation::Status erase_blocks(std::uint64_t first_block,
                                                  std::size_t block_count) noexcept override;
    [[nodiscard]] foundation::Status flush() noexcept override;
    [[nodiscard]] abstract::BlockStorageStatistics statistics() const noexcept override
    {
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

} // namespace gbx::hardware::controllers
