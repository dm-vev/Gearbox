/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Sha512.cpp
 *
 * Freestanding FIPS 180-4 SHA-512 streaming hash primitive.
 */

#include "gbx/Hardware/Realizations/Esp32S3Sha512.hpp"

#include <array>
#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::hardware::realizations
{
namespace
{

constexpr std::array<std::uint64_t, 8U> kSha512Init{
    0x6A09E667F3BCC908ULL, 0xBB67AE8584CAA73BULL, 0x3C6EF372FE94F82BULL, 0xA54FF53A5F1D36F1ULL,
    0x510E527FADE682D1ULL, 0x9B05688C2B3E6C1FULL, 0x1F83D9ABFB41BD6BULL, 0x5BE0CD19137E2179ULL,
};

constexpr std::array<std::uint64_t, 80U> kSha512K{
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
};

[[nodiscard]] constexpr std::uint64_t RotR64(std::uint64_t v, std::uint32_t n) noexcept
{
    return (v >> n) | (v << (64U - n));
}

void Compress(std::array<std::uint64_t, 8U>& st, const std::uint8_t blk[128]) noexcept
{
    std::array<std::uint64_t, 80U> w{};
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        w[i] = foundation::read_big_endian_u64(blk + (i * 8U));
    }
    for (std::size_t i = 16U; i < 80U; ++i)
    {
        const std::uint64_t s0 =
            RotR64(w[i - 15U], 1U) ^ RotR64(w[i - 15U], 8U) ^ (w[i - 15U] >> 7U);
        const std::uint64_t s1 =
            RotR64(w[i - 2U], 19U) ^ RotR64(w[i - 2U], 61U) ^ (w[i - 2U] >> 6U);
        w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
    }
    std::array<std::uint64_t, 8U> v = st;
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
        st[i] += v[i];
    }
}

} // namespace

foundation::Status Esp32S3Sha512::Digest(std::span<const std::uint8_t> message,
                                         std::span<std::uint8_t, kDigestBytes> outDigest) noexcept
{
    const std::array<std::span<const std::uint8_t>, 1U> parts{message};
    return DigestParts(parts, outDigest);
}

foundation::Status
Esp32S3Sha512::DigestParts(std::span<const std::span<const std::uint8_t>> parts,
                           std::span<std::uint8_t, kDigestBytes> outDigest) noexcept
{
    std::array<std::uint64_t, 8U> st = kSha512Init;
    std::array<std::uint8_t, kBlockBytes> blk{};
    std::size_t blkLen = 0U;
    std::uint64_t totalBytes = 0ULL;
    for (const auto part : parts)
    {
        totalBytes += part.size();
        std::size_t off = 0U;
        while (off < part.size())
        {
            const std::size_t space = kBlockBytes - blkLen;
            const std::size_t take = (part.size() - off) < space ? (part.size() - off) : space;
            std::memcpy(blk.data() + blkLen, part.data() + off, take);
            blkLen += take;
            off += take;
            if (blkLen == kBlockBytes)
            {
                Compress(st, blk.data());
                blkLen = 0U;
            }
        }
    }
    blk[blkLen++] = 0x80U;
    if (blkLen > 112U)
    {
        std::memset(blk.data() + blkLen, 0, kBlockBytes - blkLen);
        Compress(st, blk.data());
        blkLen = 0U;
    }
    std::memset(blk.data() + blkLen, 0, 112U - blkLen);
    foundation::write_big_endian_u64(blk.data() + 112U, totalBytes >> 61U);
    foundation::write_big_endian_u64(blk.data() + 120U, totalBytes << 3U);
    Compress(st, blk.data());
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        foundation::write_big_endian_u64(outDigest.data() + (i * 8U), st[i]);
    }
    return foundation::StatusCode::Ok;
}

} // namespace gbx::hardware::realizations
