/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   BootSha256.cpp
 *
 * Freestanding FIPS 180-4 SHA-256 streaming implementation using fixed stack
 * buffers and explicit big-endian word decoding. Zero dynamic allocation.
 */
#include "gbx/Bootloader/BootCrypto.hpp"

#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::bootloader
{

namespace
{

inline constexpr std::array<u32, 64> kRoundConstants{{
    0x428A2F98, 0x71374491, 0xB5C0FBCF, 0xE9B5DBA5, 0x3956C25B, 0x59F111F1, 0x923F82A4, 0xAB1C5ED5,
    0xD807AA98, 0x12835B01, 0x243185BE, 0x550C7DC3, 0x72BE5D74, 0x80DEB1FE, 0x9BDC06A7, 0xC19BF174,
    0xE49B69C1, 0xEFBE4786, 0x0FC19DC6, 0x240CA1CC, 0x2DE92C6F, 0x4A7484AA, 0x5CB0A9DC, 0x76F988DA,
    0x983E5152, 0xA831C66D, 0xB00327C8, 0xBF597FC7, 0xC6E00BF3, 0xD5A79147, 0x06CA6351, 0x14292967,
    0x27B70A85, 0x2E1B2138, 0x4D2C6DFC, 0x53380D13, 0x650A7354, 0x766A0ABB, 0x81C2C92E, 0x92722C85,
    0xA2BFE8A1, 0xA81A664B, 0xC24B8B70, 0xC76C51A3, 0xD192E819, 0xD6990624, 0xF40E3585, 0x106AA070,
    0x19A4C116, 0x1E376C08, 0x2748774C, 0x34B0BCB5, 0x391C0CB3, 0x4ED8AA4A, 0x5B9CCA4F, 0x682E6FF3,
    0x748F82EE, 0x78A5636F, 0x84C87814, 0x8CC70208, 0x90BEFFFA, 0xA4506CEB, 0xBEF9A3F7, 0xC67178F2,
}};

constexpr u32 RotateRight(u32 value, u32 bits) noexcept
{
    return (value >> bits) | (value << (32 - bits));
}

} // namespace

Sha256::Sha256() noexcept
{
    Reset();
}

void Sha256::Reset() noexcept
{
    m_state[0] = 0x6A09E667;
    m_state[1] = 0xBB67AE85;
    m_state[2] = 0x3C6EF372;
    m_state[3] = 0xA54FF53A;
    m_state[4] = 0x510E527F;
    m_state[5] = 0x9B05688C;
    m_state[6] = 0x1F83D9AB;
    m_state[7] = 0x5BE0CD19;

    m_bitCount = 0;
    m_bufferLen = 0;
    m_buffer.fill(0);
}

void Sha256::TransformBlock(const u8 block[kSha256BlockBytes]) noexcept
{
    std::array<u32, 64> schedule{};

    for (usize i = 0; i < 16; ++i)
    {
        schedule[i] = foundation::read_big_endian_u32(block + (i * 4));
    }

    for (usize i = 16; i < 64; ++i)
    {
        const u32 s0 = RotateRight(schedule[i - 15], 7) ^ RotateRight(schedule[i - 15], 18) ^
                       (schedule[i - 15] >> 3);
        const u32 s1 = RotateRight(schedule[i - 2], 17) ^ RotateRight(schedule[i - 2], 19) ^
                       (schedule[i - 2] >> 10);
        schedule[i] = schedule[i - 16] + s0 + schedule[i - 7] + s1;
    }

    u32 a = m_state[0];
    u32 b = m_state[1];
    u32 c = m_state[2];
    u32 d = m_state[3];
    u32 e = m_state[4];
    u32 f = m_state[5];
    u32 g = m_state[6];
    u32 h = m_state[7];

    for (usize i = 0; i < 64; ++i)
    {
        const u32 bigS1 = RotateRight(e, 6) ^ RotateRight(e, 11) ^ RotateRight(e, 25);
        const u32 ch = (e & f) ^ ((~e) & g);
        const u32 temp1 = h + bigS1 + ch + kRoundConstants[i] + schedule[i];
        const u32 bigS0 = RotateRight(a, 2) ^ RotateRight(a, 13) ^ RotateRight(a, 22);
        const u32 maj = (a & b) ^ (a & c) ^ (b & c);
        const u32 temp2 = bigS0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    m_state[0] += a;
    m_state[1] += b;
    m_state[2] += c;
    m_state[3] += d;
    m_state[4] += e;
    m_state[5] += f;
    m_state[6] += g;
    m_state[7] += h;
}

void Sha256::Update(const u8* data, usize len) noexcept
{
    if (!data || len == 0)
    {
        return;
    }

    m_bitCount += static_cast<u64>(len) * 8;

    usize offset = 0;
    if (m_bufferLen > 0)
    {
        const usize needed = kSha256BlockBytes - m_bufferLen;
        const usize take = (len < needed) ? len : needed;

        std::memcpy(m_buffer.data() + m_bufferLen, data, take);
        m_bufferLen += take;
        offset += take;

        if (m_bufferLen == kSha256BlockBytes)
        {
            TransformBlock(m_buffer.data());
            m_bufferLen = 0;
        }
    }

    while (offset + kSha256BlockBytes <= len)
    {
        TransformBlock(data + offset);
        offset += kSha256BlockBytes;
    }

    const usize remaining = len - offset;
    if (remaining > 0)
    {
        std::memcpy(m_buffer.data(), data + offset, remaining);
        m_bufferLen = remaining;
    }
}

void Sha256::Finalize(u8 outDigest[kSha256DigestBytes]) noexcept
{
    m_buffer[m_bufferLen++] = 0x80;

    // If the 0x80 terminator pushes past byte 56, flush an extra padded block for the bit length.
    if (m_bufferLen > 56)
    {
        std::memset(m_buffer.data() + m_bufferLen, 0, kSha256BlockBytes - m_bufferLen);
        TransformBlock(m_buffer.data());
        m_bufferLen = 0;
    }

    std::memset(m_buffer.data() + m_bufferLen, 0, 56 - m_bufferLen);
    foundation::write_big_endian_u64(m_buffer.data() + 56, m_bitCount);
    TransformBlock(m_buffer.data());

    for (usize i = 0; i < 8; ++i)
    {
        foundation::write_big_endian_u32(outDigest + (i * 4), m_state[i]);
    }
}

void Sha256::Finalize(Sha256Digest& outDigest) noexcept
{
    Finalize(outDigest.data());
}

void Sha256::Compute(const u8* data, usize len, Sha256Digest& outDigest) noexcept
{
    Sha256 hasher;
    hasher.Update(data, len);
    hasher.Finalize(outDigest);
}

} // namespace gbx::bootloader
