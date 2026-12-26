/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3CryptoHmac.cpp
 *
 * Hardware-backed HMAC-SHA256, HKDF-SHA256 expand, and SHA-512 facade methods
 * for Esp32S3CryptoAead.
 */

#include "gbx/Hardware/Realizations/Esp32S3CryptoAead.hpp"

#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Sha512.hpp"

namespace gbx::hardware::realizations
{

foundation::Status
Esp32S3CryptoAead::HmacSha256(std::span<const std::uint8_t> key,
                              std::span<const std::uint8_t> message,
                              std::span<std::uint8_t, kSha256Bytes> outMac) noexcept
{
    std::array<std::uint8_t, 64U> keyBlock{};
    if (key.size() > 64U)
    {
        if (const auto st =
                m_accel.Sha256Digest(key, std::span<std::uint8_t, 32U>{keyBlock.data(), 32U});
            !st.is_ok())
        {
            return st;
        }
    }
    else if (!key.empty())
    {
        std::memcpy(keyBlock.data(), key.data(), key.size());
    }

    std::array<std::uint8_t, 64U> ipad{};
    std::array<std::uint8_t, 64U> opad{};
    for (std::size_t i = 0U; i < 64U; ++i)
    {
        ipad[i] = static_cast<std::uint8_t>(keyBlock[i] ^ 0x36U);
        opad[i] = static_cast<std::uint8_t>(keyBlock[i] ^ 0x5CU);
    }

    Sha256BlockState inner{};
    if (const auto st = m_accel.Sha256Block(inner, ipad); !st.is_ok())
    {
        SecureWipe(keyBlock);
        return st;
    }
    std::size_t off = 0U;
    while ((message.size() - off) >= 64U)
    {
        const std::span<const std::uint8_t, 64U> blk{message.data() + off, 64U};
        if (const auto st = m_accel.Sha256Block(inner, blk); !st.is_ok())
        {
            SecureWipe(keyBlock);
            return st;
        }
        off += 64U;
    }
    std::array<std::uint8_t, 64U> tail{};
    const std::size_t rem = message.size() - off;
    if (rem > 0U)
    {
        std::memcpy(tail.data(), message.data() + off, rem);
    }
    tail[rem] = 0x80U;
    if (rem >= 56U)
    {
        if (const auto st = m_accel.Sha256Block(inner, tail); !st.is_ok())
        {
            SecureWipe(keyBlock);
            return st;
        }
        tail.fill(0U);
    }
    foundation::write_big_endian_u64(tail.data() + 56U,
                                     static_cast<std::uint64_t>(64U + message.size()) * 8ULL);
    const auto tailSt = m_accel.Sha256Block(inner, tail);
    std::array<std::uint8_t, 96U> outerBuf{};
    std::memcpy(outerBuf.data(), opad.data(), 64U);
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        foundation::write_big_endian_u32(outerBuf.data() + 64U + (i * 4U), inner.words[i]);
    }
    const auto res = tailSt.is_ok() ? m_accel.Sha256Digest(outerBuf, outMac) : tailSt;
    SecureWipe(keyBlock);
    SecureWipe(ipad);
    SecureWipe(opad);
    return res;
}

foundation::Status Esp32S3CryptoAead::HkdfSha256Expand(std::span<const std::uint8_t> prk,
                                                       std::span<const std::uint8_t> info,
                                                       std::span<std::uint8_t> outOkm) noexcept
{
    if (outOkm.size() > 255U * kSha256Bytes || info.size() > 192U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    std::array<std::uint8_t, kSha256Bytes> prev{};
    std::array<std::uint8_t, kSha256Bytes + 193U> buf{};
    std::size_t written = 0U;
    std::uint8_t ctr = 1U;
    while (written < outOkm.size())
    {
        std::size_t len = 0U;
        if (ctr > 1U)
        {
            std::memcpy(buf.data(), prev.data(), kSha256Bytes);
            len = kSha256Bytes;
        }
        if (!info.empty())
        {
            std::memcpy(buf.data() + len, info.data(), info.size());
            len += info.size();
        }
        buf[len++] = ctr++;
        if (const auto st = HmacSha256(prk, std::span<const std::uint8_t>{buf.data(), len}, prev);
            !st.is_ok())
        {
            SecureWipe(prev);
            return st;
        }
        const std::size_t take =
            (outOkm.size() - written) >= kSha256Bytes ? kSha256Bytes : (outOkm.size() - written);
        std::memcpy(outOkm.data() + written, prev.data(), take);
        written += take;
    }
    SecureWipe(prev);
    return foundation::StatusCode::Ok;
}

foundation::Status
Esp32S3CryptoAead::Sha512Digest(std::span<const std::uint8_t> message,
                                std::span<std::uint8_t, kSha512Bytes> outDigest) noexcept
{
    return Esp32S3Sha512::Digest(message, outDigest);
}

foundation::Status
Esp32S3CryptoAead::Sha512DigestParts(std::span<const std::span<const std::uint8_t>> parts,
                                     std::span<std::uint8_t, kSha512Bytes> outDigest) noexcept
{
    return Esp32S3Sha512::DigestParts(parts, outDigest);
}

} // namespace gbx::hardware::realizations
