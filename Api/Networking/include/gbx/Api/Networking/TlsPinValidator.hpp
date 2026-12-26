/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   TlsPinValidator.hpp
 *
 * Constant-time SPKI SHA-256 certificate pin validator supporting rotation
 * backup pins, clock-synced expiry enforcement, RF gating, and checkpointing.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking
{

using SpkiSha256Digest = std::array<std::uint8_t, 32U>;

/// @brief Single pinned SubjectPublicKeyInfo SHA-256 entry with optional validity window.
struct TlsPinEntry
{
    SpkiSha256Digest digest{};
    std::uint64_t notBeforeEpochSec{0ULL};
    std::uint64_t notAfterEpochSec{0ULL};
    bool isBackup{false};
    bool active{false};
};

/// @brief Peer certificate and system state inputs evaluated by TlsPinValidator.
struct TlsPeerCheckInput
{
    SpkiSha256Digest peerSpki{};
    std::uint64_t certNotBeforeEpochSec{0ULL};
    std::uint64_t certNotAfterEpochSec{0ULL};
    std::uint64_t currentEpochSec{0ULL};
    bool clockSynced{false};
    bool airplaneModeActive{false};
};

/// @brief Outcome of a TLS SPKI pin and validity-window check.
enum class TlsPinVerdict : std::uint8_t
{
    AcceptedPrimary = 0U,
    AcceptedBackup = 1U,
    RejectedAirplaneMode = 2U,
    RejectedClockUnsynced = 3U,
    RejectedNoPins = 4U,
    RejectedCertNotYetValid = 5U,
    RejectedCertExpired = 6U,
    RejectedPinWindowExpired = 7U,
    RejectedPinMismatch = 8U,
};

/// @brief Verdict plus matched slot index returned by TlsPinValidator::Validate.
struct TlsPinCheckResult
{
    TlsPinVerdict verdict{TlsPinVerdict::RejectedPinMismatch};
    std::uint8_t matchedSlot{0U};

    [[nodiscard]] constexpr bool IsAccepted() const noexcept
    {
        return verdict == TlsPinVerdict::AcceptedPrimary ||
               verdict == TlsPinVerdict::AcceptedBackup;
    }
};

/// @brief Constant-time SPKI SHA-256 pin validator with rotation backup pins,
/// clock-synced expiry enforcement, Airplane RF gating, and CRC-32 checkpointing.
class TlsPinValidator
{
public:
    static constexpr std::size_t kMaxPins = 4U;
    static constexpr std::uint32_t kCheckpointMagic = 0x5450494EU; // "TPIN"
    static constexpr std::uint32_t kCheckpointSchema = 1U;
    static constexpr std::size_t kPinRecordBytes = 50U;
    static constexpr std::size_t kMaxCheckpointBytes = 16U + 4U + (kMaxPins * kPinRecordBytes);

    TlsPinValidator() noexcept = default;

    void Clear() noexcept;
    void SetRequireClockSync(bool required) noexcept { m_requireClockSync = required; }
    [[nodiscard]] bool RequiresClockSync() const noexcept { return m_requireClockSync; }
    [[nodiscard]] std::size_t PinCount() const noexcept { return m_pinCount; }
    [[nodiscard]] bool HasRotationBackup() const noexcept;

    [[nodiscard]] foundation::Status AddPin(const SpkiSha256Digest& digest, bool isBackup = false,
                                            std::uint64_t notBeforeEpochSec = 0ULL,
                                            std::uint64_t notAfterEpochSec = 0ULL) noexcept;

    [[nodiscard]] TlsPinCheckResult Validate(const TlsPeerCheckInput& input) const noexcept;

    [[nodiscard]] foundation::Status Enforce(const TlsPeerCheckInput& input) const noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    SealCheckpoint(std::span<std::uint8_t> destination) const noexcept;

    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept;

    [[nodiscard]] static bool ConstantTimeEquals(std::span<const std::uint8_t> lhs,
                                                 std::span<const std::uint8_t> rhs) noexcept;

    [[nodiscard]] static foundation::Expected<SpkiSha256Digest>
    ParsePinHex(std::string_view hexText) noexcept;

private:
    [[nodiscard]] static bool IsAllZero(const SpkiSha256Digest& digest) noexcept;

    std::array<TlsPinEntry, kMaxPins> m_pins{};
    std::size_t m_pinCount{0U};
    bool m_requireClockSync{true};
};

} // namespace gbx::api::networking
