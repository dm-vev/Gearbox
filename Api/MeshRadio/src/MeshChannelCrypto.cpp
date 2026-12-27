/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — API Kit (World1)
 * Module: GbxApiMeshRadio
 * File:   MeshChannelCrypto.cpp
 *
 * Meshtastic AES-CTR channel encryption, PSK expansion, and channel hashing.
 */

#include "gbx/Api/MeshRadio/MeshChannelCrypto.hpp"

#include <cstring>

#include "gbx/Api/Security/Aes256Cipher.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::api::mesh_radio
{
namespace
{

constexpr std::array<std::uint8_t, 256U> kSbox{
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
constexpr std::array<std::uint8_t, 11U> kRcon{0x00, 0x01, 0x02, 0x04, 0x08, 0x10,
                                              0x20, 0x40, 0x80, 0x1B, 0x36};

[[nodiscard]] constexpr std::uint8_t XTime(std::uint8_t x) noexcept
{
    return (x & 0x80U) != 0U ? static_cast<std::uint8_t>((x << 1U) ^ 0x1BU)
                             : static_cast<std::uint8_t>(x << 1U);
}

void Aes128ExpandKey(std::span<const std::uint8_t, 16U> key,
                     std::array<std::uint32_t, 44U>& rk) noexcept
{
    for (std::size_t i = 0U; i < 4U; ++i)
    {
        rk[i] = foundation::read_big_endian_u32(key.data() + (i * 4U));
    }
    for (std::size_t i = 4U; i < 44U; ++i)
    {
        std::uint32_t t = rk[i - 1U];
        if ((i % 4U) == 0U)
        {
            t = (t << 8U) | (t >> 24U);
            t = (static_cast<std::uint32_t>(kSbox[(t >> 24U) & 0xFFU]) << 24U) |
                (static_cast<std::uint32_t>(kSbox[(t >> 16U) & 0xFFU]) << 16U) |
                (static_cast<std::uint32_t>(kSbox[(t >> 8U) & 0xFFU]) << 8U) |
                static_cast<std::uint32_t>(kSbox[t & 0xFFU]);
            t ^= static_cast<std::uint32_t>(kRcon[i / 4U]) << 24U;
        }
        rk[i] = rk[i - 4U] ^ t;
    }
}

void Aes128EncryptBlock(const std::array<std::uint32_t, 44U>& rk,
                        std::span<const std::uint8_t, 16U> in,
                        std::span<std::uint8_t, 16U> out) noexcept
{
    std::array<std::uint8_t, 16U> s{};
    std::memcpy(s.data(), in.data(), 16U);
    auto addRk = [&](std::size_t r) noexcept
    {
        for (std::size_t c = 0U; c < 4U; ++c)
        {
            const std::uint32_t w = rk[(r * 4U) + c];
            s[(c * 4U) + 0U] ^= static_cast<std::uint8_t>((w >> 24U) & 0xFFU);
            s[(c * 4U) + 1U] ^= static_cast<std::uint8_t>((w >> 16U) & 0xFFU);
            s[(c * 4U) + 2U] ^= static_cast<std::uint8_t>((w >> 8U) & 0xFFU);
            s[(c * 4U) + 3U] ^= static_cast<std::uint8_t>(w & 0xFFU);
        }
    };
    addRk(0U);
    for (std::size_t r = 1U; r <= 10U; ++r)
    {
        std::array<std::uint8_t, 16U> t{};
        for (std::size_t i = 0U; i < 16U; ++i)
        {
            t[i] = kSbox[s[i]];
        }
        for (std::size_t c = 0U; c < 4U; ++c)
        {
            s[(c * 4U) + 0U] = t[((c + 0U) % 4U) * 4U + 0U];
            s[(c * 4U) + 1U] = t[((c + 1U) % 4U) * 4U + 1U];
            s[(c * 4U) + 2U] = t[((c + 2U) % 4U) * 4U + 2U];
            s[(c * 4U) + 3U] = t[((c + 3U) % 4U) * 4U + 3U];
        }
        if (r < 10U)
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
        addRk(r);
    }
    std::memcpy(out.data(), s.data(), 16U);
}

void ApplyAes128CtrBe(std::span<const std::uint8_t, 16U> key,
                      std::array<std::uint8_t, 16U> counterBlock,
                      std::span<const std::uint8_t> input, std::span<std::uint8_t> output) noexcept
{
    std::array<std::uint32_t, 44U> rk{};
    security::ScopedMemoryZeroizer rkGuard{
        std::span<std::uint8_t>{reinterpret_cast<std::uint8_t*>(rk.data()), sizeof(rk)}};
    Aes128ExpandKey(key, rk);
    std::array<std::uint8_t, 16U> stream{};
    security::ScopedMemoryZeroizer streamGuard{stream};
    for (std::size_t off = 0U; off < input.size(); off += 16U)
    {
        Aes128EncryptBlock(rk, counterBlock, stream);
        const std::size_t n = (input.size() - off) >= 16U ? 16U : (input.size() - off);
        for (std::size_t i = 0U; i < n; ++i)
        {
            output[off + i] = static_cast<std::uint8_t>(input[off + i] ^ stream[i]);
        }
        const std::uint32_t ctr = foundation::read_big_endian_u32(counterBlock.data() + 12U);
        foundation::write_big_endian_u32(counterBlock.data() + 12U, ctr + 1U);
    }
}

} // namespace

foundation::Expected<std::size_t>
MeshChannelCrypto::ExpandMeshtasticPsk(std::span<const std::uint8_t> rawPsk,
                                       std::span<std::uint8_t, kAes256KeyBytes> outKey) noexcept
{
    std::memset(outKey.data(), 0, outKey.size());
    if (rawPsk.empty() || (rawPsk.size() == 1U && rawPsk[0] == 0U))
    {
        return std::size_t{0U};
    }
    if (rawPsk.size() == 1U)
    {
        std::memcpy(outKey.data(), kMeshtasticDefaultPsk.data(), kAes128KeyBytes);
        outKey[kAes128KeyBytes - 1U] = static_cast<std::uint8_t>(
            outKey[kAes128KeyBytes - 1U] + static_cast<std::uint8_t>(rawPsk[0] - 1U));
        return kAes128KeyBytes;
    }
    if (rawPsk.size() == kAes128KeyBytes || rawPsk.size() == kAes256KeyBytes)
    {
        std::memcpy(outKey.data(), rawPsk.data(), rawPsk.size());
        return rawPsk.size();
    }
    return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
}

std::uint8_t
MeshChannelCrypto::ComputeMeshtasticChannelHash(std::string_view channelName,
                                                std::span<const std::uint8_t> expandedKey) noexcept
{
    std::uint8_t h = 0U;
    for (const char ch : channelName)
    {
        h = static_cast<std::uint8_t>(h ^ static_cast<std::uint8_t>(ch));
    }
    for (const std::uint8_t b : expandedKey)
    {
        h = static_cast<std::uint8_t>(h ^ b);
    }
    return h;
}

void MeshChannelCrypto::BuildMeshtasticNonce(std::uint32_t packetId, std::uint32_t fromNode,
                                             std::span<std::uint8_t, kNonceBytes> outNonce) noexcept
{
    std::memset(outNonce.data(), 0, outNonce.size());
    foundation::write_little_endian_u32(outNonce.data() + 0U, packetId);
    foundation::write_little_endian_u32(outNonce.data() + 8U, fromNode);
}

foundation::Status MeshChannelCrypto::TransformMeshtasticPayload(
    std::span<const std::uint8_t> rawPsk, std::uint32_t packetId, std::uint32_t fromNode,
    std::span<const std::uint8_t> input, std::span<std::uint8_t> output) noexcept
{
    if (output.size() < input.size())
    {
        return foundation::StatusCode::BufferTooSmall;
    }
    std::array<std::uint8_t, kAes256KeyBytes> key{};
    security::ScopedMemoryZeroizer keyGuard{key};
    const auto keyLen = ExpandMeshtasticPsk(rawPsk, key);
    if (!keyLen.has_value())
    {
        return keyLen.error();
    }
    if (*keyLen == 0U)
    {
        if (!input.empty())
        {
            std::memmove(output.data(), input.data(), input.size());
        }
        return foundation::StatusCode::Ok;
    }
    std::array<std::uint8_t, kNonceBytes> nonce{};
    BuildMeshtasticNonce(packetId, fromNode, nonce);
    if (*keyLen == kAes128KeyBytes)
    {
        ApplyAes128CtrBe(std::span<const std::uint8_t, 16U>{key.data(), 16U}, nonce, input, output);
        return foundation::StatusCode::Ok;
    }
    security::Aes256Cipher cipher{};
    const auto st = cipher.SetKey(key);
    return st.is_ok() ? cipher.ApplyCtr(nonce, input, output.subspan(0U, input.size())) : st;
}

} // namespace gbx::api::mesh_radio
