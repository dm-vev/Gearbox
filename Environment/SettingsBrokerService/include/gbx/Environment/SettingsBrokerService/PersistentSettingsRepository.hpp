/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment (World1 System Services)
 * Module: GbxEnvironment (SettingsBrokerService)
 * File:   PersistentSettingsRepository.hpp
 *
 * Crash-safe repository persisting system preferences (theme, language,
 * timezone, PIN hashes), Wi-Fi profiles, and system logs to `/flash` alongside
 * user notes, contacts, and files on `/sd`.
 *
 * Invariants:
 *   - Every binary container is sealed with IEEE CRC32 `CheckpointEnvelope` and
 *     committed via atomic write-temp + rename.
 *   - Corrupted envelopes are rejected without mutating live in-memory state.
 *   - `/flash` persistence works cleanly even when microSD is absent.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Environment/SettingsBrokerService/SettingsStore.hpp"
#include "gbx/Environment/StorageMountService/StoragePersistenceCoordinator.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::settings_broker_service
{

enum class WifiSecurityMode : std::uint8_t
{
    Open = 0U,
    Wpa2Psk = 1U,
    Wpa3Sae = 2U,
};

struct WifiProfileRecord
{
    bool occupied{false};
    WifiSecurityMode security{WifiSecurityMode::Wpa2Psk};
    std::uint8_t priority{10U};
    bool autoConnect{true};
    foundation::StaticString<32U> ssid{};
    foundation::StaticString<64U> secret{};
};

struct ContactRecord
{
    bool occupied{false};
    foundation::StaticString<32U> displayName{};
    foundation::StaticString<32U> handleOrPhone{};
    foundation::StaticString<48U> note{};
};

/// @brief Persistent repository bridging `SettingsStore`, Wi-Fi profiles, logs, and SD user data.
class PersistentSettingsRepository
{
public:
    static constexpr std::size_t kMaxWifiProfiles = 6U;
    static constexpr std::size_t kMaxContacts = 12U;
    static constexpr std::uint32_t kWifiCheckpointMagic = 0x57494649U;
    static constexpr std::uint32_t kContactsCheckpointMagic = 0x434F4E54U;
    static constexpr std::uint32_t kSchemaVersion = 1U;

    static constexpr std::string_view kSettingsFlashRelPath = "config/settings.gbx";
    static constexpr std::string_view kWifiFlashRelPath = "config/wifi.gbx";
    static constexpr std::string_view kSystemLogFlashRelPath = "logs/sys.log";
    static constexpr std::string_view kContactsSdRelPath = "pim/contacts.gbx";

    PersistentSettingsRepository() noexcept = default;

    [[nodiscard]] SettingsStore& Store() noexcept { return m_store; }
    [[nodiscard]] const SettingsStore& Store() const noexcept { return m_store; }

    // Typed system preference accessors persisted in `/flash/config/settings.gbx`.
    [[nodiscard]] foundation::Status SetTheme(std::string_view themeName) noexcept;
    [[nodiscard]] foundation::Expected<std::string_view> Theme() const noexcept;
    [[nodiscard]] foundation::Status SetLanguage(std::string_view langCode) noexcept;
    [[nodiscard]] foundation::Expected<std::string_view> Language() const noexcept;
    [[nodiscard]] foundation::Status SetTimeZoneName(std::string_view tzName) noexcept;
    [[nodiscard]] foundation::Expected<std::string_view> TimeZoneName() const noexcept;
    [[nodiscard]] foundation::Status SetPinHashHex(std::string_view pinHashHex) noexcept;
    [[nodiscard]] foundation::Expected<std::string_view> PinHashHex() const noexcept;

    // Wi-Fi profile management persisted in `/flash/config/wifi.gbx`.
    [[nodiscard]] foundation::Status UpsertWifiProfile(const WifiProfileRecord& profile) noexcept;
    [[nodiscard]] foundation::Status RemoveWifiProfile(std::string_view ssid) noexcept;
    [[nodiscard]] const WifiProfileRecord* FindWifiProfile(std::string_view ssid) const noexcept;
    [[nodiscard]] std::size_t WifiProfileCount() const noexcept;

    // Contact management persisted in `/sd/pim/contacts.gbx`.
    [[nodiscard]] foundation::Status UpsertContact(const ContactRecord& contact) noexcept;
    [[nodiscard]] const ContactRecord* FindContact(std::string_view displayName) const noexcept;
    [[nodiscard]] std::size_t ContactCount() const noexcept;

    // Flash persistence operations (always available without SD card).
    [[nodiscard]] foundation::Status
    SaveSettings(storage_mount_service::StoragePersistenceCoordinator& storage) noexcept;
    [[nodiscard]] foundation::Status
    SaveFlashState(storage_mount_service::StoragePersistenceCoordinator& storage) noexcept;
    [[nodiscard]] foundation::Status
    LoadFlashState(storage_mount_service::StoragePersistenceCoordinator& storage) noexcept;

    [[nodiscard]] foundation::Status
    AppendSystemLog(storage_mount_service::StoragePersistenceCoordinator& storage,
                    std::string_view line) noexcept;
    [[nodiscard]] foundation::Expected<std::size_t>
    ReadSystemLog(storage_mount_service::StoragePersistenceCoordinator& storage,
                  std::span<std::uint8_t> outBuffer) noexcept;

    // MicroSD user data operations (notes, contacts, user files).
    [[nodiscard]] foundation::Status
    SaveContactsToSd(storage_mount_service::StoragePersistenceCoordinator& storage) noexcept;
    [[nodiscard]] foundation::Status
    LoadContactsFromSd(storage_mount_service::StoragePersistenceCoordinator& storage) noexcept;

    [[nodiscard]] foundation::Status
    SaveNote(storage_mount_service::StoragePersistenceCoordinator& storage,
             std::string_view fileName, std::string_view utf8Body) noexcept;
    [[nodiscard]] foundation::Expected<std::size_t>
    LoadNote(storage_mount_service::StoragePersistenceCoordinator& storage,
             std::string_view fileName, std::span<std::uint8_t> outBuffer) noexcept;

    [[nodiscard]] foundation::Status
    SaveUserFile(storage_mount_service::StoragePersistenceCoordinator& storage,
                 std::string_view fileName, std::span<const std::uint8_t> payload) noexcept;
    [[nodiscard]] foundation::Expected<std::size_t>
    LoadUserFile(storage_mount_service::StoragePersistenceCoordinator& storage,
                 std::string_view fileName, std::span<std::uint8_t> outBuffer) noexcept;

private:
    [[nodiscard]] foundation::Status
    SaveWifi(storage_mount_service::StoragePersistenceCoordinator& storage) noexcept;
    [[nodiscard]] foundation::Expected<std::size_t>
    EncodeWifiEnvelope(std::span<std::uint8_t> dst, std::span<std::uint8_t> scratch) const noexcept;
    [[nodiscard]] foundation::Status
    DecodeWifiEnvelope(std::span<const std::uint8_t> envelope) noexcept;
    [[nodiscard]] foundation::Expected<std::size_t>
    EncodeContactsEnvelope(std::span<std::uint8_t> dst,
                           std::span<std::uint8_t> scratch) const noexcept;
    [[nodiscard]] foundation::Status
    DecodeContactsEnvelope(std::span<const std::uint8_t> envelope) noexcept;

    // One workspace per repository. Settings and Wi-Fi checkpoints are processed serially.
    std::array<std::uint8_t, SettingsStore::kMaxCheckpointBytes> m_envelope{};
    std::array<std::uint8_t, SettingsStore::kMaxSerializedPayloadBytes> m_scratch{};
    SettingsStore m_store{};
    std::array<WifiProfileRecord, kMaxWifiProfiles> m_wifiProfiles{};
    std::array<ContactRecord, kMaxContacts> m_contacts{};
};

} // namespace gbx::environment::settings_broker_service
