/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — API Kit (World1)
 * Module: GbxApiNetworking
 * File:   Tls13KeySchedule.cpp
 *
 * TLS 1.3 HKDF-Expand-Label transcript traffic key derivation and Finished MAC.
 */

#include "gbx/Api/Networking/Tls13Handshake.hpp"

#include <cstring>

#include "gbx/Api/Security/HmacEngine.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::api::networking
{
namespace fnd = foundation;

namespace
{

constexpr std::string_view kTls13LabelPrefix = "tls13 ";

[[nodiscard]] fnd::Status HkdfExpandLabelSha256(std::span<const std::uint8_t> secret,
                                                std::string_view label,
                                                std::span<const std::uint8_t> context,
                                                std::span<std::uint8_t> out) noexcept
{
    const std::size_t fullLabelLen = kTls13LabelPrefix.size() + label.size();
    const std::size_t infoLen = 2U + 1U + fullLabelLen + 1U + context.size();
    if (infoLen > 96U || out.size() > 64U)
    {
        return fnd::StatusCode::InvalidArgument;
    }
    std::array<std::uint8_t, 96U> info{};
    fnd::write_big_endian_u16(info.data(), static_cast<std::uint16_t>(out.size()));
    info[2U] = static_cast<std::uint8_t>(fullLabelLen);
    std::memcpy(info.data() + 3U, kTls13LabelPrefix.data(), kTls13LabelPrefix.size());
    std::memcpy(info.data() + 3U + kTls13LabelPrefix.size(), label.data(), label.size());
    info[3U + fullLabelLen] = static_cast<std::uint8_t>(context.size());
    if (!context.empty())
    {
        std::memcpy(info.data() + 4U + fullLabelLen, context.data(), context.size());
    }
    return security::HmacEngine::HkdfExpand(secret, {info.data(), infoLen}, out);
}

} // namespace

Tls13Handshake::~Tls13Handshake() noexcept
{
    Wipe();
}

void Tls13Handshake::Wipe() noexcept
{
    m_transcript.Wipe();
    m_clientHelloBuf.fill(0U);
    m_clientHelloLen = 0U;
    security::secure_zero_bytes(m_localPrivate);
    security::secure_zero_bytes(m_clientHsSecret);
    security::secure_zero_bytes(m_serverHsSecret);
    security::secure_zero_bytes(m_masterSecret);
    security::secure_zero_bytes(m_clientAppSecret);
    security::secure_zero_bytes(m_serverAppSecret);
    m_state = Tls13HandshakeState::Initial;
}

fnd::Status Tls13Handshake::DeriveSecret(std::span<const std::uint8_t, kSecretBytes> secret,
                                         std::string_view label,
                                         std::span<const std::uint8_t> transcriptHash,
                                         std::span<std::uint8_t, kSecretBytes> outSecret) noexcept
{
    return HkdfExpandLabelSha256(secret, label, transcriptHash, outSecret);
}

fnd::Status Tls13Handshake::ComputeFinishedVerifyData(
    std::span<const std::uint8_t, kSecretBytes> baseSecret,
    std::span<const std::uint8_t, kSecretBytes> transcriptHash,
    std::span<std::uint8_t, kSecretBytes> outVerifyData) noexcept
{
    std::array<std::uint8_t, kSecretBytes> finishedKey{};
    security::ScopedMemoryZeroizer keyGuard{finishedKey};
    if (const auto st = HkdfExpandLabelSha256(baseSecret, "finished", {}, finishedKey); !st.is_ok())
    {
        return st;
    }
    const auto mac = security::HmacEngine::Compute(finishedKey, transcriptHash);
    if (!mac.has_value())
    {
        return mac.error();
    }
    std::memcpy(outVerifyData.data(), mac->data(), kSecretBytes);
    return fnd::StatusCode::Ok;
}

fnd::Status Tls13Handshake::DeriveKeySchedule(
    std::span<const std::uint8_t, X25519Agreement::kKeyBytes> sharedSecret,
    std::span<const std::uint8_t, kSecretBytes> helloTranscriptHash) noexcept
{
    const std::array<std::uint8_t, kSecretBytes> zeros{};
    const auto emptyHash = security::Sha256Engine::Compute({});
    std::array<std::uint8_t, kSecretBytes> earlySecret{}, derivedHs{}, hsSecret{}, derivedMaster{};
    security::ScopedMemoryZeroizer g1{earlySecret}, g2{derivedHs}, g3{hsSecret}, g4{derivedMaster};

    if (const auto s = security::HmacEngine::HkdfExtract(zeros, zeros, earlySecret); !s.is_ok())
    {
        return s;
    }
    if (const auto s = DeriveSecret(earlySecret, "derived", emptyHash, derivedHs); !s.is_ok())
    {
        return s;
    }
    if (const auto s = security::HmacEngine::HkdfExtract(derivedHs, sharedSecret, hsSecret);
        !s.is_ok())
    {
        return s;
    }
    if (const auto s =
            DeriveSecret(hsSecret, "c hs traffic", helloTranscriptHash, m_clientHsSecret);
        !s.is_ok())
    {
        return s;
    }
    if (const auto s =
            DeriveSecret(hsSecret, "s hs traffic", helloTranscriptHash, m_serverHsSecret);
        !s.is_ok())
    {
        return s;
    }
    if (const auto s = DeriveSecret(hsSecret, "derived", emptyHash, derivedMaster); !s.is_ok())
    {
        return s;
    }
    return security::HmacEngine::HkdfExtract(derivedMaster, zeros, m_masterSecret);
}

} // namespace gbx::api::networking
