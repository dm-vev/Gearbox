#include "gbx/Bootloader/BootControlBlock.hpp"

#include <cstring>

namespace gbx::bootloader
{

namespace
{

void SerializeOta(const BootOtaMetadata& meta,
                  std::array<u8, sizeof(BootOtaMetadata)>& out) noexcept
{
    foundation::write_little_endian_u32(out.data() + 0, meta.magic);
    foundation::write_little_endian_u16(out.data() + 4, meta.struct_version);
    foundation::write_little_endian_u16(out.data() + 6, meta.struct_size);
    foundation::write_little_endian_u64(out.data() + 8, meta.sequence_number);

    out[16] = static_cast<u8>(meta.active_slot);
    out[17] = static_cast<u8>(meta.last_known_good_slot);
    out[18] = meta.recovery_requested;
    out[19] = meta.max_boot_attempts;

    foundation::write_little_endian_u32(out.data() + 20, meta.last_reset_reason);
    foundation::write_little_endian_u32(out.data() + 24, meta.reserved0);

    for (usize s = 0; s < 2; ++s)
    {
        const usize base = 28 + (s * 48);
        const BootSlotRecord& rec = meta.slots[s];

        out[base + 0] = static_cast<u8>(rec.health_state);
        out[base + 1] = rec.remaining_boot_attempts;
        foundation::write_little_endian_u16(out.data() + base + 2, rec.rollback_counter);
        foundation::write_little_endian_u32(out.data() + base + 4, rec.image_size_bytes);
        foundation::write_little_endian_u32(out.data() + base + 8, rec.image_crc32);
        foundation::write_little_endian_u32(out.data() + base + 12, rec.image_version_code);
        std::memcpy(out.data() + base + 16, rec.image_sha256.data(), rec.image_sha256.size());
    }

    foundation::write_little_endian_u32(out.data() + 124, meta.metadata_crc32);
}

bool DeserializeOta(const std::array<u8, sizeof(BootOtaMetadata)>& raw,
                    BootOtaMetadata& out) noexcept
{
    BootOtaMetadata parsed{};
    parsed.magic = foundation::read_little_endian_u32(raw.data() + 0);
    parsed.struct_version = foundation::read_little_endian_u16(raw.data() + 4);
    parsed.struct_size = foundation::read_little_endian_u16(raw.data() + 6);
    parsed.sequence_number = foundation::read_little_endian_u64(raw.data() + 8);

    parsed.active_slot = static_cast<BootSlotId>(raw[16]);
    parsed.last_known_good_slot = static_cast<BootSlotId>(raw[17]);
    parsed.recovery_requested = raw[18];
    parsed.max_boot_attempts = raw[19];

    parsed.last_reset_reason = foundation::read_little_endian_u32(raw.data() + 20);
    parsed.reserved0 = foundation::read_little_endian_u32(raw.data() + 24);

    for (usize s = 0; s < 2; ++s)
    {
        const usize base = 28 + (s * 48);
        BootSlotRecord& rec = parsed.slots[s];

        rec.health_state = static_cast<BootSlotHealthState>(raw[base + 0]);
        rec.remaining_boot_attempts = raw[base + 1];
        rec.rollback_counter = foundation::read_little_endian_u16(raw.data() + base + 2);
        rec.image_size_bytes = foundation::read_little_endian_u32(raw.data() + base + 4);
        rec.image_crc32 = foundation::read_little_endian_u32(raw.data() + base + 8);
        rec.image_version_code = foundation::read_little_endian_u32(raw.data() + base + 12);
        std::memcpy(rec.image_sha256.data(), raw.data() + base + 16, rec.image_sha256.size());
    }

    parsed.metadata_crc32 = foundation::read_little_endian_u32(raw.data() + 124);
    if (!parsed.verify_integrity())
    {
        return false;
    }

    out = parsed;
    return true;
}

void SerializeControlBlock(const BootControlBlock& bcb,
                           std::array<u8, sizeof(BootControlBlock)>& out) noexcept
{
    foundation::write_little_endian_u32(out.data() + 0, bcb.magic);
    foundation::write_little_endian_u16(out.data() + 4, bcb.struct_version);
    foundation::write_little_endian_u16(out.data() + 6, bcb.struct_size);
    foundation::write_little_endian_u64(out.data() + 8, bcb.sequence_number);

    out[16] = static_cast<u8>(bcb.request_mode);
    out[17] = static_cast<u8>(bcb.lock_state);
    out[18] = bcb.owner_key_present;
    out[19] = bcb.last_crash_slot;

    foundation::write_little_endian_u32(out.data() + 20, bcb.flags);
    foundation::write_little_endian_u32(out.data() + 24, bcb.last_fault_pc);
    foundation::write_little_endian_u32(out.data() + 28, bcb.last_exception_cause);
    foundation::write_little_endian_u32(out.data() + 32, bcb.last_reset_reason);
    foundation::write_little_endian_u32(out.data() + 36, bcb.reserved0);

    std::memcpy(out.data() + 40, bcb.last_process_name, sizeof(bcb.last_process_name));
    std::memcpy(out.data() + 64, bcb.ed25519_owner_pubkey.data(), bcb.ed25519_owner_pubkey.size());
    std::memcpy(out.data() + 96, bcb.reserved1.data(), bcb.reserved1.size());
    foundation::write_little_endian_u32(out.data() + 124, bcb.control_crc32);
}

bool DeserializeControlBlock(const std::array<u8, sizeof(BootControlBlock)>& raw,
                             BootControlBlock& out) noexcept
{
    BootControlBlock parsed{};
    parsed.magic = foundation::read_little_endian_u32(raw.data() + 0);
    parsed.struct_version = foundation::read_little_endian_u16(raw.data() + 4);
    parsed.struct_size = foundation::read_little_endian_u16(raw.data() + 6);
    parsed.sequence_number = foundation::read_little_endian_u64(raw.data() + 8);

    parsed.request_mode = static_cast<BootRequestMode>(raw[16]);
    parsed.lock_state = static_cast<BootloaderLockState>(raw[17]);
    parsed.owner_key_present = raw[18];
    parsed.last_crash_slot = raw[19];

    parsed.flags = foundation::read_little_endian_u32(raw.data() + 20);
    parsed.last_fault_pc = foundation::read_little_endian_u32(raw.data() + 24);
    parsed.last_exception_cause = foundation::read_little_endian_u32(raw.data() + 28);
    parsed.last_reset_reason = foundation::read_little_endian_u32(raw.data() + 32);
    parsed.reserved0 = foundation::read_little_endian_u32(raw.data() + 36);

    std::memcpy(parsed.last_process_name, raw.data() + 40, sizeof(parsed.last_process_name));
    parsed.last_process_name[sizeof(parsed.last_process_name) - 1] = '\0';
    std::memcpy(parsed.ed25519_owner_pubkey.data(), raw.data() + 64,
                parsed.ed25519_owner_pubkey.size());
    std::memcpy(parsed.reserved1.data(), raw.data() + 96, parsed.reserved1.size());
    parsed.control_crc32 = foundation::read_little_endian_u32(raw.data() + 124);

    if (!parsed.VerifyIntegrity())
    {
        return false;
    }

    out = parsed;
    return true;
}

void SerializeEventLog(const BootEventLog& log, std::array<u8, sizeof(BootEventLog)>& out) noexcept
{
    foundation::write_little_endian_u32(out.data() + 0, log.magic);
    foundation::write_little_endian_u16(out.data() + 4, log.struct_version);
    foundation::write_little_endian_u16(out.data() + 6, log.struct_size);
    foundation::write_little_endian_u32(out.data() + 8, log.write_index);
    foundation::write_little_endian_u32(out.data() + 12, log.entry_count);

    for (usize i = 0; i < kBootEventLogCapacity; ++i)
    {
        const usize base = 16 + (i * sizeof(BootEventRecord));
        const BootEventRecord& rec = log.entries[i];

        foundation::write_little_endian_u64(out.data() + base + 0, rec.sequence_number);
        out[base + 8] = rec.slot;
        out[base + 9] = rec.from_state;
        out[base + 10] = rec.to_state;
        out[base + 11] = rec.reset_reason;
        foundation::write_little_endian_u32(out.data() + base + 12, rec.detail_code);
    }

    foundation::write_little_endian_u32(out.data() + 1040, log.log_crc32);
    foundation::write_little_endian_u32(out.data() + 1044, log.reserved0);
}

bool DeserializeEventLog(const std::array<u8, sizeof(BootEventLog)>& raw,
                         BootEventLog& out) noexcept
{
    BootEventLog parsed{};
    parsed.magic = foundation::read_little_endian_u32(raw.data() + 0);
    parsed.struct_version = foundation::read_little_endian_u16(raw.data() + 4);
    parsed.struct_size = foundation::read_little_endian_u16(raw.data() + 6);
    parsed.write_index = foundation::read_little_endian_u32(raw.data() + 8);
    parsed.entry_count = foundation::read_little_endian_u32(raw.data() + 12);

    for (usize i = 0; i < kBootEventLogCapacity; ++i)
    {
        const usize base = 16 + (i * sizeof(BootEventRecord));
        BootEventRecord& rec = parsed.entries[i];

        rec.sequence_number = foundation::read_little_endian_u64(raw.data() + base + 0);
        rec.slot = raw[base + 8];
        rec.from_state = raw[base + 9];
        rec.to_state = raw[base + 10];
        rec.reset_reason = raw[base + 11];
        rec.detail_code = foundation::read_little_endian_u32(raw.data() + base + 12);
    }

    parsed.log_crc32 = foundation::read_little_endian_u32(raw.data() + 1040);
    parsed.reserved0 = foundation::read_little_endian_u32(raw.data() + 1044);

    if (!parsed.VerifyIntegrity())
    {
        return false;
    }

    out = parsed;
    return true;
}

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

u32 BootControlBlock::ComputeCrc32() const noexcept
{
    std::array<u8, kCrcPayloadBytes> raw{};

    foundation::write_little_endian_u32(raw.data() + 0, magic);
    foundation::write_little_endian_u16(raw.data() + 4, struct_version);
    foundation::write_little_endian_u16(raw.data() + 6, struct_size);
    foundation::write_little_endian_u64(raw.data() + 8, sequence_number);

    raw[16] = static_cast<u8>(request_mode);
    raw[17] = static_cast<u8>(lock_state);
    raw[18] = owner_key_present;
    raw[19] = last_crash_slot;

    foundation::write_little_endian_u32(raw.data() + 20, flags);
    foundation::write_little_endian_u32(raw.data() + 24, last_fault_pc);
    foundation::write_little_endian_u32(raw.data() + 28, last_exception_cause);
    foundation::write_little_endian_u32(raw.data() + 32, last_reset_reason);
    foundation::write_little_endian_u32(raw.data() + 36, reserved0);

    std::memcpy(raw.data() + 40, last_process_name, sizeof(last_process_name));
    std::memcpy(raw.data() + 64, ed25519_owner_pubkey.data(), ed25519_owner_pubkey.size());
    std::memcpy(raw.data() + 96, reserved1.data(), reserved1.size());

    return foundation::crc32_ieee(raw.data(), raw.size());
}

void BootControlBlock::UpdateCrc32() noexcept
{
    struct_size = static_cast<u16>(sizeof(BootControlBlock));
    control_crc32 = ComputeCrc32();
}

bool BootControlBlock::VerifyIntegrity() const noexcept
{
    return magic == kControlBlockMagic && struct_version == kControlBlockVersion &&
           struct_size == sizeof(BootControlBlock) && control_crc32 == ComputeCrc32();
}

u32 BootEventLog::ComputeCrc32() const noexcept
{
    std::array<u8, kCrcPayloadBytes> raw{};

    foundation::write_little_endian_u32(raw.data() + 0, magic);
    foundation::write_little_endian_u16(raw.data() + 4, struct_version);
    foundation::write_little_endian_u16(raw.data() + 6, struct_size);
    foundation::write_little_endian_u32(raw.data() + 8, write_index);
    foundation::write_little_endian_u32(raw.data() + 12, entry_count);

    for (usize i = 0; i < kBootEventLogCapacity; ++i)
    {
        const usize base = 16 + (i * sizeof(BootEventRecord));
        const BootEventRecord& rec = entries[i];

        foundation::write_little_endian_u64(raw.data() + base + 0, rec.sequence_number);
        raw[base + 8] = rec.slot;
        raw[base + 9] = rec.from_state;
        raw[base + 10] = rec.to_state;
        raw[base + 11] = rec.reset_reason;
        foundation::write_little_endian_u32(raw.data() + base + 12, rec.detail_code);
    }

    return foundation::crc32_ieee(raw.data(), raw.size());
}

void BootEventLog::UpdateCrc32() noexcept
{
    struct_size = static_cast<u16>(sizeof(BootEventLog));
    log_crc32 = ComputeCrc32();
}

bool BootEventLog::VerifyIntegrity() const noexcept
{
    return magic == kBootEventLogMagic && struct_version == kBootEventLogVersion &&
           struct_size == sizeof(BootEventLog) && write_index < kBootEventLogCapacity &&
           entry_count <= kBootEventLogCapacity && log_crc32 == ComputeCrc32();
}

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
                                         DeserializeOta, out);
}

Status BootMetadataStore::CommitOta(BootOtaMetadata& meta) noexcept
{
    ++meta.sequence_number;
    meta.update_crc32();

    std::array<u8, sizeof(BootOtaMetadata)> raw{};
    SerializeOta(meta, raw);
    return WriteDualCopy(m_flash, kOtaMetaPrimaryOffset, kOtaMetaBackupOffset, raw.data(),
                         raw.size());
}

bool BootMetadataStore::LoadControlBlock(BootControlBlock& out) noexcept
{
    return LoadDualCopy<BootControlBlock>(m_flash, kControlBlockPrimaryOffset,
                                          kControlBlockBackupOffset, DeserializeControlBlock, out);
}

Status BootMetadataStore::CommitControlBlock(BootControlBlock& bcb) noexcept
{
    ++bcb.sequence_number;
    bcb.UpdateCrc32();

    std::array<u8, sizeof(BootControlBlock)> raw{};
    SerializeControlBlock(bcb, raw);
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

    return DeserializeEventLog(raw, out);
}

Status BootMetadataStore::AppendEvent(BootEventLog& log, const BootEventRecord& rec) noexcept
{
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
    SerializeEventLog(log, raw);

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
