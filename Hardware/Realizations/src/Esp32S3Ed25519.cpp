/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Ed25519.cpp
 *
 * Freestanding RFC 8032 Ed25519 key derivation, signing, and signature verification.
 */

#include "gbx/Hardware/Realizations/Esp32S3Ed25519.hpp"

#include <array>
#include <cstring>

#include "gbx/Hardware/Realizations/Esp32S3CryptoAead.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Curve25519.hpp"

namespace gbx::hardware::realizations
{
namespace
{

using Fe = Field25519::Elem;
using Point = std::array<Fe, 4U>;

// Curve constants for twisted Edwards curve -x^2 + y^2 = 1 + d*x^2*y^2 mod (2^255 - 19).
constexpr Fe kD{0x78A3, 0x1359, 0x4DCA, 0x75EB, 0xD8AB, 0x4141, 0x0A4D, 0x0070,
                0xE898, 0x7779, 0x4079, 0x8CC7, 0xFE73, 0x2B6F, 0x6CEE, 0x5203};
constexpr Fe kD2{0xF159, 0x26B2, 0x9B94, 0xEBD6, 0xB156, 0x8283, 0x149A, 0x00E0,
                 0xD130, 0xEEF3, 0x80F2, 0x198E, 0xFCE7, 0x56DF, 0xD9DC, 0x2406};
constexpr Fe kSqrtM1{0xA0B0, 0x4A0E, 0x1B27, 0xC4EE, 0xE478, 0xAD2F, 0x1806, 0x2F43,
                     0xD7A7, 0x3DFB, 0x0099, 0x2B4D, 0xDF0B, 0x4FC1, 0x2480, 0x2B83};
constexpr Fe kBaseX{0xD51A, 0x8F25, 0x2D60, 0xC956, 0xA7B2, 0x9525, 0xC760, 0x692C,
                    0xDC5C, 0xFDD6, 0xE231, 0xC0A4, 0x53FE, 0xCD6E, 0x36D3, 0x2169};
constexpr Fe kBaseY{0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666,
                    0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666};

constexpr std::array<std::uint8_t, 32U> kGroupOrderL{
    0xED, 0xD3, 0xF5, 0x5C, 0x1A, 0x63, 0x12, 0x58, 0xD6, 0x9C, 0xF7, 0xA2, 0xDE, 0xF9, 0xDE, 0x14,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10,
};

void CSwapPoint(Point& p, Point& q, std::int64_t bit) noexcept
{
    for (std::size_t i = 0U; i < 4U; ++i)
    {
        Field25519::Sel(p[i], q[i], bit);
    }
}

void AddPoint(Point& p, const Point& q) noexcept
{
    Fe a{};
    Fe b{};
    Fe c{};
    Fe d{};
    Fe e{};
    Fe f{};
    Fe g{};
    Fe h{};
    Fe t{};
    Field25519::Sub(a, p[1], p[0]);
    Field25519::Sub(t, q[1], q[0]);
    Field25519::Mul(a, a, t);
    Field25519::Add(b, p[0], p[1]);
    Field25519::Add(t, q[0], q[1]);
    Field25519::Mul(b, b, t);
    Field25519::Mul(c, p[3], q[3]);
    Field25519::Mul(c, c, kD2);
    Field25519::Mul(d, p[2], q[2]);
    Field25519::Add(d, d, d);
    Field25519::Sub(e, b, a);
    Field25519::Sub(f, d, c);
    Field25519::Add(g, d, c);
    Field25519::Add(h, b, a);
    Field25519::Mul(p[0], e, f);
    Field25519::Mul(p[1], h, g);
    Field25519::Mul(p[2], g, f);
    Field25519::Mul(p[3], e, h);
}

void ScalarMultPoint(Point& p, Point q, std::span<const std::uint8_t, 32U> s) noexcept
{
    p[0] = Field25519::kZero;
    p[1] = Field25519::kOne;
    p[2] = Field25519::kOne;
    p[3] = Field25519::kZero;
    for (int i = 255; i >= 0; --i)
    {
        const std::int64_t b =
            static_cast<std::int64_t>((s[static_cast<std::size_t>(i >> 3)] >> (i & 7)) & 1U);
        CSwapPoint(p, q, b);
        AddPoint(q, p);
        AddPoint(p, p);
        CSwapPoint(p, q, b);
    }
}

void ScalarMultBase(Point& p, std::span<const std::uint8_t, 32U> s) noexcept
{
    Point base{};
    base[0] = kBaseX;
    base[1] = kBaseY;
    base[2] = Field25519::kOne;
    Field25519::Mul(base[3], kBaseX, kBaseY);
    ScalarMultPoint(p, base, s);
}

void PackPoint(std::span<std::uint8_t, 32U> out, const Point& p) noexcept
{
    Fe zi{};
    Fe tx{};
    Fe ty{};
    Field25519::Inv(zi, p[2]);
    Field25519::Mul(tx, p[0], zi);
    Field25519::Mul(ty, p[1], zi);
    Field25519::Pack(out, ty);
    out[31] = static_cast<std::uint8_t>(out[31] ^ (Field25519::ParityBit(tx) << 7U));
}

[[nodiscard]] bool UnpackNegPoint(Point& r, std::span<const std::uint8_t, 32U> p) noexcept
{
    Fe t{};
    Fe chk{};
    Fe num{};
    Fe den{};
    Fe den2{};
    Fe den4{};
    Fe den6{};
    r[2] = Field25519::kOne;
    Field25519::Unpack(r[1], p);
    Field25519::Sq(num, r[1]);
    Field25519::Mul(den, num, kD);
    Field25519::Sub(num, num, r[2]);
    Field25519::Add(den, r[2], den);
    Field25519::Sq(den2, den);
    Field25519::Sq(den4, den2);
    Field25519::Mul(den6, den4, den2);
    Field25519::Mul(t, den6, num);
    Field25519::Mul(t, t, den);
    Field25519::Pow2523(t, t);
    Field25519::Mul(t, t, num);
    Field25519::Mul(t, t, den);
    Field25519::Mul(t, t, den);
    Field25519::Mul(r[0], t, den);

    Field25519::Sq(chk, r[0]);
    Field25519::Mul(chk, chk, den);
    if (!Field25519::Equals(chk, num))
    {
        Field25519::Mul(r[0], r[0], kSqrtM1);
    }
    Field25519::Sq(chk, r[0]);
    Field25519::Mul(chk, chk, den);
    if (!Field25519::Equals(chk, num))
    {
        return false;
    }
    if (Field25519::ParityBit(r[0]) == static_cast<std::uint8_t>(p[31] >> 7U))
    {
        Field25519::Sub(r[0], Field25519::kZero, r[0]);
    }
    Field25519::Mul(r[3], r[0], r[1]);
    return true;
}

void ModL(std::span<std::uint8_t, 32U> out, std::array<std::int64_t, 64U>& x) noexcept
{
    for (std::size_t i = 63U; i >= 32U; --i)
    {
        std::int64_t carry = 0;
        const std::size_t k = i - 12U;
        for (std::size_t j = i - 32U; j < k; ++j)
        {
            x[j] += carry - 16LL * x[i] * static_cast<std::int64_t>(kGroupOrderL[j - (i - 32U)]);
            carry = (x[j] + 128LL) >> 8U;
            x[j] -= carry * 256LL;
        }
        x[k] += carry;
        x[i] = 0;
    }
    std::int64_t carry = 0;
    for (std::size_t j = 0U; j < 32U; ++j)
    {
        x[j] += carry - (x[31] >> 4U) * static_cast<std::int64_t>(kGroupOrderL[j]);
        carry = x[j] >> 8U;
        x[j] &= 255LL;
    }
    for (std::size_t j = 0U; j < 32U; ++j)
    {
        x[j] -= carry * static_cast<std::int64_t>(kGroupOrderL[j]);
    }
    for (std::size_t i = 0U; i < 32U; ++i)
    {
        x[i + 1U] += x[i] >> 8U;
        out[i] = static_cast<std::uint8_t>(x[i] & 255LL);
    }
}

void Reduce64ModL(std::span<std::uint8_t, 64U> r) noexcept
{
    std::array<std::int64_t, 64U> x{};
    for (std::size_t i = 0U; i < 64U; ++i)
    {
        x[i] = static_cast<std::int64_t>(r[i]);
    }
    ModL(std::span<std::uint8_t, 32U>{r.data(), 32U}, x);
}

[[nodiscard]] bool IsScalarCanonical(std::span<const std::uint8_t, 32U> s) noexcept
{
    for (int i = 31; i >= 0; --i)
    {
        const auto idx = static_cast<std::size_t>(i);
        if (s[idx] < kGroupOrderL[idx])
        {
            return true;
        }
        if (s[idx] > kGroupOrderL[idx])
        {
            return false;
        }
    }
    return false;
}

} // namespace

foundation::Status
Esp32S3Ed25519::KeypairFromSeed(std::span<const std::uint8_t, kSeedBytes> seed,
                                std::span<std::uint8_t, kPublicKeyBytes> outPublicKey,
                                std::span<std::uint8_t, kPrivateKeyBytes> outPrivateKey) noexcept
{
    std::array<std::uint8_t, 64U> d{};
    if (const auto st = Esp32S3CryptoAead::Sha512Digest(seed, d); !st.is_ok())
    {
        return st;
    }
    d[0] = static_cast<std::uint8_t>(d[0] & 248U);
    d[31] = static_cast<std::uint8_t>((d[31] & 127U) | 64U);

    Point p{};
    ScalarMultBase(p, std::span<const std::uint8_t, 64U>{d}.first<32U>());
    PackPoint(outPublicKey, p);
    std::memcpy(outPrivateKey.data(), seed.data(), kSeedBytes);
    std::memcpy(outPrivateKey.data() + kSeedBytes, outPublicKey.data(), kPublicKeyBytes);
    Esp32S3CryptoAead::SecureWipe(d);
    return foundation::StatusCode::Ok;
}

foundation::Status
Esp32S3Ed25519::Sign(std::span<const std::uint8_t, kPrivateKeyBytes> privateKey,
                     std::span<const std::uint8_t> message,
                     std::span<std::uint8_t, kSignatureBytes> outSignature) noexcept
{
    std::array<std::uint8_t, 64U> d{};
    if (const auto st = Esp32S3CryptoAead::Sha512Digest(privateKey.subspan(0U, 32U), d);
        !st.is_ok())
    {
        return st;
    }
    d[0] = static_cast<std::uint8_t>(d[0] & 248U);
    d[31] = static_cast<std::uint8_t>((d[31] & 127U) | 64U);

    std::array<std::uint8_t, 64U> r{};
    const std::array<std::span<const std::uint8_t>, 2U> rParts{
        std::span<const std::uint8_t>{d.data() + 32U, 32U}, message};
    if (const auto st = Esp32S3CryptoAead::Sha512DigestParts(rParts, r); !st.is_ok())
    {
        Esp32S3CryptoAead::SecureWipe(d);
        return st;
    }
    Reduce64ModL(r);

    Point p{};
    ScalarMultBase(p, std::span<const std::uint8_t, 64U>{r}.first<32U>());
    PackPoint(outSignature.first<32U>(), p);

    std::array<std::uint8_t, 64U> hram{};
    const std::array<std::span<const std::uint8_t>, 3U> hParts{
        std::span<const std::uint8_t>{outSignature.data(), 32U},
        std::span<const std::uint8_t>{privateKey.data() + 32U, 32U}, message};
    if (const auto st = Esp32S3CryptoAead::Sha512DigestParts(hParts, hram); !st.is_ok())
    {
        Esp32S3CryptoAead::SecureWipe(d);
        Esp32S3CryptoAead::SecureWipe(r);
        return st;
    }
    Reduce64ModL(hram);

    std::array<std::int64_t, 64U> x{};
    for (std::size_t i = 0U; i < 32U; ++i)
    {
        x[i] = static_cast<std::int64_t>(r[i]);
    }
    for (std::size_t i = 0U; i < 32U; ++i)
    {
        for (std::size_t j = 0U; j < 32U; ++j)
        {
            x[i + j] += static_cast<std::int64_t>(hram[i]) * static_cast<std::int64_t>(d[j]);
        }
    }
    ModL(outSignature.subspan<32U, 32U>(), x);
    Esp32S3CryptoAead::SecureWipe(d);
    Esp32S3CryptoAead::SecureWipe(r);
    return foundation::StatusCode::Ok;
}

foundation::Status
Esp32S3Ed25519::Verify(std::span<const std::uint8_t, kPublicKeyBytes> publicKey,
                       std::span<const std::uint8_t> message,
                       std::span<const std::uint8_t, kSignatureBytes> signature) noexcept
{
    if (!IsScalarCanonical(signature.subspan<32U, 32U>()))
    {
        return foundation::StatusCode::AuthenticationFailed;
    }
    Point p{};
    if (!UnpackNegPoint(p, publicKey))
    {
        return foundation::StatusCode::AuthenticationFailed;
    }

    std::array<std::uint8_t, 64U> h{};
    const std::array<std::span<const std::uint8_t>, 3U> hParts{
        std::span<const std::uint8_t>{signature.data(), 32U}, publicKey, message};
    if (const auto st = Esp32S3CryptoAead::Sha512DigestParts(hParts, h); !st.is_ok())
    {
        return st;
    }
    Reduce64ModL(h);

    Point q{};
    Point sB{};
    ScalarMultPoint(q, p, std::span<const std::uint8_t, 64U>{h}.first<32U>());
    ScalarMultBase(sB, signature.subspan<32U, 32U>());
    AddPoint(sB, q);

    std::array<std::uint8_t, 32U> checkR{};
    PackPoint(checkR, sB);
    return Esp32S3CryptoAead::ConstantTimeEqual(checkR, signature.subspan(0U, 32U))
               ? foundation::StatusCode::Ok
               : foundation::StatusCode::AuthenticationFailed;
}

} // namespace gbx::hardware::realizations
