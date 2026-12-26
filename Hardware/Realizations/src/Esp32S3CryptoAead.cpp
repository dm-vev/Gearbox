/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3CryptoAead.cpp
 *
 * Hardware-backed AES-256-CTR and AES-256-GCM authenticated encryption primitives.
 */

#include "gbx/Hardware/Realizations/Esp32S3CryptoAead.hpp"

#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::hardware::realizations
{
namespace
{

using fnd_u64 = std::uint64_t;

void Gf128Mul(std::array<std::uint8_t, 16U>& x, const std::array<std::uint8_t, 16U>& h) noexcept
{
    std::array<std::uint8_t, 16U> z{};
    std::array<std::uint8_t, 16U> v = h;
    for (std::size_t byteIdx = 0U; byteIdx < 16U; ++byteIdx)
    {
        for (int bit = 7; bit >= 0; --bit)
        {
            const std::uint8_t mask =
                static_cast<std::uint8_t>(0U - ((x[byteIdx] >> static_cast<unsigned>(bit)) & 1U));
            for (std::size_t k = 0U; k < 16U; ++k)
            {
                z[k] = static_cast<std::uint8_t>(z[k] ^ (v[k] & mask));
            }
            const std::uint8_t lsbMask = static_cast<std::uint8_t>(0U - (v[15] & 1U));
            for (std::size_t k = 15U; k > 0U; --k)
            {
                v[k] = static_cast<std::uint8_t>((v[k] >> 1U) | ((v[k - 1U] & 1U) << 7U));
            }
            v[0] = static_cast<std::uint8_t>((v[0] >> 1U) ^ (0xE1U & lsbMask));
        }
    }
    x = z;
}

void GhashUpdate(std::array<std::uint8_t, 16U>& y, const std::array<std::uint8_t, 16U>& h,
                 std::span<const std::uint8_t> data) noexcept
{
    std::size_t off = 0U;
    while (off < data.size())
    {
        const std::size_t chunk = (data.size() - off) >= 16U ? 16U : (data.size() - off);
        for (std::size_t i = 0U; i < chunk; ++i)
        {
            y[i] ^= data[off + i];
        }
        Gf128Mul(y, h);
        off += chunk;
    }
}

void IncrementBe32(std::span<std::uint8_t, 16U> counter) noexcept
{
    const std::uint32_t next = foundation::read_big_endian_u32(counter.data() + 12U) + 1U;
    foundation::write_big_endian_u32(counter.data() + 12U, next);
}

} // namespace

Esp32S3CryptoAead::Esp32S3CryptoAead(Esp32S3CryptoAccel& accel) noexcept
    : m_accel(accel)
{
}

bool Esp32S3CryptoAead::ConstantTimeEqual(std::span<const std::uint8_t> lhs,
                                          std::span<const std::uint8_t> rhs) noexcept
{
    if (lhs.size() != rhs.size())
    {
        return false;
    }
    std::uint8_t diff = 0U;
    for (std::size_t i = 0U; i < lhs.size(); ++i)
    {
        diff = static_cast<std::uint8_t>(diff | (lhs[i] ^ rhs[i]));
    }
    return diff == 0U;
}

void Esp32S3CryptoAead::SecureWipe(std::span<std::uint8_t> bytes) noexcept
{
    volatile std::uint8_t* ptr = bytes.data();
    for (std::size_t i = 0U; i < bytes.size(); ++i)
    {
        ptr[i] = 0U;
    }
}

foundation::Status
Esp32S3CryptoAead::Aes256CtrTransform(std::span<const std::uint8_t, kAes256KeyBytes> key,
                                      std::span<std::uint8_t, kAesBlockBytes> counterBlock,
                                      std::span<const std::uint8_t> input,
                                      std::span<std::uint8_t> output) noexcept
{
    if (output.size() < input.size())
    {
        return foundation::StatusCode::BufferTooSmall;
    }
    std::array<std::uint8_t, kAesBlockBytes> keystream{};
    for (std::size_t off = 0U; off < input.size(); off += kAesBlockBytes)
    {
        if (const auto st = m_accel.Aes256EncryptBlock(key, counterBlock, keystream); !st.is_ok())
        {
            SecureWipe(keystream);
            return st;
        }
        const std::size_t n =
            (input.size() - off) >= kAesBlockBytes ? kAesBlockBytes : (input.size() - off);
        for (std::size_t i = 0U; i < n; ++i)
        {
            output[off + i] = static_cast<std::uint8_t>(input[off + i] ^ keystream[i]);
        }
        IncrementBe32(counterBlock);
    }
    SecureWipe(keystream);
    return foundation::StatusCode::Ok;
}

foundation::Status Esp32S3CryptoAead::ComputeGcmTag(
    std::span<const std::uint8_t, kAes256KeyBytes> key,
    std::span<const std::uint8_t, kGcmNonceBytes> nonce, std::span<const std::uint8_t> aad,
    std::span<const std::uint8_t> ciphertext, std::span<std::uint8_t, kGcmTagBytes> outTag) noexcept
{
    const std::array<std::uint8_t, kAesBlockBytes> zeroBlock{};
    std::array<std::uint8_t, kAesBlockBytes> hashSubkey{};
    std::array<std::uint8_t, kAesBlockBytes> j0{};
    std::array<std::uint8_t, kAesBlockBytes> s0{};
    std::memcpy(j0.data(), nonce.data(), kGcmNonceBytes);
    j0[15] = 1U;
    if (const auto st = m_accel.Aes256EncryptBlock(key, zeroBlock, hashSubkey); !st.is_ok())
    {
        return st;
    }
    if (const auto st = m_accel.Aes256EncryptBlock(key, j0, s0); !st.is_ok())
    {
        SecureWipe(hashSubkey);
        return st;
    }

    std::array<std::uint8_t, kAesBlockBytes> y{};
    GhashUpdate(y, hashSubkey, aad);
    GhashUpdate(y, hashSubkey, ciphertext);
    std::array<std::uint8_t, kAesBlockBytes> lenBlock{};
    foundation::write_big_endian_u64(lenBlock.data(), static_cast<fnd_u64>(aad.size()) * 8ULL);
    foundation::write_big_endian_u64(lenBlock.data() + 8U,
                                     static_cast<fnd_u64>(ciphertext.size()) * 8ULL);
    GhashUpdate(y, hashSubkey, lenBlock);
    for (std::size_t i = 0U; i < kGcmTagBytes; ++i)
    {
        outTag[i] = static_cast<std::uint8_t>(y[i] ^ s0[i]);
    }
    SecureWipe(hashSubkey);
    SecureWipe(s0);
    return foundation::StatusCode::Ok;
}

foundation::Status Esp32S3CryptoAead::Aes256GcmSeal(
    std::span<const std::uint8_t, kAes256KeyBytes> key,
    std::span<const std::uint8_t, kGcmNonceBytes> nonce, std::span<const std::uint8_t> aad,
    std::span<const std::uint8_t> plaintext, std::span<std::uint8_t> outCiphertext,
    std::span<std::uint8_t, kGcmTagBytes> outTag) noexcept
{
    if (outCiphertext.size() < plaintext.size())
    {
        return foundation::StatusCode::BufferTooSmall;
    }
    std::array<std::uint8_t, kAesBlockBytes> ctr{};
    std::memcpy(ctr.data(), nonce.data(), kGcmNonceBytes);
    ctr[15] = 2U;
    if (const auto st = Aes256CtrTransform(key, ctr, plaintext, outCiphertext); !st.is_ok())
    {
        return st;
    }
    return ComputeGcmTag(key, nonce, aad, outCiphertext.subspan(0U, plaintext.size()), outTag);
}

foundation::Status
Esp32S3CryptoAead::Aes256GcmOpen(std::span<const std::uint8_t, kAes256KeyBytes> key,
                                 std::span<const std::uint8_t, kGcmNonceBytes> nonce,
                                 std::span<const std::uint8_t> aad,
                                 std::span<const std::uint8_t> ciphertext,
                                 std::span<const std::uint8_t, kGcmTagBytes> expectedTag,
                                 std::span<std::uint8_t> outPlaintext) noexcept
{
    if (outPlaintext.size() < ciphertext.size())
    {
        return foundation::StatusCode::BufferTooSmall;
    }
    std::array<std::uint8_t, kGcmTagBytes> calcTag{};
    if (const auto st = ComputeGcmTag(key, nonce, aad, ciphertext, calcTag); !st.is_ok())
    {
        SecureWipe(outPlaintext.subspan(0U, ciphertext.size()));
        return st;
    }
    if (!ConstantTimeEqual(calcTag, expectedTag))
    {
        SecureWipe(calcTag);
        SecureWipe(outPlaintext.subspan(0U, ciphertext.size()));
        return foundation::StatusCode::AuthenticationFailed;
    }
    SecureWipe(calcTag);
    std::array<std::uint8_t, kAesBlockBytes> ctr{};
    std::memcpy(ctr.data(), nonce.data(), kGcmNonceBytes);
    ctr[15] = 2U;
    return Aes256CtrTransform(key, ctr, ciphertext, outPlaintext);
}

} // namespace gbx::hardware::realizations
