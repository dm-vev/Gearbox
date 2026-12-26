/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment (World1 System Services)
 * Module: GbxEnvironment (SettingsBrokerService)
 * File:   PersistentSettingsRepository.cpp
 *
 * Implements in-memory preference accessors, Wi-Fi/contact tables,
 * system logs, and SD user-file persistence helpers.
 */

#include "gbx/Environment/SettingsBrokerService/PersistentSettingsRepository.hpp"

#include <cstring>

namespace gbx::environment::settings_broker_service
{
namespace
{

using foundation::Expected;
using foundation::StaticString;
using foundation::Status;
using foundation::StatusCode;
using storage_mount_service::StoragePersistenceCoordinator;

constexpr std::size_t kLogBufferMaxBytes = 2048U;

} // namespace

Status PersistentSettingsRepository::SetTheme(std::string_view themeName) noexcept
{
    return m_store.Set(SettingsScope::System, "ui.theme", themeName);
}

Expected<std::string_view> PersistentSettingsRepository::Theme() const noexcept
{
    return m_store.Get(SettingsScope::System, "ui.theme");
}

Status PersistentSettingsRepository::SetLanguage(std::string_view langCode) noexcept
{
    return m_store.Set(SettingsScope::System, "ui.language", langCode);
}

Expected<std::string_view> PersistentSettingsRepository::Language() const noexcept
{
    return m_store.Get(SettingsScope::System, "ui.language");
}

Status PersistentSettingsRepository::SetTimeZoneName(std::string_view tzName) noexcept
{
    return m_store.Set(SettingsScope::System, "time.timezone", tzName);
}

Expected<std::string_view> PersistentSettingsRepository::TimeZoneName() const noexcept
{
    return m_store.Get(SettingsScope::System, "time.timezone");
}

Status PersistentSettingsRepository::SetPinHashHex(std::string_view pinHashHex) noexcept
{
    return m_store.Set(SettingsScope::System, "security.pin_hash", pinHashHex);
}

Expected<std::string_view> PersistentSettingsRepository::PinHashHex() const noexcept
{
    return m_store.Get(SettingsScope::System, "security.pin_hash");
}

Status PersistentSettingsRepository::UpsertWifiProfile(const WifiProfileRecord& profile) noexcept
{
    if (profile.ssid.empty())
    {
        return StatusCode::InvalidArgument;
    }
    for (WifiProfileRecord& slot : m_wifiProfiles)
    {
        if (slot.occupied && slot.ssid.view() == profile.ssid.view())
        {
            slot = profile;
            slot.occupied = true;
            return Status::ok();
        }
    }
    for (WifiProfileRecord& slot : m_wifiProfiles)
    {
        if (!slot.occupied)
        {
            slot = profile;
            slot.occupied = true;
            return Status::ok();
        }
    }
    return StatusCode::QuotaExceeded;
}

Status PersistentSettingsRepository::RemoveWifiProfile(std::string_view ssid) noexcept
{
    for (WifiProfileRecord& slot : m_wifiProfiles)
    {
        if (slot.occupied && slot.ssid.view() == ssid)
        {
            slot = WifiProfileRecord{};
            return Status::ok();
        }
    }
    return StatusCode::NotFound;
}

const WifiProfileRecord*
PersistentSettingsRepository::FindWifiProfile(std::string_view ssid) const noexcept
{
    for (const WifiProfileRecord& slot : m_wifiProfiles)
    {
        if (slot.occupied && slot.ssid.view() == ssid)
        {
            return &slot;
        }
    }
    return nullptr;
}

std::size_t PersistentSettingsRepository::WifiProfileCount() const noexcept
{
    std::size_t count = 0U;
    for (const WifiProfileRecord& slot : m_wifiProfiles)
    {
        count += slot.occupied ? 1U : 0U;
    }
    return count;
}

Status PersistentSettingsRepository::UpsertContact(const ContactRecord& contact) noexcept
{
    if (contact.displayName.empty())
    {
        return StatusCode::InvalidArgument;
    }
    for (ContactRecord& slot : m_contacts)
    {
        if (slot.occupied && slot.displayName.view() == contact.displayName.view())
        {
            slot = contact;
            slot.occupied = true;
            return Status::ok();
        }
    }
    for (ContactRecord& slot : m_contacts)
    {
        if (!slot.occupied)
        {
            slot = contact;
            slot.occupied = true;
            return Status::ok();
        }
    }
    return StatusCode::QuotaExceeded;
}

const ContactRecord*
PersistentSettingsRepository::FindContact(std::string_view displayName) const noexcept
{
    for (const ContactRecord& slot : m_contacts)
    {
        if (slot.occupied && slot.displayName.view() == displayName)
        {
            return &slot;
        }
    }
    return nullptr;
}

std::size_t PersistentSettingsRepository::ContactCount() const noexcept
{
    std::size_t count = 0U;
    for (const ContactRecord& slot : m_contacts)
    {
        count += slot.occupied ? 1U : 0U;
    }
    return count;
}

Status PersistentSettingsRepository::AppendSystemLog(StoragePersistenceCoordinator& storage,
                                                     std::string_view line) noexcept
{
    std::array<std::uint8_t, kLogBufferMaxBytes> buf{};
    std::size_t existingLen = 0U;
    if (const auto rd = storage.ReadFlash(kSystemLogFlashRelPath, buf); rd.has_value())
    {
        existingLen = rd.value();
    }
    const std::size_t addLen = line.size() + 1U;
    if (addLen > kLogBufferMaxBytes)
    {
        return StatusCode::BufferTooSmall;
    }
    if (existingLen + addLen > kLogBufferMaxBytes)
    {
        const std::size_t drop = (existingLen + addLen) - kLogBufferMaxBytes;
        const std::size_t keep = existingLen - drop;
        std::memmove(buf.data(), buf.data() + drop, keep);
        existingLen = keep;
    }
    if (!line.empty())
    {
        std::memcpy(buf.data() + existingLen, line.data(), line.size());
        existingLen += line.size();
    }
    buf[existingLen++] = '\n';
    return storage.WriteFlashAtomic(kSystemLogFlashRelPath,
                                    std::span<const std::uint8_t>{buf.data(), existingLen});
}

Expected<std::size_t>
PersistentSettingsRepository::ReadSystemLog(StoragePersistenceCoordinator& storage,
                                            std::span<std::uint8_t> outBuffer) noexcept
{
    return storage.ReadFlash(kSystemLogFlashRelPath, outBuffer);
}

Status PersistentSettingsRepository::SaveNote(StoragePersistenceCoordinator& storage,
                                              std::string_view fileName,
                                              std::string_view utf8Body) noexcept
{
    StaticString<96U> rel{};
    if (fileName.empty() || !rel.assign("notes/") || !rel.append(fileName))
    {
        return StatusCode::InvalidArgument;
    }
    return storage.WriteSdAtomic(
        rel.view(), std::span<const std::uint8_t>{
                        reinterpret_cast<const std::uint8_t*>(utf8Body.data()), utf8Body.size()});
}

Expected<std::size_t>
PersistentSettingsRepository::LoadNote(StoragePersistenceCoordinator& storage,
                                       std::string_view fileName,
                                       std::span<std::uint8_t> outBuffer) noexcept
{
    StaticString<96U> rel{};
    if (fileName.empty() || !rel.assign("notes/") || !rel.append(fileName))
    {
        return foundation::unexpected(Status{StatusCode::InvalidArgument});
    }
    return storage.ReadSd(rel.view(), outBuffer);
}

Status PersistentSettingsRepository::SaveUserFile(StoragePersistenceCoordinator& storage,
                                                  std::string_view fileName,
                                                  std::span<const std::uint8_t> payload) noexcept
{
    StaticString<96U> rel{};
    if (fileName.empty() || !rel.assign("files/") || !rel.append(fileName))
    {
        return StatusCode::InvalidArgument;
    }
    return storage.WriteSdAtomic(rel.view(), payload);
}

Expected<std::size_t>
PersistentSettingsRepository::LoadUserFile(StoragePersistenceCoordinator& storage,
                                           std::string_view fileName,
                                           std::span<std::uint8_t> outBuffer) noexcept
{
    StaticString<96U> rel{};
    if (fileName.empty() || !rel.assign("files/") || !rel.append(fileName))
    {
        return foundation::unexpected(Status{StatusCode::InvalidArgument});
    }
    return storage.ReadSd(rel.view(), outBuffer);
}

} // namespace gbx::environment::settings_broker_service
