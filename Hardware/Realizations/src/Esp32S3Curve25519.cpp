/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Curve25519.cpp
 *
 * Constant-time GF(2^255-19) field arithmetic and RFC 7748 X25519 key agreement.
 */

#include "gbx/Hardware/Realizations/Esp32S3Curve25519.hpp"

#include <cstring>

namespace gbx::hardware::realizations
{
namespace
{

constexpr Field25519::Elem kA24{0xDB41, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
constexpr std::array<std::uint8_t, 32U> kBasePointU{9U};

} // namespace

void Field25519::Carry(Elem& o) noexcept
{
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        o[i] += 65536LL;
        const std::int64_t c = o[i] >> 16U;
        if (i < 15U)
        {
            o[i + 1U] += (c - 1LL);
        }
        else
        {
            o[0] += 38LL * (c - 1LL);
        }
        o[i] -= c * 65536LL;
    }
}

void Field25519::Sel(Elem& p, Elem& q, std::int64_t bit) noexcept
{
    const std::int64_t mask = ~(bit - 1LL);
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        const std::int64_t t = mask & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

void Field25519::Add(Elem& o, const Elem& a, const Elem& b) noexcept
{
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        o[i] = a[i] + b[i];
    }
}

void Field25519::Sub(Elem& o, const Elem& a, const Elem& b) noexcept
{
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        o[i] = a[i] - b[i];
    }
}

void Field25519::Mul(Elem& o, const Elem& a, const Elem& b) noexcept
{
    std::array<std::int64_t, 31U> t{};
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        for (std::size_t j = 0U; j < 16U; ++j)
        {
            t[i + j] += a[i] * b[j];
        }
    }
    for (std::size_t i = 0U; i < 15U; ++i)
    {
        t[i] += 38LL * t[i + 16U];
    }
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        o[i] = t[i];
    }
    Carry(o);
    Carry(o);
}

void Field25519::Sq(Elem& o, const Elem& a) noexcept
{
    Mul(o, a, a);
}

void Field25519::Inv(Elem& o, const Elem& i) noexcept
{
    Elem c = i;
    for (int bit = 253; bit >= 0; --bit)
    {
        Sq(c, c);
        if (bit != 2 && bit != 4)
        {
            Mul(c, c, i);
        }
    }
    o = c;
}

void Field25519::Pow2523(Elem& o, const Elem& i) noexcept
{
    Elem c = i;
    for (int bit = 250; bit >= 0; --bit)
    {
        Sq(c, c);
        if (bit != 1)
        {
            Mul(c, c, i);
        }
    }
    o = c;
}

void Field25519::Unpack(Elem& o, std::span<const std::uint8_t, 32U> n) noexcept
{
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        o[i] = static_cast<std::int64_t>(n[2U * i]) +
               (static_cast<std::int64_t>(n[(2U * i) + 1U]) << 8U);
    }
    o[15] &= 0x7FFFLL;
}

void Field25519::Pack(std::span<std::uint8_t, 32U> o, const Elem& n) noexcept
{
    Elem t = n;
    Carry(t);
    Carry(t);
    Carry(t);
    Elem m{};
    for (int pass = 0; pass < 2; ++pass)
    {
        m[0] = t[0] - 0xFFEDLL;
        for (std::size_t i = 1U; i < 15U; ++i)
        {
            m[i] = t[i] - 0xFFFFLL - ((m[i - 1U] >> 16U) & 1LL);
            m[i - 1U] &= 0xFFFFLL;
        }
        m[15] = t[15] - 0x7FFFLL - ((m[14] >> 16U) & 1LL);
        const std::int64_t borrow = (m[15] >> 16U) & 1LL;
        m[14] &= 0xFFFFLL;
        Sel(t, m, 1LL - borrow);
    }
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        o[2U * i] = static_cast<std::uint8_t>(t[i] & 0xFFLL);
        o[(2U * i) + 1U] = static_cast<std::uint8_t>((t[i] >> 8U) & 0xFFLL);
    }
}

std::uint8_t Field25519::ParityBit(const Elem& a) noexcept
{
    std::array<std::uint8_t, 32U> d{};
    Pack(d, a);
    return static_cast<std::uint8_t>(d[0] & 1U);
}

bool Field25519::Equals(const Elem& a, const Elem& b) noexcept
{
    std::array<std::uint8_t, 32U> pa{};
    std::array<std::uint8_t, 32U> pb{};
    Pack(pa, a);
    Pack(pb, b);
    std::uint8_t diff = 0U;
    for (std::size_t i = 0U; i < 32U; ++i)
    {
        diff = static_cast<std::uint8_t>(diff | (pa[i] ^ pb[i]));
    }
    return diff == 0U;
}

foundation::Status
Esp32S3Curve25519::X25519ScalarMult(std::span<const std::uint8_t, kKeyBytes> scalar,
                                    std::span<const std::uint8_t, kKeyBytes> point,
                                    std::span<std::uint8_t, kKeyBytes> outPoint) noexcept
{
    std::array<std::uint8_t, 32U> z{};
    std::memcpy(z.data(), scalar.data(), 32U);
    z[0] = static_cast<std::uint8_t>(z[0] & 248U);
    z[31] = static_cast<std::uint8_t>((z[31] & 127U) | 64U);

    Field25519::Elem x{};
    Field25519::Unpack(x, point);
    Field25519::Elem a = Field25519::kOne;
    Field25519::Elem b = x;
    Field25519::Elem c = Field25519::kZero;
    Field25519::Elem d = Field25519::kOne;
    Field25519::Elem e{};
    Field25519::Elem f{};

    for (int pos = 254; pos >= 0; --pos)
    {
        const std::int64_t bit =
            static_cast<std::int64_t>((z[static_cast<std::size_t>(pos >> 3)] >> (pos & 7)) & 1U);
        Field25519::Sel(a, b, bit);
        Field25519::Sel(c, d, bit);
        Field25519::Add(e, a, c);
        Field25519::Sub(a, a, c);
        Field25519::Add(c, b, d);
        Field25519::Sub(b, b, d);
        Field25519::Sq(d, e);
        Field25519::Sq(f, a);
        Field25519::Mul(a, c, a);
        Field25519::Mul(c, b, e);
        Field25519::Add(e, a, c);
        Field25519::Sub(a, a, c);
        Field25519::Sq(b, a);
        Field25519::Sub(c, d, f);
        Field25519::Mul(a, c, kA24);
        Field25519::Add(a, a, d);
        Field25519::Mul(c, c, a);
        Field25519::Mul(a, d, f);
        Field25519::Mul(d, b, x);
        Field25519::Sq(b, e);
        Field25519::Sel(a, b, bit);
        Field25519::Sel(c, d, bit);
    }

    Field25519::Inv(c, c);
    Field25519::Mul(a, a, c);
    Field25519::Pack(outPoint, a);
    return foundation::StatusCode::Ok;
}

foundation::Status
Esp32S3Curve25519::X25519DerivePublic(std::span<const std::uint8_t, kKeyBytes> privateScalar,
                                      std::span<std::uint8_t, kKeyBytes> outPublicKey) noexcept
{
    return X25519ScalarMult(privateScalar, kBasePointU, outPublicKey);
}

foundation::Status
Esp32S3Curve25519::X25519SharedSecret(std::span<const std::uint8_t, kKeyBytes> ourPrivateScalar,
                                      std::span<const std::uint8_t, kKeyBytes> peerPublicKey,
                                      std::span<std::uint8_t, kKeyBytes> outSharedSecret) noexcept
{
    if (const auto st = X25519ScalarMult(ourPrivateScalar, peerPublicKey, outSharedSecret);
        !st.is_ok())
    {
        return st;
    }
    std::uint8_t acc = 0U;
    for (const std::uint8_t byte : outSharedSecret)
    {
        acc = static_cast<std::uint8_t>(acc | byte);
    }
    if (acc == 0U)
    {
        return foundation::StatusCode::AuthenticationFailed;
    }
    return foundation::StatusCode::Ok;
}

} // namespace gbx::hardware::realizations
