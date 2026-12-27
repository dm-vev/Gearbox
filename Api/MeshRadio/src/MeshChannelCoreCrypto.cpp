/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — API Kit (World1)
 * Module: GbxApiMeshRadio
 * File:   MeshChannelCoreCrypto.cpp
 *
 * MeshCore authenticated channel encryption (HKDF-SHA256 subkeys, AES-256-CTR
 * encryption, and truncated HMAC-SHA256 tag verification).
 */

#include "gbx/Api/MeshRadio/MeshChannelCrypto.hpp"

#include <cstring>

#include "gbx/Api/Security/Aes256Cipher.hpp"
#include "gbx/Api/Security/HmacEngine.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::api::mesh_radio
{
namespace
{

[[nodiscard]] foundation::Status
DeriveMeshCoreKeys(std::span<const std::uint8_t, 32U> masterKey,
                   std::array<std::uint8_t, 32U>& outEncKey,
                   std::array<std::uint8_t, 32U>& outMacKey) noexcept
{
    constexpr std::array<std::uint8_t, 8U> kEnc{'m', 'c', '-', 'e', 'n', 'c', 'v', '1'};
    constexpr std::array<std::uint8_t, 8U> kMac{'m', 'c', '-', 'm', 'a', 'c', 'v', '1'};
    const auto st = security::HmacEngine::HkdfExpand(masterKey, kEnc, outEncKey);
    return st.is_ok() ? security::HmacEngine::HkdfExpand(masterKey, kMac, outMacKey) : st;
}

[[nodiscard]] foundation::Expected<std::array<std::uint8_t, 4U>>
ComputeMeshCoreMac(std::span<const std::uint8_t, 32U> macKey, std::uint32_t senderNode,
                   std::uint32_t packetId, std::span<const std::uint8_t> ciphertext) noexcept
{
    security::HmacEngine hmac{};
    std::array<std::uint8_t, 8U> hdr{};
    foundation::write_little_endian_u32(hdr.data(), senderNode);
    foundation::write_little_endian_u32(hdr.data() + 4U, packetId);
    std::array<std::uint8_t, 32U> fullTag{};
    security::ScopedMemoryZeroizer fullTagGuard{fullTag};
    if (const auto s = hmac.Init(macKey); !s.is_ok())
    {
        return foundation::unexpected(s);
    }
    if (const auto s = hmac.Update(hdr); !s.is_ok())
    {
        return foundation::unexpected(s);
    }
    if (const auto s = hmac.Update(ciphertext); !s.is_ok())
    {
        return foundation::unexpected(s);
    }
    if (const auto s = hmac.Finalize(fullTag); !s.is_ok())
    {
        return foundation::unexpected(s);
    }
    return std::array<std::uint8_t, 4U>{fullTag[0], fullTag[1], fullTag[2], fullTag[3]};
}

} // namespace

foundation::Expected<std::size_t>
MeshChannelCrypto::SealMeshCorePayload(std::span<const std::uint8_t, kAes256KeyBytes> channelKey,
                                       std::uint32_t senderNode, std::uint32_t packetId,
                                       std::span<const std::uint8_t> plaintext,
                                       std::span<std::uint8_t> outCipherWithMac) noexcept
{
    if (outCipherWithMac.size() < kMeshCoreMacBytes ||
        plaintext.size() > (outCipherWithMac.size() - kMeshCoreMacBytes))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    std::array<std::uint8_t, 32U> encKey{};
    std::array<std::uint8_t, 32U> macKey{};
    security::ScopedMemoryZeroizer g1{encKey};
    security::ScopedMemoryZeroizer g2{macKey};
    if (const auto st = DeriveMeshCoreKeys(channelKey, encKey, macKey); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    std::array<std::uint8_t, kNonceBytes> nonce{};
    BuildMeshtasticNonce(packetId, senderNode, nonce);
    security::Aes256Cipher cipher{};
    const auto ctSpan = outCipherWithMac.subspan(0U, plaintext.size());
    if (const auto st = cipher.SetKey(encKey); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const auto st = cipher.ApplyCtr(nonce, plaintext, ctSpan); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    const auto mac = ComputeMeshCoreMac(macKey, senderNode, packetId, ctSpan);
    if (!mac.has_value())
    {
        return foundation::unexpected(mac.error());
    }
    std::memcpy(outCipherWithMac.data() + plaintext.size(), mac->data(), kMeshCoreMacBytes);
    return plaintext.size() + kMeshCoreMacBytes;
}

foundation::Expected<std::size_t>
MeshChannelCrypto::OpenMeshCorePayload(std::span<const std::uint8_t, kAes256KeyBytes> channelKey,
                                       std::uint32_t senderNode, std::uint32_t packetId,
                                       std::span<const std::uint8_t> cipherWithMac,
                                       std::span<std::uint8_t> outPlaintext) noexcept
{
    if (cipherWithMac.size() < kMeshCoreMacBytes)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::size_t ctLen = cipherWithMac.size() - kMeshCoreMacBytes;
    if (outPlaintext.size() < ctLen)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    std::array<std::uint8_t, 32U> encKey{};
    std::array<std::uint8_t, 32U> macKey{};
    security::ScopedMemoryZeroizer g1{encKey};
    security::ScopedMemoryZeroizer g2{macKey};
    if (const auto st = DeriveMeshCoreKeys(channelKey, encKey, macKey); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    const auto ctSpan = cipherWithMac.subspan(0U, ctLen);
    const auto mac = ComputeMeshCoreMac(macKey, senderNode, packetId, ctSpan);
    if (!mac.has_value())
    {
        return foundation::unexpected(mac.error());
    }
    if (!security::constant_time_equals(std::span<const std::uint8_t>{*mac},
                                        cipherWithMac.subspan(ctLen, kMeshCoreMacBytes)))
    {
        security::secure_zero_bytes(outPlaintext.subspan(0U, ctLen));
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::AuthenticationFailed});
    }
    std::array<std::uint8_t, kNonceBytes> nonce{};
    BuildMeshtasticNonce(packetId, senderNode, nonce);
    security::Aes256Cipher cipher{};
    if (const auto st = cipher.SetKey(encKey); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    const auto st = cipher.ApplyCtr(nonce, ctSpan, outPlaintext.subspan(0U, ctLen));
    return st.is_ok() ? foundation::Expected<std::size_t>{ctLen} : foundation::unexpected(st);
}

} // namespace gbx::api::mesh_radio
