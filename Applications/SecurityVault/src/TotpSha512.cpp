/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   TotpSha512.cpp
 *
 * Compact freestanding FIPS 180-4 SHA-512 and RFC 2104 HMAC-SHA-512 used solely
 * by `TotpVaultPersistence` for RFC 6238 HMAC-SHA-512 TOTP interoperability.
 */

#include "gbx/Applications/SecurityVault/TotpVaultPersistence.hpp"

#include <cstring>

#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::apps::security_vault::detail
{
namespace
{

constexpr std::size_t kSha512BlockBytes = 128U;
constexpr std::size_t kSha512DigestBytes = 64U;

constexpr std::array<std::uint64_t, 80U> kSha512K{{
    0x428A2F98D728AE22ULL, 0x7137449123EF65CDULL, 0xB5C0FBCFEC4D3B2FULL, 0xE9B5DBA58189DBBCULL,
    0x3956C25BF348B538ULL, 0x59F111F1B605D019ULL, 0x923F82A4AF194F9BULL, 0xAB1C5ED5DA6D8118ULL,
    0xD807AA98A3030242ULL, 0x12835B0145706FBEULL, 0x243185BE4EE4B28CULL, 0x550C7DC3D5FFB4E2ULL,
    0x72BE5D74F27B896FULL, 0x80DEB1FE3B1696B1ULL, 0x9BDC06A725C71235ULL, 0xC19BF174CF692694ULL,
    0xE49B69C19EF14AD2ULL, 0xEFBE4786384F25E3ULL, 0x0FC19DC68B8CD5B5ULL, 0x240CA1CC77AC9C65ULL,
    0x2DE92C6F592B0275ULL, 0x4A7484AA6EA6E483ULL, 0x5CB0A9DCBD41FBD4ULL, 0x76F988DA831153B5ULL,
    0x983E5152EE66DFABULL, 0xA831C66D2DB43210ULL, 0xB00327C898FB213FULL, 0xBF597FC7BEEF0EE4ULL,
    0xC6E00BF33DA88FC2ULL, 0xD5A79147930AA725ULL, 0x06CA6351E003826FULL, 0x142929670A0E6E70ULL,
    0x27B70A8546D22FFCULL, 0x2E1B21385C26C926ULL, 0x4D2C6DFC5AC42AEDULL, 0x53380D139D95B3DFULL,
    0x650A73548BAF63DEULL, 0x766A0ABB3C77B2A8ULL, 0x81C2C92E47EDAEE6ULL, 0x92722C851482353BULL,
    0xA2BFE8A14CF10364ULL, 0xA81A664BBC423001ULL, 0xC24B8B70D0F89791ULL, 0xC76C51A30654BE30ULL,
    0xD192E819D6EF5218ULL, 0xD69906245565A910ULL, 0xF40E35855771202AULL, 0x106AA07032BBD1B8ULL,
    0x19A4C116B8D2D0C8ULL, 0x1E376C085141AB53ULL, 0x2748774CDF8EEB99ULL, 0x34B0BCB5E19B48A8ULL,
    0x391C0CB3C5C95A63ULL, 0x4ED8AA4AE3418ACBULL, 0x5B9CCA4F7763E373ULL, 0x682E6FF3D6B2B8A3ULL,
    0x748F82EE5DEFB2FCULL, 0x78A5636F43172F60ULL, 0x84C87814A1F0AB72ULL, 0x8CC702081A6439ECULL,
    0x90BEFFFA23631E28ULL, 0xA4506CEBDE82BDE9ULL, 0xBEF9A3F7B2C67915ULL, 0xC67178F2E372532BULL,
    0xCA273ECEEA26619CULL, 0xD186B8C721C0C207ULL, 0xEADA7DD6CDE0EB1EULL, 0xF57D4F7FEE6ED178ULL,
    0x06F067AA72176FBAULL, 0x0A637DC5A2C898A6ULL, 0x113F9804BEF90DAEULL, 0x1B710B35131C471BULL,
    0x28DB77F523047D84ULL, 0x32CAAB7B40C72493ULL, 0x3C9EBE0A15C9BEBCULL, 0x431D67C49C100D4CULL,
    0x4CC5D4BECB3E42B6ULL, 0x597F299CFC657E2AULL, 0x5FCB6FAB3AD6FAECULL, 0x6C44198C4A475817ULL,
}};

[[nodiscard]] constexpr std::uint64_t RotR64(std::uint64_t v, std::uint32_t n) noexcept
{
    return (v >> n) | (v << (64U - n));
}

struct Sha512State
{
    std::array<std::uint64_t, 8U> h{
        0x6A09E667F3BCC908ULL, 0xBB67AE8584CAA73BULL, 0x3C6EF372FE94F82BULL, 0xA54FF53A5F1D36F1ULL,
        0x510E527FADE682D1ULL, 0x9B05688C2B3E6C1FULL, 0x1F83D9ABFB41BD6BULL, 0x5BE0CD19137E2179ULL,
    };
    std::array<std::uint8_t, kSha512BlockBytes> buf{};
    std::uint64_t totalBytes{0ULL};
    std::size_t bufLen{0U};

    void Compress(const std::uint8_t block[kSha512BlockBytes]) noexcept
    {
        std::array<std::uint64_t, 80U> w{};
        for (std::size_t i = 0U; i < 16U; ++i)
        {
            w[i] = foundation::read_big_endian_u64(block + (i * 8U));
        }
        for (std::size_t i = 16U; i < 80U; ++i)
        {
            const std::uint64_t s0 =
                RotR64(w[i - 15U], 1U) ^ RotR64(w[i - 15U], 8U) ^ (w[i - 15U] >> 7U);
            const std::uint64_t s1 =
                RotR64(w[i - 2U], 19U) ^ RotR64(w[i - 2U], 61U) ^ (w[i - 2U] >> 6U);
            w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
        }
        std::array<std::uint64_t, 8U> v = h;
        for (std::size_t i = 0U; i < 80U; ++i)
        {
            const std::uint64_t s1 = RotR64(v[4], 14U) ^ RotR64(v[4], 18U) ^ RotR64(v[4], 41U);
            const std::uint64_t ch = (v[4] & v[5]) ^ ((~v[4]) & v[6]);
            const std::uint64_t t1 = v[7] + s1 + ch + kSha512K[i] + w[i];
            const std::uint64_t s0 = RotR64(v[0], 28U) ^ RotR64(v[0], 34U) ^ RotR64(v[0], 39U);
            const std::uint64_t maj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
            v = {t1 + s0 + maj, v[0], v[1], v[2], v[3] + t1, v[4], v[5], v[6]};
        }
        for (std::size_t i = 0U; i < 8U; ++i)
        {
            h[i] += v[i];
        }
        api::security::secure_zero_memory(w.data(), sizeof(w));
    }

    void Update(std::span<const std::uint8_t> data) noexcept
    {
        totalBytes += data.size();
        std::size_t off = 0U;
        if (bufLen > 0U)
        {
            const std::size_t n = std::min(data.size(), kSha512BlockBytes - bufLen);
            std::memcpy(buf.data() + bufLen, data.data(), n);
            bufLen += n;
            off += n;
            if (bufLen == kSha512BlockBytes)
            {
                Compress(buf.data());
                bufLen = 0U;
            }
        }
        while ((data.size() - off) >= kSha512BlockBytes)
        {
            Compress(data.data() + off);
            off += kSha512BlockBytes;
        }
        const std::size_t rem = data.size() - off;
        if (rem > 0U)
        {
            std::memcpy(buf.data(), data.data() + off, rem);
            bufLen = rem;
        }
    }

    void Finalize(std::span<std::uint8_t, kSha512DigestBytes> out) noexcept
    {
        const std::uint64_t bitLen = totalBytes * 8ULL;
        buf[bufLen++] = 0x80U;
        if (bufLen > 112U)
        {
            std::memset(buf.data() + bufLen, 0, kSha512BlockBytes - bufLen);
            Compress(buf.data());
            bufLen = 0U;
        }
        std::memset(buf.data() + bufLen, 0, 112U - bufLen);
        foundation::write_big_endian_u64(buf.data() + 112U, 0ULL);
        foundation::write_big_endian_u64(buf.data() + 120U, bitLen);
        Compress(buf.data());
        for (std::size_t i = 0U; i < 8U; ++i)
        {
            foundation::write_big_endian_u64(out.data() + (i * 8U), h[i]);
        }
        api::security::secure_zero_memory(this, sizeof(*this));
    }
};

} // namespace

foundation::Expected<std::array<std::uint8_t, kSha512DigestBytes>>
ComputeHmacSha512(std::span<const std::uint8_t> key, std::span<const std::uint8_t> message) noexcept
{
    std::array<std::uint8_t, kSha512BlockBytes> keyBlk{};
    std::array<std::uint8_t, kSha512BlockBytes> ipad{};
    std::array<std::uint8_t, kSha512BlockBytes> opad{};
    std::array<std::uint8_t, kSha512DigestBytes> inner{};
    api::security::ScopedMemoryZeroizer g0{std::span<std::uint8_t>{keyBlk}};
    api::security::ScopedMemoryZeroizer g1{std::span<std::uint8_t>{ipad}};
    api::security::ScopedMemoryZeroizer g2{std::span<std::uint8_t>{opad}};
    api::security::ScopedMemoryZeroizer g3{std::span<std::uint8_t>{inner}};

    if (key.size() > kSha512BlockBytes)
    {
        Sha512State ks{};
        ks.Update(key);
        std::array<std::uint8_t, kSha512DigestBytes> hashed{};
        api::security::ScopedMemoryZeroizer g4{std::span<std::uint8_t>{hashed}};
        ks.Finalize(hashed);
        std::memcpy(keyBlk.data(), hashed.data(), kSha512DigestBytes);
    }
    else if (!key.empty())
    {
        std::memcpy(keyBlk.data(), key.data(), key.size());
    }
    for (std::size_t i = 0U; i < kSha512BlockBytes; ++i)
    {
        ipad[i] = static_cast<std::uint8_t>(keyBlk[i] ^ 0x36U);
        opad[i] = static_cast<std::uint8_t>(keyBlk[i] ^ 0x5CU);
    }
    Sha512State st{};
    st.Update(ipad);
    st.Update(message);
    st.Finalize(inner);

    std::array<std::uint8_t, kSha512DigestBytes> out{};
    Sha512State outer{};
    outer.Update(opad);
    outer.Update(inner);
    outer.Finalize(out);
    return out;
}

} // namespace gbx::apps::security_vault::detail
