/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project | Layer 1 — Bootloader (World0)
 * Module: GbxBootloader | File: BootPartitionTable.hpp
 *
 * Canonical 16 MB Flash partition table and A/B OTA metadata ABI contracts.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::bootloader
{

// Canonical 16 MB Internal Flash geometry for ESP32-S3 bare-metal boot and A/B OTA rollback.
inline constexpr std::uint32_t kInternalFlashTotalBytes = 16U * 1024U * 1024U;
inline constexpr std::uint32_t kFlashMmuPageBytes = 64U * 1024U;
inline constexpr std::uint32_t kBootMetadataMagic = 0x47425431U; // "GBT1"
inline constexpr std::uint16_t kBootMetadataVersion = 1U;
inline constexpr std::uint8_t kDefaultMaxBootAttempts = 3U;

enum class BootPartitionId : std::uint8_t
{
    Bootloader = 0U,
    PartitionTableMeta = 1U,
    KernelSlotA = 2U,
    KernelSlotB = 3U,
    Recovery = 4U,
    LittleFsConfig = 5U,
    FlashXipCache = 6U,
};

enum class BootPartitionFlag : std::uint32_t
{
    None = 0U,
    ReadOnly = (1U << 0),
    ExecutableXip = (1U << 1),
    OtaBootSlot = (1U << 2),
    Encrypted = (1U << 3),
};

struct alignas(4) BootPartitionEntry
{
    BootPartitionId id{BootPartitionId::Bootloader};
    std::uint8_t reserved0{0U};
    std::uint16_t flags{0U};
    std::uint32_t offset_bytes{0U};
    std::uint32_t size_bytes{0U};
    std::uint32_t alignment_bytes{kFlashMmuPageBytes};
    char label[16]{};

    [[nodiscard]] constexpr std::uint32_t end_offset_bytes() const noexcept
    {
        return offset_bytes + size_bytes;
    }

    [[nodiscard]] constexpr std::uint32_t mmu_page_count() const noexcept
    {
        return size_bytes / kFlashMmuPageBytes;
    }
};

static_assert(std::is_trivially_copyable_v<BootPartitionEntry>);
static_assert(sizeof(BootPartitionEntry) == 32U);
static_assert(alignof(BootPartitionEntry) == 4U);

inline constexpr std::size_t kPartitionEntryCount = 7U;

// Exact 16 MB ESP32-S3 Internal Flash layout:
//   0x000000 - 0x00FFFF (64 KB)    : 2nd-stage Bootloader
//   0x010000 - 0x01FFFF (64 KB)    : Partition Table + A/B Boot Metadata
//   0x020000 - 0x21FFFF (2 MB)     : Kernel Slot A
//   0x220000 - 0x41FFFF (2 MB)     : Kernel Slot B
//   0x420000 - 0x51FFFF (1 MB)     : Recovery Image
//   0x520000 - 0x71FFFF (2 MB)     : LittleFS Config / Crash Minidumps
//   0x720000 - 0xFFFFFF (~8.875 MB): Flash XIP Cache (142 x 64 KB MMU pages)
inline constexpr std::array<BootPartitionEntry, kPartitionEntryCount> kDefaultFlashPartitionTable{{
    BootPartitionEntry{
        BootPartitionId::Bootloader,
        0U,
        static_cast<std::uint16_t>(BootPartitionFlag::ReadOnly),
        0x000000U,
        0x010000U,
        kFlashMmuPageBytes,
        "bootloader",
    },
    BootPartitionEntry{
        BootPartitionId::PartitionTableMeta,
        0U,
        0U,
        0x010000U,
        0x010000U,
        kFlashMmuPageBytes,
        "boot_meta",
    },
    BootPartitionEntry{
        BootPartitionId::KernelSlotA,
        0U,
        static_cast<std::uint16_t>(static_cast<std::uint32_t>(BootPartitionFlag::ExecutableXip) |
                                   static_cast<std::uint32_t>(BootPartitionFlag::OtaBootSlot)),
        0x020000U,
        0x200000U,
        kFlashMmuPageBytes,
        "kernel_a",
    },
    BootPartitionEntry{
        BootPartitionId::KernelSlotB,
        0U,
        static_cast<std::uint16_t>(static_cast<std::uint32_t>(BootPartitionFlag::ExecutableXip) |
                                   static_cast<std::uint32_t>(BootPartitionFlag::OtaBootSlot)),
        0x220000U,
        0x200000U,
        kFlashMmuPageBytes,
        "kernel_b",
    },
    BootPartitionEntry{
        BootPartitionId::Recovery,
        0U,
        static_cast<std::uint16_t>(static_cast<std::uint32_t>(BootPartitionFlag::ReadOnly) |
                                   static_cast<std::uint32_t>(BootPartitionFlag::ExecutableXip)),
        0x420000U,
        0x100000U,
        kFlashMmuPageBytes,
        "recovery",
    },
    BootPartitionEntry{
        BootPartitionId::LittleFsConfig,
        0U,
        static_cast<std::uint16_t>(BootPartitionFlag::Encrypted),
        0x520000U,
        0x200000U,
        kFlashMmuPageBytes,
        "littlefs_cfg",
    },
    BootPartitionEntry{
        BootPartitionId::FlashXipCache,
        0U,
        static_cast<std::uint16_t>(BootPartitionFlag::ExecutableXip),
        0x720000U,
        0x8E0000U,
        kFlashMmuPageBytes,
        "flash_xip",
    },
}};

[[nodiscard]] constexpr const BootPartitionEntry* find_partition(BootPartitionId id) noexcept
{
    for (const auto& entry : kDefaultFlashPartitionTable)
    {
        if (entry.id == id)
        {
            return &entry;
        }
    }
    return nullptr;
}

[[nodiscard]] constexpr bool
validate_partition_table(const std::array<BootPartitionEntry, kPartitionEntryCount>& table) noexcept
{
    std::uint32_t expected_offset = 0U;
    for (std::size_t i = 0U; i < table.size(); ++i)
    {
        const BootPartitionEntry& e = table[i];
        if (e.size_bytes == 0U || (e.offset_bytes % kFlashMmuPageBytes) != 0U ||
            (e.size_bytes % kFlashMmuPageBytes) != 0U)
        {
            return false;
        }
        if (e.offset_bytes != expected_offset)
        {
            return false;
        }
        if (e.size_bytes > kInternalFlashTotalBytes - e.offset_bytes)
        {
            return false;
        }
        expected_offset = e.offset_bytes + e.size_bytes;
    }
    return expected_offset == kInternalFlashTotalBytes;
}

static_assert(validate_partition_table(kDefaultFlashPartitionTable),
              "16 MB Flash partition table must be contiguous, 64 KB aligned, and total 16 MB");
static_assert(kDefaultFlashPartitionTable[6].size_bytes == 0x8E0000U);
static_assert(kDefaultFlashPartitionTable[6].mmu_page_count() == 142U);

enum class BootSlotId : std::uint8_t
{
    SlotA = 0U,
    SlotB = 1U,
    Recovery = 2U,
};

enum class BootSlotHealthState : std::uint8_t
{
    Empty = 0U,
    PendingVerify = 1U,
    ConfirmedHealthy = 2U,
    RolledBack = 3U,
    Corrupt = 4U,
};

struct alignas(4) BootSlotRecord
{
    BootSlotHealthState health_state{BootSlotHealthState::Empty};
    std::uint8_t remaining_boot_attempts{0U};
    std::uint16_t rollback_counter{0U};
    std::uint32_t image_size_bytes{0U};
    std::uint32_t image_crc32{0U};
    std::uint32_t image_version_code{0U};
    std::array<std::uint8_t, 32U> image_sha256{};

    [[nodiscard]] constexpr bool is_bootable() const noexcept
    {
        if (image_size_bytes == 0U || image_size_bytes > kDefaultFlashPartitionTable[2].size_bytes)
        {
            return false;
        }
        return health_state == BootSlotHealthState::ConfirmedHealthy ||
               (health_state == BootSlotHealthState::PendingVerify &&
                remaining_boot_attempts > 0U && remaining_boot_attempts <= kDefaultMaxBootAttempts);
    }
};

static_assert(std::is_trivially_copyable_v<BootSlotRecord>);
static_assert(sizeof(BootSlotRecord) == 48U);
static_assert(alignof(BootSlotRecord) == 4U);

// Persistent A/B OTA health and rollback control block stored inside `PartitionTableMeta`.
struct alignas(8) BootOtaMetadata
{
    std::uint32_t magic{kBootMetadataMagic};
    std::uint16_t struct_version{kBootMetadataVersion};
    std::uint16_t struct_size{128U};
    std::uint64_t sequence_number{1ULL};
    BootSlotId active_slot{BootSlotId::SlotA};
    BootSlotId last_known_good_slot{BootSlotId::SlotA};
    std::uint8_t recovery_requested{0U};
    std::uint8_t max_boot_attempts{kDefaultMaxBootAttempts};
    std::uint32_t last_reset_reason{0U};
    std::uint32_t reserved0{0U};
    std::array<BootSlotRecord, 2U> slots{};
    std::uint32_t metadata_crc32{0U};

    static constexpr std::size_t kCrcPayloadBytes = 124U;

    [[nodiscard]] constexpr std::uint32_t compute_crc32() const noexcept
    {
        // Portable deterministic serialization over fixed fields without reading trailing CRC.
        std::array<std::uint8_t, kCrcPayloadBytes> raw{};
        foundation::write_little_endian_u32(raw.data() + 0U, magic);
        foundation::write_little_endian_u16(raw.data() + 4U, struct_version);
        foundation::write_little_endian_u16(raw.data() + 6U, struct_size);
        foundation::write_little_endian_u64(raw.data() + 8U, sequence_number);
        raw[16] = static_cast<std::uint8_t>(active_slot);
        raw[17] = static_cast<std::uint8_t>(last_known_good_slot);
        raw[18] = recovery_requested;
        raw[19] = max_boot_attempts;
        foundation::write_little_endian_u32(raw.data() + 20U, last_reset_reason);
        foundation::write_little_endian_u32(raw.data() + 24U, reserved0);

        for (std::size_t s = 0U; s < 2U; ++s)
        {
            const std::size_t base = 28U + (s * 48U);
            const BootSlotRecord& rec = slots[s];
            raw[base + 0U] = static_cast<std::uint8_t>(rec.health_state);
            raw[base + 1U] = rec.remaining_boot_attempts;
            foundation::write_little_endian_u16(raw.data() + base + 2U, rec.rollback_counter);
            foundation::write_little_endian_u32(raw.data() + base + 4U, rec.image_size_bytes);
            foundation::write_little_endian_u32(raw.data() + base + 8U, rec.image_crc32);
            foundation::write_little_endian_u32(raw.data() + base + 12U, rec.image_version_code);
            for (std::size_t k = 0U; k < 32U; ++k)
            {
                raw[base + 16U + k] = rec.image_sha256[k];
            }
        }
        return foundation::crc32_ieee(raw.data(), raw.size());
    }

    constexpr void update_crc32() noexcept
    {
        struct_size = static_cast<std::uint16_t>(sizeof(BootOtaMetadata));
        metadata_crc32 = compute_crc32();
    }

    [[nodiscard]] constexpr bool verify_integrity() const noexcept
    {
        if (magic != kBootMetadataMagic || struct_version != kBootMetadataVersion ||
            struct_size != sizeof(BootOtaMetadata) || metadata_crc32 != compute_crc32() ||
            active_slot > BootSlotId::SlotB || last_known_good_slot > BootSlotId::SlotB ||
            recovery_requested > 1U || max_boot_attempts == 0U ||
            max_boot_attempts > kDefaultMaxBootAttempts)
        {
            return false;
        }
        for (const auto& slot : slots)
        {
            if (slot.health_state > BootSlotHealthState::Corrupt ||
                slot.remaining_boot_attempts > max_boot_attempts ||
                slot.image_size_bytes > kDefaultFlashPartitionTable[2].size_bytes)
            {
                return false;
            }
        }
        return true;
    }

    // Selects the boot slot for the upcoming boot, decrementing trial attempts on `PendingVerify`
    // slots and automatically rolling back to the peer healthy slot or `Recovery` on exhaustion.
    [[nodiscard]] constexpr BootSlotId select_boot_slot_and_record_attempt() noexcept
    {
        if (active_slot > BootSlotId::SlotB)
        {
            return BootSlotId::Recovery;
        }
        const std::size_t idx = static_cast<std::size_t>(active_slot);
        auto& primary = slots[idx];
        const auto& peer = slots[idx ^ 1U];
        BootSlotId target = BootSlotId::Recovery;
        if (recovery_requested != 0U)
        {
            recovery_requested = 0U;
        }
        else if (primary.is_bootable() && primary.remaining_boot_attempts <= max_boot_attempts)
        {
            if (primary.health_state == BootSlotHealthState::ConfirmedHealthy)
            {
                return active_slot;
            }
            --primary.remaining_boot_attempts;
            target = active_slot;
        }
        else
        {
            if (primary.health_state == BootSlotHealthState::PendingVerify)
            {
                primary.health_state = BootSlotHealthState::RolledBack;
                primary.remaining_boot_attempts = 0U;
                if (primary.rollback_counter != 0xFFFFU)
                {
                    ++primary.rollback_counter;
                }
            }
            else if (peer.health_state != BootSlotHealthState::ConfirmedHealthy ||
                     !peer.is_bootable())
            {
                return BootSlotId::Recovery;
            }
            if (peer.health_state == BootSlotHealthState::ConfirmedHealthy && peer.is_bootable())
            {
                target = active_slot = last_known_good_slot = static_cast<BootSlotId>(idx ^ 1U);
            }
        }
        ++sequence_number;
        update_crc32();
        return target;
    }

    // Called by the newly booted kernel once self-checks pass to confirm the active OTA slot.
    [[nodiscard]] constexpr foundation::Status confirm_active_slot() noexcept
    {
        if (active_slot != BootSlotId::SlotA && active_slot != BootSlotId::SlotB)
        {
            return foundation::StatusCode::InvalidState;
        }
        const std::size_t idx = (active_slot == BootSlotId::SlotB) ? 1U : 0U;
        if (slots[idx].health_state == BootSlotHealthState::ConfirmedHealthy &&
            slots[idx].is_bootable())
        {
            return foundation::Status::ok();
        }
        if (slots[idx].health_state != BootSlotHealthState::PendingVerify ||
            slots[idx].image_size_bytes == 0U ||
            slots[idx].image_size_bytes > kDefaultFlashPartitionTable[2].size_bytes)
        {
            return foundation::StatusCode::InvalidState;
        }
        slots[idx].health_state = BootSlotHealthState::ConfirmedHealthy;
        slots[idx].remaining_boot_attempts = 0U;
        last_known_good_slot = active_slot;
        ++sequence_number;
        update_crc32();
        return foundation::Status::ok();
    }
};

static_assert(std::is_trivially_copyable_v<BootOtaMetadata>);
static_assert(sizeof(BootOtaMetadata) == 128U);
static_assert(alignof(BootOtaMetadata) == 8U);
static_assert(offsetof(BootOtaMetadata, metadata_crc32) == BootOtaMetadata::kCrcPayloadBytes);

} // namespace gbx::bootloader
