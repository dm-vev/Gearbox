/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   BootMetadataStore.cpp
 *
 * Dual-copy persistent flash storage for OTA metadata and the BCB, plus the
 * single-sector circular boot event log. Replaces the older copy first so an
 * unexpected reset always leaves at least one CRC32-valid copy intact.
 */
#include "gbx/Bootloader/BootControlBlock.hpp"

#include "BootMetadataCodec.hpp"

namespace gbx::bootloader
{

namespace
{

template <typename T>
[[nodiscard]] Status
WriteDualCopy(IBootFlashStorage& flash, u32 primaryOffset, u32 backupOffset, T& value,
              bool (*decode)(const std::array<u8, sizeof(T)>&, T&) noexcept,
              void (*encode)(const T&, std::array<u8, sizeof(T)>&) noexcept) noexcept
{
    std::array<u8, sizeof(T)> raw{};
    T current{};
    // Do not erase a sector when an I/O error leaves its generation unknown.
    Status st = flash.Read(primaryOffset, raw.data(), raw.size());
    if (!st.is_ok())
        return st;
    const bool primaryValid = decode(raw, current);
    const u64 primarySeq = primaryValid ? current.sequence_number : 0U;
    st = flash.Read(backupOffset, raw.data(), raw.size());
    if (!st.is_ok())
        return st;
    const bool backupValid = decode(raw, current);
    const bool keepBackup = backupValid && (!primaryValid || current.sequence_number > primarySeq);
    const u64 latest = keepBackup ? current.sequence_number : primarySeq;
    if (latest == UINT64_MAX || value.sequence_number == UINT64_MAX)
    {
        return StatusCode::InvalidState;
    }
    T candidate = value;
    // A fresh caller may replace existing metadata. Never publish an older generation.
    if (candidate.sequence_number < latest)
        candidate.sequence_number = latest;
    ++candidate.sequence_number;
    if constexpr (std::is_same_v<T, BootOtaMetadata>)
        candidate.update_crc32();
    else
        candidate.UpdateCrc32();
    encode(candidate, raw);
    if (!decode(raw, current))
        return StatusCode::InvalidArgument;

    const u32 first = keepBackup ? primaryOffset : backupOffset;
    const u32 second = keepBackup ? backupOffset : primaryOffset;
    for (const u32 offset : {first, second})
    {
        st = flash.EraseSector(offset);
        if (!st.is_ok())
            return st;
        st = flash.Write(offset, raw.data(), raw.size());
        if (!st.is_ok())
            return st;
        std::array<u8, sizeof(T)> check{};
        st = flash.Read(offset, check.data(), check.size());
        if (!st.is_ok())
            return st;
        if (check != raw)
            return StatusCode::ChecksumMismatch;
    }
    value = candidate;
    return Status::ok();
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
    return WriteDualCopy(m_flash, kOtaMetaPrimaryOffset, kOtaMetaBackupOffset, meta,
                         internal::DeserializeOta, internal::SerializeOta);
}

bool BootMetadataStore::LoadControlBlock(BootControlBlock& out) noexcept
{
    return LoadDualCopy<BootControlBlock>(m_flash, kControlBlockPrimaryOffset,
                                          kControlBlockBackupOffset,
                                          internal::DeserializeControlBlock, out);
}

Status BootMetadataStore::CommitControlBlock(BootControlBlock& bcb) noexcept
{
    return WriteDualCopy(m_flash, kControlBlockPrimaryOffset, kControlBlockBackupOffset, bcb,
                         internal::DeserializeControlBlock, internal::SerializeControlBlock);
}

Status BootMetadataStore::RequestBootMode(BootRequestMode mode) noexcept
{
    BootControlBlock bcb{};
    if (!LoadControlBlock(bcb))
        return StatusCode::CheckpointCorrupt;
    bcb.request_mode = mode;
    return CommitControlBlock(bcb);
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
