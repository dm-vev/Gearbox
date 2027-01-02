/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment (World1 System Services)
 * Module: GbxEnvironment (SettingsBrokerService)
 * File:   PersistentSettingsCodec.cpp
 *
 * CRC32 CheckpointEnvelope serialization and flash/SD commit routines for
 * `PersistentSettingsRepository`.
 */

#include "gbx/Environment/SettingsBrokerService/PersistentSettingsRepository.hpp"

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::environment::settings_broker_service
{
namespace
{

using foundation::BinaryReader;
using foundation::BinaryWriter;
using foundation::CheckpointEnvelope;
using foundation::Expected;
using foundation::StaticString;
using foundation::Status;
using foundation::StatusCode;
using storage_mount_service::StoragePersistenceCoordinator;

[[nodiscard]] bool WriteLenPrefixedString(BinaryWriter& writer, std::string_view text) noexcept
{
    const auto bytes = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
    return writer.WriteU8(static_cast<std::uint8_t>(text.size())).is_ok() &&
           writer.WriteBytes(bytes).is_ok();
}

template <std::size_t Capacity>
[[nodiscard]] bool ReadLenPrefixedString(BinaryReader& reader,
                                         StaticString<Capacity>& outStr) noexcept
{
    const auto len = reader.ReadU8();
    if (!len.has_value() || len.value() > Capacity)
    {
        return false;
    }
    const auto slice = reader.SliceBytes(len.value());
    if (!slice.has_value())
    {
        return false;
    }
    return outStr.assign(std::string_view{reinterpret_cast<const char*>(slice.value().data()),
                                          slice.value().size()});
}

} // namespace

Status PersistentSettingsRepository::SaveSettings(StoragePersistenceCoordinator& storage) noexcept
{
    std::array<std::uint8_t, SettingsStore::kMaxCheckpointBytes> env{};
    std::array<std::uint8_t, SettingsStore::kMaxSerializedPayloadBytes> scratch{};
    const auto settingsSz = m_store.SaveCheckpoint(env, scratch);
    if (!settingsSz.has_value())
    {
        return settingsSz.error();
    }
    if (const Status st = storage.WriteFlashAtomic(
            kSettingsFlashRelPath, std::span<const std::uint8_t>{env.data(), settingsSz.value()});
        !st.is_ok())
    {
        return st;
    }
    m_store.MarkClean();
    return Status::ok();
}

Status PersistentSettingsRepository::SaveFlashState(StoragePersistenceCoordinator& storage) noexcept
{
    const auto write = SaveWifi(storage);
    return write.is_ok() ? SaveSettings(storage) : write;
}

Status PersistentSettingsRepository::SaveWifi(StoragePersistenceCoordinator& storage) noexcept
{
    std::array<std::uint8_t, SettingsStore::kMaxCheckpointBytes> env{};
    std::array<std::uint8_t, SettingsStore::kMaxSerializedPayloadBytes> scratch{};
    const auto wifiSz = EncodeWifiEnvelope(env, scratch);
    if (!wifiSz.has_value())
    {
        return wifiSz.error();
    }
    return storage.WriteFlashAtomic(kWifiFlashRelPath,
                                    std::span<const std::uint8_t>{env.data(), wifiSz.value()});
}

Status PersistentSettingsRepository::LoadFlashState(StoragePersistenceCoordinator& storage) noexcept
{
    std::array<std::uint8_t, SettingsStore::kMaxCheckpointBytes> env{};
    const auto rdSet = storage.ReadFlash(kSettingsFlashRelPath, env);
    if (rdSet.has_value())
    {
        if (const Status st =
                m_store.RestoreCheckpoint(std::span<const std::uint8_t>{env.data(), rdSet.value()});
            !st.is_ok())
        {
            return st;
        }
    }
    else if (rdSet.error().code() != StatusCode::NotFound)
    {
        return rdSet.error();
    }

    const auto rdWifi = storage.ReadFlash(kWifiFlashRelPath, env);
    if (rdWifi.has_value())
    {
        return DecodeWifiEnvelope(std::span<const std::uint8_t>{env.data(), rdWifi.value()});
    }
    return (rdWifi.error().code() == StatusCode::NotFound) ? Status::ok() : rdWifi.error();
}

Status
PersistentSettingsRepository::SaveContactsToSd(StoragePersistenceCoordinator& storage) noexcept
{
    std::array<std::uint8_t, 2048U> env{};
    std::array<std::uint8_t, 2048U> scratch{};
    const auto sz = EncodeContactsEnvelope(env, scratch);
    if (!sz.has_value())
    {
        return sz.error();
    }
    return storage.WriteSdAtomic(kContactsSdRelPath,
                                 std::span<const std::uint8_t>{env.data(), sz.value()});
}

Status
PersistentSettingsRepository::LoadContactsFromSd(StoragePersistenceCoordinator& storage) noexcept
{
    std::array<std::uint8_t, 2048U> env{};
    const auto rd = storage.ReadSd(kContactsSdRelPath, env);
    if (!rd.has_value())
    {
        return rd.error();
    }
    return DecodeContactsEnvelope(std::span<const std::uint8_t>{env.data(), rd.value()});
}

Expected<std::size_t>
PersistentSettingsRepository::EncodeWifiEnvelope(std::span<std::uint8_t> dst,
                                                 std::span<std::uint8_t> scratch) const noexcept
{
    BinaryWriter writer{scratch};
    bool ok = writer.WriteU8(static_cast<std::uint8_t>(WifiProfileCount())).is_ok();
    for (const WifiProfileRecord& p : m_wifiProfiles)
    {
        if (!ok || !p.occupied)
        {
            continue;
        }
        ok = writer.WriteU8(static_cast<std::uint8_t>(p.security)).is_ok() &&
             writer.WriteU8(p.priority).is_ok() &&
             writer.WriteU8(p.autoConnect ? 1U : 0U).is_ok() &&
             WriteLenPrefixedString(writer, p.ssid.view()) &&
             WriteLenPrefixedString(writer, p.secret.view());
    }
    if (!ok)
    {
        return foundation::unexpected(Status{StatusCode::BufferTooSmall});
    }
    return CheckpointEnvelope::Seal(kWifiCheckpointMagic, kSchemaVersion, writer.WrittenSpan(),
                                    dst);
}

Status
PersistentSettingsRepository::DecodeWifiEnvelope(std::span<const std::uint8_t> envelope) noexcept
{
    const auto payload = CheckpointEnvelope::Verify(kWifiCheckpointMagic, kSchemaVersion, envelope);
    if (!payload.has_value())
    {
        return payload.error();
    }
    BinaryReader reader{payload.value()};
    const auto count = reader.ReadU8();
    if (!count.has_value() || count.value() > kMaxWifiProfiles)
    {
        return StatusCode::CheckpointCorrupt;
    }
    std::array<WifiProfileRecord, kMaxWifiProfiles> decoded{};
    for (std::uint8_t i = 0U; i < count.value(); ++i)
    {
        const auto sec = reader.ReadU8();
        const auto prio = reader.ReadU8();
        const auto autoConn = reader.ReadU8();
        if (!sec.has_value() || !prio.has_value() || !autoConn.has_value() ||
            !ReadLenPrefixedString(reader, decoded[i].ssid) ||
            !ReadLenPrefixedString(reader, decoded[i].secret))
        {
            return StatusCode::CheckpointCorrupt;
        }
        decoded[i].occupied = true;
        decoded[i].security = static_cast<WifiSecurityMode>(sec.value());
        decoded[i].priority = prio.value();
        decoded[i].autoConnect = (autoConn.value() != 0U);
    }
    if (!reader.IsAtEnd())
    {
        return StatusCode::CheckpointCorrupt;
    }
    m_wifiProfiles = decoded;
    return Status::ok();
}

Expected<std::size_t>
PersistentSettingsRepository::EncodeContactsEnvelope(std::span<std::uint8_t> dst,
                                                     std::span<std::uint8_t> scratch) const noexcept
{
    BinaryWriter writer{scratch};
    bool ok = writer.WriteU8(static_cast<std::uint8_t>(ContactCount())).is_ok();
    for (const ContactRecord& c : m_contacts)
    {
        if (!ok || !c.occupied)
        {
            continue;
        }
        ok = WriteLenPrefixedString(writer, c.displayName.view()) &&
             WriteLenPrefixedString(writer, c.handleOrPhone.view()) &&
             WriteLenPrefixedString(writer, c.note.view());
    }
    if (!ok)
    {
        return foundation::unexpected(Status{StatusCode::BufferTooSmall});
    }
    return CheckpointEnvelope::Seal(kContactsCheckpointMagic, kSchemaVersion, writer.WrittenSpan(),
                                    dst);
}

Status PersistentSettingsRepository::DecodeContactsEnvelope(
    std::span<const std::uint8_t> envelope) noexcept
{
    const auto payload =
        CheckpointEnvelope::Verify(kContactsCheckpointMagic, kSchemaVersion, envelope);
    if (!payload.has_value())
    {
        return payload.error();
    }
    BinaryReader reader{payload.value()};
    const auto count = reader.ReadU8();
    if (!count.has_value() || count.value() > kMaxContacts)
    {
        return StatusCode::CheckpointCorrupt;
    }
    std::array<ContactRecord, kMaxContacts> decoded{};
    for (std::uint8_t i = 0U; i < count.value(); ++i)
    {
        if (!ReadLenPrefixedString(reader, decoded[i].displayName) ||
            !ReadLenPrefixedString(reader, decoded[i].handleOrPhone) ||
            !ReadLenPrefixedString(reader, decoded[i].note))
        {
            return StatusCode::CheckpointCorrupt;
        }
        decoded[i].occupied = true;
    }
    if (!reader.IsAtEnd())
    {
        return StatusCode::CheckpointCorrupt;
    }
    m_contacts = decoded;
    return Status::ok();
}

} // namespace gbx::environment::settings_broker_service
