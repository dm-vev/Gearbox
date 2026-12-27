/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   EcdsaP256Field.hpp
 *
 * Freestanding zero-heap 256-bit mod-p and mod-n arithmetic for NIST P-256
 * (secp256r1 / prime256v1) using 8x32-bit little-endian limbs.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace gbx::api::security::p256
{

using Fe = std::array<std::uint32_t, 8U>;
using Wide = std::array<std::uint32_t, 16U>;

inline constexpr Fe kPrimeP = {0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU, 0x00000000U,
                               0x00000000U, 0x00000000U, 0x00000001U, 0xFFFFFFFFU};

inline constexpr Fe kOrderN = {0xFC632551U, 0xF3B9CAC2U, 0xA7179E84U, 0xBCE6FAADU,
                               0xFFFFFFFFU, 0xFFFFFFFFU, 0x00000000U, 0xFFFFFFFFU};

inline constexpr Fe kCurveB = {0x27D2604BU, 0x3BCE3C3EU, 0xCC53B0F6U, 0x651D06B0U,
                               0x769886BCU, 0xB3EBBD55U, 0xAA3A93E7U, 0x5AC635D8U};

inline constexpr Fe kBaseGx = {0xD898C296U, 0xF4A13945U, 0x2DEB33A0U, 0x77037D81U,
                               0x63A440F2U, 0xF8BCE6E5U, 0xE12C4247U, 0x6B17D1F2U};

inline constexpr Fe kBaseGy = {0x37BF51F5U, 0xCBB64068U, 0x6B315ECEU, 0x2BCE3357U,
                               0x7C0F9E16U, 0x8EE7EB4AU, 0xFE1A7F9BU, 0x4FE342E2U};

inline constexpr Fe kPMinus2 = {0xFFFFFFFDU, 0xFFFFFFFFU, 0xFFFFFFFFU, 0x00000000U,
                                0x00000000U, 0x00000000U, 0x00000001U, 0xFFFFFFFFU};

inline constexpr Fe kNMinus2 = {0xFC63254FU, 0xF3B9CAC2U, 0xA7179E84U, 0xBCE6FAADU,
                                0xFFFFFFFFU, 0xFFFFFFFFU, 0x00000000U, 0xFFFFFFFFU};

[[nodiscard]] constexpr bool IsZero(const Fe& a) noexcept
{
    std::uint32_t acc = 0U;
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        acc |= a[i];
    }
    return acc == 0U;
}

[[nodiscard]] constexpr bool IsEqual(const Fe& a, const Fe& b) noexcept
{
    std::uint32_t diff = 0U;
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        diff |= (a[i] ^ b[i]);
    }
    return diff == 0U;
}

[[nodiscard]] constexpr int Compare(const Fe& a, const Fe& b) noexcept
{
    for (std::size_t i = 8U; i > 0U; --i)
    {
        if (a[i - 1U] != b[i - 1U])
        {
            return (a[i - 1U] < b[i - 1U]) ? -1 : 1;
        }
    }
    return 0;
}

[[nodiscard]] constexpr std::uint32_t GetBit(const Fe& a, std::size_t bitIndex) noexcept
{
    return (a[bitIndex >> 5U] >> (bitIndex & 31U)) & 1U;
}

[[nodiscard]] inline Fe LoadBigEndian(std::span<const std::uint8_t> bytes) noexcept
{
    Fe out{};
    const std::size_t len = bytes.size();
    for (std::size_t i = 0U; i < len && i < 32U; ++i)
    {
        const std::uint8_t b = bytes[len - 1U - i];
        out[i >> 2U] |= static_cast<std::uint32_t>(b) << ((i & 3U) << 3U);
    }
    return out;
}

[[nodiscard]] constexpr std::uint32_t AddRaw(const Fe& a, const Fe& b, Fe& out) noexcept
{
    std::uint64_t carry = 0ULL;
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        const std::uint64_t sum =
            static_cast<std::uint64_t>(a[i]) + static_cast<std::uint64_t>(b[i]) + carry;
        out[i] = static_cast<std::uint32_t>(sum);
        carry = sum >> 32U;
    }
    return static_cast<std::uint32_t>(carry);
}

[[nodiscard]] constexpr std::uint32_t SubRaw(const Fe& a, const Fe& b, Fe& out) noexcept
{
    std::uint64_t borrow = 0ULL;
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        const std::uint64_t lhs = static_cast<std::uint64_t>(a[i]);
        const std::uint64_t rhs = static_cast<std::uint64_t>(b[i]) + borrow;
        out[i] = static_cast<std::uint32_t>(lhs - rhs);
        borrow = (lhs < rhs) ? 1ULL : 0ULL;
    }
    return static_cast<std::uint32_t>(borrow);
}

[[nodiscard]] constexpr Fe AddMod(const Fe& a, const Fe& b, const Fe& mod) noexcept
{
    Fe r{};
    const std::uint32_t carry = AddRaw(a, b, r);
    if (carry != 0U || Compare(r, mod) >= 0)
    {
        static_cast<void>(SubRaw(r, mod, r));
    }
    return r;
}

[[nodiscard]] constexpr Fe SubMod(const Fe& a, const Fe& b, const Fe& mod) noexcept
{
    Fe r{};
    if (SubRaw(a, b, r) != 0U)
    {
        static_cast<void>(AddRaw(r, mod, r));
    }
    return r;
}

[[nodiscard]] constexpr Wide MulRaw(const Fe& a, const Fe& b) noexcept
{
    Wide out{};
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        std::uint64_t carry = 0ULL;
        const std::uint64_t ai = a[i];
        for (std::size_t j = 0U; j < 8U; ++j)
        {
            const std::uint64_t prod = (ai * static_cast<std::uint64_t>(b[j])) + out[i + j] + carry;
            out[i + j] = static_cast<std::uint32_t>(prod);
            carry = prod >> 32U;
        }
        out[i + 8U] = static_cast<std::uint32_t>(carry);
    }
    return out;
}

// FIPS 186-4 D.2.3 Solinas reduction modulo NIST P-256 prime p.
[[nodiscard]] constexpr Fe ReduceModP(const Wide& c) noexcept
{
    const auto sc = [&](std::size_t idx) -> std::int64_t
    { return static_cast<std::int64_t>(c[idx]); };
    std::array<std::int64_t, 8U> acc{};
    acc[0U] = sc(0U) + sc(8U) + sc(9U) - sc(11U) - sc(12U) - sc(13U) - sc(14U);
    acc[1U] = sc(1U) + sc(9U) + sc(10U) - sc(12U) - sc(13U) - sc(14U) - sc(15U);
    acc[2U] = sc(2U) + sc(10U) + sc(11U) - sc(13U) - sc(14U) - sc(15U);
    acc[3U] = sc(3U) + (2LL * sc(11U)) + (2LL * sc(12U)) + sc(13U) - sc(15U) - sc(8U) - sc(9U);
    acc[4U] = sc(4U) + (2LL * sc(12U)) + (2LL * sc(13U)) + sc(14U) - sc(9U) - sc(10U);
    acc[5U] = sc(5U) + (2LL * sc(13U)) + (2LL * sc(14U)) + sc(15U) - sc(10U) - sc(11U);
    acc[6U] = sc(6U) + (2LL * sc(14U)) + (2LL * sc(15U)) + sc(14U) + sc(13U) - sc(8U) - sc(9U);
    acc[7U] = sc(7U) + (2LL * sc(15U)) + sc(15U) + sc(8U) - sc(10U) - sc(11U) - sc(12U) - sc(13U);

    Fe out{};
    std::int64_t carry = 0LL;
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        const std::int64_t v = acc[i] + carry;
        out[i] = static_cast<std::uint32_t>(static_cast<std::uint64_t>(v));
        carry = v >> 32U;
    }
    while (carry > 0LL)
    {
        carry -= static_cast<std::int64_t>(SubRaw(out, kPrimeP, out));
    }
    while (carry < 0LL)
    {
        carry += static_cast<std::int64_t>(AddRaw(out, kPrimeP, out));
    }
    if (Compare(out, kPrimeP) >= 0)
    {
        static_cast<void>(SubRaw(out, kPrimeP, out));
    }
    return out;
}

[[nodiscard]] constexpr Fe ReduceModN(const Wide& c) noexcept
{
    Fe r{};
    for (std::size_t bit = 512U; bit > 0U; --bit)
    {
        const std::size_t idx = bit - 1U;
        const std::uint32_t inBit = (c[idx >> 5U] >> (idx & 31U)) & 1U;
        std::uint32_t carry = inBit;
        for (std::size_t i = 0U; i < 8U; ++i)
        {
            const std::uint32_t nextCarry = r[i] >> 31U;
            r[i] = (r[i] << 1U) | carry;
            carry = nextCarry;
        }
        if (carry != 0U || Compare(r, kOrderN) >= 0)
        {
            static_cast<void>(SubRaw(r, kOrderN, r));
        }
    }
    return r;
}

[[nodiscard]] constexpr Fe ReduceFeModN(const Fe& a) noexcept
{
    Fe r = a;
    if (Compare(r, kOrderN) >= 0)
    {
        static_cast<void>(SubRaw(r, kOrderN, r));
    }
    return r;
}

[[nodiscard]] constexpr Fe AddModP(const Fe& a, const Fe& b) noexcept
{
    return AddMod(a, b, kPrimeP);
}

[[nodiscard]] constexpr Fe SubModP(const Fe& a, const Fe& b) noexcept
{
    return SubMod(a, b, kPrimeP);
}

[[nodiscard]] constexpr Fe MulModP(const Fe& a, const Fe& b) noexcept
{
    return ReduceModP(MulRaw(a, b));
}

[[nodiscard]] constexpr Fe SqrModP(const Fe& a) noexcept
{
    return MulModP(a, a);
}

[[nodiscard]] constexpr Fe MulModN(const Fe& a, const Fe& b) noexcept
{
    return ReduceModN(MulRaw(a, b));
}

[[nodiscard]] constexpr Fe PowModP(const Fe& base, const Fe& exp) noexcept
{
    Fe res{1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    Fe cur = base;
    for (std::size_t i = 0U; i < 256U; ++i)
    {
        if (GetBit(exp, i) != 0U)
        {
            res = MulModP(res, cur);
        }
        cur = SqrModP(cur);
    }
    return res;
}

[[nodiscard]] constexpr Fe InvModP(const Fe& a) noexcept
{
    return PowModP(a, kPMinus2);
}

[[nodiscard]] constexpr Fe InvModN(const Fe& a) noexcept
{
    Fe res{1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    Fe cur = a;
    for (std::size_t i = 0U; i < 256U; ++i)
    {
        if (GetBit(kNMinus2, i) != 0U)
        {
            res = MulModN(res, cur);
        }
        cur = MulModN(cur, cur);
    }
    return res;
}

} // namespace gbx::api::security::p256
