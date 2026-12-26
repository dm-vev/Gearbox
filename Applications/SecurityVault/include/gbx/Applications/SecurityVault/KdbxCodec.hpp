/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   KdbxCodec.hpp
 *
 * Freestanding KeePass KDBX 3.x / 4.x container header inspector, exporter, and
 * importer for `TotpVaultModel` with ChaCha20 outer encryption and HMAC-SHA-256
 * header/block authentication.
 *
 * Invariants:
 *   - Zero dynamic allocation, zero exceptions, zero hardcoded passphrases/salts.
 *   - All intermediate key material and XML plaintext buffers are zeroized on exit.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Applications/SecurityVault/TotpVaultModel.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::security_vault
{

/// @brief Parsed KeePass KDBX 3.x / 4.x outer header metadata.
struct KdbxMetadata
{
    std::uint16_t versionMajor{0U};
    std::uint16_t versionMinor{0U};
    std::uint32_t compressionFlags{0U};
    std::size_t headerLengthBytes{0U};
    std::array<std::uint8_t, 32U> masterSeed{};
    std::array<std::uint8_t, 12U> chachaNonce{};
    bool isChaCha20{false};
};

/// @brief Outcome report returned after importing a KDBX3/4 archive into `TotpVaultModel`.
struct KdbxImportReport
{
    std::size_t entriesImported{0U};
    std::size_t totpEntriesImported{0U};
    std::size_t entriesSkipped{0U};
    std::uint16_t sourceVersionMajor{0U};
};

/// @brief KeePass KDBX 3.x and 4.x binary container codec, importer, and exporter.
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
    static constexpr std::size_t kMaxXmlBytes = 2048U;

    /// @brief Parses and validates the outer TLV header of a KDBX3 or KDBX4 container.
    [[nodiscard]] static foundation::Expected<KdbxMetadata>
    InspectHeader(std::span<const std::uint8_t> kdbxBytes) noexcept;

    /// @brief Exports unlocked `vault` entries into a KDBX3 or KDBX4 binary container.
    [[nodiscard]] static foundation::Expected<std::size_t>
    ExportVault(const TotpVaultModel& vault, std::span<const std::uint8_t> passphrase,
                std::span<const std::uint8_t, kMasterSeedBytes> masterSeed,
                std::span<const std::uint8_t, kChaChaNonceBytes> nonce,
                std::span<std::uint8_t> outBuffer, std::uint64_t nowMs,
                std::uint16_t versionMajor = kVersionKdbx4) noexcept;

    /// @brief Authenticates, decrypts, and imports entries from a KDBX3/4 buffer into `destVault`.
    [[nodiscard]] static foundation::Expected<KdbxImportReport>
    ImportVault(std::span<const std::uint8_t> kdbxBytes, std::span<const std::uint8_t> passphrase,
                TotpVaultModel& destVault, std::uint64_t nowMs) noexcept;
};

} // namespace gbx::apps::security_vault
