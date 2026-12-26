/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   ProfileSwitcherModel.cpp
 *
 * Implementation of the communication/power profile state machine, timed Silent
 * override transitions, policy bitmask projection, and checkpoint codec.
 */

#include "gbx/Applications/Profiles/ProfileSwitcherModel.hpp"

#include <array>
#include <limits>

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::apps::profiles
{

namespace
{

using gbx::foundation::AsciiText;
using gbx::foundation::BinaryReader;
using gbx::foundation::BinaryWriter;
using gbx::foundation::CheckpointEnvelope;
using gbx::foundation::Expected;
using gbx::foundation::Status;
using gbx::foundation::StatusCode;
using gbx::foundation::unexpected;

constexpr std::array<ProfilePolicy, ProfileSwitcherModel::kProfileCount> kPolicies = {{
    {ProfileId::Normal, "Normal", "Обычный", 65U, true, true, true, true, true, true, 15U},
    {ProfileId::Silent, "Silent", "Тихий", 50U, true, true, true, true, true, false, 30U},
    {ProfileId::Outdoor, "Outdoor", "Улица", 100U, true, true, true, true, true, true, 15U},
    {ProfileId::Eco, "Eco", "Эко", 25U, true, true, false, true, false, false, 0U},
    {ProfileId::Airplane, "Airplane", "В самолёте", 50U, false, false, false, false, false, false,
     0U},
}};

[[nodiscard]] bool IsValidProfileId(std::uint8_t raw) noexcept
{
    return raw <= static_cast<std::uint8_t>(ProfileId::Airplane);
}

} // namespace

const ProfilePolicy& ProfileSwitcherModel::PolicyFor(ProfileId id) noexcept
{
    const std::uint8_t idx = static_cast<std::uint8_t>(id);
    if (idx < kPolicies.size())
    {
        return kPolicies[idx];
    }
    return kPolicies[0U];
}

Expected<ProfileId> ProfileSwitcherModel::ParseProfileName(std::string_view name) noexcept
{
    const std::string_view trimmed = AsciiText::TrimWhitespace(name);
    for (const auto& policy : kPolicies)
    {
        if (AsciiText::EqualsIgnoreCase(policy.nameEn, trimmed) || policy.nameRu == trimmed)
        {
            return policy.id;
        }
    }
    return unexpected(Status{StatusCode::NotFound});
}

ProfileId ProfileSwitcherModel::ActiveProfile() const noexcept
{
    return m_activeProfile;
}

const ProfilePolicy& ProfileSwitcherModel::ActivePolicy() const noexcept
{
    return PolicyFor(m_activeProfile);
}

void ProfileSwitcherModel::SetProfile(ProfileId id) noexcept
{
    if (!IsValidProfileId(static_cast<std::uint8_t>(id)))
    {
        return;
    }
    m_activeProfile = id;
    m_fallbackProfile = id;
    m_timedOverrideActive = false;
    m_overrideExpiresAtMs = 0U;
}

Status ProfileSwitcherModel::ActivateTimedSilent(std::uint64_t nowMs,
                                                 std::uint64_t durationMs) noexcept
{
    if (durationMs == 0U)
    {
        return Status{StatusCode::InvalidArgument};
    }
    // Reject durations that would wrap uint64_t expiry timestamps.
    if (durationMs > (std::numeric_limits<std::uint64_t>::max() - nowMs))
    {
        return Status{StatusCode::OutOfRange};
    }
    // Re-entering timed Silent extends the deadline without overwriting the original fallback.
    if (!m_timedOverrideActive)
    {
        m_fallbackProfile = m_activeProfile;
    }
    m_activeProfile = ProfileId::Silent;
    m_timedOverrideActive = true;
    m_overrideExpiresAtMs = nowMs + durationMs;
    return Status::ok();
}

void ProfileSwitcherModel::CancelTimedOverride() noexcept
{
    if (!m_timedOverrideActive)
    {
        return;
    }
    m_activeProfile = m_fallbackProfile;
    m_timedOverrideActive = false;
    m_overrideExpiresAtMs = 0U;
}

bool ProfileSwitcherModel::Tick(std::uint64_t nowMs) noexcept
{
    if (!m_timedOverrideActive || nowMs < m_overrideExpiresAtMs)
    {
        return false;
    }
    m_activeProfile = m_fallbackProfile;
    m_timedOverrideActive = false;
    m_overrideExpiresAtMs = 0U;
    return true;
}

bool ProfileSwitcherModel::IsTimedOverrideActive() const noexcept
{
    return m_timedOverrideActive;
}

ProfileId ProfileSwitcherModel::FallbackProfile() const noexcept
{
    return m_fallbackProfile;
}

std::uint64_t ProfileSwitcherModel::OverrideExpiresAtMs() const noexcept
{
    return m_overrideExpiresAtMs;
}

std::uint64_t ProfileSwitcherModel::RemainingOverrideMs(std::uint64_t nowMs) const noexcept
{
    if (!m_timedOverrideActive || nowMs >= m_overrideExpiresAtMs)
    {
        return 0U;
    }
    return m_overrideExpiresAtMs - nowMs;
}

std::uint32_t ProfileSwitcherModel::PolicyFlags() const noexcept
{
    const ProfilePolicy& p = ActivePolicy();
    std::uint32_t flags = 0U;
    if (p.loraRxEnabled)
    {
        flags |= kFlagLoraRx;
    }
    if (p.loraTxEnabled)
    {
        flags |= kFlagLoraTx;
    }
    if (p.wifiAutoSyncEnabled)
    {
        flags |= kFlagWifiAutoSync;
    }
    if (p.wifiBurstAllowed)
    {
        flags |= kFlagWifiBurst;
    }
    if (p.vibrationEnabled)
    {
        flags |= kFlagVibration;
    }
    if (p.audioAlertsEnabled)
    {
        flags |= kFlagAudioAlerts;
    }
    if (p.backlightPercent >= 80U)
    {
        flags |= kFlagHighBacklight;
    }
    if (p.backlightPercent <= 30U)
    {
        flags |= kFlagEcoBacklight;
    }
    return flags;
}

Expected<std::size_t>
ProfileSwitcherModel::SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept
{
    std::array<std::uint8_t, kMaxPayloadBytes> payload{};
    BinaryWriter writer{payload};
    if (const Status st = writer.WriteU8(static_cast<std::uint8_t>(m_activeProfile)); !st.is_ok())
    {
        return unexpected(st);
    }
    if (const Status st = writer.WriteU8(static_cast<std::uint8_t>(m_fallbackProfile)); !st.is_ok())
    {
        return unexpected(st);
    }
    if (const Status st = writer.WriteU8(m_timedOverrideActive ? 1U : 0U); !st.is_ok())
    {
        return unexpected(st);
    }
    if (const Status st = writer.WriteU64(m_overrideExpiresAtMs); !st.is_ok())
    {
        return unexpected(st);
    }
    return CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchemaVersion,
                                    writer.WrittenSpan(), destination);
}

Status ProfileSwitcherModel::RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept
{
    const auto payload =
        CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchemaVersion, envelopeBytes);
    if (!payload.has_value())
    {
        return payload.error();
    }

    BinaryReader reader{payload.value()};
    const auto activeRaw = reader.ReadU8();
    const auto fallbackRaw = reader.ReadU8();
    const auto timedRaw = reader.ReadU8();
    const auto expiresRaw = reader.ReadU64();
    if (!activeRaw.has_value() || !fallbackRaw.has_value() || !timedRaw.has_value() ||
        !expiresRaw.has_value() || !reader.IsAtEnd())
    {
        return Status{StatusCode::CheckpointCorrupt};
    }
    if (!IsValidProfileId(activeRaw.value()) || !IsValidProfileId(fallbackRaw.value()) ||
        timedRaw.value() > 1U)
    {
        return Status{StatusCode::MalformedPayload};
    }
    // Timed override is only valid when Silent is active with a non-zero deadline.
    const bool timedActive = (timedRaw.value() == 1U);
    if (timedActive && (expiresRaw.value() == 0U ||
                        activeRaw.value() != static_cast<std::uint8_t>(ProfileId::Silent)))
    {
        return Status{StatusCode::MalformedPayload};
    }

    m_activeProfile = static_cast<ProfileId>(activeRaw.value());
    m_fallbackProfile = static_cast<ProfileId>(fallbackRaw.value());
    m_timedOverrideActive = timedActive;
    m_overrideExpiresAtMs = timedActive ? expiresRaw.value() : 0U;
    return Status::ok();
}

} // namespace gbx::apps::profiles
