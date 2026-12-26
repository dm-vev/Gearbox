/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — System API (World1)
 * Module: GbxApiSecurity
 * File:   Sha1Engine.cpp
 *
 * Implementation of compact freestanding RFC 3174 SHA-1 and RFC 2104 HMAC-SHA-1
 * solely for RFC 6238 / RFC 4226 2FA TOTP/HOTP interoperability.
 */

#include "gbx/Api/Security/Sha1Engine.hpp"

#include <cstring>

#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::api::security
{
namespace
{

[[nodiscard]] constexpr std::uint32_t RotL32(std::uint32_t v, std::uint32_t n) noexcept
{
    return (v << n) | (v >> (32U - n));
}

} // namespace

void Sha1Engine::Reset() noexcept
{
    m_state = {0x67452301U, 0xEFCDAB89U, 0x98BADCFEU, 0x10325476U, 0xC3D2E1F0U};
    m_buffer.fill(0U);
    m_totalBytes = 0ULL;
    m_bufferLen = 0U;
}

void Sha1Engine::CompressBlock(const std::uint8_t block[kBlockBytes]) noexcept
{
    std::array<std::uint32_t, 80U> w{};
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        w[i] = foundation::read_big_endian_u32(block + (i * 4U));
    }
    for (std::size_t i = 16U; i < 80U; ++i)
    {
        w[i] = RotL32(w[i - 3U] ^ w[i - 8U] ^ w[i - 14U] ^ w[i - 16U], 1U);
    }

    std::uint32_t a = m_state[0];
    std::uint32_t b = m_state[1];
    std::uint32_t c = m_state[2];
    std::uint32_t d = m_state[3];
    std::uint32_t e = m_state[4];

    for (std::size_t i = 0U; i < 80U; ++i)
    {
        std::uint32_t f = 0U;
        std::uint32_t k = 0U;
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
        const std::uint32_t temp = RotL32(a, 5U) + f + e + k + w[i];
        e = d;
        d = c;
        c = RotL32(b, 30U);
        b = a;
        a = temp;
    }

    m_state[0] += a;
    m_state[1] += b;
    m_state[2] += c;
    m_state[3] += d;
    m_state[4] += e;
    secure_zero_memory(w.data(), sizeof(w));
}

void Sha1Engine::Update(std::span<const std::uint8_t> data) noexcept
{
    if (data.empty())
    {
        return;
    }
    m_totalBytes += data.size();
    std::size_t offset = 0U;
    if (m_bufferLen > 0U)
    {
        const std::size_t needed = kBlockBytes - m_bufferLen;
        const std::size_t copyLen = (data.size() < needed) ? data.size() : needed;
        std::memcpy(m_buffer.data() + m_bufferLen, data.data(), copyLen);
        m_bufferLen += copyLen;
        offset += copyLen;
        if (m_bufferLen == kBlockBytes)
        {
            CompressBlock(m_buffer.data());
            m_bufferLen = 0U;
        }
    }
    while ((data.size() - offset) >= kBlockBytes)
    {
        CompressBlock(data.data() + offset);
        offset += kBlockBytes;
    }
    const std::size_t rem = data.size() - offset;
    if (rem > 0U)
    {
        std::memcpy(m_buffer.data(), data.data() + offset, rem);
        m_bufferLen = rem;
    }
}

void Sha1Engine::Finalize(std::span<std::uint8_t, kDigestBytes> outDigest) noexcept
{
    const std::uint64_t totalBits = m_totalBytes * 8ULL;
    m_buffer[m_bufferLen++] = 0x80U;
    if (m_bufferLen > 56U)
    {
        if (m_bufferLen < kBlockBytes)
        {
            std::memset(m_buffer.data() + m_bufferLen, 0, kBlockBytes - m_bufferLen);
        }
        CompressBlock(m_buffer.data());
        m_bufferLen = 0U;
    }
    if (m_bufferLen < 56U)
    {
        std::memset(m_buffer.data() + m_bufferLen, 0, 56U - m_bufferLen);
    }
    foundation::write_big_endian_u64(m_buffer.data() + 56U, totalBits);
    CompressBlock(m_buffer.data());

    for (std::size_t i = 0U; i < m_state.size(); ++i)
    {
        foundation::write_big_endian_u32(outDigest.data() + (i * 4U), m_state[i]);
    }
    Wipe();
}

void Sha1Engine::Wipe() noexcept
{
    secure_zero_memory(m_state.data(), sizeof(m_state));
    secure_zero_bytes(m_buffer);
    m_totalBytes = 0ULL;
    m_bufferLen = 0U;
}

Sha1Engine::Sha1Digest Sha1Engine::Compute(std::span<const std::uint8_t> message) noexcept
{
    Sha1Engine engine{};
    engine.Update(message);
    Sha1Digest out{};
    engine.Finalize(out);
    return out;
}

foundation::Expected<Sha1Engine::Sha1Digest>
Sha1Engine::ComputeHmac(std::span<const std::uint8_t> key,
                        std::span<const std::uint8_t> message) noexcept
{
    std::array<std::uint8_t, kBlockBytes> keyBlock{};
    std::array<std::uint8_t, kBlockBytes> ipad{};
    std::array<std::uint8_t, kBlockBytes> opad{};
    std::array<std::uint8_t, kDigestBytes> innerDigest{};
    ScopedMemoryZeroizer keyGuard{std::span<std::uint8_t>{keyBlock}};
    ScopedMemoryZeroizer ipadGuard{std::span<std::uint8_t>{ipad}};
    ScopedMemoryZeroizer opadGuard{std::span<std::uint8_t>{opad}};
    ScopedMemoryZeroizer innerGuard{std::span<std::uint8_t>{innerDigest}};

    if (key.size() > kBlockBytes)
    {
        Sha1Digest hashed = Compute(key);
        ScopedMemoryZeroizer hashGuard{std::span<std::uint8_t>{hashed}};
        std::memcpy(keyBlock.data(), hashed.data(), kDigestBytes);
    }
    else if (!key.empty())
    {
        std::memcpy(keyBlock.data(), key.data(), key.size());
    }
    for (std::size_t i = 0U; i < kBlockBytes; ++i)
    {
        ipad[i] = static_cast<std::uint8_t>(keyBlock[i] ^ 0x36U);
        opad[i] = static_cast<std::uint8_t>(keyBlock[i] ^ 0x5CU);
    }

    Sha1Engine engine{};
    engine.Update(ipad);
    engine.Update(message);
    engine.Finalize(innerDigest);

    Sha1Digest outerDigest{};
    engine.Reset();
    engine.Update(opad);
    engine.Update(innerDigest);
    engine.Finalize(outerDigest);
    return outerDigest;
}

bool Sha1Engine::VerifyHmacConstantTime(std::span<const std::uint8_t> key,
                                        std::span<const std::uint8_t> message,
                                        std::span<const std::uint8_t> expectedTag) noexcept
{
    if (expectedTag.size() != kDigestBytes)
    {
        return false;
    }
    auto computed = ComputeHmac(key, message);
    if (!computed.has_value())
    {
        return false;
    }
    ScopedMemoryZeroizer guard{std::span<std::uint8_t>{computed.value()}};
    return constant_time_equals(computed.value(), expectedTag);
}

} // namespace gbx::api::security
