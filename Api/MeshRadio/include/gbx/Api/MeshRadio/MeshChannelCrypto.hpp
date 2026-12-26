/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — API Kit (World1)
 * Module: GbxApiMeshRadio
 * File:   MeshChannelCrypto.hpp
 *
 * Meshtastic AES-CTR channel encryption, PSK expansion, and channel hashing.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::mesh_radio
{

// Meshtastic & MeshCore symmetric channel encryption/decryption and authentication.
// Meshtastic: AES-128-CTR (default AQ== or 16B PSK) and AES-256-CTR (32B PSK) with
//   standard 16-byte nonce [packetId(4B LE) | 0(4B) | fromNode(4B LE) | ctr(4B LE)].
// MeshCore: AES-256-CTR + truncated 4-byte HMAC-SHA256 tag verified in constant time.
class MeshChannelCrypto
{
public:
    static constexpr std::size_t kAes128KeyBytes = 16U;
    static constexpr std::size_t kAes256KeyBytes = 32U;
    static constexpr std::size_t kNonceBytes = 16U;
    static constexpr std::size_t kMeshCoreMacBytes = 4U;

    // Official Meshtastic default public channel 16-byte PSK (shorthand 0x01 / "AQ==").
    static constexpr std::array<std::uint8_t, kAes128KeyBytes> kMeshtasticDefaultPsk{
        0xD4U, 0xF1U, 0xBBU, 0x3AU, 0x20U, 0x29U, 0x07U, 0x59U,
        0xF0U, 0xBCU, 0xFFU, 0xABU, 0xCFU, 0x4EU, 0x69U, 0x01U,
    };

    // Expands a Meshtastic PSK (0B = none, 1B = default+delta, 16B = AES-128, 32B = AES-256).
    [[nodiscard]] static foundation::Expected<std::size_t>
    ExpandMeshtasticPsk(std::span<const std::uint8_t> rawPsk,
                        std::span<std::uint8_t, kAes256KeyBytes> outKey) noexcept;

    // Official Meshtastic 1-byte channel hash: XOR(channelName) ^ XOR(expandedPsk).
    [[nodiscard]] static std::uint8_t
    ComputeMeshtasticChannelHash(std::string_view channelName,
                                 std::span<const std::uint8_t> expandedKey) noexcept;

    // Builds standard 16-byte Meshtastic AES-CTR nonce from packetId and sender node number.
    static void BuildMeshtasticNonce(std::uint32_t packetId, std::uint32_t fromNode,
                                     std::span<std::uint8_t, kNonceBytes> outNonce) noexcept;

    // Symmetrically encrypts/decrypts a Meshtastic packet payload using AES-128-CTR or AES-256-CTR.
    [[nodiscard]] static foundation::Status
    TransformMeshtasticPayload(std::span<const std::uint8_t> rawPsk, std::uint32_t packetId,
                               std::uint32_t fromNode, std::span<const std::uint8_t> input,
                               std::span<std::uint8_t> output) noexcept;

    // Seals a MeshCore channel/direct payload with AES-256-CTR + 4-byte HMAC-SHA256 tag.
    [[nodiscard]] static foundation::Expected<std::size_t>
    SealMeshCorePayload(std::span<const std::uint8_t, kAes256KeyBytes> channelKey,
                        std::uint32_t senderNode, std::uint32_t packetId,
                        std::span<const std::uint8_t> plaintext,
                        std::span<std::uint8_t> outCipherWithMac) noexcept;

    // Verifies 4-byte HMAC-SHA256 in constant time, then decrypts MeshCore payload.
    [[nodiscard]] static foundation::Expected<std::size_t>
    OpenMeshCorePayload(std::span<const std::uint8_t, kAes256KeyBytes> channelKey,
                        std::uint32_t senderNode, std::uint32_t packetId,
                        std::span<const std::uint8_t> cipherWithMac,
                        std::span<std::uint8_t> outPlaintext) noexcept;
};

} // namespace gbx::api::mesh_radio
