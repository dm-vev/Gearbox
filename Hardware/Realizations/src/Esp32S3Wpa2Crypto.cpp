/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Wpa2Crypto.cpp
 *
 * Zero-heap RFC 3174 SHA-1, RFC 2104 HMAC-SHA-1, RFC 8018 PBKDF2-SHA1, and
 * IEEE 802.11i PRF-384 for the ESP32-S3 WPA2-PSK 4-way supplicant.
 */

#include <cstring>

#include "gbx/Hardware/Realizations/Esp32S3Wpa2PskSupplicant.hpp"

namespace gbx::hardware::realizations
{
namespace
{

[[nodiscard]] constexpr std::uint32_t RotL32(std::uint32_t v, std::uint32_t n) noexcept
{
    return (v << n) | (v >> (32U - n));
}

[[nodiscard]] std::uint32_t ReadBe32(const std::uint8_t* p) noexcept
{
    return (static_cast<std::uint32_t>(p[0]) << 24U) | (static_cast<std::uint32_t>(p[1]) << 16U) |
           (static_cast<std::uint32_t>(p[2]) << 8U) | static_cast<std::uint32_t>(p[3]);
}

void WriteBe32(std::uint8_t* p, std::uint32_t v) noexcept
{
    p[0] = static_cast<std::uint8_t>((v >> 24U) & 0xFFU);
    p[1] = static_cast<std::uint8_t>((v >> 16U) & 0xFFU);
    p[2] = static_cast<std::uint8_t>((v >> 8U) & 0xFFU);
    p[3] = static_cast<std::uint8_t>(v & 0xFFU);
}

void Sha1Compress(std::array<std::uint32_t, 5>& h, const std::uint8_t block[64]) noexcept
{
    std::array<std::uint32_t, 80> w{};
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        w[i] = ReadBe32(&block[i * 4U]);
    }
    for (std::size_t i = 16U; i < 80U; ++i)
    {
        w[i] = RotL32(w[i - 3U] ^ w[i - 8U] ^ w[i - 14U] ^ w[i - 16U], 1U);
    }
    std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (std::size_t i = 0U; i < 80U; ++i)
    {
        std::uint32_t f = 0U, k = 0U;
        if (i < 20U)
        {
            f = (b & c) | ((~b) & d);
            k = 0x5A827999U;
        }
        else if (i < 40U)
        {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1U;
        }
        else if (i < 60U)
        {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCU;
        }
        else
        {
            f = b ^ c ^ d;
            k = 0xCA62C1D6U;
        }
        const std::uint32_t tmp = RotL32(a, 5U) + f + e + k + w[i];
        e = d;
        d = c;
        c = RotL32(b, 30U);
        b = a;
        a = tmp;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
}

} // namespace

void Esp32S3Wpa2PskSupplicant::Sha1Digest(std::span<const std::uint8_t> data,
                                          std::array<std::uint8_t, 20>& outDigest) noexcept
{
    std::array<std::uint32_t, 5> h{0x67452301U, 0xEFCDAB89U, 0x98BADCFEU, 0x10325476U, 0xC3D2E1F0U};
    std::size_t offset = 0U;
    while ((offset + 64U) <= data.size())
    {
        Sha1Compress(h, &data[offset]);
        offset += 64U;
    }
    std::array<std::uint8_t, 128> tail{};
    const std::size_t rem = data.size() - offset;
    if (rem > 0U)
    {
        std::memcpy(tail.data(), &data[offset], rem);
    }
    tail[rem] = 0x80U;
    const std::size_t paddedLen = (rem < 56U) ? 64U : 128U;
    const std::uint64_t bitLen = static_cast<std::uint64_t>(data.size()) * 8ULL;
    WriteBe32(&tail[paddedLen - 8U], static_cast<std::uint32_t>(bitLen >> 32U));
    WriteBe32(&tail[paddedLen - 4U], static_cast<std::uint32_t>(bitLen & 0xFFFFFFFFULL));
    Sha1Compress(h, tail.data());
    if (paddedLen == 128U)
    {
        Sha1Compress(h, &tail[64]);
    }
    for (std::size_t i = 0U; i < 5U; ++i)
    {
        WriteBe32(&outDigest[i * 4U], h[i]);
    }
}

void Esp32S3Wpa2PskSupplicant::HmacSha1(std::span<const std::uint8_t> key,
                                        std::span<const std::uint8_t> data,
                                        std::array<std::uint8_t, 20>& outMac) noexcept
{
    std::array<std::uint8_t, 64> blockKey{};
    if (key.size() > 64U)
    {
        std::array<std::uint8_t, 20> hashed{};
        Sha1Digest(key, hashed);
        std::memcpy(blockKey.data(), hashed.data(), hashed.size());
    }
    else if (!key.empty())
    {
        std::memcpy(blockKey.data(), key.data(), key.size());
    }
    std::array<std::uint8_t, 64> ipad{}, opad{};
    for (std::size_t i = 0U; i < 64U; ++i)
    {
        ipad[i] = static_cast<std::uint8_t>(blockKey[i] ^ 0x36U);
        opad[i] = static_cast<std::uint8_t>(blockKey[i] ^ 0x5CU);
    }
    std::array<std::uint8_t, 320> innerBuf{};
    std::size_t innerLen = 64U + data.size();
    std::memcpy(innerBuf.data(), ipad.data(), 64U);
    if (innerLen <= innerBuf.size() && !data.empty())
    {
        std::memcpy(&innerBuf[64], data.data(), data.size());
    }
    else
    {
        innerLen = 64U;
    }
    std::array<std::uint8_t, 20> innerDigest{};
    Sha1Digest(std::span<const std::uint8_t>{innerBuf.data(), innerLen}, innerDigest);
    std::array<std::uint8_t, 84> outerBuf{};
    std::memcpy(outerBuf.data(), opad.data(), 64U);
    std::memcpy(&outerBuf[64], innerDigest.data(), 20U);
    Sha1Digest(outerBuf, outMac);
}

foundation::Status Esp32S3Wpa2PskSupplicant::Pbkdf2Sha1(std::span<const std::uint8_t> passphrase,
                                                        std::span<const std::uint8_t> salt,
                                                        std::uint32_t iterations,
                                                        std::span<std::uint8_t> outKey) noexcept
{
    if (iterations == 0U || salt.size() > 64U || outKey.empty())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    std::size_t written = 0U;
    std::uint32_t blockIdx = 1U;
    while (written < outKey.size())
    {
        std::array<std::uint8_t, 68> saltBlock{};
        if (!salt.empty())
        {
            std::memcpy(saltBlock.data(), salt.data(), salt.size());
        }
        WriteBe32(&saltBlock[salt.size()], blockIdx);
        std::array<std::uint8_t, 20> u{}, t{};
        HmacSha1(passphrase, std::span<const std::uint8_t>{saltBlock.data(), salt.size() + 4U}, u);
        t = u;
        for (std::uint32_t c = 1U; c < iterations; ++c)
        {
            std::array<std::uint8_t, 20> next{};
            HmacSha1(passphrase, u, next);
            u = next;
            for (std::size_t i = 0U; i < 20U; ++i)
            {
                t[i] ^= u[i];
            }
        }
        const std::size_t take =
            ((outKey.size() - written) < 20U) ? (outKey.size() - written) : 20U;
        std::memcpy(&outKey[written], t.data(), take);
        written += take;
        ++blockIdx;
    }
    return foundation::Status::ok();
}

void Esp32S3Wpa2PskSupplicant::DerivePtkPrf384(const std::array<std::uint8_t, kPmkBytes>& pmk,
                                               const std::array<std::uint8_t, 6>& addrA,
                                               const std::array<std::uint8_t, 6>& addrB,
                                               const std::array<std::uint8_t, kNonceBytes>& nonceA,
                                               const std::array<std::uint8_t, kNonceBytes>& nonceB,
                                               std::array<std::uint8_t, kPtkBytes>& outPtk) noexcept
{
    static constexpr char kLabel[] = "Pairwise key expansion";
    std::array<std::uint8_t, 100> buf{};
    std::memcpy(buf.data(), kLabel, 23U);
    const bool aFirst = (std::memcmp(addrA.data(), addrB.data(), 6U) < 0);
    std::memcpy(&buf[23], aFirst ? addrA.data() : addrB.data(), 6U);
    std::memcpy(&buf[29], aFirst ? addrB.data() : addrA.data(), 6U);
    const bool nFirst = (std::memcmp(nonceA.data(), nonceB.data(), kNonceBytes) < 0);
    std::memcpy(&buf[35], nFirst ? nonceA.data() : nonceB.data(), kNonceBytes);
    std::memcpy(&buf[67], nFirst ? nonceB.data() : nonceA.data(), kNonceBytes);
    std::size_t outPos = 0U;
    for (std::uint8_t counter = 0U; outPos < kPtkBytes; ++counter)
    {
        buf[99] = counter;
        std::array<std::uint8_t, 20> mac{};
        HmacSha1(pmk, buf, mac);
        const std::size_t take = ((kPtkBytes - outPos) < 20U) ? (kPtkBytes - outPos) : 20U;
        std::memcpy(&outPtk[outPos], mac.data(), take);
        outPos += take;
    }
}

} // namespace gbx::hardware::realizations
