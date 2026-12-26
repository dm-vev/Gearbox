/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   BootEd25519.cpp
 *
 * Compact freestanding RFC 8032 Ed25519 signature verifier (TweetNaCl GF(2^255-19)
 * field & extended twisted Edwards coordinates, canonical `S < L` check).
 */

#include "gbx/Bootloader/BootEd25519.hpp"

#include <cstring>

namespace gbx::bootloader
{
namespace
{

using Gf = std::int64_t[16];

constexpr Gf kGf0{}, kGf1{1};
constexpr Gf kD{0x78A3, 0x1359, 0x4DCA, 0x75EB, 0xD8AB, 0x4141, 0x0A4D, 0x0070,
                0xE898, 0x7779, 0x4079, 0x8CC7, 0xFE73, 0x2B6F, 0x6CEE, 0x5203};
constexpr Gf kD2{0xF159, 0x26B2, 0x9B94, 0xEBD6, 0xB156, 0x8283, 0x149A, 0x00E0,
                 0xD130, 0xEEF3, 0x80F2, 0x198E, 0xFCE7, 0x56DF, 0xD9DC, 0x2406};
constexpr Gf kX{0xD51A, 0x8F25, 0x2D60, 0xC956, 0xA7B2, 0x9525, 0xC760, 0x692C,
                0xDC5C, 0xFDD6, 0xE231, 0xC0A4, 0x53FE, 0xCD6E, 0x36D3, 0x2169};
constexpr Gf kY{0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666,
                0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666};
constexpr Gf kI{0xA0B0, 0x4A0E, 0x1B27, 0xC4EE, 0xE478, 0xAD2F, 0x1806, 0x2F43,
                0xD7A7, 0x3DFB, 0x0099, 0x2B4D, 0xDF0B, 0x4FC1, 0x2480, 0x2B83};

void SetGf(Gf r, const Gf a) noexcept
{
    std::memcpy(r, a, sizeof(Gf));
}

void Car25519(Gf o) noexcept
{
    for (int i = 0; i < 16; ++i)
    {
        o[i] += (1LL << 16);
        const std::int64_t c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c << 16;
    }
}
void Sel25519(Gf p, Gf q, std::int64_t b) noexcept
{
    const std::int64_t c = ~(b - 1);
    for (int i = 0; i < 16; ++i)
    {
        const std::int64_t t = c & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}
void Pack25519(u8 o[32], const Gf n) noexcept
{
    Gf m{}, t{};
    SetGf(t, n);
    Car25519(t);
    Car25519(t);
    Car25519(t);
    for (int j = 0; j < 2; ++j)
    {
        m[0] = t[0] - 0xFFED;
        for (int i = 1; i < 15; ++i)
        {
            m[i] = t[i] - 0xFFFF - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xFFFF;
        }
        m[15] = t[15] - 0x7FFF - ((m[14] >> 16) & 1);
        const std::int64_t b = (m[15] >> 16) & 1;
        m[14] &= 0xFFFF;
        Sel25519(t, m, 1 - b);
    }
    for (int i = 0; i < 16; ++i)
    {
        o[2 * i] = static_cast<u8>(t[i] & 0xFF);
        o[2 * i + 1] = static_cast<u8>(t[i] >> 8);
    }
}
void Unpack25519(Gf o, const u8 n[32]) noexcept
{
    for (int i = 0; i < 16; ++i)
    {
        o[i] = static_cast<std::int64_t>(n[2 * i]) + (static_cast<std::int64_t>(n[2 * i + 1]) << 8);
    }
    o[15] &= 0x7FFF;
}

void AddSubGf(Gf o, const Gf a, const Gf b, bool sub) noexcept
{
    for (int i = 0; i < 16; ++i)
    {
        o[i] = sub ? (a[i] - b[i]) : (a[i] + b[i]);
    }
}
void A(Gf o, const Gf a, const Gf b) noexcept
{
    AddSubGf(o, a, b, false);
}
void Z(Gf o, const Gf a, const Gf b) noexcept
{
    AddSubGf(o, a, b, true);
}

void M(Gf o, const Gf a, const Gf b) noexcept
{
    std::int64_t t[31]{};
    for (int i = 0; i < 16; ++i)
    {
        for (int j = 0; j < 16; ++j)
        {
            t[i + j] += a[i] * b[j];
        }
    }
    for (int i = 0; i < 15; ++i)
    {
        t[i] += 38 * t[i + 16];
    }
    for (int i = 0; i < 16; ++i)
    {
        o[i] = t[i];
    }
    Car25519(o);
    Car25519(o);
}

void PowIter(Gf o, const Gf i, int top, int skipA, int skipB) noexcept
{
    Gf c{};
    SetGf(c, i);
    for (int a = top; a >= 0; --a)
    {
        M(c, c, c);
        if (a != skipA && a != skipB)
        {
            M(c, c, i);
        }
    }
    SetGf(o, c);
}

[[nodiscard]] bool Neq25519(const Gf a, const Gf b) noexcept
{
    u8 c[32]{}, d[32]{};
    Pack25519(c, a);
    Pack25519(d, b);
    u8 diff = 0U;
    for (int i = 0; i < 32; ++i)
    {
        diff |= static_cast<u8>(c[i] ^ d[i]);
    }
    return diff != 0U;
}

[[nodiscard]] u8 Par25519(const Gf a) noexcept
{
    u8 d[32]{};
    Pack25519(d, a);
    return static_cast<u8>(d[0] & 1U);
}

void AddPoint(Gf p[4], Gf q[4]) noexcept
{
    Gf a{}, b{}, c{}, d{}, e{}, f{}, g{}, h{}, t{};
    Z(a, p[1], p[0]);
    Z(t, q[1], q[0]);
    M(a, a, t);
    A(b, p[0], p[1]);
    A(t, q[0], q[1]);
    M(b, b, t);
    M(c, p[3], q[3]);
    M(c, c, kD2);
    M(d, p[2], q[2]);
    A(d, d, d);
    Z(e, b, a);
    Z(f, d, c);
    A(g, d, c);
    A(h, b, a);
    M(p[0], e, f);
    M(p[1], h, g);
    M(p[2], g, f);
    M(p[3], e, h);
}

void Cswap(Gf p[4], Gf q[4], u8 b) noexcept
{
    for (int i = 0; i < 4; ++i)
    {
        Sel25519(p[i], q[i], b);
    }
}

void ScalarMult(Gf p[4], Gf q[4], const u8* s) noexcept
{
    SetGf(p[0], kGf0);
    SetGf(p[1], kGf1);
    SetGf(p[2], kGf1);
    SetGf(p[3], kGf0);
    for (int i = 255; i >= 0; --i)
    {
        const u8 b = static_cast<u8>((s[i / 8] >> (i & 7)) & 1U);
        Cswap(p, q, b);
        AddPoint(q, p);
        AddPoint(p, p);
        Cswap(p, q, b);
    }
}

void PackPoint(u8 r[32], Gf p[4]) noexcept
{
    Gf tx{}, ty{}, zi{};
    PowIter(zi, p[2], 253, 2, 4);
    M(tx, p[0], zi);
    M(ty, p[1], zi);
    Pack25519(r, ty);
    r[31] ^= static_cast<u8>(Par25519(tx) << 7U);
}

[[nodiscard]] bool UnpackNeg(Gf r[4], const u8 p[32]) noexcept
{
    Gf t{}, chk{}, num{}, den{}, den2{}, den4{}, den6{};
    SetGf(r[2], kGf1);
    Unpack25519(r[1], p);
    M(num, r[1], r[1]);
    M(den, num, kD);
    Z(num, num, r[2]);
    A(den, r[2], den);
    M(den2, den, den);
    M(den4, den2, den2);
    M(den6, den4, den2);
    M(t, den6, num);
    M(t, t, den);
    PowIter(t, t, 250, 1, -1);
    M(t, t, num);
    M(t, t, den);
    M(t, t, den);
    M(r[0], t, den);
    M(chk, r[0], r[0]);
    M(chk, chk, den);
    if (Neq25519(chk, num))
    {
        M(r[0], r[0], kI);
    }
    M(chk, r[0], r[0]);
    M(chk, chk, den);
    if (Neq25519(chk, num))
    {
        return false;
    }
    if (Par25519(r[0]) == static_cast<u8>(p[31] >> 7U))
    {
        Z(r[0], kGf0, r[0]);
    }
    M(r[3], r[0], r[1]);
    return true;
}

} // namespace

bool BootEd25519Verify(const u8 pubkey[kEd25519PublicKeyBytes], const u8* message, usize messageLen,
                       const u8 signature[kEd25519SignatureBytes]) noexcept
{
    if (pubkey == nullptr || signature == nullptr || (message == nullptr && messageLen > 0U))
    {
        return false;
    }
    if (!ed25519_detail::IsCanonicalScalar(signature + 32))
    {
        return false;
    }
    Gf p[4]{}, q[4]{};
    if (!UnpackNeg(q, pubkey))
    {
        return false;
    }
    u8 h[64]{};
    ed25519_detail::ComputeSha512Parts(signature, 32U, pubkey, 32U, message, messageLen, h);
    ed25519_detail::ReduceScalarModL(h);
    ScalarMult(p, q, h);
    SetGf(q[0], kX);
    SetGf(q[1], kY);
    SetGf(q[2], kGf1);
    M(q[3], kX, kY);
    Gf bPoint[4]{};
    ScalarMult(bPoint, q, signature + 32);
    AddPoint(p, bPoint);
    u8 t[32]{};
    PackPoint(t, p);
    u8 diff = 0U;
    for (int i = 0; i < 32; ++i)
    {
        diff |= static_cast<u8>(t[i] ^ signature[i]);
    }
    return diff == 0U;
}

} // namespace gbx::bootloader
