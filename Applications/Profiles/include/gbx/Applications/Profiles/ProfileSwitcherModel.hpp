/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   ProfileSwitcherModel.hpp
 *
 * Communication/power profile state machine with timed Silent override and
 * versioned checkpoint serialization. Zero dynamic allocation; all policy
 * tables reside in read-only storage.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::profiles
{

/// Built-in device communication and alert profiles.
enum class ProfileId : std::uint8_t
{
    Normal = 0U,   ///< Balanced defaults for daily use.
    Silent = 1U,   ///< Vibration on, audio alerts muted, extended sync interval.
    Outdoor = 2U,  ///< Maximum backlight with full alerts and radios.
    Eco = 3U,      ///< Dim backlight, auto-sync disabled, alerts muted.
    Airplane = 4U, ///< All LoRa and Wi-Fi radios disabled.
};

/// Static policy parameters associated with a `ProfileId`.
struct ProfilePolicy
{
    ProfileId id{ProfileId::Normal};        ///< Identifier this policy describes.
    std::string_view nameEn{};              ///< English display name / parse token.
    std::string_view nameRu{};              ///< Russian display name / parse token.
    std::uint8_t backlightPercent{65U};     ///< Target display backlight percentage (0..100).
    bool loraRxEnabled{true};               ///< Whether LoRa RX stays active.
    bool loraTxEnabled{true};               ///< Whether LoRa TX is permitted.
    bool wifiAutoSyncEnabled{true};         ///< Whether periodic Wi-Fi sync runs.
    bool wifiBurstAllowed{true};            ///< Whether on-demand Wi-Fi bursts are allowed.
    bool vibrationEnabled{true};            ///< Whether haptic alerts fire.
    bool audioAlertsEnabled{true};          ///< Whether audible alerts fire.
    std::uint16_t syncIntervalMinutes{15U}; ///< Auto-sync period (0 disables periodic sync).
};

/// Stateful manager for the active profile, timed Silent overrides, and checkpoints.
class ProfileSwitcherModel
{
public:
    static constexpr std::size_t kProfileCount = 5U;
    static constexpr std::size_t kMaxPayloadBytes = 64U;
    static constexpr std::uint32_t kCheckpointMagic = 0x50524F46U; // "PROF"
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;

    /// Bit flags returned by `PolicyFlags()`.
    static constexpr std::uint32_t kFlagLoraRx = 1U << 0U;
    static constexpr std::uint32_t kFlagLoraTx = 1U << 1U;
    static constexpr std::uint32_t kFlagWifiAutoSync = 1U << 2U;
    static constexpr std::uint32_t kFlagWifiBurst = 1U << 3U;
    static constexpr std::uint32_t kFlagVibration = 1U << 4U;
    static constexpr std::uint32_t kFlagAudioAlerts = 1U << 5U;
    static constexpr std::uint32_t kFlagHighBacklight = 1U << 6U;
    static constexpr std::uint32_t kFlagEcoBacklight = 1U << 7U;

    ProfileSwitcherModel() noexcept = default;

    /// Returns the immutable policy record for `id` (falls back to Normal if out of range).
    [[nodiscard]] static const ProfilePolicy& PolicyFor(ProfileId id) noexcept;
    /// Parses a trimmed English (case-insensitive) or Russian profile name.
    [[nodiscard]] static gbx::foundation::Expected<ProfileId>
    ParseProfileName(std::string_view name) noexcept;

    [[nodiscard]] ProfileId ActiveProfile() const noexcept;
    [[nodiscard]] const ProfilePolicy& ActivePolicy() const noexcept;
    /// Switches immediately to `id` and cancels any active timed Silent override.
    void SetProfile(ProfileId id) noexcept;

    /// Temporarily forces Silent for `durationMs`, preserving the prior profile as fallback.
    [[nodiscard]] gbx::foundation::Status ActivateTimedSilent(std::uint64_t nowMs,
                                                              std::uint64_t durationMs) noexcept;
    /// Restores the fallback profile if a timed Silent override is currently active.
    void CancelTimedOverride() noexcept;
    /// Advances the override timer; returns true when Silent expired and fallback was restored.
    [[nodiscard]] bool Tick(std::uint64_t nowMs) noexcept;

    [[nodiscard]] bool IsTimedOverrideActive() const noexcept;
    [[nodiscard]] ProfileId FallbackProfile() const noexcept;
    [[nodiscard]] std::uint64_t OverrideExpiresAtMs() const noexcept;
    [[nodiscard]] std::uint64_t RemainingOverrideMs(std::uint64_t nowMs) const noexcept;
    /// Packs the active profile's boolean capabilities into a `kFlag*` bitmask.
    [[nodiscard]] std::uint32_t PolicyFlags() const noexcept;

    /// Serializes model state into a sealed `CheckpointEnvelope`.
    [[nodiscard]] gbx::foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
    /// Verifies and restores state from a sealed `CheckpointEnvelope`.
    [[nodiscard]] gbx::foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept;

private:
    ProfileId m_activeProfile{ProfileId::Normal};
    ProfileId m_fallbackProfile{ProfileId::Normal};
    bool m_timedOverrideActive{false};
    std::uint64_t m_overrideExpiresAtMs{0U};
};

} // namespace gbx::apps::profiles
