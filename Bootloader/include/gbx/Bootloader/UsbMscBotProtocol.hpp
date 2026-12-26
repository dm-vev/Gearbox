/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   UsbMscBotProtocol.hpp
 *
 * Self-contained USB Mass Storage Class Bulk-Only Transport (BOT) and minimal
 * SCSI command engine exposing a 512-byte-sector block device (microSD) to host
 * PCs during Recovery rescue mode.
 *
 * Invariants:
 *   - Freestanding C++20; zero dynamic allocation; zero `Hardware/` dependencies.
 *   - Enforces strict LBA bounds checks on `READ(10)` and `WRITE(10)`.
 */

#pragma once

#include <array>
#include <span>

#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::bootloader
{

inline constexpr u32 kMscCbwSignature = 0x43425355U; // "USBC"
inline constexpr u32 kMscCswSignature = 0x53425355U; // "USBS"
inline constexpr usize kMscCbwBytes = 31U;
inline constexpr usize kMscCswBytes = 13U;
inline constexpr u32 kMscSectorBytes = 512U;

/// @brief Abstract 512-byte block storage interface shared by MSC BOT and Recovery FAT32 reader.
class IMassStorageBlockDevice
{
public:
    virtual ~IMassStorageBlockDevice() = default;

    [[nodiscard]] virtual bool IsReady() const noexcept = 0;
    [[nodiscard]] virtual u32 SectorCount() const noexcept = 0;
    [[nodiscard]] virtual foundation::Status ReadSectors(u32 lba, u32 count, u8* dst) noexcept = 0;
    [[nodiscard]] virtual foundation::Status WriteSectors(u32 lba, u32 count,
                                                          const u8* src) noexcept = 0;
};

/// @brief USB Mass Storage Bulk-Only Transport phase.
enum class MscBotPhase : u8
{
    AwaitCbw = 0U,
    DataIn = 1U,
    DataOut = 2U,
    SendCsw = 3U,
};

/// @brief Stateless-allocation USB MSC BOT + SCSI Transparent Command Set engine.
class UsbMscBotEngine
{
public:
    /// @brief Constructs a BOT engine backed by `device` and a caller-owned 512-byte sector buffer.
    UsbMscBotEngine(IMassStorageBlockDevice& device,
                    std::span<u8, kMscSectorBytes> sectorBuffer) noexcept;

    /// @brief Resets protocol state back to `AwaitCbw` (called on USB reset or BOT reset).
    void Reset() noexcept;

    /// @brief Processes a 31-byte USB Command Block Wrapper (CBW).
    [[nodiscard]] bool HandleCbw(std::span<const u8> cbw) noexcept;

    /// @brief Pulls up to `dst.size()` bytes for the Bulk-IN endpoint (`DataIn` or `SendCsw`).
    [[nodiscard]] usize ReadDataIn(std::span<u8> dst) noexcept;

    /// @brief Pushes bytes received from the Bulk-OUT endpoint (`DataOut` `WRITE(10)` payload).
    [[nodiscard]] usize WriteDataOut(std::span<const u8> src) noexcept;

    [[nodiscard]] MscBotPhase Phase() const noexcept { return m_phase; }
    [[nodiscard]] u32 LastTag() const noexcept { return m_tag; }

private:
    void SetSense(u8 key, u8 asc, u8 ascq) noexcept;
    void FinishCommand(u8 cswStatus, u32 residue) noexcept;
    void HandleRead10(const u8* cdb) noexcept;
    void HandleWrite10(const u8* cdb) noexcept;
    void HandleInquiry(const u8* cdb) noexcept;
    void HandleRequestSense(const u8* cdb) noexcept;
    void HandleReadCapacity10() noexcept;
    void HandleModeSense6(const u8* cdb) noexcept;
    [[nodiscard]] bool LoadCurrentReadSector() noexcept;

    IMassStorageBlockDevice& m_dev;
    std::span<u8, kMscSectorBytes> m_sectorBuf;
    MscBotPhase m_phase{MscBotPhase::AwaitCbw};
    u32 m_tag{0U};
    u32 m_dataTransferLength{0U};
    u32 m_currentLba{0U};
    u32 m_sectorsRemaining{0U};
    u32 m_sectorPos{0U};
    u32 m_residue{0U};
    u8 m_cswStatus{0U};
    u8 m_senseKey{0U};
    u8 m_asc{0U};
    u8 m_ascq{0U};
    std::array<u8, 36U> m_respBuf{};
    usize m_respLen{0U};
    usize m_respPos{0U};
    bool m_isBlockTransfer{false};
};

} // namespace gbx::bootloader
