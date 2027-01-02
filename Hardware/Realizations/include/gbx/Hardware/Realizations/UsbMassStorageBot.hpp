/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   UsbMassStorageBot.hpp
 *
 * Freestanding USB Mass Storage Class Bulk-Only Transport (BOT) and SCSI SBC-3 /
 * SPC-4 command processor exposing an `IBlockStorageDevice` LUN over bulk endpoints.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero FreeRTOS, zero heap.
 *   - Uses a caller-supplied 512-byte-aligned sector bounce buffer (zero large `.bss`).
 *   - Enforces overflow-safe LBA bounds checks and read-only LUN write protection.
 *   - Zero OS or application domain concepts inside Layer 1 Hardware.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/BlockStorageDevice.hpp"

namespace gbx::hardware::realizations
{

/// @brief USB Mass Storage BOT protocol signatures and fixed packet sizes.
struct UsbBotConstants
{
    static constexpr std::uint32_t kCbwSignature = 0x43425355U; ///< `"USBC"` little-endian.
    static constexpr std::uint32_t kCswSignature = 0x53425355U; ///< `"USBS"` little-endian.
    static constexpr std::size_t kCbwSize = 31U;
    static constexpr std::size_t kCswSize = 13U;
    static constexpr std::uint8_t kCswStatusPassed = 0x00U;
    static constexpr std::uint8_t kCswStatusFailed = 0x01U;
    static constexpr std::uint8_t kCswStatusPhaseError = 0x02U;
    static constexpr std::uint8_t kDirFlagIn = 0x80U;
};

/// @brief Decoded 31-byte USB BOT Command Block Wrapper (CBW).
struct UsbBotCbw
{
    std::uint32_t tag{0U};
    std::uint32_t dataTransferLength{0U};
    std::uint8_t flags{0U};
    std::uint8_t lun{0U};
    std::uint8_t cbLength{0U};
    std::array<std::uint8_t, 16U> cb{};
};

/// @brief SCSI command transport outcome reported to the USB bulk endpoint driver.
enum class UsbMscPhase : std::uint8_t
{
    CommandIdle = 0U,    ///< Waiting for the next 31-byte CBW on bulk OUT.
    DataInPending = 1U,  ///< Host must read `pendingBytes` from bulk IN before CSW.
    DataOutPending = 2U, ///< Waiting for `pendingBytes` from host on bulk OUT.
    StatusPending = 3U,  ///< Ready to transmit 13-byte CSW on bulk IN.
};

/// @brief USB Mass Storage BOT + SCSI SBC-3 state machine backed by `IBlockStorageDevice`.
class UsbMassStorageBot
{
public:
    UsbMassStorageBot() noexcept = default;

    /// @brief Attaches a block device LUN and caller-supplied sector bounce buffer (>= 512 B).
    [[nodiscard]] foundation::Status AttachLun(abstract::IBlockStorageDevice* device, bool readOnly,
                                               std::span<std::uint8_t> bounceBuffer) noexcept;

    /// @brief Detaches the active LUN and clears transient command state.
    void DetachLun() noexcept;
    void ResetTransport() noexcept { m_phase = UsbMscPhase::CommandIdle; }

    /// @brief Parses and dispatches a 31-byte Bulk-Only Transport CBW packet.
    [[nodiscard]] foundation::Status ProcessCbw(std::span<const std::uint8_t> cbwBytes) noexcept;

    /// @brief Reads pending Data-In bytes (for INQUIRY, READ CAPACITY, READ(10), etc.).
    [[nodiscard]] foundation::Expected<std::size_t>
    ReadDataIn(std::span<std::uint8_t> outBytes) noexcept;

    /// @brief Supplies incoming host Data-Out bytes (for WRITE(10) sectors).
    [[nodiscard]] foundation::Expected<std::size_t>
    WriteDataOut(std::span<const std::uint8_t> inBytes) noexcept;

    /// @brief Encodes the completed 13-byte CSW status packet and returns to `CommandIdle`.
    [[nodiscard]] foundation::Status
    BuildCsw(std::span<std::uint8_t, UsbBotConstants::kCswSize> out) noexcept;

    [[nodiscard]] UsbMscPhase Phase() const noexcept { return m_phase; }
    [[nodiscard]] bool WasEjectedByHost() const noexcept { return m_hostEjected; }
    [[nodiscard]] bool IsAttached() const noexcept { return m_device != nullptr; }
    [[nodiscard]] std::uint64_t BlocksRead() const noexcept { return m_blocksRead; }
    [[nodiscard]] std::uint64_t BlocksWritten() const noexcept { return m_blocksWritten; }
    [[nodiscard]] std::uint32_t ProtocolErrors() const noexcept { return m_errorCount; }

    /// @brief Encodes a standalone 13-byte CSW from explicit fields.
    static void EncodeCsw(std::uint32_t tag, std::uint32_t residue, std::uint8_t status,
                          std::span<std::uint8_t, UsbBotConstants::kCswSize> out) noexcept;

private:
    void SetSense(std::uint8_t senseKey, std::uint8_t asc, std::uint8_t ascq) noexcept;
    void ClearSense() noexcept;
    void FinishCommand(std::uint8_t status, std::uint32_t residue) noexcept;
    [[nodiscard]] foundation::Status HandleInquiry() noexcept;
    [[nodiscard]] foundation::Status HandleRequestSense(std::uint8_t allocLen) noexcept;
    [[nodiscard]] foundation::Status HandleReadCapacity10() noexcept;
    [[nodiscard]] foundation::Status HandleReadFormatCapacities() noexcept;
    [[nodiscard]] foundation::Status HandleModeSense6(std::uint8_t allocLen) noexcept;
    [[nodiscard]] foundation::Status HandleRead10(const UsbBotCbw& cbw) noexcept;
    [[nodiscard]] foundation::Status HandleWrite10(const UsbBotCbw& cbw) noexcept;
    [[nodiscard]] foundation::Status HandleStartStopUnit(const UsbBotCbw& cbw) noexcept;
    [[nodiscard]] foundation::Status LoadNextReadSector() noexcept;
    [[nodiscard]] bool CheckLbaRange(std::uint64_t lba, std::uint32_t count) const noexcept;

    abstract::IBlockStorageDevice* m_device{nullptr};
    std::span<std::uint8_t> m_bounce{};
    [[nodiscard]] bool MediaReady() const noexcept
    {
        return !m_hostEjected && m_device && m_device->is_media_present() &&
               m_device->media_generation() == m_generation;
    }
    [[nodiscard]] foundation::Status SyncMedia(bool eject) noexcept;
    std::uint32_t m_generation{0U};
    bool m_readOnly{false};
    bool m_hostEjected{false};
    bool m_mediaChanged{false};
    UsbMscPhase m_phase{UsbMscPhase::CommandIdle};
    std::uint32_t m_activeTag{0U};
    std::uint32_t m_expectedLen{0U};
    std::uint32_t m_dataResidue{0U};
    std::uint8_t m_cswStatus{UsbBotConstants::kCswStatusPassed};
    std::uint8_t m_senseKey{0U};
    std::uint8_t m_asc{0U};
    std::uint8_t m_ascq{0U};
    std::array<std::uint8_t, 64U> m_smallInBuf{};
    std::size_t m_smallInLen{0U};
    std::size_t m_smallInOffset{0U};
    bool m_useBlockStream{false};
    std::uint64_t m_streamLba{0ULL};
    std::uint32_t m_streamBlocksLeft{0U};
    std::size_t m_sectorOffset{0U};
    std::uint64_t m_blocksRead{0ULL};
    std::uint64_t m_blocksWritten{0ULL};
    std::uint32_t m_errorCount{0U};
};

} // namespace gbx::hardware::realizations
