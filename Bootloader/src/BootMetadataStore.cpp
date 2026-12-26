/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   BootMetadataStore.cpp
 *
 * Dual-copy persistent flash storage for OTA metadata and the BCB, plus the
 * single-sector circular boot event log. Writes backup before primary so an
 * unexpected reset always leaves at least one CRC32-valid copy intact.
 */
#include "gbx/Bootloader/BootControlBlock.hpp"

#include "BootMetadataCodec.hpp"

namespace gbx::bootloader
{

namespace
{

Status WriteDualCopy(IBootFlashStorage& flash, u32 primaryOffset, u32 backupOffset, const u8* data,
                     usize size) noexcept
{
    // Backup sector first, then primary sector for power-fail safety.
    Status st = flash.EraseSector(backupOffset);
    if (!st.is_ok())
    {
        return st;
    }

    st = flash.Write(backupOffset, data, size);
    if (!st.is_ok())
    {
        return st;
    }

    st = flash.EraseSector(primaryOffset);
    if (!st.is_ok())
    {
        return st;
    }

    return flash.Write(primaryOffset, data, size);
}

template <typename T>
bool LoadDualCopy(IBootFlashStorage& flash, u32 primaryOffset, u32 backupOffset,
                  bool (*deserialize)(const std::array<u8, sizeof(T)>&, T&) noexcept,
                  T& out) noexcept
{
    std::array<u8, sizeof(T)> raw{};
    T primary{};
    T backup{};

    const bool primaryOk =
        flash.Read(primaryOffset, raw.data(), raw.size()).is_ok() && deserialize(raw, primary);
    const bool backupOk =
        flash.Read(backupOffset, raw.data(), raw.size()).is_ok() && deserialize(raw, backup);

    if (primaryOk && backupOk)
    {
        out = (primary.sequence_number >= backup.sequence_number) ? primary : backup;
        return true;
    }

    if (primaryOk)
    {
        out = primary;
        return true;
    }

    if (backupOk)
    {
        out = backup;
        return true;
    }

    return false;
}

} // namespace

BootMetadataStore::BootMetadataStore(IBootFlashStorage& flash) noexcept
    : m_flash(flash)
{
}

BootOtaMetadata BootMetadataStore::DefaultOta() noexcept
{
    BootOtaMetadata meta{};
    meta.magic = kBootMetadataMagic;
    meta.struct_version = kBootMetadataVersion;
    meta.struct_size = static_cast<u16>(sizeof(BootOtaMetadata));
    meta.sequence_number = 1;
    meta.active_slot = BootSlotId::SlotA;
    meta.last_known_good_slot = BootSlotId::SlotA;
    meta.recovery_requested = 0;
    meta.max_boot_attempts = kDefaultMaxBootAttempts;
    meta.update_crc32();
    return meta;
}

BootControlBlock BootMetadataStore::DefaultControlBlock() noexcept
{
    BootControlBlock bcb{};
    bcb.magic = kControlBlockMagic;
    bcb.struct_version = kControlBlockVersion;
    bcb.struct_size = static_cast<u16>(sizeof(BootControlBlock));
    bcb.sequence_number = 1;
    bcb.request_mode = BootRequestMode::Normal;
    bcb.lock_state = BootloaderLockState::DevUnlocked;
    bcb.last_crash_slot = kBootSlotNone;
    bcb.UpdateCrc32();
    return bcb;
}

BootEventLog BootMetadataStore::EmptyEventLog() noexcept
{
    BootEventLog log{};
    log.magic = kBootEventLogMagic;
    log.struct_version = kBootEventLogVersion;
    log.struct_size = static_cast<u16>(sizeof(BootEventLog));
    log.write_index = 0;
    log.entry_count = 0;
    log.UpdateCrc32();
    return log;
}

bool BootMetadataStore::LoadOta(BootOtaMetadata& out) noexcept
{
    return LoadDualCopy<BootOtaMetadata>(m_flash, kOtaMetaPrimaryOffset, kOtaMetaBackupOffset,
                                         internal::DeserializeOta, out);
}

Status BootMetadataStore::CommitOta(BootOtaMetadata& meta) noexcept
{
    ++meta.sequence_number;
    meta.update_crc32();

    std::array<u8, sizeof(BootOtaMetadata)> raw{};
    internal::SerializeOta(meta, raw);
    return WriteDualCopy(m_flash, kOtaMetaPrimaryOffset, kOtaMetaBackupOffset, raw.data(),
                         raw.size());
}

bool BootMetadataStore::LoadControlBlock(BootControlBlock& out) noexcept
{
    return LoadDualCopy<BootControlBlock>(m_flash, kControlBlockPrimaryOffset,
                                          kControlBlockBackupOffset,
                                          internal::DeserializeControlBlock, out);
}

Status BootMetadataStore::CommitControlBlock(BootControlBlock& bcb) noexcept
{
    ++bcb.sequence_number;
    bcb.UpdateCrc32();

    std::array<u8, sizeof(BootControlBlock)> raw{};
    internal::SerializeControlBlock(bcb, raw);
    return WriteDualCopy(m_flash, kControlBlockPrimaryOffset, kControlBlockBackupOffset, raw.data(),
                         raw.size());
}

bool BootMetadataStore::LoadEventLog(BootEventLog& out) noexcept
{
    std::array<u8, sizeof(BootEventLog)> raw{};
    if (!m_flash.Read(kBootEventLogOffset, raw.data(), raw.size()).is_ok())
    {
        return false;
    }

    return internal::DeserializeEventLog(raw, out);
}

Status BootMetadataStore::AppendEvent(BootEventLog& log, const BootEventRecord& rec) noexcept
{
    // Recover cleanly from an erased or corrupted log sector instead of blocking boot.
    if (!log.VerifyIntegrity())
    {
        log = EmptyEventLog();
    }

    log.entries[log.write_index] = rec;
    log.write_index = (log.write_index + 1) % static_cast<u32>(kBootEventLogCapacity);
    if (log.entry_count < static_cast<u32>(kBootEventLogCapacity))
    {
        ++log.entry_count;
    }
    log.UpdateCrc32();

    std::array<u8, sizeof(BootEventLog)> raw{};
    internal::SerializeEventLog(log, raw);

    Status st = m_flash.EraseSector(kBootEventLogOffset);
    if (!st.is_ok())
    {
        return st;
    }

    return m_flash.Write(kBootEventLogOffset, raw.data(), raw.size());
}

const BootEventRecord* BootMetadataStore::GetEventFromNewest(const BootEventLog& log,
                                                             usize reverseIdx) const noexcept
{
    if (reverseIdx >= log.entry_count || log.write_index >= kBootEventLogCapacity)
    {
        return nullptr;
    }

    const usize slot =
        (static_cast<usize>(log.write_index) + kBootEventLogCapacity - 1 - reverseIdx) %
        kBootEventLogCapacity;
    return &log.entries[slot];
}

} // namespace gbx::bootloader
