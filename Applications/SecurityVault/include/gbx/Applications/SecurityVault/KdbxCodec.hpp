/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   KdbxCodec.hpp
 *
 * KeePass KDBX 3.x / 4.x header inspector, inner-header parser, Gearbox6
 * ChaCha20 export/import, and KeePass KDBX 3.1 AES-KDF + AES-256-CBC + Gzip.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

#include "gbx/Api/Security/Aes256Cipher.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/Security/Sha256Engine.hpp"
#include "gbx/Applications/SecurityVault/TotpVaultModel.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::security_vault
{

struct KdbxMetadata
{
    std::uint16_t versionMajor{0U};
    std::uint16_t versionMinor{0U};
    std::uint32_t compressionFlags{0U};
    std::size_t headerLengthBytes{0U};
    std::array<std::uint8_t, 32U> masterSeed{};
    std::array<std::uint8_t, 12U> chachaNonce{};
    std::array<std::uint8_t, 16U> aesIv{};
    std::array<std::uint8_t, 32U> transformSeed{};
    std::array<std::uint8_t, 32U> streamStartBytes{};
    std::uint64_t transformRounds{0U};
    bool isChaCha20{false};
    bool isAes256Cbc{false};
    bool hasAesKdf{false};
    bool hasStreamStart{false};
};

struct KdbxInnerHeader
{
    std::uint32_t innerStreamId{0U};
    std::array<std::uint8_t, 64U> innerStreamKey{};
    std::size_t innerStreamKeyLen{0U};
    std::size_t binaryCount{0U};
    std::size_t xmlOffset{0U};
};

struct KdbxImportReport
{
    std::size_t entriesImported{0U};
    std::size_t totpEntriesImported{0U};
    std::size_t entriesSkipped{0U};
    std::uint16_t sourceVersionMajor{0U};
};

class KdbxCodec
{
public:
    static constexpr std::uint32_t kSignature1 = 0x9AA2D903U;
    static constexpr std::uint32_t kSignature2 = 0xB54BFB67U;
    static constexpr std::uint16_t kVersionKdbx3 = 3U;
    static constexpr std::uint16_t kVersionKdbx4 = 4U;
    static constexpr std::size_t kPreambleBytes = 12U;
    static constexpr std::size_t kMasterSeedBytes = 32U;
    static constexpr std::size_t kChaChaNonceBytes = 12U;
    static constexpr std::size_t kAesIvBytes = 16U;
    static constexpr std::size_t kMaxXmlBytes = 2048U;
    static constexpr std::uint64_t kMaxAesKdfRounds = 500000ULL;

    [[nodiscard]] static foundation::Expected<KdbxMetadata>
    InspectHeader(std::span<const std::uint8_t> kdbxBytes) noexcept;

    [[nodiscard]] static foundation::Expected<KdbxInnerHeader>
    ParseInnerHeader(std::span<const std::uint8_t> src) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    ExportVault(const TotpVaultModel& vault, std::span<const std::uint8_t> pass,
                std::span<const std::uint8_t, kMasterSeedBytes> seed,
                std::span<const std::uint8_t, kChaChaNonceBytes> nonce, std::span<std::uint8_t> out,
                std::uint64_t nowMs, std::uint16_t ver = kVersionKdbx4) noexcept;

    [[nodiscard]] static foundation::Expected<KdbxImportReport>
    ImportVault(std::span<const std::uint8_t> bytes, std::span<const std::uint8_t> pass,
                TotpVaultModel& dst, std::uint64_t nowMs) noexcept;
};

namespace kdbx_detail
{
[[nodiscard]] constexpr std::uint8_t RotL8(std::uint8_t v, unsigned n) noexcept
{
    return static_cast<std::uint8_t>((v << n) | (v >> (8U - n)));
}

[[nodiscard]] constexpr std::uint8_t GfMul(std::uint8_t a, std::uint8_t b) noexcept
{
    std::uint8_t p = 0U;
    for (int i = 0; i < 8; ++i)
    {
        p ^= static_cast<std::uint8_t>(((b & 1U) != 0U) ? a : 0U);
        a = static_cast<std::uint8_t>((a << 1U) ^ (((a & 0x80U) != 0U) ? 0x1BU : 0U));
        b = static_cast<std::uint8_t>(b >> 1U);
    }
    return p;
}

[[nodiscard]] constexpr std::uint8_t GfInv(std::uint8_t a) noexcept
{
    std::uint8_t r = 1U, base = a;
    for (unsigned e = 254U; e > 0U; e >>= 1U)
    {
        r = ((e & 1U) != 0U) ? GfMul(r, base) : r;
        base = GfMul(base, base);
    }
    return (a == 0U) ? 0U : r;
}

[[nodiscard]] constexpr std::uint8_t AesSbox(std::uint8_t x) noexcept
{
    const std::uint8_t b = GfInv(x);
    return static_cast<std::uint8_t>(b ^ RotL8(b, 1U) ^ RotL8(b, 2U) ^ RotL8(b, 3U) ^ RotL8(b, 4U) ^
                                     0x63U);
}

[[nodiscard]] constexpr std::uint8_t AesInvSbox(std::uint8_t y) noexcept
{
    return GfInv(static_cast<std::uint8_t>(RotL8(y, 1U) ^ RotL8(y, 3U) ^ RotL8(y, 6U) ^ 0x05U));
}

static_assert(AesSbox(0x00U) == 0x63U && AesSbox(0x53U) == 0xEDU && AesInvSbox(0x63U) == 0x00U &&
              AesInvSbox(0xEDU) == 0x53U);

[[nodiscard]] constexpr std::uint32_t AesSubWord(std::uint32_t w) noexcept
{
    return (static_cast<std::uint32_t>(AesSbox(static_cast<std::uint8_t>(w >> 24U))) << 24U) |
           (static_cast<std::uint32_t>(AesSbox(static_cast<std::uint8_t>(w >> 16U))) << 16U) |
           (static_cast<std::uint32_t>(AesSbox(static_cast<std::uint8_t>(w >> 8U))) << 8U) |
           static_cast<std::uint32_t>(AesSbox(static_cast<std::uint8_t>(w)));
}

inline void AesAddRoundKey(std::array<std::uint8_t, 16U>& s, const std::uint32_t* rk) noexcept
{
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        s[i] ^= static_cast<std::uint8_t>(rk[i >> 2U] >> (24U - ((i & 3U) * 8U)));
    }
}

inline void AesInvRound(std::array<std::uint8_t, 16U>& s, const std::uint32_t* rk,
                        bool mix) noexcept
{
    // clang-format off
    static constexpr std::array<std::uint8_t, 16U> kInv{0,13,10,7,4,1,14,11,8,5,2,15,12,9,6,3};
    // clang-format on
    std::array<std::uint8_t, 16U> n{};
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        n[i] = AesInvSbox(s[kInv[i]]);
    }
    AesAddRoundKey(n, rk);
    if (mix)
    {
        for (std::size_t i = 0U; i < 16U; i += 4U)
        {
            const std::uint8_t a = n[i], b = n[i + 1U], c = n[i + 2U], d = n[i + 3U];
            s[i] = static_cast<std::uint8_t>(GfMul(a, 14U) ^ GfMul(b, 11U) ^ GfMul(c, 13U) ^
                                             GfMul(d, 9U));
            s[i + 1U] = static_cast<std::uint8_t>(GfMul(a, 9U) ^ GfMul(b, 14U) ^ GfMul(c, 11U) ^
                                                  GfMul(d, 13U));
            s[i + 2U] = static_cast<std::uint8_t>(GfMul(a, 13U) ^ GfMul(b, 9U) ^ GfMul(c, 14U) ^
                                                  GfMul(d, 11U));
            s[i + 3U] = static_cast<std::uint8_t>(GfMul(a, 11U) ^ GfMul(b, 13U) ^ GfMul(c, 9U) ^
                                                  GfMul(d, 14U));
        }
    }
    else
    {
        s = n;
    }
}

[[nodiscard]] inline foundation::Status Aes256CbcDecrypt(std::span<const std::uint8_t, 32U> key,
                                                         std::span<const std::uint8_t, 16U> iv,
                                                         std::span<const std::uint8_t> ct,
                                                         std::span<std::uint8_t> pt) noexcept
{
    static constexpr std::array<std::uint8_t, 8U> kRcon{0, 1, 2, 4, 8, 16, 32, 64};
    if (ct.empty() || (ct.size() & 15U) != 0U || pt.size() < ct.size())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    std::array<std::uint32_t, 60U> rk{};
    std::array<std::uint8_t, 16U> prev{}, saved{}, s{};
    api::security::ScopedMemoryZeroizer gRk{
        std::span<std::uint8_t>{reinterpret_cast<std::uint8_t*>(rk.data()), sizeof(rk)}};
    api::security::ScopedMemoryZeroizer gP{prev}, gSv{saved}, gS{s};
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        rk[i] = foundation::read_big_endian_u32(key.data() + (i * 4U));
    }
    for (std::size_t i = 8U; i < 60U; ++i)
    {
        const std::uint32_t p = rk[i - 1U];
        const std::uint32_t t = (i % 8U) == 0U
                                    ? (AesSubWord((p << 8U) | (p >> 24U)) ^
                                       (static_cast<std::uint32_t>(kRcon[i / 8U]) << 24U))
                                    : ((i % 8U) == 4U ? AesSubWord(p) : p);
        rk[i] = rk[i - 8U] ^ t;
    }
    std::memcpy(prev.data(), iv.data(), 16U);
    for (std::size_t off = 0U; off < ct.size(); off += 16U)
    {
        std::memcpy(saved.data(), ct.data() + off, 16U);
        s = saved;
        AesAddRoundKey(s, rk.data() + 56U);
        for (std::size_t r = 13U; r >= 1U; --r)
        {
            AesInvRound(s, rk.data() + (r * 4U), true);
        }
        AesInvRound(s, rk.data(), false);
        for (std::size_t i = 0U; i < 16U; ++i)
        {
            pt[off + i] = static_cast<std::uint8_t>(s[i] ^ prev[i]);
        }
        prev = saved;
    }
    return foundation::Status::ok();
}

[[nodiscard]] inline foundation::Expected<std::size_t>
Pkcs7Unpad(std::span<const std::uint8_t> data) noexcept
{
    if (data.empty())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::uint8_t pad = data.back();
    if (pad == 0U || pad > 16U || pad > data.size())
    {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::AuthenticationFailed});
    }
    std::uint8_t diff = 0U;
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        diff |= (i < pad) ? static_cast<std::uint8_t>(data[data.size() - 1U - i] ^ pad) : 0U;
    }
    return (diff == 0U) ? foundation::Expected<std::size_t>{data.size() - pad}
                        : foundation::Expected<std::size_t>{foundation::unexpected(
                              foundation::Status{foundation::StatusCode::AuthenticationFailed})};
}

[[nodiscard]] inline foundation::Status
DeriveAesMasterKey(const KdbxMetadata& m, std::span<const std::uint8_t> pass,
                   std::array<std::uint8_t, 32U>& outKey) noexcept
{
    if (!m.hasAesKdf || m.transformRounds == 0U || m.transformRounds > KdbxCodec::kMaxAesKdfRounds)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    auto ph = api::security::Sha256Engine::Compute(pass);
    auto comp = api::security::Sha256Engine::Compute(ph);
    std::array<std::uint8_t, 16U> h0{}, h1{}, tmp{};
    std::array<std::uint8_t, 32U> halves{};
    std::array<std::uint8_t, 64U> min{};
    api::security::ScopedMemoryZeroizer g1{ph}, g2{comp}, g3{h0}, g4{h1}, g5{tmp}, g6{halves},
        g7{min};
    std::memcpy(h0.data(), comp.data(), 16U);
    std::memcpy(h1.data(), comp.data() + 16U, 16U);
    api::security::Aes256Cipher aes{};
    if (const auto st = aes.SetKey(m.transformSeed); !st.is_ok())
    {
        return st;
    }
    for (std::uint64_t r = 0U; r < m.transformRounds; ++r)
    {
        if (!aes.EncryptBlock(h0, tmp).is_ok())
        {
            return foundation::StatusCode::InternalError;
        }
        h0 = tmp;
        if (!aes.EncryptBlock(h1, tmp).is_ok())
        {
            return foundation::StatusCode::InternalError;
        }
        h1 = tmp;
    }
    std::memcpy(halves.data(), h0.data(), 16U);
    std::memcpy(halves.data() + 16U, h1.data(), 16U);
    auto tk = api::security::Sha256Engine::Compute(halves);
    api::security::ScopedMemoryZeroizer g8{tk};
    std::memcpy(min.data(), m.masterSeed.data(), 32U);
    std::memcpy(min.data() + 32U, tk.data(), 32U);
    outKey = api::security::Sha256Engine::Compute(min);
    return foundation::Status::ok();
}

[[nodiscard]] inline foundation::Expected<std::size_t>
ReadHashedBlocks(std::span<const std::uint8_t> src, std::span<std::uint8_t> out) noexcept
{
    const std::array<std::uint8_t, 32U> zeros{};
    for (std::size_t p = 0U, outPos = 0U, expId = 0U; (p + 40U) <= src.size(); ++expId)
    {
        const auto id = foundation::read_little_endian_u32(src.data() + p);
        const auto hash = src.subspan(p + 4U, 32U);
        const auto sz = foundation::read_little_endian_u32(src.data() + p + 36U);
        p += 40U;
        if (id != expId)
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::MalformedPayload});
        }
        if (sz == 0U)
        {
            return api::security::constant_time_equals(hash, zeros)
                       ? foundation::Expected<std::size_t>{outPos}
                       : foundation::Expected<std::size_t>{foundation::unexpected(
                             foundation::Status{foundation::StatusCode::CheckpointCorrupt})};
        }
        if ((p + sz) > src.size() || (outPos + sz) > out.size())
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::BufferTooSmall});
        }
        const auto blk = src.subspan(p, sz);
        if (!api::security::constant_time_equals(api::security::Sha256Engine::Compute(blk), hash))
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::CheckpointCorrupt});
        }
        std::memcpy(out.data() + outPos, blk.data(), sz);
        outPos += sz, p += sz;
    }
    return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
}
} // namespace kdbx_detail

} // namespace gbx::apps::security_vault
