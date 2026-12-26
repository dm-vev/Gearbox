/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   Aes256Cipher.cpp
 *
 * FIPS 197 AES-256, CTR, and constant-time GCM implementation (zero heap).
 */

#include "gbx/Api/Security/Aes256Cipher.hpp"

#include <cstring>

#include "gbx/Api/Security/CryptoBackendHook.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::api::security
{

using foundation::Status;
using foundation::StatusCode;

namespace
{

using Block = std::array<std::uint8_t, Aes256Cipher::kBlockBytes>;

// clang-format off
constexpr std::array<std::uint8_t, 256U> kSbox = {
    0x63,0x7C,0x77,0x7B,0xF2,0x6B,0x6F,0xC5,0x30,0x01,0x67,0x2B,0xFE,0xD7,0xAB,0x76,
    0xCA,0x82,0xC9,0x7D,0xFA,0x59,0x47,0xF0,0xAD,0xD4,0xA2,0xAF,0x9C,0xA4,0x72,0xC0,
    0xB7,0xFD,0x93,0x26,0x36,0x3F,0xF7,0xCC,0x34,0xA5,0xE5,0xF1,0x71,0xD8,0x31,0x15,
    0x04,0xC7,0x23,0xC3,0x18,0x96,0x05,0x9A,0x07,0x12,0x80,0xE2,0xEB,0x27,0xB2,0x75,
    0x09,0x83,0x2C,0x1A,0x1B,0x6E,0x5A,0xA0,0x52,0x3B,0xD6,0xB3,0x29,0xE3,0x2F,0x84,
    0x53,0xD1,0x00,0xED,0x20,0xFC,0xB1,0x5B,0x6A,0xCB,0xBE,0x39,0x4A,0x4C,0x58,0xCF,
    0xD0,0xEF,0xAA,0xFB,0x43,0x4D,0x33,0x85,0x45,0xF9,0x02,0x7F,0x50,0x3C,0x9F,0xA8,
    0x51,0xA3,0x40,0x8F,0x92,0x9D,0x38,0xF5,0xBC,0xB6,0xDA,0x21,0x10,0xFF,0xF3,0xD2,
    0xCD,0x0C,0x13,0xEC,0x5F,0x97,0x44,0x17,0xC4,0xA7,0x7E,0x3D,0x64,0x5D,0x19,0x73,
    0x60,0x81,0x4F,0xDC,0x22,0x2A,0x90,0x88,0x46,0xEE,0xB8,0x14,0xDE,0x5E,0x0B,0xDB,
    0xE0,0x32,0x3A,0x0A,0x49,0x06,0x24,0x5C,0xC2,0xD3,0xAC,0x62,0x91,0x95,0xE4,0x79,
    0xE7,0xC8,0x37,0x6D,0x8D,0xD5,0x4E,0xA9,0x6C,0x56,0xF4,0xEA,0x65,0x7A,0xAE,0x08,
    0xBA,0x78,0x25,0x2E,0x1C,0xA6,0xB4,0xC6,0xE8,0xDD,0x74,0x1F,0x4B,0xBD,0x8B,0x8A,
    0x70,0x3E,0xB5,0x66,0x48,0x03,0xF6,0x0E,0x61,0x35,0x57,0xB9,0x86,0xC1,0x1D,0x9E,
    0xE1,0xF8,0x98,0x11,0x69,0xD9,0x8E,0x94,0x9B,0x1E,0x87,0xE9,0xCE,0x55,0x28,0xDF,
    0x8C,0xA1,0x89,0x0D,0xBF,0xE6,0x42,0x68,0x41,0x99,0x2D,0x0F,0xB0,0x54,0xBB,0x16,
};
// clang-format on

constexpr std::array<std::uint8_t, 8U> kRcon = {0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40};
constexpr std::array<std::uint8_t, 16U> kShiftMap = {0, 5,  10, 15, 4,  9, 14, 3,
                                                     8, 13, 2,  7,  12, 1, 6,  11};

[[nodiscard]] constexpr std::uint32_t SubWord(std::uint32_t w) noexcept
{
    return (static_cast<std::uint32_t>(kSbox[(w >> 24U) & 0xFFU]) << 24U) |
           (static_cast<std::uint32_t>(kSbox[(w >> 16U) & 0xFFU]) << 16U) |
           (static_cast<std::uint32_t>(kSbox[(w >> 8U) & 0xFFU]) << 8U) |
           static_cast<std::uint32_t>(kSbox[w & 0xFFU]);
}

[[nodiscard]] constexpr std::uint8_t Xtime(std::uint8_t v) noexcept
{
    return static_cast<std::uint8_t>((v << 1U) ^
                                     (0x1BU & static_cast<std::uint8_t>(0U - (v >> 7U))));
}

void AddRoundKey(Block& s, const std::uint32_t* rk) noexcept
{
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        s[i] ^= static_cast<std::uint8_t>(rk[i >> 2U] >> (24U - (i & 3U) * 8U));
    }
}

void ShiftSubBytes(Block& s) noexcept
{
    Block next{};
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        next[i] = kSbox[s[kShiftMap[i]]];
    }
    s = next;
}

void MixColumns(Block& state) noexcept
{
    for (std::size_t i = 0U; i < 16U; i += 4U)
    {
        const std::uint8_t a = state[i], b = state[i + 1U], c = state[i + 2U], d = state[i + 3U];
        const auto s = static_cast<std::uint8_t>(a ^ b ^ c ^ d);
        state[i + 0U] ^= static_cast<std::uint8_t>(s ^ Xtime(static_cast<std::uint8_t>(a ^ b)));
        state[i + 1U] ^= static_cast<std::uint8_t>(s ^ Xtime(static_cast<std::uint8_t>(b ^ c)));
        state[i + 2U] ^= static_cast<std::uint8_t>(s ^ Xtime(static_cast<std::uint8_t>(c ^ d)));
        state[i + 3U] ^= static_cast<std::uint8_t>(s ^ Xtime(static_cast<std::uint8_t>(d ^ a)));
    }
}

void IncrementCounter(Block& ctr, std::size_t startByte) noexcept
{
    for (std::size_t i = ctr.size(); i > startByte && ++ctr[i - 1U] == 0U; --i)
    {
    }
}

// Constant-time GF(2^128) multiply with GCM reduction polynomial R = 0xE1 << 120.
void GcmMultiply(Block& x, const Block& h) noexcept
{
    Block z{}, v = h;
    for (std::size_t bi = 0U; bi < 16U; ++bi)
    {
        for (int bit = 7; bit >= 0; --bit)
        {
            const auto xm = static_cast<std::uint8_t>(0U - ((x[bi] >> bit) & 1U));
            for (std::size_t i = 0U; i < 16U; ++i)
            {
                z[i] ^= static_cast<std::uint8_t>(v[i] & xm);
            }
            const auto lsb = static_cast<std::uint8_t>(0U - (v[15U] & 1U));
            for (std::size_t i = 15U; i > 0U; --i)
            {
                v[i] = static_cast<std::uint8_t>((v[i] >> 1U) | (v[i - 1U] << 7U));
            }
            v[0U] = static_cast<std::uint8_t>((v[0U] >> 1U) ^ (0xE1U & lsb));
        }
    }
    x = z;
}

void GhashUpdate(Block& acc, const Block& h, std::span<const std::uint8_t> data) noexcept
{
    for (std::size_t off = 0U; off < data.size(); off += 16U)
    {
        const std::size_t chunk = (data.size() - off) < 16U ? (data.size() - off) : 16U;
        for (std::size_t i = 0U; i < chunk; ++i)
        {
            acc[i] ^= data[off + i];
        }
        GcmMultiply(acc, h);
    }
}

void BuildJ0(std::span<const std::uint8_t> nonce, Block& j0) noexcept
{
    std::memcpy(j0.data(), nonce.data(), Aes256Cipher::kNonceBytes);
    j0[12U] = j0[13U] = j0[14U] = 0U;
    j0[15U] = 1U;
}

} // namespace

Aes256Cipher::~Aes256Cipher() noexcept
{
    Wipe();
}

Status Aes256Cipher::SetKey(std::span<const std::uint8_t> key) noexcept
{
    if (key.size() != kKeyBytes)
    {
        return StatusCode::InvalidArgument;
    }
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        m_roundKeys[i] = foundation::read_big_endian_u32(key.data() + (i * 4U));
    }
    for (std::size_t i = 8U; i < kRoundKeyWords; ++i)
    {
        const std::uint32_t p = m_roundKeys[i - 1U];
        const std::uint32_t t = (i % 8U) == 0U
                                    ? (SubWord((p << 8U) | (p >> 24U)) ^
                                       (static_cast<std::uint32_t>(kRcon[i / 8U]) << 24U))
                                    : ((i % 8U) == 4U ? SubWord(p) : p);
        m_roundKeys[i] = m_roundKeys[i - 8U] ^ t;
    }
    m_keyLoaded = true;
    return Status::ok();
}

void Aes256Cipher::Wipe() noexcept
{
    secure_zero_memory(m_roundKeys.data(), m_roundKeys.size() * sizeof(std::uint32_t));
    m_keyLoaded = false;
}

Status Aes256Cipher::EncryptBlock(std::span<const std::uint8_t, kBlockBytes> input,
                                  std::span<std::uint8_t, kBlockBytes> output) const noexcept
{
    if (!m_keyLoaded)
    {
        return StatusCode::InvalidState;
    }
    const CryptoHardwareBackend* backend = ActiveCryptoBackend();
    if (backend != nullptr && backend->aes256EncryptBlockFn != nullptr)
    {
        std::array<std::uint8_t, kKeyBytes> rawKey{};
        ScopedMemoryZeroizer keyGuard{rawKey};
        for (std::size_t i = 0U; i < 8U; ++i)
        {
            foundation::write_big_endian_u32(rawKey.data() + (i * 4U), m_roundKeys[i]);
        }
        if (backend->aes256EncryptBlockFn(backend->context, rawKey.data(), input.data(),
                                          output.data()))
        {
            return Status::ok();
        }
    }
    Block state{};
    std::memcpy(state.data(), input.data(), kBlockBytes);
    AddRoundKey(state, m_roundKeys.data());
    for (std::size_t r = 1U; r < kRounds; ++r)
    {
        ShiftSubBytes(state);
        MixColumns(state);
        AddRoundKey(state, m_roundKeys.data() + (r * 4U));
    }
    ShiftSubBytes(state);
    AddRoundKey(state, m_roundKeys.data() + (kRounds * 4U));
    std::memcpy(output.data(), state.data(), kBlockBytes);
    secure_zero_bytes(state);
    return Status::ok();
}

Status Aes256Cipher::ApplyCtr(std::span<const std::uint8_t> initialCounterBlock,
                              std::span<const std::uint8_t> input,
                              std::span<std::uint8_t> output) const noexcept
{
    if (!m_keyLoaded || initialCounterBlock.size() != kBlockBytes || output.size() < input.size())
    {
        return !m_keyLoaded ? StatusCode::InvalidState
                            : (output.size() < input.size() ? StatusCode::BufferTooSmall
                                                            : StatusCode::InvalidArgument);
    }
    Block ctr{}, ks{};
    ScopedMemoryZeroizer g1{ctr}, g2{ks};
    std::memcpy(ctr.data(), initialCounterBlock.data(), kBlockBytes);
    for (std::size_t off = 0U; off < input.size(); off += kBlockBytes)
    {
        const auto st = EncryptBlock(ctr, ks);
        if (!st.is_ok())
        {
            return st;
        }
        const std::size_t n =
            (input.size() - off) < kBlockBytes ? (input.size() - off) : kBlockBytes;
        for (std::size_t i = 0U; i < n; ++i)
        {
            output[off + i] = static_cast<std::uint8_t>(input[off + i] ^ ks[i]);
        }
        IncrementCounter(ctr, kNonceBytes);
    }
    return Status::ok();
}

void Aes256Cipher::ComputeGcmTag(std::span<const std::uint8_t> nonce,
                                 std::span<const std::uint8_t> aad,
                                 std::span<const std::uint8_t> ciphertext,
                                 std::span<std::uint8_t, kTagBytes> outTag) const noexcept
{
    Block zero{}, h{}, j0{}, s{}, len{}, mask{};
    ScopedMemoryZeroizer g1{h}, g2{mask}, g3{s}, g4{j0};
    if (!EncryptBlock(zero, h).is_ok())
    {
        secure_zero_bytes(outTag);
        return;
    }
    BuildJ0(nonce, j0);
    GhashUpdate(s, h, aad);
    GhashUpdate(s, h, ciphertext);
    foundation::write_big_endian_u64(len.data(), static_cast<std::uint64_t>(aad.size()) * 8ULL);
    foundation::write_big_endian_u64(len.data() + 8U,
                                     static_cast<std::uint64_t>(ciphertext.size()) * 8ULL);
    GhashUpdate(s, h, len);
    if (!EncryptBlock(j0, mask).is_ok())
    {
        secure_zero_bytes(outTag);
        return;
    }
    for (std::size_t i = 0U; i < kTagBytes; ++i)
    {
        outTag[i] = static_cast<std::uint8_t>(s[i] ^ mask[i]);
    }
}

Status Aes256Cipher::SealGcm(std::span<const std::uint8_t> nonce, std::span<const std::uint8_t> aad,
                             std::span<const std::uint8_t> plaintext,
                             std::span<std::uint8_t> ciphertext,
                             std::span<std::uint8_t, kTagBytes> outTag) const noexcept
{
    if (!m_keyLoaded || nonce.size() != kNonceBytes || ciphertext.size() < plaintext.size())
    {
        return !m_keyLoaded ? StatusCode::InvalidState
                            : (ciphertext.size() < plaintext.size() ? StatusCode::BufferTooSmall
                                                                    : StatusCode::InvalidArgument);
    }
    Block ctr{};
    BuildJ0(nonce, ctr);
    IncrementCounter(ctr, kNonceBytes);
    const auto st = ApplyCtr(ctr, plaintext, ciphertext);
    if (!st.is_ok())
    {
        secure_zero_bytes(ciphertext.subspan(0U, plaintext.size()));
        secure_zero_bytes(outTag);
        return st;
    }
    ComputeGcmTag(nonce, aad, ciphertext.subspan(0U, plaintext.size()), outTag);
    return Status::ok();
}

Status Aes256Cipher::OpenGcm(std::span<const std::uint8_t> nonce, std::span<const std::uint8_t> aad,
                             std::span<const std::uint8_t> ciphertext,
                             std::span<const std::uint8_t> expectedTag,
                             std::span<std::uint8_t> plaintext) const noexcept
{
    if (!m_keyLoaded || nonce.size() != kNonceBytes || expectedTag.size() != kTagBytes ||
        plaintext.size() < ciphertext.size())
    {
        secure_zero_bytes(plaintext);
        return !m_keyLoaded ? StatusCode::InvalidState
                            : (plaintext.size() < ciphertext.size() ? StatusCode::BufferTooSmall
                                                                    : StatusCode::InvalidArgument);
    }
    Block tag{};
    ScopedMemoryZeroizer g{tag};
    ComputeGcmTag(nonce, aad, ciphertext, tag);
    if (!constant_time_equals(tag, expectedTag))
    {
        secure_zero_bytes(plaintext.subspan(0U, ciphertext.size()));
        return StatusCode::AuthenticationFailed;
    }
    Block ctr{};
    BuildJ0(nonce, ctr);
    IncrementCounter(ctr, kNonceBytes);
    const auto st = ApplyCtr(ctr, ciphertext, plaintext);
    if (!st.is_ok())
    {
        secure_zero_bytes(plaintext.subspan(0U, ciphertext.size()));
    }
    return st;
}

} // namespace gbx::api::security
