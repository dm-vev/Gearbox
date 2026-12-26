/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   WifiProfileVault.cpp
 *
 * Wi-Fi 2.4 GHz scan cache and AES-256-GCM encrypted WPA2/WPA3 credential vault.
 */

#include "gbx/Environment/NetworkManager/WifiProfileVault.hpp"

#include <cstring>

#include "gbx/Api/Security/Aes256Cipher.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"

namespace gbx::environment::network_manager
{
namespace fnd = foundation;

fnd::Expected<std::uint32_t> WifiProfileVault::SaveEncryptedProfile(
    std::span<const std::uint8_t, 32U> flashMasterKey, std::string_view ssid,
    api::networking::WifiSecurityMode securityMode, std::string_view plaintextPassphrase,
    std::span<const std::uint8_t, 12U> nonce, std::uint8_t priority,
    bool autoConnectOnBurst) noexcept
{
    if (ssid.empty() || ssid.size() > EncryptedWifiProfileRecord::kMaxSsidBytes ||
        plaintextPassphrase.size() > EncryptedWifiProfileRecord::kMaxPassphraseBytes)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidArgument});
    }
    if (securityMode != api::networking::WifiSecurityMode::Open && plaintextPassphrase.size() < 8U)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidArgument});
    }

    EncryptedWifiProfileRecord* slot = nullptr;
    for (auto& rec : m_profiles)
    {
        if (rec.active && rec.ssid.view() == ssid)
        {
            slot = &rec;
            break;
        }
        if (!rec.active && slot == nullptr)
        {
            slot = &rec;
        }
    }
    if (slot == nullptr)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::QuotaExceeded});
    }

    EncryptedWifiProfileRecord staged{};
    staged.profileId = slot->active ? slot->profileId : m_nextProfileId++;
    if (!staged.ssid.assign(ssid))
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    staged.securityMode = securityMode;
    staged.priority = priority;
    staged.autoConnectOnBurst = autoConnectOnBurst;
    std::memcpy(staged.nonce.data(), nonce.data(), EncryptedWifiProfileRecord::kNonceBytes);

    if (!plaintextPassphrase.empty())
    {
        api::security::Aes256Cipher cipher{};
        if (const auto st = cipher.SetKey(flashMasterKey); !st.is_ok())
        {
            return fnd::unexpected(st);
        }
        const auto aad = std::span<const std::uint8_t>{
            reinterpret_cast<const std::uint8_t*>(ssid.data()), ssid.size()};
        const auto pt = std::span<const std::uint8_t>{
            reinterpret_cast<const std::uint8_t*>(plaintextPassphrase.data()),
            plaintextPassphrase.size()};
        if (const auto st = cipher.SealGcm(
                staged.nonce, aad, pt,
                std::span<std::uint8_t>{staged.cipherPassphrase.data(), plaintextPassphrase.size()},
                staged.authTag);
            !st.is_ok())
        {
            return fnd::unexpected(st);
        }
        staged.cipherLen = static_cast<std::uint8_t>(plaintextPassphrase.size());
    }
    staged.active = true;
    const bool wasActive = slot->active;
    *slot = staged;
    if (!wasActive)
    {
        ++m_profileCount;
    }
    return staged.profileId;
}

fnd::Expected<std::size_t>
WifiProfileVault::UnlockPassphrase(std::span<const std::uint8_t, 32U> flashMasterKey,
                                   std::string_view ssid,
                                   std::span<char> outPlaintext) const noexcept
{
    const auto* rec = FindProfile(ssid);
    if (rec == nullptr)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::NotFound});
    }
    if (rec->cipherLen == 0U)
    {
        return std::size_t{0U};
    }
    if (outPlaintext.size() < rec->cipherLen)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    api::security::Aes256Cipher cipher{};
    if (const auto st = cipher.SetKey(flashMasterKey); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    const auto aad = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(rec->ssid.view().data()), rec->ssid.size()};
    const auto ct = std::span<const std::uint8_t>{rec->cipherPassphrase.data(), rec->cipherLen};
    const auto outBytes = std::span<std::uint8_t>{
        reinterpret_cast<std::uint8_t*>(outPlaintext.data()), rec->cipherLen};
    if (const auto st = cipher.OpenGcm(rec->nonce, aad, ct, rec->authTag, outBytes); !st.is_ok())
    {
        api::security::secure_zero_bytes(outBytes);
        return fnd::unexpected(st);
    }
    return std::size_t{rec->cipherLen};
}

fnd::Status WifiProfileVault::RemoveProfile(std::string_view ssid) noexcept
{
    for (auto& rec : m_profiles)
    {
        if (rec.active && rec.ssid.view() == ssid)
        {
            api::security::secure_zero_bytes(rec.cipherPassphrase);
            rec = EncryptedWifiProfileRecord{};
            --m_profileCount;
            return fnd::StatusCode::Ok;
        }
    }
    return fnd::StatusCode::NotFound;
}

const EncryptedWifiProfileRecord*
WifiProfileVault::FindProfile(std::string_view ssid) const noexcept
{
    for (const auto& rec : m_profiles)
    {
        if (rec.active && rec.ssid.view() == ssid)
        {
            return &rec;
        }
    }
    return nullptr;
}

void WifiProfileVault::SortScanByRssi() noexcept
{
    for (std::size_t i = 1U; i < m_scanCount; ++i)
    {
        const auto cur = m_scanResults[i];
        std::size_t j = i;
        while (j > 0U && m_scanResults[j - 1U].rssi_dbm < cur.rssi_dbm)
        {
            m_scanResults[j] = m_scanResults[j - 1U];
            --j;
        }
        m_scanResults[j] = cur;
    }
}

fnd::Status WifiProfileVault::IngestScanEntry(const api::networking::WifiScanEntry& entry) noexcept
{
    if (entry.channel < 1U || entry.channel > 14U)
    {
        return fnd::StatusCode::InvalidArgument;
    }
    api::networking::WifiScanEntry copy = entry;
    copy.known_saved_profile = (!copy.ssid.empty() && FindProfile(copy.ssid.view()) != nullptr);

    for (std::size_t i = 0U; i < m_scanCount; ++i)
    {
        if (m_scanResults[i].bssid == copy.bssid ||
            (!copy.ssid.empty() && m_scanResults[i].ssid.view() == copy.ssid.view()))
        {
            if (copy.rssi_dbm > m_scanResults[i].rssi_dbm)
            {
                m_scanResults[i] = copy;
                SortScanByRssi();
            }
            return fnd::StatusCode::Ok;
        }
    }
    if (m_scanCount < kMaxScanEntries)
    {
        m_scanResults[m_scanCount++] = copy;
        SortScanByRssi();
        return fnd::StatusCode::Ok;
    }
    if (copy.rssi_dbm > m_scanResults[m_scanCount - 1U].rssi_dbm)
    {
        m_scanResults[m_scanCount - 1U] = copy;
        SortScanByRssi();
    }
    return fnd::StatusCode::Ok;
}

const api::networking::WifiScanEntry* WifiProfileVault::SelectBestConnectCandidate() const noexcept
{
    const api::networking::WifiScanEntry* best = nullptr;
    std::uint8_t bestPriority = 0U;
    for (std::size_t i = 0U; i < m_scanCount; ++i)
    {
        const auto& ap = m_scanResults[i];
        const auto* prof = FindProfile(ap.ssid.view());
        if (prof == nullptr || !prof->autoConnectOnBurst)
        {
            continue;
        }
        if (best == nullptr || prof->priority > bestPriority ||
            (prof->priority == bestPriority && ap.rssi_dbm > best->rssi_dbm))
        {
            best = &ap;
            bestPriority = prof->priority;
        }
    }
    return best;
}

fnd::Expected<std::size_t>
WifiProfileVault::SaveCheckpoint(std::span<std::uint8_t> destination,
                                 std::span<std::uint8_t> scratch) const noexcept
{
    fnd::BinaryWriter w{scratch};
    if (!w.WriteU32(m_nextProfileId).is_ok() ||
        !w.WriteU32(static_cast<std::uint32_t>(m_profileCount)).is_ok())
    {
        return fnd::unexpected(w.GetStatus());
    }
    for (const auto& rec : m_profiles)
    {
        if (!rec.active)
        {
            continue;
        }
        const bool ok =
            w.WriteU32(rec.profileId).is_ok() &&
            w.WriteLengthPrefixedString(rec.ssid.view()).is_ok() &&
            w.WriteU8(static_cast<std::uint8_t>(rec.securityMode)).is_ok() &&
            w.WriteU8(rec.priority).is_ok() &&
            w.WriteU8(rec.autoConnectOnBurst ? 1U : 0U).is_ok() &&
            w.WriteU8(rec.cipherLen).is_ok() && w.WriteBytes(rec.nonce).is_ok() &&
            w.WriteBytes(std::span<const std::uint8_t>{rec.cipherPassphrase.data(), rec.cipherLen})
                .is_ok() &&
            w.WriteBytes(rec.authTag).is_ok();
        if (!ok)
        {
            return fnd::unexpected(w.GetStatus());
        }
    }
    return fnd::CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchema, w.WrittenSpan(),
                                         destination);
}

fnd::Status
WifiProfileVault::RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept
{
    const auto payload =
        fnd::CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchema, envelopeBytes);
    if (!payload.has_value())
    {
        return payload.error();
    }
    fnd::BinaryReader r{*payload};
    const auto nextId = r.ReadU32();
    const auto count = r.ReadU32();
    if (!nextId.has_value() || !count.has_value() || *count > kMaxProfiles)
    {
        return fnd::StatusCode::CheckpointCorrupt;
    }
    std::array<EncryptedWifiProfileRecord, kMaxProfiles> staged{};
    for (std::uint32_t i = 0U; i < *count; ++i)
    {
        auto& rec = staged[i];
        const auto pid = r.ReadU32();
        const auto ssid = r.ReadLengthPrefixedString();
        const auto sec = r.ReadU8();
        const auto prio = r.ReadU8();
        const auto autoConn = r.ReadU8();
        const auto cLen = r.ReadU8();
        if (!pid || !ssid || !sec || !prio || !autoConn || !cLen ||
            *cLen > EncryptedWifiProfileRecord::kMaxPassphraseBytes || !rec.ssid.assign(*ssid))
        {
            return fnd::StatusCode::CheckpointCorrupt;
        }
        rec.profileId = *pid;
        rec.securityMode = static_cast<api::networking::WifiSecurityMode>(*sec);
        rec.priority = *prio;
        rec.autoConnectOnBurst = (*autoConn != 0U);
        rec.cipherLen = *cLen;
        if (!r.ReadBytes(rec.nonce).is_ok() ||
            (*cLen > 0U &&
             !r.ReadBytes(std::span<std::uint8_t>{rec.cipherPassphrase.data(), *cLen}).is_ok()) ||
            !r.ReadBytes(rec.authTag).is_ok())
        {
            return fnd::StatusCode::CheckpointCorrupt;
        }
        rec.active = true;
    }
    if (!r.IsAtEnd())
    {
        return fnd::StatusCode::CheckpointCorrupt;
    }
    m_profiles = staged;
    m_profileCount = *count;
    m_nextProfileId = *nextId;
    return fnd::StatusCode::Ok;
}

} // namespace gbx::environment::network_manager
