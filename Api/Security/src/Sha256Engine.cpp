/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   Sha256Engine.cpp
 *
 * FIPS 180-4 SHA-256 compression and streaming implementation with optional
 * hardware block offload and message-schedule scrubbing after each block.
 */

#include "gbx/Api/Security/Sha256Engine.hpp"

#include <cstring>

#include "gbx/Api/Security/CryptoBackendHook.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::api::security
{

namespace
{

constexpr std::array<std::uint32_t, Sha256Engine::kStateWords> kInitialState = {
    0x6A09E667U, 0xBB67AE85U, 0x3C6EF372U, 0xA54FF53AU,
    0x510E527FU, 0x9B05688CU, 0x1F83D9ABU, 0x5BE0CD19U,
};

constexpr std::array<std::uint32_t, 64U> kRoundConstants = {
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

[[nodiscard]] constexpr std::uint32_t RotateRight(std::uint32_t value, std::uint32_t bits) noexcept
{
    return (value >> bits) | (value << (32U - bits));
}

[[nodiscard]] constexpr std::uint32_t Ch(std::uint32_t x, std::uint32_t y, std::uint32_t z) noexcept
{
    return (x & y) ^ ((~x) & z);
}

[[nodiscard]] constexpr std::uint32_t Maj(std::uint32_t x, std::uint32_t y,
                                          std::uint32_t z) noexcept
{
    return (x & y) ^ (x & z) ^ (y & z);
}

[[nodiscard]] constexpr std::uint32_t BigSigma0(std::uint32_t x) noexcept
{
    return RotateRight(x, 2U) ^ RotateRight(x, 13U) ^ RotateRight(x, 22U);
}

[[nodiscard]] constexpr std::uint32_t BigSigma1(std::uint32_t x) noexcept
{
    return RotateRight(x, 6U) ^ RotateRight(x, 11U) ^ RotateRight(x, 25U);
}

[[nodiscard]] constexpr std::uint32_t SmallSigma0(std::uint32_t x) noexcept
{
    return RotateRight(x, 7U) ^ RotateRight(x, 18U) ^ (x >> 3U);
}

[[nodiscard]] constexpr std::uint32_t SmallSigma1(std::uint32_t x) noexcept
{
    return RotateRight(x, 17U) ^ RotateRight(x, 19U) ^ (x >> 10U);
}

} // namespace

Sha256Engine::Sha256Engine() noexcept
{
    Reset();
}

Sha256Engine::~Sha256Engine() noexcept
{
    Wipe();
}

void Sha256Engine::Reset() noexcept
{
    m_state = kInitialState;
    secure_zero_bytes(std::span<std::uint8_t>{m_block});
    m_bitCount = 0ULL;
    m_blockLen = 0U;
}

void Sha256Engine::Wipe() noexcept
{
    secure_zero_memory(m_state.data(), m_state.size() * sizeof(std::uint32_t));
    secure_zero_bytes(std::span<std::uint8_t>{m_block});
    m_bitCount = 0ULL;
    m_blockLen = 0U;
}

void Sha256Engine::CompressBlock(std::array<std::uint32_t, kStateWords>& state,
                                 const std::uint8_t* block) noexcept
{
    const CryptoHardwareBackend* backend = ActiveCryptoBackend();
    if (backend != nullptr && backend->sha256BlockFn != nullptr &&
        backend->sha256BlockFn(backend->context, state.data(), block))
    {
        return;
    }

    std::array<std::uint32_t, 64U> schedule{};
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        schedule[i] = foundation::read_big_endian_u32(block + (i * 4U));
    }
    for (std::size_t i = 16U; i < 64U; ++i)
    {
        schedule[i] = SmallSigma1(schedule[i - 2U]) + schedule[i - 7U] +
                      SmallSigma0(schedule[i - 15U]) + schedule[i - 16U];
    }

    std::uint32_t a = state[0U];
    std::uint32_t b = state[1U];
    std::uint32_t c = state[2U];
    std::uint32_t d = state[3U];
    std::uint32_t e = state[4U];
    std::uint32_t f = state[5U];
    std::uint32_t g = state[6U];
    std::uint32_t h = state[7U];

    for (std::size_t i = 0U; i < 64U; ++i)
    {
        const std::uint32_t t1 = h + BigSigma1(e) + Ch(e, f, g) + kRoundConstants[i] + schedule[i];
        const std::uint32_t t2 = BigSigma0(a) + Maj(a, b, c);
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    state[0U] += a;
    state[1U] += b;
    state[2U] += c;
    state[3U] += d;
    state[4U] += e;
    state[5U] += f;
    state[6U] += g;
    state[7U] += h;

    secure_zero_memory(schedule.data(), schedule.size() * sizeof(std::uint32_t));
}

void Sha256Engine::Update(std::span<const std::uint8_t> data) noexcept
{
    if (data.empty())
    {
        return;
    }

    m_bitCount += static_cast<std::uint64_t>(data.size()) * 8ULL;
    std::size_t offset = 0U;
    std::size_t remaining = data.size();

    if (m_blockLen > 0U)
    {
        const std::size_t space = kBlockBytes - m_blockLen;
        const std::size_t copyCount = remaining < space ? remaining : space;
        std::memcpy(m_block.data() + m_blockLen, data.data(), copyCount);
        m_blockLen += copyCount;
        offset += copyCount;
        remaining -= copyCount;

        if (m_blockLen == kBlockBytes)
        {
            CompressBlock(m_state, m_block.data());
            m_blockLen = 0U;
        }
    }

    while (remaining >= kBlockBytes)
    {
        CompressBlock(m_state, data.data() + offset);
        offset += kBlockBytes;
        remaining -= kBlockBytes;
    }

    if (remaining > 0U)
    {
        std::memcpy(m_block.data(), data.data() + offset, remaining);
        m_blockLen = remaining;
    }
}

void Sha256Engine::Finalize(std::span<std::uint8_t, kDigestBytes> outDigest) noexcept
{
    // Append 0x80 terminator and pad so the final 64-bit big-endian bit length fits at [56..63].
    m_block[m_blockLen++] = 0x80U;
    if (m_blockLen > 56U)
    {
        std::memset(m_block.data() + m_blockLen, 0, kBlockBytes - m_blockLen);
        CompressBlock(m_state, m_block.data());
        m_blockLen = 0U;
    }

    std::memset(m_block.data() + m_blockLen, 0, 56U - m_blockLen);
    foundation::write_big_endian_u64(m_block.data() + 56U, m_bitCount);
    CompressBlock(m_state, m_block.data());

    for (std::size_t i = 0U; i < kStateWords; ++i)
    {
        foundation::write_big_endian_u32(outDigest.data() + (i * 4U), m_state[i]);
    }

    Reset();
}

Sha256Engine::Sha256Digest Sha256Engine::Finalize() noexcept
{
    Sha256Digest digest{};
    Finalize(std::span<std::uint8_t, kDigestBytes>{digest});
    return digest;
}

Sha256Engine::Sha256Digest Sha256Engine::Compute(std::span<const std::uint8_t> data) noexcept
{
    Sha256Engine engine{};
    engine.Update(data);
    return engine.Finalize();
}

foundation::Status Sha256Engine::ComputeInto(std::span<const std::uint8_t> data,
                                             std::span<std::uint8_t> outDigest) noexcept
{
    if (outDigest.size() < kDigestBytes)
    {
        return foundation::StatusCode::BufferTooSmall;
    }
    Sha256Engine engine{};
    engine.Update(data);
    engine.Finalize(std::span<std::uint8_t, kDigestBytes>{outDigest.data(), kDigestBytes});
    return foundation::Status::ok();
}

} // namespace gbx::api::security
