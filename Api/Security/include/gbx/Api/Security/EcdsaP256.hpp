/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   EcdsaP256.hpp
 *
 * Freestanding zero-heap NIST P-256 (secp256r1) Jacobian point operations,
 * Shamir double-scalar multiply, SPKI public-key extraction, strict ASN.1 DER
 * signature parsing, and ECDSA-P256-SHA256 verification.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/Security/EcdsaP256Field.hpp"

namespace gbx::api::security
{
namespace p256
{

struct JacobianPoint
{
    Fe x{};
    Fe y{};
    Fe z{};
};

struct AffinePoint
{
    Fe x{};
    Fe y{};
    bool infinity{true};
};

[[nodiscard]] constexpr JacobianPoint MakeInfinity() noexcept
{
    return JacobianPoint{};
}

[[nodiscard]] constexpr JacobianPoint ToJacobian(const AffinePoint& p) noexcept
{
    if (p.infinity)
    {
        return MakeInfinity();
    }
    return JacobianPoint{p.x, p.y, Fe{1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U}};
}

[[nodiscard]] constexpr bool IsOnCurve(const AffinePoint& p) noexcept
{
    if (p.infinity || Compare(p.x, kPrimeP) >= 0 || Compare(p.y, kPrimeP) >= 0)
    {
        return false;
    }
    const Fe y2 = SqrModP(p.y);
    const Fe x2 = SqrModP(p.x);
    const Fe x3 = MulModP(x2, p.x);
    const Fe threeX = AddModP(AddModP(p.x, p.x), p.x);
    const Fe rhs = AddModP(SubModP(x3, threeX), kCurveB);
    return IsEqual(y2, rhs);
}

[[nodiscard]] constexpr JacobianPoint PointDouble(const JacobianPoint& p) noexcept
{
    if (IsZero(p.z) || IsZero(p.y))
    {
        return MakeInfinity();
    }
    const Fe d = SqrModP(p.z), g = SqrModP(p.y), b = MulModP(p.x, g);
    const Fe t = MulModP(SubModP(p.x, d), AddModP(p.x, d));
    const Fe a = AddModP(AddModP(t, t), t);
    const Fe b2 = AddModP(b, b), b4 = AddModP(b2, b2), b8 = AddModP(b4, b4);
    const Fe x3 = SubModP(SqrModP(a), b8);
    const Fe z3 = SubModP(SubModP(SqrModP(AddModP(p.y, p.z)), g), d);
    const Fe g2 = SqrModP(g), g2x2 = AddModP(g2, g2), g2x4 = AddModP(g2x2, g2x2);
    const Fe y3 = SubModP(MulModP(a, SubModP(b4, x3)), AddModP(g2x4, g2x4));
    return JacobianPoint{x3, y3, z3};
}

[[nodiscard]] constexpr JacobianPoint PointAdd(const JacobianPoint& p,
                                               const JacobianPoint& q) noexcept
{
    if (IsZero(p.z))
    {
        return q;
    }
    if (IsZero(q.z))
    {
        return p;
    }
    const Fe z1z1 = SqrModP(p.z), z2z2 = SqrModP(q.z);
    const Fe u1 = MulModP(p.x, z2z2), u2 = MulModP(q.x, z1z1);
    const Fe s1 = MulModP(p.y, MulModP(q.z, z2z2)), s2 = MulModP(q.y, MulModP(p.z, z1z1));
    const Fe h = SubModP(u2, u1), r = SubModP(s2, s1);
    if (IsZero(h))
    {
        return IsZero(r) ? PointDouble(p) : MakeInfinity();
    }
    const Fe h2 = SqrModP(h), h3 = MulModP(h, h2), u1h2 = MulModP(u1, h2);
    const Fe x3 = SubModP(SubModP(SqrModP(r), h3), AddModP(u1h2, u1h2));
    const Fe y3 = SubModP(MulModP(r, SubModP(u1h2, x3)), MulModP(s1, h3));
    const Fe z3 = MulModP(h, MulModP(p.z, q.z));
    return JacobianPoint{x3, y3, z3};
}

[[nodiscard]] constexpr AffinePoint ToAffine(const JacobianPoint& p) noexcept
{
    if (IsZero(p.z))
    {
        return AffinePoint{};
    }
    const Fe zInv = InvModP(p.z);
    const Fe zInv2 = SqrModP(zInv);
    const Fe zInv3 = MulModP(zInv2, zInv);
    return AffinePoint{MulModP(p.x, zInv2), MulModP(p.y, zInv3), false};
}

[[nodiscard]] constexpr JacobianPoint ScalarMul(const Fe& scalar, const AffinePoint& base) noexcept
{
    JacobianPoint acc = MakeInfinity();
    const JacobianPoint bj = ToJacobian(base);
    for (std::size_t bit = 256U; bit > 0U; --bit)
    {
        acc = PointDouble(acc);
        if (GetBit(scalar, bit - 1U) != 0U)
        {
            acc = PointAdd(acc, bj);
        }
    }
    return acc;
}

[[nodiscard]] constexpr JacobianPoint DoubleScalarMul(const Fe& u1, const Fe& u2,
                                                      const AffinePoint& q) noexcept
{
    const JacobianPoint gJ = ToJacobian(AffinePoint{kBaseGx, kBaseGy, false});
    const JacobianPoint qJ = ToJacobian(q);
    const JacobianPoint gqJ = PointAdd(gJ, qJ);
    JacobianPoint acc = MakeInfinity();
    for (std::size_t bit = 256U; bit > 0U; --bit)
    {
        acc = PointDouble(acc);
        const std::uint32_t b1 = GetBit(u1, bit - 1U);
        const std::uint32_t b2 = GetBit(u2, bit - 1U);
        if (b1 != 0U && b2 != 0U)
        {
            acc = PointAdd(acc, gqJ);
        }
        else if (b1 != 0U)
        {
            acc = PointAdd(acc, gJ);
        }
        else if (b2 != 0U)
        {
            acc = PointAdd(acc, qJ);
        }
    }
    return acc;
}

[[nodiscard]] inline bool ParseDerInteger(std::span<const std::uint8_t> der, std::size_t& pos,
                                          Fe& out) noexcept
{
    if (pos + 2U > der.size() || der[pos] != 0x02U)
    {
        return false;
    }
    const std::size_t len = der[pos + 1U];
    pos += 2U;
    if (len == 0U || len > 33U || pos + len > der.size())
    {
        return false;
    }
    auto val = der.subspan(pos, len);
    pos += len;
    if ((val[0U] & 0x80U) != 0U)
    {
        return false;
    }
    if (val[0U] == 0x00U)
    {
        if (len == 1U || (val[1U] & 0x80U) == 0U)
        {
            return false;
        }
        val = val.subspan(1U);
    }
    if (val.size() > 32U)
    {
        return false;
    }
    out = LoadBigEndian(val);
    return !IsZero(out) && Compare(out, kOrderN) < 0;
}

[[nodiscard]] inline bool ParseDerSignature(std::span<const std::uint8_t> derSig, Fe& outR,
                                            Fe& outS) noexcept
{
    if (derSig.size() < 8U || derSig.size() > 72U || derSig[0U] != 0x30U)
    {
        return false;
    }
    const std::size_t seqLen = derSig[1U];
    if (seqLen >= 0x80U || seqLen + 2U != derSig.size())
    {
        return false;
    }
    std::size_t pos = 2U;
    return ParseDerInteger(derSig, pos, outR) && ParseDerInteger(derSig, pos, outS) &&
           pos == derSig.size();
}

} // namespace p256

/// @brief Extracts an uncompressed 65-byte NIST P-256 public key from a DER SubjectPublicKeyInfo.
[[nodiscard]] inline bool
ExtractP256SpkiPublicKey(std::span<const std::uint8_t> spkiDer,
                         std::array<std::uint8_t, 65U>& outPubKey) noexcept
{
    static constexpr std::array<std::uint8_t, 26U> kP256SpkiPrefix = {
        0x30U, 0x59U, 0x30U, 0x13U, 0x06U, 0x07U, 0x2AU, 0x86U, 0x48U, 0xCEU, 0x3DU, 0x02U, 0x01U,
        0x06U, 0x08U, 0x2AU, 0x86U, 0x48U, 0xCEU, 0x3DU, 0x03U, 0x01U, 0x07U, 0x03U, 0x42U, 0x00U};
    if (spkiDer.size() != 91U || spkiDer[26U] != 0x04U)
    {
        return false;
    }
    for (std::size_t i = 0U; i < kP256SpkiPrefix.size(); ++i)
    {
        if (spkiDer[i] != kP256SpkiPrefix[i])
        {
            return false;
        }
    }
    for (std::size_t i = 0U; i < 65U; ++i)
    {
        outPubKey[i] = spkiDer[26U + i];
    }
    return true;
}

/// @brief Verifies a DER-encoded ECDSA-P256 signature over a 32-byte SHA-256 digest.
[[nodiscard]] inline bool VerifyEcdsaP256Sha256(std::span<const std::uint8_t, 65U> pubKey65,
                                                std::span<const std::uint8_t, 32U> msgHash32,
                                                std::span<const std::uint8_t> derSig) noexcept
{
    if (pubKey65[0U] != 0x04U)
    {
        return false;
    }
    const p256::AffinePoint q{p256::LoadBigEndian(pubKey65.subspan(1U, 32U)),
                              p256::LoadBigEndian(pubKey65.subspan(33U, 32U)), false};
    if (!p256::IsOnCurve(q))
    {
        return false;
    }
    p256::Fe r{}, s{};
    if (!p256::ParseDerSignature(derSig, r, s))
    {
        return false;
    }
    const p256::Fe z = p256::ReduceFeModN(p256::LoadBigEndian(msgHash32));
    const p256::Fe w = p256::InvModN(s);
    const p256::Fe u1 = p256::MulModN(z, w);
    const p256::Fe u2 = p256::MulModN(r, w);
    const p256::AffinePoint pt = p256::ToAffine(p256::DoubleScalarMul(u1, u2, q));
    if (pt.infinity)
    {
        return false;
    }
    return p256::IsEqual(p256::ReduceFeModN(pt.x), r);
}

/// @brief Encodes a scalar in minimal ASN.1 DER INTEGER format into @p out (max 35 bytes).
[[nodiscard]] inline std::size_t EncodeDerInteger(const p256::Fe& value, std::uint8_t* out) noexcept
{
    std::array<std::uint8_t, 32U> be{};
    for (std::size_t i = 0U; i < 32U; ++i)
    {
        be[31U - i] = static_cast<std::uint8_t>((value[i >> 2U] >> ((i & 3U) << 3U)) & 0xFFU);
    }
    std::size_t skip = 0U;
    while (skip < 31U && be[skip] == 0U)
    {
        ++skip;
    }
    const bool pad = (be[skip] & 0x80U) != 0U;
    const std::size_t len = (32U - skip) + (pad ? 1U : 0U);
    out[0U] = 0x02U;
    out[1U] = static_cast<std::uint8_t>(len);
    std::size_t dst = 2U;
    if (pad)
    {
        out[dst++] = 0x00U;
    }
    for (std::size_t i = skip; i < 32U; ++i)
    {
        out[dst++] = be[i];
    }
    return dst;
}

/// @brief Signs @p msgHash32 with a caller-supplied unique nonce @p kNonce in [1, n-1].
/// Returns DER byte length (<= 72), or 0 if inputs yield invalid (r, s).
[[nodiscard]] inline std::size_t
SignEcdsaP256WithNonce(const p256::Fe& privD, const p256::Fe& kNonce,
                       std::span<const std::uint8_t, 32U> msgHash32,
                       std::span<std::uint8_t, 72U> outDer) noexcept
{
    using namespace p256;
    if (IsZero(privD) || Compare(privD, kOrderN) >= 0 || IsZero(kNonce) ||
        Compare(kNonce, kOrderN) >= 0)
    {
        return 0U;
    }
    const Fe r = ReduceFeModN(ToAffine(ScalarMul(kNonce, AffinePoint{kBaseGx, kBaseGy, false})).x);
    const Fe z = ReduceFeModN(LoadBigEndian(msgHash32));
    const Fe s = MulModN(InvModN(kNonce), AddMod(z, MulModN(r, privD), kOrderN));
    if (IsZero(r) || IsZero(s))
    {
        return 0U;
    }
    std::array<std::uint8_t, 72U> body{};
    const std::size_t rl = EncodeDerInteger(r, body.data());
    const std::size_t sl = EncodeDerInteger(s, body.data() + rl);
    outDer[0U] = 0x30U;
    outDer[1U] = static_cast<std::uint8_t>(rl + sl);
    for (std::size_t i = 0U; i < rl + sl; ++i)
    {
        outDer[2U + i] = body[i];
    }
    return 2U + rl + sl;
}

} // namespace gbx::api::security
