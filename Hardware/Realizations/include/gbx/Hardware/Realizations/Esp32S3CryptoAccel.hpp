/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3CryptoAccel.hpp
 *
 * ESP32-S3 hardware cryptographic accelerator backend (TRNG, SHA-256, AES-256)
 * with a deterministic host software fallback implementing identical FIPS-180-4
 * and FIPS-197 semantics. Zero dynamic allocation; caller-serialized access.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::hardware::realizations
{

// Verified ESP32-S3 PeriBUS2 hardware cryptographic register map (TRM v1.x).
struct Esp32S3CryptoRegs
{
    static constexpr std::uint32_t kWdevRndReg = 0x600350B0U;

    static constexpr std::uint32_t kAesBase = 0x6003A000U;
    static constexpr std::uint32_t kAesKeyBase = kAesBase + 0x00U;
    static constexpr std::uint32_t kAesTextInBase = kAesBase + 0x20U;
    static constexpr std::uint32_t kAesTextOutBase = kAesBase + 0x30U;
    static constexpr std::uint32_t kAesModeReg = kAesBase + 0x40U;
    static constexpr std::uint32_t kAesTriggerReg = kAesBase + 0x48U;
    static constexpr std::uint32_t kAesStateReg = kAesBase + 0x4CU;
    static constexpr std::uint32_t kAesDmaEnableReg = kAesBase + 0x90U;
    static constexpr std::uint32_t kAesMode256Encrypt = 2U;

    static constexpr std::uint32_t kShaBase = 0x6003B000U;
    static constexpr std::uint32_t kShaModeReg = kShaBase + 0x00U;
    static constexpr std::uint32_t kShaDmaBlockNumReg = kShaBase + 0x0CU;
    static constexpr std::uint32_t kShaStartReg = kShaBase + 0x10U;
    static constexpr std::uint32_t kShaContinueReg = kShaBase + 0x14U;
    static constexpr std::uint32_t kShaBusyReg = kShaBase + 0x18U;
    static constexpr std::uint32_t kShaHMemBase = kShaBase + 0x40U;
    static constexpr std::uint32_t kShaMMemBase = kShaBase + 0x80U;
    static constexpr std::uint32_t kShaModeSha256 = 2U;

    static constexpr std::uint32_t kSystemPeripClkEn1Reg = 0x600C001CU;
    static constexpr std::uint32_t kSystemPeripRstEn1Reg = 0x600C0024U;
    static constexpr std::uint32_t kAesClkRstBit = 1U << 1U;
    static constexpr std::uint32_t kShaClkRstBit = 1U << 2U;

    static constexpr std::uint32_t kDefaultPollLimit = 100'000U;
    static constexpr std::uint32_t kTrngWarmupReads = 4U;
    static constexpr std::uint32_t kMaxIdenticalTrngReads = 8U;
};

struct Sha256BlockState
{
    std::array<std::uint32_t, 8> words{
        0x6A09E667U, 0xBB67AE85U, 0x3C6EF372U, 0xA54FF53AU,
        0x510E527FU, 0x9B05688CU, 0x1F83D9ABU, 0x5BE0CD19U,
    };
    bool started{false};
};

// Layer 1 concrete cryptographic accelerator backend for ESP32-S3 with a
// deterministic host fallback providing identical FIPS-180-4 / FIPS-197 semantics.
class Esp32S3CryptoAccel
{
public:
    static constexpr std::size_t kAes256KeyBytes = 32U;
    static constexpr std::size_t kAesBlockBytes = 16U;
    static constexpr std::size_t kSha256BlockBytes = 64U;
    static constexpr std::size_t kSha256DigestBytes = 32U;
    static constexpr std::uint32_t kDefaultHostSeed = 0x9E3779B9U;

    explicit Esp32S3CryptoAccel(
        std::uint32_t pollLimit = Esp32S3CryptoRegs::kDefaultPollLimit) noexcept;

    [[nodiscard]] bool IsHardwareBacked() const noexcept
    {
#if defined(GEARBOX_TARGET_ESP32S3)
        return true;
#else
        return false;
#endif
    }
    [[nodiscard]] foundation::Status Initialize() noexcept;

    [[nodiscard]] foundation::Expected<std::uint32_t> ReadTrngWord() noexcept;
    [[nodiscard]] foundation::Status FillRandomBytes(std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] foundation::Status
    Sha256Block(Sha256BlockState& state,
                std::span<const std::uint8_t, kSha256BlockBytes> block) noexcept;

    [[nodiscard]] foundation::Status
    Sha256Digest(std::span<const std::uint8_t> message,
                 std::span<std::uint8_t, kSha256DigestBytes> outDigest) noexcept;

    [[nodiscard]] foundation::Status
    Aes256EncryptBlock(std::span<const std::uint8_t, kAes256KeyBytes> key,
                       std::span<const std::uint8_t, kAesBlockBytes> plaintext,
                       std::span<std::uint8_t, kAesBlockBytes> outCiphertext) noexcept;

    void SetHostEntropySeed(std::uint32_t seed) noexcept
    {
        m_prngState = (seed == 0U) ? kDefaultHostSeed : seed;
    }

private:
    [[maybe_unused]] std::uint32_t m_pollLimit{Esp32S3CryptoRegs::kDefaultPollLimit};
    std::uint32_t m_prngState{kDefaultHostSeed};
    std::uint32_t m_lastTrngWord{0U};
    std::uint32_t m_identicalStreak{0U};
    bool m_initialized{false};
};

namespace detail
{

inline constexpr std::array<std::uint8_t, 8> kAesRcon{0x00, 0x01, 0x02, 0x04,
                                                      0x08, 0x10, 0x20, 0x40};

inline constexpr std::array<std::uint8_t, 256> kAesSbox{
    0x63, 0x7C, 0x77, 0x7B, 0xF2, 0x6B, 0x6F, 0xC5, 0x30, 0x01, 0x67, 0x2B, 0xFE, 0xD7, 0xAB, 0x76,
    0xCA, 0x82, 0xC9, 0x7D, 0xFA, 0x59, 0x47, 0xF0, 0xAD, 0xD4, 0xA2, 0xAF, 0x9C, 0xA4, 0x72, 0xC0,
    0xB7, 0xFD, 0x93, 0x26, 0x36, 0x3F, 0xF7, 0xCC, 0x34, 0xA5, 0xE5, 0xF1, 0x71, 0xD8, 0x31, 0x15,
    0x04, 0xC7, 0x23, 0xC3, 0x18, 0x96, 0x05, 0x9A, 0x07, 0x12, 0x80, 0xE2, 0xEB, 0x27, 0xB2, 0x75,
    0x09, 0x83, 0x2C, 0x1A, 0x1B, 0x6E, 0x5A, 0xA0, 0x52, 0x3B, 0xD6, 0xB3, 0x29, 0xE3, 0x2F, 0x84,
    0x53, 0xD1, 0x00, 0xED, 0x20, 0xFC, 0xB1, 0x5B, 0x6A, 0xCB, 0xBE, 0x39, 0x4A, 0x4C, 0x58, 0xCF,
    0xD0, 0xEF, 0xAA, 0xFB, 0x43, 0x4D, 0x33, 0x85, 0x45, 0xF9, 0x02, 0x7F, 0x50, 0x3C, 0x9F, 0xA8,
    0x51, 0xA3, 0x40, 0x8F, 0x92, 0x9D, 0x38, 0xF5, 0xBC, 0xB6, 0xDA, 0x21, 0x10, 0xFF, 0xF3, 0xD2,
    0xCD, 0x0C, 0x13, 0xEC, 0x5F, 0x97, 0x44, 0x17, 0xC4, 0xA7, 0x7E, 0x3D, 0x64, 0x5D, 0x19, 0x73,
    0x60, 0x81, 0x4F, 0xDC, 0x22, 0x2A, 0x90, 0x88, 0x46, 0xEE, 0xB8, 0x14, 0xDE, 0x5E, 0x0B, 0xDB,
    0xE0, 0x32, 0x3A, 0x0A, 0x49, 0x06, 0x24, 0x5C, 0xC2, 0xD3, 0xAC, 0x62, 0x91, 0x95, 0xE4, 0x79,
    0xE7, 0xC8, 0x37, 0x6D, 0x8D, 0xD5, 0x4E, 0xA9, 0x6C, 0x56, 0xF4, 0xEA, 0x65, 0x7A, 0xAE, 0x08,
    0xBA, 0x78, 0x25, 0x2E, 0x1C, 0xA6, 0xB4, 0xC6, 0xE8, 0xDD, 0x74, 0x1F, 0x4B, 0xBD, 0x8B, 0x8A,
    0x70, 0x3E, 0xB5, 0x66, 0x48, 0x03, 0xF6, 0x0E, 0x61, 0x35, 0x57, 0xB9, 0x86, 0xC1, 0x1D, 0x9E,
    0xE1, 0xF8, 0x98, 0x11, 0x69, 0xD9, 0x8E, 0x94, 0x9B, 0x1E, 0x87, 0xE9, 0xCE, 0x55, 0x28, 0xDF,
    0x8C, 0xA1, 0x89, 0x0D, 0xBF, 0xE6, 0x42, 0x68, 0x41, 0x99, 0x2D, 0x0F, 0xB0, 0x54, 0xBB, 0x16,
};

inline constexpr std::array<std::uint32_t, 64> kSha256RoundConstants{
    0x428A2F98U, 0x71374491U, 0xB5C0FBCFU, 0xE9B5DBA5U, 0x3956C25BU, 0x59F111F1U, 0x923F82A4U,
    0xAB1C5ED5U, 0xD807AA98U, 0x12835B01U, 0x243185BEU, 0x550C7DC3U, 0x72BE5D74U, 0x80DEB1FEU,
    0x9BDC06A7U, 0xC19BF174U, 0xE49B69C1U, 0xEFBE4786U, 0x0FC19DC6U, 0x240CA1CCU, 0x2DE92C6FU,
    0x4A7484AAU, 0x5CB0A9DCU, 0x76F988DAU, 0x983E5152U, 0xA831C66DU, 0xB00327C8U, 0xBF597FC7U,
    0xC6E00BF3U, 0xD5A79147U, 0x06CA6351U, 0x14292967U, 0x27B70A85U, 0x2E1B2138U, 0x4D2C6DFCU,
    0x53380D13U, 0x650A7354U, 0x766A0ABBU, 0x81C2C92EU, 0x92722C85U, 0xA2BFE8A1U, 0xA81A664BU,
    0xC24B8B70U, 0xC76C51A3U, 0xD192E819U, 0xD6990624U, 0xF40E3585U, 0x106AA070U, 0x19A4C116U,
    0x1E376C08U, 0x2748774CU, 0x34B0BCB5U, 0x391C0CB3U, 0x4ED8AA4AU, 0x5B9CCA4FU, 0x682E6FF3U,
    0x748F82EEU, 0x78A5636FU, 0x84C87814U, 0x8CC70208U, 0x90BEFFFAU, 0xA4506CEBU, 0xBEF9A3F7U,
    0xC67178F2U,
};

[[nodiscard]] constexpr std::uint32_t RotR32(std::uint32_t v, std::uint32_t n) noexcept
{
    return (v >> n) | (v << (32U - n));
}

[[nodiscard]] constexpr std::uint8_t XTime(std::uint8_t v) noexcept
{
    const auto s = static_cast<std::uint8_t>(v << 1U);
    return (v & 0x80U) != 0U ? static_cast<std::uint8_t>(s ^ 0x1BU) : s;
}

[[nodiscard]] constexpr std::uint32_t SubWord(std::uint32_t w) noexcept
{
    return (static_cast<std::uint32_t>(kAesSbox[(w >> 24U) & 0xFFU]) << 24U) |
           (static_cast<std::uint32_t>(kAesSbox[(w >> 16U) & 0xFFU]) << 16U) |
           (static_cast<std::uint32_t>(kAesSbox[(w >> 8U) & 0xFFU]) << 8U) |
           static_cast<std::uint32_t>(kAesSbox[w & 0xFFU]);
}

inline void AddRoundKey(std::array<std::uint8_t, 16>& s, const std::array<std::uint32_t, 60>& rk,
                        std::size_t r) noexcept
{
    for (std::size_t c = 0U; c < 4U; ++c)
    {
        const std::uint32_t kw = rk[(r * 4U) + c];
        s[(c * 4U) + 0U] ^= static_cast<std::uint8_t>((kw >> 24U) & 0xFFU);
        s[(c * 4U) + 1U] ^= static_cast<std::uint8_t>((kw >> 16U) & 0xFFU);
        s[(c * 4U) + 2U] ^= static_cast<std::uint8_t>((kw >> 8U) & 0xFFU);
        s[(c * 4U) + 3U] ^= static_cast<std::uint8_t>(kw & 0xFFU);
    }
}

inline void ApplySubShiftRows(std::array<std::uint8_t, 16>& s) noexcept
{
    std::array<std::uint8_t, 16> t{};
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        t[i] = kAesSbox[s[i]];
    }
    for (std::size_t c = 0U; c < 4U; ++c)
    {
        s[(c * 4U) + 0U] = t[((c + 0U) % 4U) * 4U + 0U];
        s[(c * 4U) + 1U] = t[((c + 1U) % 4U) * 4U + 1U];
        s[(c * 4U) + 2U] = t[((c + 2U) % 4U) * 4U + 2U];
        s[(c * 4U) + 3U] = t[((c + 3U) % 4U) * 4U + 3U];
    }
}

inline void MixColumns(std::array<std::uint8_t, 16>& s) noexcept
{
    for (std::size_t c = 0U; c < 4U; ++c)
    {
        const std::size_t k = c * 4U;
        const std::uint8_t a0 = s[k], a1 = s[k + 1U], a2 = s[k + 2U], a3 = s[k + 3U];
        const auto sum = static_cast<std::uint8_t>(a0 ^ a1 ^ a2 ^ a3);
        s[k + 0U] = static_cast<std::uint8_t>(a0 ^ sum ^ XTime(a0 ^ a1));
        s[k + 1U] = static_cast<std::uint8_t>(a1 ^ sum ^ XTime(a1 ^ a2));
        s[k + 2U] = static_cast<std::uint8_t>(a2 ^ sum ^ XTime(a2 ^ a3));
        s[k + 3U] = static_cast<std::uint8_t>(a3 ^ sum ^ XTime(a3 ^ a0));
    }
}

} // namespace detail

} // namespace gbx::hardware::realizations
