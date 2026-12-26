/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3SdSpiDevice.hpp
 *
 * SPI-mode microSDHC/SDXC block storage driver on the shared SPI2 bus.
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
#include "gbx/Hardware/Realizations/Esp32S3Spi2BusArbiter.hpp"

namespace gbx::hardware::realizations
{

struct SdSpiDriverConfig
{
    std::uint32_t initClockHz{Esp32S3Spi2Pins::kSdInitHz};
    std::uint32_t transferClockHz{Esp32S3Spi2Pins::kSdTransferHz};
    std::uint32_t busyPollLimit{20000U};
    std::uint32_t initRetryLimit{256U};
    std::uint32_t busTimeoutUs{25000U};
};

using SdCardDetectCallback = bool (*)(void* context) noexcept;

// Layer 1 real SD/SDHC/SDXC SPI-mode block device over Esp32S3Spi2BusArbiter.
// Implements CMD0/CMD8/CMD55+ACMD41/CMD58/CMD9/CMD10/CMD13/CMD16/CMD17/CMD18+CMD12/CMD24/CMD25,
// hot-eject detection with monotonic media_generation fencing, cooperative SPI2 yield, and flush.
class Esp32S3SdSpiDevice final : public abstract::IBlockStorageDevice
{
public:
    static constexpr std::uint32_t kSectorBytes = 512U;

    Esp32S3SdSpiDevice(Esp32S3Spi2BusArbiter& arbiter, std::uint8_t sdClientSlot,
                       SdSpiDriverConfig config = {}, SdCardDetectCallback cardDetectFn = nullptr,
                       void* cardDetectCtx = nullptr) noexcept;

    [[nodiscard]] std::string_view component_name() const noexcept override
    {
        return "ESP32-S3 microSD SPI Block Device";
    }
    [[nodiscard]] foundation::Status initialize() noexcept override;
    [[nodiscard]] foundation::Status
    set_power_state(abstract::HardwarePowerState targetState) noexcept override;
    [[nodiscard]] abstract::HardwarePowerState power_state() const noexcept override
    {
        return m_powerState;
    }

    [[nodiscard]] bool is_media_present() const noexcept override
    {
        return m_mediaPresent.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool is_write_protected() const noexcept override { return m_geometry.read_only; }
    [[nodiscard]] std::uint32_t media_generation() const noexcept override
    {
        return m_mediaGeneration.load(std::memory_order_acquire);
    }
    [[nodiscard]] foundation::Expected<std::uint32_t> probe_media() noexcept override;
    [[nodiscard]] abstract::BlockStorageGeometry geometry() const noexcept override
    {
        return m_geometry;
    }
    [[nodiscard]] foundation::Status
    read_card_identification(abstract::BlockCardIdentification& outId) const noexcept override;

    [[nodiscard]] foundation::Status
    read_blocks(std::uint64_t firstBlock, std::size_t blockCount,
                std::span<std::uint8_t> destination) noexcept override;
    [[nodiscard]] foundation::Status
    write_blocks(std::uint64_t firstBlock, std::size_t blockCount,
                 std::span<const std::uint8_t> source) noexcept override;
    [[nodiscard]] foundation::Status erase_blocks(std::uint64_t firstBlock,
                                                  std::size_t blockCount) noexcept override;
    [[nodiscard]] foundation::Status flush() noexcept override;
    [[nodiscard]] abstract::BlockStorageStatistics statistics() const noexcept override
    {
        return m_stats;
    }

    void NotifyHotEject() noexcept;
    void SetReadOnlyForTesting(bool readOnly) noexcept { m_geometry.read_only = readOnly; }
    [[nodiscard]] std::uint32_t ActiveClockHz() const noexcept { return m_activeClockHz; }
    [[nodiscard]] std::uint32_t CooperativeYieldCount() const noexcept { return m_yieldCount; }

private:
    [[nodiscard]] bool CheckCardDetectPin() const noexcept;
    [[nodiscard]] foundation::Status WaitCardReady(std::uint32_t ticketId) noexcept;
    [[nodiscard]] foundation::Expected<std::uint8_t> SendCommand(std::uint32_t ticketId,
                                                                 std::uint8_t cmd,
                                                                 std::uint32_t arg,
                                                                 std::uint8_t crcByte) noexcept;
    [[nodiscard]] foundation::Expected<std::uint8_t>
    SendAppCommand(std::uint32_t ticketId, std::uint8_t acmd, std::uint32_t arg) noexcept;
    [[nodiscard]] foundation::Status ReceiveDataBlock(std::uint32_t ticketId,
                                                      std::span<std::uint8_t> outBlock) noexcept;
    [[nodiscard]] foundation::Status SendDataBlock(std::uint32_t ticketId, std::uint8_t token,
                                                   std::span<const std::uint8_t> block) noexcept;
    [[nodiscard]] foundation::Status ReadCsdMetadata(std::uint32_t ticketId) noexcept;
    [[nodiscard]] foundation::Status ReadCidMetadata(std::uint32_t ticketId) noexcept;
    [[nodiscard]] foundation::Status RunIdentificationSequence(std::uint32_t ticketId) noexcept;
    [[nodiscard]] std::uint32_t TranslateBlockAddress(std::uint64_t blockIndex) const noexcept;

    Esp32S3Spi2BusArbiter& m_arbiter;
    std::uint8_t m_clientSlot{controllers::SpiArbiterQueue::kInvalidSlot};
    SdSpiDriverConfig m_config{};
    SdCardDetectCallback m_cardDetectFn{nullptr};
    void* m_cardDetectCtx{nullptr};

    abstract::BlockStorageGeometry m_geometry{kSectorBytes, 0ULL, true, false, 16U, 128U};
    abstract::BlockCardIdentification m_cardId{};
    abstract::BlockStorageStatistics m_stats{};
    abstract::HardwarePowerState m_powerState{abstract::HardwarePowerState::PoweredOff};
    std::uint32_t m_activeClockHz{Esp32S3Spi2Pins::kSdInitHz};
    std::uint32_t m_lastSerialNumber{0U};
    std::uint32_t m_yieldCount{0U};
    std::atomic<std::uint32_t> m_mediaGeneration{0U};
    std::atomic<bool> m_mediaPresent{false};
    bool m_highCapacity{false};
};

} // namespace gbx::hardware::realizations
