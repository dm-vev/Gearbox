/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   TotpVaultPersistence.hpp
 *
 * RFC 6238 TOTP generator supporting HMAC-SHA-1 (standard default),
 * HMAC-SHA-256, and HMAC-SHA-512 backed by the real Wall Clock Unix epoch,
 * plus encrypted `/sd/vault/vault.enc` persistence and secure scrub helpers.
 *
 * Invariants:
 *   - Zero hardcoded passphrases or demo salts anywhere in this module.
 *   - Rejects pre-plausible cold-boot RTC epochs (< 2024-01-01T00:00:00Z).
 *   - Zero dynamic allocation; stack checkpoint buffers zeroized on exit.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/SecurityVault/TotpVaultModel.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::security_vault
{

/// @brief Hash algorithm for RFC 6238 TOTP (defaults to SHA-1 for universal 2FA compatibility).
enum class TotpHashAlgorithm : std::uint8_t
{
    Sha1 = 0U,   ///< RFC 6238 default (Google Authenticator / Authy / GitHub standard).
    Sha256 = 1U, ///< HMAC-SHA-256.
    Sha512 = 2U, ///< HMAC-SHA-512.
};

/// @brief Minimal storage hooks allowing host tests to substitute `/sd/vault/vault.enc` I/O.
struct VaultClipboardHooks
{
    void* context{};
    bool (*copy)(void*, std::string_view, std::uint64_t, std::uint64_t) noexcept {};
    void (*expire)(void*, std::uint64_t) noexcept {};
    void (*lock)(void*) noexcept {};
};

struct VaultFileHooks
{
    void* userContext{nullptr};
    foundation::Status (*writeFile)(void* ctx, std::string_view path,
                                    std::span<const std::uint8_t> data) noexcept {nullptr};
    foundation::Expected<std::size_t> (*readFile)(void* ctx, std::string_view path,
                                                  std::span<std::uint8_t> dst) noexcept {nullptr};
    foundation::Status (*scrubFile)(void* ctx, std::string_view path) noexcept {nullptr};
    VaultClipboardHooks clipboard{};
};

/// @brief Compact freestanding FIPS 180-4 SHA-512 / RFC 2104 HMAC-SHA-512 helper.
namespace detail
{
[[nodiscard]] foundation::Expected<std::array<std::uint8_t, 64U>>
ComputeHmacSha512(std::span<const std::uint8_t> key,
                  std::span<const std::uint8_t> message) noexcept;
} // namespace detail

/// @brief RFC 6238 multi-algorithm TOTP generator and encrypted `/sd/vault/vault.enc` persistence.
class TotpVaultPersistence
{
public:
    static constexpr std::string_view kDefaultVaultPath = "/sd/vault/vault.enc";
    static constexpr std::int64_t kMinPlausibleUnixSeconds =
        1'704'067'200LL; // 2024-01-01T00:00:00Z
    static constexpr std::uint32_t kDefaultPeriodSeconds = 30U;
    static constexpr std::size_t kMaxEnvelopeBytes = TotpVaultModel::kCheckpointBufferBytes + 128U;

    /// @brief Generates an RFC 6238 TOTP code for explicit Unix epoch seconds.
    [[nodiscard]] static foundation::Expected<std::uint32_t>
    GenerateTotp(std::span<const std::uint8_t> secret, std::uint64_t unixSeconds,
                 TotpHashAlgorithm algorithm = TotpHashAlgorithm::Sha1,
                 std::uint32_t periodSeconds = kDefaultPeriodSeconds,
                 std::uint8_t digits = 6U) noexcept;

    /// @brief Generates an RFC 6238 TOTP code using the live Wall Clock (`SystemClock::now_utc()`).
    [[nodiscard]] static foundation::Expected<std::uint32_t> GenerateTotpNow(
        std::span<const std::uint8_t> secret, TotpHashAlgorithm algorithm = TotpHashAlgorithm::Sha1,
        std::uint32_t periodSeconds = kDefaultPeriodSeconds, std::uint8_t digits = 6U) noexcept;

    /// @brief Computes an entry's live RFC 6238 TOTP code using the real Wall Clock Unix epoch.
    [[nodiscard]] static foundation::Expected<std::uint32_t>
    ComputeEntryTotpNow(TotpVaultModel& vault, std::size_t slotIndex, std::uint64_t nowMs,
                        TotpHashAlgorithm algorithm = TotpHashAlgorithm::Sha1) noexcept;

    /// @brief Encrypts and writes `vault` checkpoint to `/sd/vault/vault.enc`.
    [[nodiscard]] static foundation::Status
    SaveToFile(const TotpVaultModel& vault, std::string_view path = kDefaultVaultPath,
               const VaultFileHooks* hooks = nullptr) noexcept;

    /// @brief Loads and verifies an encrypted vault checkpoint from `/sd/vault/vault.enc`.
    [[nodiscard]] static foundation::Status
    LoadFromFile(TotpVaultModel& vault, std::string_view path = kDefaultVaultPath,
                 const VaultFileHooks* hooks = nullptr) noexcept;

    /// @brief Overwrites `/sd/vault/vault.enc` with zeros and removes it from storage.
    [[nodiscard]] static foundation::Status
    ScrubFile(std::string_view path = kDefaultVaultPath,
              const VaultFileHooks* hooks = nullptr) noexcept;
};

} // namespace gbx::apps::security_vault
