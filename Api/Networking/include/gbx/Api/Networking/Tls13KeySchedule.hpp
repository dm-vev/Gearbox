/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   Tls13KeySchedule.hpp
 *
 * RFC 8446 TLS 1.3 TLS_AES_128_GCM_SHA256 (0x1301) cryptographic primitives:
 * zero-heap FIPS 197 AES-128-GCM, snapshot-capable SHA-256 transcript hasher,
 * and RFC 8446 section 7.1 HKDF-Expand-Label / traffic secret schedule.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Api/Security/HmacEngine.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/Security/Sha256Engine.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking
{

/// @brief Zero-heap FIPS 197 AES-128-GCM AEAD for RFC 8446 TLS_AES_128_GCM_SHA256 (0x1301).
class Tls13Aes128Gcm
{
public:
    static constexpr std::size_t kKeyBytes = 16U;
    static constexpr std::size_t kBlockBytes = 16U;
    static constexpr std::size_t kNonceBytes = 12U;
    static constexpr std::size_t kTagBytes = 16U;
    static constexpr std::size_t kRounds = 10U;
    static constexpr std::size_t kRoundKeyWords = 4U * (kRounds + 1U);

    Tls13Aes128Gcm() noexcept = default;
    ~Tls13Aes128Gcm() noexcept;

    Tls13Aes128Gcm(const Tls13Aes128Gcm&) = delete;
    Tls13Aes128Gcm& operator=(const Tls13Aes128Gcm&) = delete;
    Tls13Aes128Gcm(Tls13Aes128Gcm&&) = delete;
    Tls13Aes128Gcm& operator=(Tls13Aes128Gcm&&) = delete;

    [[nodiscard]] foundation::Status SetKey(std::span<const std::uint8_t> key) noexcept;
    void Wipe() noexcept;
    [[nodiscard]] bool IsKeyLoaded() const noexcept { return m_keyLoaded; }

    [[nodiscard]] foundation::Status
    EncryptBlock(std::span<const std::uint8_t, kBlockBytes> input,
                 std::span<std::uint8_t, kBlockBytes> output) const noexcept;
    [[nodiscard]] foundation::Status
    SealGcm(std::span<const std::uint8_t> nonce, std::span<const std::uint8_t> aad,
            std::span<const std::uint8_t> plaintext, std::span<std::uint8_t> ciphertext,
            std::span<std::uint8_t, kTagBytes> outTag) const noexcept;
    [[nodiscard]] foundation::Status OpenGcm(std::span<const std::uint8_t> nonce,
                                             std::span<const std::uint8_t> aad,
                                             std::span<const std::uint8_t> ciphertext,
                                             std::span<const std::uint8_t> expectedTag,
                                             std::span<std::uint8_t> plaintext) const noexcept;

private:
    void ComputeTag(std::span<const std::uint8_t> nonce, std::span<const std::uint8_t> aad,
                    std::span<const std::uint8_t> ciphertext,
                    std::span<std::uint8_t, kTagBytes> outTag) const noexcept;
    void ApplyCtr(std::span<const std::uint8_t> counterBlock, std::span<const std::uint8_t> input,
                  std::span<std::uint8_t> output) const noexcept;

    std::array<std::uint32_t, kRoundKeyWords> m_roundKeys{};
    bool m_keyLoaded{false};
};

/// @brief Streaming FIPS 180-4 SHA-256 transcript hasher supporting non-destructive Digest().
class Tls13Transcript
{
public:
    static constexpr std::size_t kDigestBytes = 32U;
    static constexpr std::size_t kBlockBytes = 64U;
    using Digest = std::array<std::uint8_t, kDigestBytes>;

    Tls13Transcript() noexcept { Reset(); }
    ~Tls13Transcript() noexcept { Wipe(); }

    void Reset() noexcept
    {
        m_state = {0x6A09E667U, 0xBB67AE85U, 0x3C6EF372U, 0xA54FF53AU,
                   0x510E527FU, 0x9B05688CU, 0x1F83D9ABU, 0x5BE0CD19U};
        m_block.fill(0U);
        m_bitCount = 0ULL;
        m_blockLen = 0U;
    }

    void Update(std::span<const std::uint8_t> data) noexcept
    {
        for (const std::uint8_t b : data)
        {
            m_block[m_blockLen++] = b;
            m_bitCount += 8ULL;
            if (m_blockLen == kBlockBytes)
            {
                Compress(m_state, m_block.data());
                m_blockLen = 0U;
            }
        }
    }

    [[nodiscard]] Digest DigestCurrent() const noexcept
    {
        auto st = m_state;
        auto blk = m_block;
        std::size_t len = m_blockLen;
        blk[len++] = 0x80U;
        if (len > 56U)
        {
            std::memset(blk.data() + len, 0, kBlockBytes - len);
            Compress(st, blk.data());
            len = 0U;
        }
        std::memset(blk.data() + len, 0, 56U - len);
        foundation::write_big_endian_u64(blk.data() + 56U, m_bitCount);
        Compress(st, blk.data());
        Digest out{};
        for (std::size_t i = 0U; i < 8U; ++i)
        {
            foundation::write_big_endian_u32(out.data() + (i * 4U), st[i]);
        }
        return out;
    }

    void Wipe() noexcept
    {
        security::secure_zero_memory(m_state.data(), m_state.size() * sizeof(std::uint32_t));
        security::secure_zero_bytes(m_block);
        m_bitCount = 0ULL;
        m_blockLen = 0U;
    }

private:
    static constexpr std::uint32_t Ror(std::uint32_t x, unsigned n) noexcept
    {
        return (x >> n) | (x << (32U - n));
    }

    static void Compress(std::array<std::uint32_t, 8U>& st, const std::uint8_t* blk) noexcept
    {
        // clang-format off
        static constexpr std::array<std::uint32_t, 64U> kK = {
            0x428A2F98U,0x71374491U,0xB5C0FBCFU,0xE9B5DBA5U,0x3956C25BU,0x59F111F1U,0x923F82A4U,0xAB1C5ED5U,
            0xD807AA98U,0x12835B01U,0x243185BEU,0x550C7DC3U,0x72BE5D74U,0x80DEB1FEU,0x9BDC06A7U,0xC19BF174U,
            0xE49B69C1U,0xEFBE4786U,0x0FC19DC6U,0x240CA1CCU,0x2DE92C6FU,0x4A7484AAU,0x5CB0A9DCU,0x76F988DAU,
            0x983E5152U,0xA831C66DU,0xB00327C8U,0xBF597FC7U,0xC6E00BF3U,0xD5A79147U,0x06CA6351U,0x14292967U,
            0x27B70A85U,0x2E1B2138U,0x4D2C6DFCU,0x53380D13U,0x650A7354U,0x766A0ABBU,0x81C2C92EU,0x92722C85U,
            0xA2BFE8A1U,0xA81A664BU,0xC24B8B70U,0xC76C51A3U,0xD192E819U,0xD6990624U,0xF40E3585U,0x106AA070U,
            0x19A4C116U,0x1E376C08U,0x2748774CU,0x34B0BCB5U,0x391C0CB3U,0x4ED8AA4AU,0x5B9CCA4FU,0x682E6FF3U,
            0x748F82EEU,0x78A5636FU,0x84C87814U,0x8CC70208U,0x90BEFFFAU,0xA4506CEBU,0xBEF9A3F7U,0xC67178F2U};
        // clang-format on
        std::array<std::uint32_t, 64U> w{};
        for (std::size_t i = 0U; i < 16U; ++i)
        {
            w[i] = foundation::read_big_endian_u32(blk + (i * 4U));
        }
        for (std::size_t i = 16U; i < 64U; ++i)
        {
            const std::uint32_t s0 =
                Ror(w[i - 15U], 7U) ^ Ror(w[i - 15U], 18U) ^ (w[i - 15U] >> 3U);
            const std::uint32_t s1 = Ror(w[i - 2U], 17U) ^ Ror(w[i - 2U], 19U) ^ (w[i - 2U] >> 10U);
            w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
        }
        std::uint32_t a = st[0], b = st[1], c = st[2], d = st[3];
        std::uint32_t e = st[4], f = st[5], g = st[6], h = st[7];
        for (std::size_t i = 0U; i < 64U; ++i)
        {
            const std::uint32_t t1 = h + (Ror(e, 6U) ^ Ror(e, 11U) ^ Ror(e, 25U)) +
                                     ((e & f) ^ ((~e) & g)) + kK[i] + w[i];
            const std::uint32_t t2 =
                (Ror(a, 2U) ^ Ror(a, 13U) ^ Ror(a, 22U)) + ((a & b) ^ (a & c) ^ (b & c));
            h = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }
        st[0] += a;
        st[1] += b;
        st[2] += c;
        st[3] += d;
        st[4] += e;
        st[5] += f;
        st[6] += g;
        st[7] += h;
    }

    std::array<std::uint32_t, 8U> m_state{};
    std::array<std::uint8_t, kBlockBytes> m_block{};
    std::uint64_t m_bitCount{0ULL};
    std::size_t m_blockLen{0U};
};

/// @brief RFC 8446 section 7.1 HKDF-Expand-Label and SHA-256 TLS 1.3 key schedule helpers.
struct Tls13KeySchedule
{
    static constexpr std::size_t kSecretBytes = 32U;
    static constexpr std::uint16_t kCipherAes128GcmSha256 = 0x1301U;

    [[nodiscard]] static foundation::Status HkdfExpandLabel(std::span<const std::uint8_t> secret,
                                                            std::string_view label,
                                                            std::span<const std::uint8_t> context,
                                                            std::span<std::uint8_t> out) noexcept
    {
        static constexpr std::string_view kPrefix = "tls13 ";
        const std::size_t fullLen = kPrefix.size() + label.size();
        const std::size_t infoLen = 2U + 1U + fullLen + 1U + context.size();
        if (infoLen > 96U || out.size() > 64U)
        {
            return foundation::StatusCode::InvalidArgument;
        }
        std::array<std::uint8_t, 96U> info{};
        foundation::write_big_endian_u16(info.data(), static_cast<std::uint16_t>(out.size()));
        info[2U] = static_cast<std::uint8_t>(fullLen);
        std::memcpy(info.data() + 3U, kPrefix.data(), kPrefix.size());
        std::memcpy(info.data() + 3U + kPrefix.size(), label.data(), label.size());
        info[3U + fullLen] = static_cast<std::uint8_t>(context.size());
        if (!context.empty())
        {
            std::memcpy(info.data() + 4U + fullLen, context.data(), context.size());
        }
        return security::HmacEngine::HkdfExpand(secret, {info.data(), infoLen}, out);
    }

    [[nodiscard]] static foundation::Status
    DeriveSecret(std::span<const std::uint8_t, kSecretBytes> secret, std::string_view label,
                 std::span<const std::uint8_t> transcriptHash,
                 std::span<std::uint8_t, kSecretBytes> outSecret) noexcept
    {
        return HkdfExpandLabel(secret, label, transcriptHash, outSecret);
    }

    [[nodiscard]] static foundation::Status
    ComputeFinishedVerifyData(std::span<const std::uint8_t, kSecretBytes> baseSecret,
                              std::span<const std::uint8_t, kSecretBytes> transcriptHash,
                              std::span<std::uint8_t, kSecretBytes> outVerifyData) noexcept
    {
        std::array<std::uint8_t, kSecretBytes> finKey{};
        security::ScopedMemoryZeroizer keyGuard{finKey};
        if (const auto st = HkdfExpandLabel(baseSecret, "finished", {}, finKey); !st.is_ok())
        {
            return st;
        }
        const auto mac = security::HmacEngine::Compute(finKey, transcriptHash);
        if (!mac.has_value())
        {
            return mac.error();
        }
        std::memcpy(outVerifyData.data(), mac->data(), kSecretBytes);
        return foundation::StatusCode::Ok;
    }

    [[nodiscard]] static foundation::Status
    DeriveHandshakeSecrets(std::span<const std::uint8_t, 32U> sharedSecret,
                           std::span<const std::uint8_t, kSecretBytes> helloHash,
                           std::span<std::uint8_t, kSecretBytes> outCliHs,
                           std::span<std::uint8_t, kSecretBytes> outSrvHs,
                           std::span<std::uint8_t, kSecretBytes> outMaster) noexcept
    {
        const std::array<std::uint8_t, kSecretBytes> zeros{};
        const auto emptyHash = security::Sha256Engine::Compute({});
        std::array<std::uint8_t, kSecretBytes> early{}, dHs{}, hs{}, dMaster{};
        security::ScopedMemoryZeroizer g1{early}, g2{dHs}, g3{hs}, g4{dMaster};
        auto st = security::HmacEngine::HkdfExtract(zeros, zeros, early);
        if (st.is_ok())
        {
            st = DeriveSecret(early, "derived", emptyHash, dHs);
        }
        if (st.is_ok())
        {
            st = security::HmacEngine::HkdfExtract(dHs, sharedSecret, hs);
        }
        if (st.is_ok())
        {
            st = DeriveSecret(hs, "c hs traffic", helloHash, outCliHs);
        }
        if (st.is_ok())
        {
            st = DeriveSecret(hs, "s hs traffic", helloHash, outSrvHs);
        }
        if (st.is_ok())
        {
            st = DeriveSecret(hs, "derived", emptyHash, dMaster);
        }
        return st.is_ok() ? security::HmacEngine::HkdfExtract(dMaster, zeros, outMaster) : st;
    }

    [[nodiscard]] static foundation::Status
    DeriveAppSecrets(std::span<const std::uint8_t, kSecretBytes> masterSecret,
                     std::span<const std::uint8_t, kSecretBytes> sfHash,
                     std::span<std::uint8_t, kSecretBytes> outCliApp,
                     std::span<std::uint8_t, kSecretBytes> outSrvApp) noexcept
    {
        const auto st = DeriveSecret(masterSecret, "c ap traffic", sfHash, outCliApp);
        return st.is_ok() ? DeriveSecret(masterSecret, "s ap traffic", sfHash, outSrvApp) : st;
    }
};

} // namespace gbx::api::networking
