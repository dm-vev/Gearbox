/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   WifiProfileVault.hpp
 *
 * Wi-Fi 2.4 GHz scan cache and AES-256-GCM encrypted WPA2/WPA3 credential vault.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Networking/WifiProfile.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::network_manager
{

struct EncryptedWifiProfileRecord
{
    static constexpr std::size_t kMaxSsidBytes = 32U;
    static constexpr std::size_t kMaxPassphraseBytes = 64U;
    static constexpr std::size_t kNonceBytes = 12U;
    static constexpr std::size_t kTagBytes = 16U;

    std::uint32_t profileId{0U};
    foundation::StaticString<kMaxSsidBytes> ssid{};
    api::networking::WifiSecurityMode securityMode{api::networking::WifiSecurityMode::Wpa2Psk};
    std::uint8_t priority{100U};
    bool autoConnectOnBurst{true};
    std::uint8_t cipherLen{0U};
    std::array<std::uint8_t, kNonceBytes> nonce{};
    std::array<std::uint8_t, kMaxPassphraseBytes> cipherPassphrase{};
    std::array<std::uint8_t, kTagBytes> authTag{};
    bool active{false};
};

// Bounded 2.4 GHz Wi-Fi AP scan cache (RSSI-sorted, BSSID/SSID deduplicated) paired with
// AES-256-GCM encrypted WPA2/WPA3 profile storage persisted to /flash/wifi_profiles.gbx.
class WifiProfileVault
{
public:
    static constexpr std::size_t kMaxProfiles = 8U;
    static constexpr std::size_t kMaxScanEntries = 16U;
    static constexpr std::uint32_t kCheckpointMagic = 0x50464957U; // "WIFP"
    static constexpr std::uint32_t kCheckpointSchema = 1U;
    static constexpr std::size_t kMaxSerializedBytes = 16U + (kMaxProfiles * 140U);
    static constexpr std::size_t kMaxCheckpointBytes =
        foundation::CheckpointHeader::kEncodedBytes + kMaxSerializedBytes;
    static constexpr std::string_view kFlashPath = "/flash/wifi_profiles.gbx";

    WifiProfileVault() noexcept = default;

    [[nodiscard]] foundation::Expected<std::uint32_t>
    SaveEncryptedProfile(std::span<const std::uint8_t, 32U> flashMasterKey, std::string_view ssid,
                         api::networking::WifiSecurityMode securityMode,
                         std::string_view plaintextPassphrase,
                         std::span<const std::uint8_t, 12U> nonce, std::uint8_t priority = 100U,
                         bool autoConnectOnBurst = true) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    UnlockPassphrase(std::span<const std::uint8_t, 32U> flashMasterKey, std::string_view ssid,
                     std::span<char> outPlaintext) const noexcept;

    [[nodiscard]] foundation::Status RemoveProfile(std::string_view ssid) noexcept;
    [[nodiscard]] const EncryptedWifiProfileRecord*
    FindProfile(std::string_view ssid) const noexcept;
    [[nodiscard]] std::size_t ProfileCount() const noexcept { return m_profileCount; }

    void ClearScanResults() noexcept { m_scanCount = 0U; }
    [[nodiscard]] foundation::Status
    IngestScanEntry(const api::networking::WifiScanEntry& entry) noexcept;
    [[nodiscard]] std::span<const api::networking::WifiScanEntry> ScanResults() const noexcept
    {
        return std::span<const api::networking::WifiScanEntry>{m_scanResults.data(), m_scanCount};
    }

    // Selects highest-priority (tie-break strongest RSSI) visible AP with a saved burst profile.
    [[nodiscard]] const api::networking::WifiScanEntry* SelectBestConnectCandidate() const noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination,
                   std::span<std::uint8_t> scratch) const noexcept;

    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept;

private:
    void SortScanByRssi() noexcept;

    std::array<EncryptedWifiProfileRecord, kMaxProfiles> m_profiles{};
    std::size_t m_profileCount{0U};
    std::uint32_t m_nextProfileId{1U};
    std::array<api::networking::WifiScanEntry, kMaxScanEntries> m_scanResults{};
    std::size_t m_scanCount{0U};
};

} // namespace gbx::environment::network_manager
