/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — API Kit (World1)
 * Module: GbxApiNetworking
 * File:   X25519Agreement.cpp
 *
 * Portable Layer 2 constant-time RFC 7748 X25519 elliptic-curve Diffie-Hellman.
 */

#include "gbx/Api/Networking/X25519Agreement.hpp"

#include <array>
#include <cstring>

#include "gbx/Api/Security/SecureBuffer.hpp"

namespace gbx::api::networking
{
namespace
{

using Fe = std::array<std::int64_t, 16U>;

constexpr Fe kA24{0xDB41, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
constexpr std::array<std::uint8_t, 32U> kBasePoint{9U};

void Carry(Fe& o) noexcept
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

void Sel(Fe& p, Fe& q, std::int64_t bit) noexcept
{
    const std::int64_t mask = ~(bit - 1LL);
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        const std::int64_t t = mask & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

void Add(Fe& o, const Fe& a, const Fe& b) noexcept
{
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        o[i] = a[i] + b[i];
    }
}

void Sub(Fe& o, const Fe& a, const Fe& b) noexcept
{
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        o[i] = a[i] - b[i];
    }
}

void Mul(Fe& o, const Fe& a, const Fe& b) noexcept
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

void Inv(Fe& o, const Fe& i) noexcept
{
    Fe c = i;
    for (int bit = 253; bit >= 0; --bit)
    {
        Mul(c, c, c);
        if (bit != 2 && bit != 4)
        {
            Mul(c, c, i);
        }
    }
    o = c;
}

void ScalarMult(std::span<const std::uint8_t, 32U> scalar, std::span<const std::uint8_t, 32U> point,
                std::span<std::uint8_t, 32U> outPoint) noexcept
{
    std::array<std::uint8_t, 32U> z{};
    security::ScopedMemoryZeroizer zGuard{z};
    std::memcpy(z.data(), scalar.data(), 32U);
    z[0] = static_cast<std::uint8_t>(z[0] & 248U);
    z[31] = static_cast<std::uint8_t>((z[31] & 127U) | 64U);

    Fe x{};
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        x[i] = static_cast<std::int64_t>(point[2U * i]) +
               (static_cast<std::int64_t>(point[(2U * i) + 1U]) << 8U);
    }
    x[15] &= 0x7FFFLL;

    Fe a{1};
    Fe b = x;
    Fe c{};
    Fe d{1};
    Fe e{};
    Fe f{};
    for (int pos = 254; pos >= 0; --pos)
    {
        const std::int64_t bit =
            static_cast<std::int64_t>((z[static_cast<std::size_t>(pos >> 3)] >> (pos & 7)) & 1U);
        Sel(a, b, bit);
        Sel(c, d, bit);
        Add(e, a, c);
        Sub(a, a, c);
        Add(c, b, d);
        Sub(b, b, d);
        Mul(d, e, e);
        Mul(f, a, a);
        Mul(a, c, a);
        Mul(c, b, e);
        Add(e, a, c);
        Sub(a, a, c);
        Mul(b, a, a);
        Sub(c, d, f);
        Mul(a, c, kA24);
        Add(a, a, d);
        Mul(c, c, a);
        Mul(a, d, f);
        Mul(d, b, x);
        Mul(b, e, e);
        Sel(a, b, bit);
        Sel(c, d, bit);
    }
    Inv(c, c);
    Mul(a, a, c);
    Carry(a);
    Carry(a);
    Carry(a);
    Fe m{};
    for (int pass = 0; pass < 2; ++pass)
    {
        m[0] = a[0] - 0xFFEDLL;
        for (std::size_t i = 1U; i < 15U; ++i)
        {
            m[i] = a[i] - 0xFFFFLL - ((m[i - 1U] >> 16U) & 1LL);
            m[i - 1U] &= 0xFFFFLL;
        }
        m[15] = a[15] - 0x7FFFLL - ((m[14] >> 16U) & 1LL);
        const std::int64_t borrow = (m[15] >> 16U) & 1LL;
        m[14] &= 0xFFFFLL;
        Sel(a, m, 1LL - borrow);
    }
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        outPoint[2U * i] = static_cast<std::uint8_t>(a[i] & 0xFFLL);
        outPoint[(2U * i) + 1U] = static_cast<std::uint8_t>((a[i] >> 8U) & 0xFFLL);
    }
}

} // namespace

foundation::Status
X25519Agreement::DerivePublicKey(std::span<const std::uint8_t, kKeyBytes> privateScalar,
                                 std::span<std::uint8_t, kKeyBytes> outPublicKey) noexcept
{
    ScalarMult(privateScalar, kBasePoint, outPublicKey);
    return foundation::StatusCode::Ok;
}

foundation::Status
X25519Agreement::ComputeSharedSecret(std::span<const std::uint8_t, kKeyBytes> ourPrivateScalar,
                                     std::span<const std::uint8_t, kKeyBytes> peerPublicKey,
                                     std::span<std::uint8_t, kKeyBytes> outSharedSecret) noexcept
{
    ScalarMult(ourPrivateScalar, peerPublicKey, outSharedSecret);
    std::uint8_t acc = 0U;
    for (const std::uint8_t b : outSharedSecret)
    {
        acc = static_cast<std::uint8_t>(acc | b);
    }
    return (acc != 0U) ? foundation::StatusCode::Ok : foundation::StatusCode::AuthenticationFailed;
}

} // namespace gbx::api::networking
