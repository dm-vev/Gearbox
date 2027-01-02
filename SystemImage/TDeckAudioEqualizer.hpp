/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckAudioEqualizer.hpp
 *
 * Fixed-point peaking filters for interleaved mono and stereo PCM.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

namespace gbx::system_image::detail
{
[[nodiscard]] inline std::uint16_t IntegerSqrtU64(std::uint64_t val) noexcept
{
    if (val == 0ULL)
    {
        return 0U;
    }
    std::uint64_t x = val;
    std::uint64_t y = (x + 1ULL) >> 1U;
    while (y < x)
    {
        x = y;
        y = (x + val / x) >> 1U;
    }
    return static_cast<std::uint16_t>(std::min<std::uint64_t>(x, 65535ULL));
}

inline std::uint16_t ComputeRms(std::span<const std::int16_t> samples) noexcept
{
    if (samples.empty())
    {
        return 0U;
    }
    std::uint64_t sumSq = 0ULL;
    for (const std::int16_t s : samples)
    {
        const std::int64_t v = s;
        sumSq += static_cast<std::uint64_t>(v * v);
    }
    return IntegerSqrtU64(sumSq / static_cast<std::uint64_t>(samples.size()));
}

class AudioEqualizer
{
    // Q26 coefficients and Q10 history keep low-frequency poles distinct.
    static constexpr std::int64_t kOne = 1LL << 26;
    static constexpr std::int64_t kScale = 1024;
    struct History
    {
        std::int32_t x1{}, x2{}, d1{}, d2{};
    };
    struct Band
    {
        std::int32_t delta{}, feedback{}, decay{};
        std::array<History, 2U> channel{};
    };

    // Bhaskara's rational sine approximation on [0, pi].
    static std::int64_t SinPi(std::uint32_t n, std::uint32_t den) noexcept
    {
        const std::int64_t product = static_cast<std::int64_t>(n) * (den - n);
        return product * kOne / ((5LL * den * den - 4 * product) / 16);
    }

    static Band Coefficients(std::uint32_t hz, std::uint32_t rate, std::int8_t db) noexcept
    {
        if (!db || 2U * hz >= rate || rate > 384000U)
        {
            return {};
        }
        // RBJ peaking EQ, Q=1. The lookup holds 10^(dB/40) in Q16.
        constexpr std::array<std::int32_t, 25U> gains{
            32846, 34792, 36854,  39037,  41350,  43801,  46396, 49145, 52057,
            55142, 58409, 61870,  65536,  69419,  73533,  77890, 82505, 87394,
            92572, 98057, 103868, 110022, 116541, 123447, 130762};
        const auto a = gains[static_cast<std::size_t>(std::clamp<int>(db, -12, 12) + 12)];
        const auto alpha = SinPi(2U * hz, rate) / 2;
        const auto half = SinPi(hz, rate);
        const auto cosine = kOne - 2 * half * half / kOne;
        const auto attenuation = alpha * 65536 / a;
        const auto norm = kOne + attenuation;
        const auto scale = [norm](std::int64_t value) noexcept
        { return static_cast<std::int32_t>(value * kOne / norm); };
        return {scale(alpha * a / 65536 - attenuation),
                scale(2 * cosine),
                scale(attenuation - kOne),
                {}};
    }

public:
    void Reset(std::uint32_t rate, const std::array<std::int8_t, 5U>& db) noexcept
    {
        constexpr std::array<std::uint32_t, 5U> hz{60U, 230U, 910U, 3600U, 14000U};
        for (std::size_t i = 0U; i < hz.size(); ++i)
        {
            m_bands[i] = Coefficients(hz[i], rate, db[i]);
        }
    }

    void Apply(std::span<std::int16_t> pcm, std::size_t channels) noexcept
    {
        if (channels == 0U || channels > 2U)
        {
            return;
        }
        for (auto& band : m_bands)
        {
            if (!band.delta)
            {
                continue;
            }
            std::size_t ch = 0U;
            for (auto& sample : pcm)
            {
                auto& h = band.channel[ch];
                const auto x = static_cast<std::int32_t>(sample * kScale);
                // Filter only the difference between the dry and equalized signal.
                const auto acc = static_cast<std::int64_t>(band.delta) * (x - h.x2) +
                                 static_cast<std::int64_t>(band.feedback) * h.d1 +
                                 static_cast<std::int64_t>(band.decay) * h.d2;
                h = {x, h.x1,
                     static_cast<std::int32_t>(
                         std::clamp<std::int64_t>(acc / kOne, -(1LL << 29), 1LL << 29)),
                     h.d1};
                sample = static_cast<std::int16_t>(
                    std::clamp<std::int64_t>((x + h.d1) / kScale, -32768, 32767));
                ch = (ch + 1U == channels) ? 0U : 1U;
            }
        }
    }

private:
    std::array<Band, 5U> m_bands{};
};
} // namespace gbx::system_image::detail
