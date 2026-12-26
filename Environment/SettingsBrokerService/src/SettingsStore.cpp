/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 3 — Environment Daemon (World1) | Module: GbxEnvironment
 * File:   SettingsStore.cpp
 * Scoped key/value CRUD, observer invalidation, and two-pass atomic
 * CheckpointEnvelope restore for SettingsStore. Zero heap allocation.
 */
#include "gbx/Environment/SettingsBrokerService/SettingsStore.hpp"

#include <cstring>

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"

namespace gbx::environment::settings_broker_service
{

using foundation::AsciiText;
using foundation::BinaryReader;
using foundation::BinaryWriter;
using foundation::CheckpointEnvelope;
using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;

Status SettingsStore::Set(SettingsScope scope, std::string_view key,
                          std::string_view value) noexcept
{
    const std::string_view k = AsciiText::TrimWhitespace(key);
    if (!IsValidScope(static_cast<std::uint8_t>(scope)) || !IsValidKey(k) ||
        value.size() > SettingEntry::kMaxValueBytes)
    {
        return (value.size() > SettingEntry::kMaxValueBytes) ? StatusCode::BufferTooSmall
                                                             : StatusCode::InvalidArgument;
    }
    std::size_t idx = FindIndex(scope, k);
    const bool isNew = (idx == kMaxEntries);
    if (isNew)
    {
        idx = FindFreeSlot();
        if (idx == kMaxEntries)
        {
            return StatusCode::QuotaExceeded;
        }
    }
    SettingEntry& entry = m_entries[idx];
    if (!isNew && entry.ValueView() == value)
    {
        return Status::ok();
    }
    entry.occupied = true;
    entry.scope = scope;
    entry.keyLen = static_cast<std::uint8_t>(k.size());
    entry.valueLen = static_cast<std::uint8_t>(value.size());
    entry.key.fill('\0');
    entry.value.fill('\0');
    std::memcpy(entry.key.data(), k.data(), k.size());
    if (!value.empty())
    {
        std::memcpy(entry.value.data(), value.data(), value.size());
    }
    m_count += isNew ? 1U : 0U;
    m_revision += 1ULL;
    m_dirty = true;
    MarkObserversDirty(scope, k);
    return Status::ok();
}
Expected<std::string_view> SettingsStore::Get(SettingsScope scope,
                                              std::string_view key) const noexcept
{
    const std::string_view k = AsciiText::TrimWhitespace(key);
    if (!IsValidScope(static_cast<std::uint8_t>(scope)) || !IsValidKey(k))
    {
        return foundation::unexpected(Status{StatusCode::InvalidArgument});
    }
    const std::size_t idx = FindIndex(scope, k);
    if (idx == kMaxEntries)
    {
        return foundation::unexpected(Status{StatusCode::NotFound});
    }
    return m_entries[idx].ValueView();
}
Status SettingsStore::Remove(SettingsScope scope, std::string_view key) noexcept
{
    const std::string_view k = AsciiText::TrimWhitespace(key);
    if (!IsValidScope(static_cast<std::uint8_t>(scope)) || !IsValidKey(k))
    {
        return StatusCode::InvalidArgument;
    }
    const std::size_t idx = FindIndex(scope, k);
    if (idx == kMaxEntries)
    {
        return StatusCode::NotFound;
    }
    m_entries[idx] = SettingEntry{};
    m_count -= 1U;
    m_revision += 1ULL;
    m_dirty = true;
    MarkObserversDirty(scope, k);
    return Status::ok();
}
Expected<std::size_t> SettingsStore::RegisterObserver(SettingsScope scope,
                                                      std::string_view prefix) noexcept
{
    const std::string_view trimmed = AsciiText::TrimWhitespace(prefix);
    if (!IsValidScope(static_cast<std::uint8_t>(scope)) || !IsValidPrefix(trimmed) ||
        trimmed.size() > SettingEntry::kMaxKeyBytes)
    {
        return foundation::unexpected(Status{StatusCode::InvalidArgument});
    }
    for (std::size_t i = 0U; i < kMaxObservers; ++i)
    {
        if (m_observers[i].registered)
        {
            continue;
        }
        SettingsObserverSlot& slot = m_observers[i];
        slot = SettingsObserverSlot{};
        slot.registered = true;
        slot.scope = scope;
        slot.prefixLen = static_cast<std::uint8_t>(trimmed.size());
        if (!trimmed.empty())
        {
            std::memcpy(slot.prefix.data(), trimmed.data(), trimmed.size());
        }
        return i + 1U;
    }
    return foundation::unexpected(Status{StatusCode::QuotaExceeded});
}
Status SettingsStore::UnregisterObserver(std::size_t observerId) noexcept
{
    if (observerId == 0U || observerId > kMaxObservers)
    {
        return StatusCode::InvalidArgument;
    }
    if (!m_observers[observerId - 1U].registered)
    {
        return StatusCode::NotFound;
    }
    m_observers[observerId - 1U] = SettingsObserverSlot{};
    return Status::ok();
}
Expected<std::size_t> SettingsStore::SaveCheckpoint(std::span<std::uint8_t> destination,
                                                    std::span<std::uint8_t> scratch) const noexcept
{
    BinaryWriter writer{scratch};
    if (const Status st = SerializePayload(writer); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    return CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchemaVersion,
                                    writer.WrittenSpan(), destination);
}
Status SettingsStore::RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept
{
    const auto payload =
        CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchemaVersion, envelopeBytes);
    if (!payload.has_value())
    {
        return payload.error();
    }
    BinaryReader validateReader{payload.value()};
    const auto rev = validateReader.ReadU64();
    const auto count = validateReader.ReadU32();
    if (!rev.has_value() || !count.has_value() || count.value() > kMaxEntries)
    {
        return StatusCode::CheckpointCorrupt;
    }
    const std::size_t entriesOffset = validateReader.BytesRead();
    SettingEntry temp{};
    SettingEntry prev{};
    for (std::uint32_t i = 0U; i < count.value(); ++i)
    {
        if (const Status st = DecodeEntry(validateReader, temp); !st.is_ok())
        {
            return st;
        }
        BinaryReader dupReader{payload.value().subspan(entriesOffset)};
        for (std::uint32_t j = 0U; j < i; ++j)
        {
            if (const Status st = DecodeEntry(dupReader, prev); !st.is_ok())
            {
                return st;
            }
            if (prev.scope == temp.scope &&
                AsciiText::EqualsIgnoreCase(prev.KeyView(), temp.KeyView()))
            {
                return StatusCode::CheckpointCorrupt;
            }
        }
    }
    if (!validateReader.IsAtEnd())
    {
        return StatusCode::CheckpointCorrupt;
    }
    m_entries.fill(SettingEntry{});
    std::uint64_t nextRevision = 0ULL;
    std::uint32_t nextCount = 0U;
    if (const Status st = DecodePayload(payload.value(), m_entries, nextRevision, nextCount);
        !st.is_ok())
    {
        return st;
    }
    m_count = nextCount;
    m_revision = nextRevision;
    m_dirty = false;
    for (SettingsObserverSlot& obs : m_observers)
    {
        if (obs.registered)
        {
            obs.dirty = true;
        }
    }
    return Status::ok();
}
std::size_t SettingsStore::FindIndex(SettingsScope scope, std::string_view key) const noexcept
{
    for (std::size_t i = 0U; i < kMaxEntries; ++i)
    {
        if (m_entries[i].occupied && m_entries[i].scope == scope &&
            AsciiText::EqualsIgnoreCase(m_entries[i].KeyView(), key))
        {
            return i;
        }
    }
    return kMaxEntries;
}
std::size_t SettingsStore::FindFreeSlot() const noexcept
{
    for (std::size_t i = 0U; i < kMaxEntries; ++i)
    {
        if (!m_entries[i].occupied)
        {
            return i;
        }
    }
    return kMaxEntries;
}
void SettingsStore::MarkObserversDirty(SettingsScope scope, std::string_view key) noexcept
{
    for (SettingsObserverSlot& obs : m_observers)
    {
        if (obs.registered && obs.scope == scope && MatchesPrefix(obs.PrefixView(), key))
        {
            obs.dirty = true;
        }
    }
}

Status SettingsStore::SerializePayload(BinaryWriter& writer) const noexcept
{
    if (!writer.WriteU64(m_revision).is_ok() ||
        !writer.WriteU32(static_cast<std::uint32_t>(m_count)).is_ok())
    {
        return writer.GetStatus();
    }
    for (const SettingEntry& entry : m_entries)
    {
        if (!entry.occupied)
        {
            continue;
        }
        const auto kb = std::span<const std::uint8_t>{
            reinterpret_cast<const std::uint8_t*>(entry.key.data()), entry.keyLen};
        const auto vb = std::span<const std::uint8_t>{
            reinterpret_cast<const std::uint8_t*>(entry.value.data()), entry.valueLen};
        if (!writer.WriteU8(static_cast<std::uint8_t>(entry.scope)).is_ok() ||
            !writer.WriteU8(entry.keyLen).is_ok() || !writer.WriteU8(entry.valueLen).is_ok() ||
            !writer.WriteBytes(kb).is_ok() || !writer.WriteBytes(vb).is_ok())
        {
            return writer.GetStatus();
        }
    }
    return Status::ok();
}

Status SettingsStore::DecodeEntry(BinaryReader& reader, SettingEntry& outEntry) noexcept
{
    const auto scope = reader.ReadU8();
    const auto kLen = reader.ReadU8();
    const auto vLen = reader.ReadU8();
    if (!scope.has_value() || !kLen.has_value() || !vLen.has_value() ||
        !IsValidScope(scope.value()) || kLen.value() == 0U ||
        kLen.value() > SettingEntry::kMaxKeyBytes || vLen.value() > SettingEntry::kMaxValueBytes)
    {
        return StatusCode::CheckpointCorrupt;
    }
    const auto kb = reader.SliceBytes(kLen.value());
    const auto vb = reader.SliceBytes(vLen.value());
    if (!kb.has_value() || !vb.has_value())
    {
        return StatusCode::CheckpointCorrupt;
    }
    const std::string_view kv{reinterpret_cast<const char*>(kb.value().data()), kb.value().size()};
    if (AsciiText::TrimWhitespace(kv).size() != kv.size() || !IsValidKey(kv))
    {
        return StatusCode::CheckpointCorrupt;
    }
    outEntry = SettingEntry{};
    outEntry.occupied = true;
    outEntry.scope = static_cast<SettingsScope>(scope.value());
    outEntry.keyLen = kLen.value();
    outEntry.valueLen = vLen.value();
    std::memcpy(outEntry.key.data(), kb.value().data(), kb.value().size());
    if (!vb.value().empty())
    {
        std::memcpy(outEntry.value.data(), vb.value().data(), vb.value().size());
    }
    return Status::ok();
}

Status SettingsStore::DecodePayload(std::span<const std::uint8_t> payload,
                                    std::array<SettingEntry, kMaxEntries>& outEntries,
                                    std::uint64_t& outRevision, std::uint32_t& outCount) noexcept
{
    BinaryReader reader{payload};
    const auto rev = reader.ReadU64();
    const auto count = reader.ReadU32();
    if (!rev.has_value() || !count.has_value() || count.value() > kMaxEntries)
    {
        return StatusCode::CheckpointCorrupt;
    }
    for (std::uint32_t i = 0U; i < count.value(); ++i)
    {
        if (const Status st = DecodeEntry(reader, outEntries[i]); !st.is_ok())
        {
            return st;
        }
        for (std::uint32_t j = 0U; j < i; ++j)
        {
            if (outEntries[j].scope == outEntries[i].scope &&
                AsciiText::EqualsIgnoreCase(outEntries[j].KeyView(), outEntries[i].KeyView()))
            {
                return StatusCode::CheckpointCorrupt;
            }
        }
    }
    if (!reader.IsAtEnd())
    {
        return StatusCode::CheckpointCorrupt;
    }
    outRevision = rev.value();
    outCount = count.value();
    return Status::ok();
}
} // namespace gbx::environment::settings_broker_service
