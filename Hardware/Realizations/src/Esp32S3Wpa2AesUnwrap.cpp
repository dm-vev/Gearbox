/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Wpa2AesUnwrap.cpp
 *
 * RFC 3394 AES-128 Key Unwrap reusing `detail::kAesSbox` / `kAesRcon` from
 * `Esp32S3CryptoAccel.hpp` (zero heap, zero duplicate AES lookup tables).
 */

#include <cstring>

#include "gbx/Hardware/Realizations/Esp32S3CryptoAccel.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Wpa2PskSupplicant.hpp"

namespace gbx::hardware::realizations
{
namespace
{

[[nodiscard]] std::uint32_t ReadBe32Aes(const std::uint8_t* p) noexcept
{
    return (static_cast<std::uint32_t>(p[0]) << 24U) | (static_cast<std::uint32_t>(p[1]) << 16U) |
           (static_cast<std::uint32_t>(p[2]) << 8U) | static_cast<std::uint32_t>(p[3]);
}

constexpr std::array<std::uint8_t, 256> BuildInvSbox() noexcept
{
    std::array<std::uint8_t, 256> inv{};
    for (std::size_t i = 0U; i < 256U; ++i)
    {
        inv[detail::kAesSbox[i]] = static_cast<std::uint8_t>(i);
    }
    return inv;
}

inline constexpr std::array<std::uint8_t, 256> kInvSbox = BuildInvSbox();

std::uint8_t GfMul(std::uint8_t a, std::uint8_t b) noexcept
{
    std::uint8_t out = 0U;
    std::uint8_t cur = a;
    for (int i = 0; i < 8; ++i)
    {
        if ((b & (1U << i)) != 0U)
        {
            out ^= cur;
        }
        cur = detail::XTime(cur);
    }
    return out;
}

void InvShiftSub(std::array<std::uint8_t, 16>& s, const std::array<std::uint8_t, 256>& inv) noexcept
{
    const std::array<std::uint8_t, 16> t = s;
    for (std::size_t c = 0U; c < 4U; ++c)
    {
        s[(c * 4U) + 0U] = inv[t[(c * 4U) + 0U]];
        s[(c * 4U) + 1U] = inv[t[(((c + 3U) % 4U) * 4U) + 1U]];
        s[(c * 4U) + 2U] = inv[t[(((c + 2U) % 4U) * 4U) + 2U]];
        s[(c * 4U) + 3U] = inv[t[(((c + 1U) % 4U) * 4U) + 3U]];
    }
}

void AddRoundKey128(std::array<std::uint8_t, 16>& s, const std::array<std::uint32_t, 44>& rk,
                    std::size_t round) noexcept
{
    for (std::size_t c = 0U; c < 4U; ++c)
    {
        const std::uint32_t kw = rk[(round * 4U) + c];
        s[(c * 4U) + 0U] ^= static_cast<std::uint8_t>((kw >> 24U) & 0xFFU);
        s[(c * 4U) + 1U] ^= static_cast<std::uint8_t>((kw >> 16U) & 0xFFU);
        s[(c * 4U) + 2U] ^= static_cast<std::uint8_t>((kw >> 8U) & 0xFFU);
        s[(c * 4U) + 3U] ^= static_cast<std::uint8_t>(kw & 0xFFU);
    }
}

void Aes128DecryptBlock(const std::array<std::uint8_t, 16>& key,
                        std::array<std::uint8_t, 16>& s) noexcept
{
    static constexpr std::array<std::uint8_t, 11> kRcon128{0x00U, 0x01U, 0x02U, 0x04U, 0x08U, 0x10U,
                                                           0x20U, 0x40U, 0x80U, 0x1BU, 0x36U};
    std::array<std::uint32_t, 44> rk{};
    for (std::size_t i = 0U; i < 4U; ++i)
    {
        rk[i] = ReadBe32Aes(&key[i * 4U]);
    }
    for (std::size_t i = 4U; i < 44U; ++i)
    {
        std::uint32_t t = rk[i - 1U];
        if ((i % 4U) == 0U)
        {
            t = detail::SubWord((t << 8U) | (t >> 24U)) ^
                (static_cast<std::uint32_t>(kRcon128[i / 4U]) << 24U);
        }
        rk[i] = rk[i - 4U] ^ t;
    }
    AddRoundKey128(s, rk, 10U);
    for (std::size_t r = 9U; r >= 1U; --r)
    {
        InvShiftSub(s, kInvSbox);
        AddRoundKey128(s, rk, r);
        for (std::size_t c = 0U; c < 4U; ++c)
        {
            const std::size_t k = c * 4U;
            const std::uint8_t a0 = s[k], a1 = s[k + 1U], a2 = s[k + 2U], a3 = s[k + 3U];
            s[k + 0U] = GfMul(a0, 14U) ^ GfMul(a1, 11U) ^ GfMul(a2, 13U) ^ GfMul(a3, 9U);
            s[k + 1U] = GfMul(a0, 9U) ^ GfMul(a1, 14U) ^ GfMul(a2, 11U) ^ GfMul(a3, 13U);
            s[k + 2U] = GfMul(a0, 13U) ^ GfMul(a1, 9U) ^ GfMul(a2, 14U) ^ GfMul(a3, 11U);
            s[k + 3U] = GfMul(a0, 11U) ^ GfMul(a1, 13U) ^ GfMul(a2, 9U) ^ GfMul(a3, 14U);
        }
    }
    InvShiftSub(s, kInvSbox);
    AddRoundKey128(s, rk, 0U);
}

} // namespace

foundation::Status
Esp32S3Wpa2PskSupplicant::Aes128KeyUnwrap(const std::array<std::uint8_t, kKekBytes>& kek,
                                          std::span<const std::uint8_t> wrapped,
                                          std::span<std::uint8_t> outPlain) noexcept
{
    if (wrapped.size() < 24U || (wrapped.size() % 8U) != 0U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const std::size_t n = (wrapped.size() / 8U) - 1U;
    if (n > 8U || outPlain.size() < (n * 8U))
    {
        return foundation::StatusCode::BufferTooSmall;
    }
    std::array<std::uint8_t, 8> a{};
    std::array<std::uint8_t, 64> r{};
    std::memcpy(a.data(), wrapped.data(), 8U);
    std::memcpy(r.data(), &wrapped[8], n * 8U);
    for (int j = 5; j >= 0; --j)
    {
        for (int i = static_cast<int>(n); i >= 1; --i)
        {
            const auto t = static_cast<std::uint64_t>((n * static_cast<std::size_t>(j)) +
                                                      static_cast<std::size_t>(i));
            std::array<std::uint8_t, 16> block{};
            std::memcpy(block.data(), a.data(), 8U);
            for (std::size_t k = 0U; k < 8U; ++k)
            {
                block[k] ^= static_cast<std::uint8_t>((t >> (56U - (k * 8U))) & 0xFFU);
            }
            std::memcpy(&block[8], &r[(static_cast<std::size_t>(i - 1) * 8U)], 8U);
            Aes128DecryptBlock(kek, block);
            std::memcpy(a.data(), block.data(), 8U);
            std::memcpy(&r[(static_cast<std::size_t>(i - 1) * 8U)], &block[8], 8U);
        }
    }
    for (const std::uint8_t byte : a)
    {
        if (byte != 0xA6U)
        {
            return foundation::StatusCode::AuthenticationFailed;
        }
    }
    std::memcpy(outPlain.data(), r.data(), n * 8U);
    return foundation::Status::ok();
}

} // namespace gbx::hardware::realizations
