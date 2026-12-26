/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   AudioMixerEngine.hpp
 *
 * Bounded 4-stream PCM mixer interface with saturating s16 output, exact
 * integer dB-to-permille conversion, master mute, and alert ducking.
 * Zero-heap fixed-array state; safe for deterministic World1 execution.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::audio_mixer_service
{

/// Logical routing category used to apply per-role ducking policy.
enum class StreamRole : std::uint8_t
{
    Media = 0U,
    Voice = 1U,
    UiEffect = 2U,
    Alert = 3U,
};

/// Per-slot mixer configuration and activity flags.
struct MixerStreamState
{
    StreamRole role{StreamRole::Media}; ///< Policy role for automatic alert ducking.
    std::uint16_t gainPermille{1000U};  ///< Linear stream gain in permille (1000 = unity).
    bool muted{false};                  ///< Per-stream mute flag.
    bool active{false};                 ///< True when the stream contributes audio.
};

/// 4-stream bounded PCM mixer with saturating s16 output, exact integer
/// dB-to-permille gain conversion, master mute, and automatic alert ducking.
class AudioMixerEngine
{
public:
    static constexpr std::size_t kStreamCount = 4U;
    static constexpr std::uint16_t kUnityGainPermille = 1000U;
    static constexpr std::uint16_t kMaxGainPermille = 2000U;
    static constexpr std::uint16_t kDefaultAlertDuckPermille = 300U;
    static constexpr std::int32_t kMinDb = -60;
    static constexpr std::int32_t kMaxDb = 6;

    /// Clamps a 32-bit accumulated PCM sample into signed 16-bit range.
    [[nodiscard]] static constexpr std::int16_t SaturateS16(std::int32_t sample) noexcept
    {
        if (sample > 32767)
        {
            return 32767;
        }
        if (sample < -32768)
        {
            return -32768;
        }
        return static_cast<std::int16_t>(sample);
    }

    /// Converts an integer dB gain value in [kMinDb, kMaxDb] to linear permille.
    [[nodiscard]] static constexpr std::uint16_t DbToPermille(std::int32_t db) noexcept
    {
        if (db <= kMinDb)
        {
            return 0U;
        }
        if (db >= kMaxDb)
        {
            return 1995U;
        }
        if (db > 0)
        {
            return kPosDbPermille[static_cast<std::size_t>(db - 1)];
        }
        const std::int32_t mag = -db;
        const std::int32_t decades = mag / 20;
        const std::size_t rem = static_cast<std::size_t>(mag % 20);
        std::uint32_t val = kNegDbPermille[rem];
        for (std::int32_t i = 0; i < decades; ++i)
        {
            val = (val + 5U) / 10U;
        }
        return static_cast<std::uint16_t>(val);
    }

    [[nodiscard]] foundation::Status ConfigureStream(std::size_t index, StreamRole role,
                                                     std::uint16_t gainPermille) noexcept;
    [[nodiscard]] foundation::Status SetStreamGainPermille(std::size_t index,
                                                           std::uint16_t gainPermille) noexcept;
    [[nodiscard]] foundation::Status SetStreamGainDb(std::size_t index, std::int32_t db) noexcept;
    [[nodiscard]] foundation::Status SetStreamMuted(std::size_t index, bool muted) noexcept;
    [[nodiscard]] foundation::Status SetStreamActive(std::size_t index, bool active) noexcept;

    [[nodiscard]] foundation::Status SetMasterGainPermille(std::uint16_t gainPermille) noexcept;
    [[nodiscard]] foundation::Status SetMasterGainDb(std::int32_t db) noexcept;
    void SetMasterMuted(bool muted) noexcept { m_masterMuted = muted; }

    [[nodiscard]] foundation::Status SetAlertDuckPermille(std::uint16_t duckPermille) noexcept;
    void SetAlertDuckingActive(bool active) noexcept { m_manualDucking = active; }

    [[nodiscard]] bool IsDuckingActive() const noexcept;
    [[nodiscard]] bool IsMasterMuted() const noexcept { return m_masterMuted; }
    [[nodiscard]] std::uint16_t MasterGainPermille() const noexcept { return m_masterGainPermille; }
    [[nodiscard]] std::uint16_t AlertDuckPermille() const noexcept { return m_alertDuckPermille; }
    [[nodiscard]] std::uint16_t EffectiveStreamGainPermille(std::size_t index) const noexcept;

    /// Mixes up to kStreamCount active inputs into output with s16 saturation.
    [[nodiscard]] foundation::Expected<std::size_t>
    MixFrames(const std::array<std::span<const std::int16_t>, kStreamCount>& inputs,
              std::span<std::int16_t> output) noexcept;

    [[nodiscard]] std::uint64_t MixedSampleCount() const noexcept { return m_mixedSampleCount; }
    [[nodiscard]] std::uint64_t ClippedSampleCount() const noexcept { return m_clippedSampleCount; }
    /// Resets mixed-sample and clipped-sample telemetry counters to zero.
    void ResetCounters() noexcept;

private:
    static constexpr std::array<std::uint16_t, 6U> kPosDbPermille = {
        1122U, 1259U, 1413U, 1585U, 1778U, 1995U,
    };
    static constexpr std::array<std::uint16_t, 20U> kNegDbPermille = {
        1000U, 891U, 794U, 708U, 631U, 562U, 501U, 447U, 398U, 355U,
        316U,  282U, 251U, 224U, 200U, 178U, 158U, 141U, 126U, 112U,
    };

    [[nodiscard]] static constexpr bool IsValidRole(StreamRole role) noexcept
    {
        switch (role)
        {
        case StreamRole::Media:
        case StreamRole::Voice:
        case StreamRole::UiEffect:
        case StreamRole::Alert:
            return true;
        }
        return false;
    }

    std::array<MixerStreamState, kStreamCount> m_streams{};
    std::uint16_t m_masterGainPermille{kUnityGainPermille};
    std::uint16_t m_alertDuckPermille{kDefaultAlertDuckPermille};
    bool m_masterMuted{false};
    bool m_manualDucking{false};
    std::uint64_t m_mixedSampleCount{0ULL};
    std::uint64_t m_clippedSampleCount{0ULL};
};

} // namespace gbx::environment::audio_mixer_service
