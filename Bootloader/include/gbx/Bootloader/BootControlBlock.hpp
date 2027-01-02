/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   BootControlBlock.hpp
 *
 * Persistent boot control block (BCB), circular boot event log, and dual-copy
 * flash metadata store. All persisted records are trivially copyable,
 * CRC32-protected, and statically sized to fit within a single flash sector.
 */
#pragma once

#include <array>
#include <cstddef>
#include <type_traits>

#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::bootloader
{

// A one-shot fallback for a failed PSRAM boot when BCB storage is unavailable.
inline constexpr u32 kRtcRecoveryFallback = 0x47425246U;
inline constexpr u32 kOtaMetaPrimaryOffset = 0x010000;
inline constexpr u32 kOtaMetaBackupOffset = 0x011000;
inline constexpr u32 kControlBlockPrimaryOffset = 0x012000;
inline constexpr u32 kControlBlockBackupOffset = 0x013000;
inline constexpr u32 kBootEventLogOffset = 0x014000;

inline constexpr u32 kControlBlockMagic = 0x47424342; // "GBCB"
inline constexpr u16 kControlBlockVersion = 1;
inline constexpr u32 kBootEventLogMagic = 0x47424C47; // "GBLG"
inline constexpr u16 kBootEventLogVersion = 1;
inline constexpr usize kBootEventLogCapacity = 64;

inline constexpr u32 kBcbFlagPendingWipeOnUnlock = u32{1} << 0;
inline constexpr u8 kBootSlotNone = 0xFF;

/// Boot target requested for the next reboot cycle.
enum class BootRequestMode : u8
{
    Normal = 0,
    Recovery = 1,
    Fastboot = 2,
    FactoryReset = 3,
};

/// Persistent bootloader lock policy stored in the BCB.
enum class BootloaderLockState : u8
{
    DevUnlocked = 0,
    ProductionLockdown = 1,
};

/// Persistent 128-byte control block shared across bootloader and kernel.
/// Stored as dual CRC32-protected copies for power-fail atomic updates.
struct alignas(8) BootControlBlock
{
    u32 magic{kControlBlockMagic};
    u16 struct_version{kControlBlockVersion};
    u16 struct_size{128};
    u64 sequence_number{1};
    BootRequestMode request_mode{BootRequestMode::Normal};
    BootloaderLockState lock_state{BootloaderLockState::DevUnlocked};
    u8 owner_key_present{0};
    u8 last_crash_slot{kBootSlotNone};
    u32 flags{0};
    u32 last_fault_pc{0};
    u32 last_exception_cause{0};
    u32 last_reset_reason{0};
    u32 reserved0{0};
    char last_process_name[24]{};
    std::array<u8, 32> ed25519_owner_pubkey{};
    std::array<u8, 28> reserved1{};
    u32 control_crc32{0};

    static constexpr usize kCrcPayloadBytes = 124;

    [[nodiscard]] u32 ComputeCrc32() const noexcept;
    void UpdateCrc32() noexcept;
    [[nodiscard]] bool VerifyIntegrity() const noexcept;
};

static_assert(std::is_trivially_copyable_v<BootControlBlock>);
static_assert(sizeof(BootControlBlock) == 128);
static_assert(alignof(BootControlBlock) == 8);
static_assert(offsetof(BootControlBlock, control_crc32) == BootControlBlock::kCrcPayloadBytes);

/// Fixed-size 16-byte record appended to the boot event ring buffer.
struct alignas(8) BootEventRecord
{
    u64 sequence_number{0};
    u8 slot{kBootSlotNone};
    u8 from_state{0};
    u8 to_state{0};
    u8 reset_reason{0};
    u32 detail_code{0};
};

static_assert(std::is_trivially_copyable_v<BootEventRecord>);
static_assert(sizeof(BootEventRecord) == 16);
static_assert(alignof(BootEventRecord) == 8);

/// Sector-sized CRC32-protected circular log of recent boot state transitions.
struct alignas(8) BootEventLog
{
    u32 magic{kBootEventLogMagic};
    u16 struct_version{kBootEventLogVersion};
    u16 struct_size{1048};
    u32 write_index{0};
    u32 entry_count{0};
    std::array<BootEventRecord, kBootEventLogCapacity> entries{};
    u32 log_crc32{0};
    u32 reserved0{0};

    static constexpr usize kCrcPayloadBytes = 1040;

    [[nodiscard]] u32 ComputeCrc32() const noexcept;
    void UpdateCrc32() noexcept;
    [[nodiscard]] bool VerifyIntegrity() const noexcept;
};

static_assert(std::is_trivially_copyable_v<BootEventLog>);
static_assert(sizeof(BootEventLog) == 1048);
static_assert(sizeof(BootEventLog) <= kDefaultFlashSectorBytes);
static_assert(alignof(BootEventLog) == 8);
static_assert(offsetof(BootEventLog, log_crc32) == BootEventLog::kCrcPayloadBytes);

/// Dual-copy persistent store for OTA metadata, BCB, and boot event logs.
/// Verifies the replacement before erasing the newest valid copy.
class BootMetadataStore
{
public:
    explicit BootMetadataStore(IBootFlashStorage& flash) noexcept;

    [[nodiscard]] bool LoadOta(BootOtaMetadata& out) noexcept;
    [[nodiscard]] Status CommitOta(BootOtaMetadata& meta) noexcept;

    [[nodiscard]] bool LoadControlBlock(BootControlBlock& out) noexcept;
    [[nodiscard]] Status CommitControlBlock(BootControlBlock& bcb) noexcept;
    [[nodiscard]] Status RequestBootMode(BootRequestMode mode) noexcept;

    [[nodiscard]] bool LoadEventLog(BootEventLog& out) noexcept;
    [[nodiscard]] Status AppendEvent(BootEventLog& log, const BootEventRecord& rec) noexcept;

    const BootEventRecord* GetEventFromNewest(const BootEventLog& log,
                                              usize reverseIdx) const noexcept;

    static BootOtaMetadata DefaultOta() noexcept;
    static BootControlBlock DefaultControlBlock() noexcept;
    static BootEventLog EmptyEventLog() noexcept;

private:
    IBootFlashStorage& m_flash;
};

} // namespace gbx::bootloader
