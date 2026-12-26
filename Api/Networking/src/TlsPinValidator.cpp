/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   TlsPinValidator.cpp
 *
 * Constant-time SPKI SHA-256 pin validator implementation with clock-synced
 * expiry enforcement, backup rotation pins, and CheckpointEnvelope storage.
 */

#include "gbx/Api/Networking/TlsPinValidator.hpp"

#include <atomic>

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::api::networking
{
namespace
{

[[nodiscard]] int DecodeHexNibble(char ch) noexcept
{
    const char lower = foundation::AsciiText::ToLower(ch);
    if (lower >= '0' && lower <= '9')
    {
        return lower - '0';
    }
    if (lower >= 'a' && lower <= 'f')
    {
        return 10 + (lower - 'a');
    }
    return -1;
}

[[nodiscard]] bool IsWithinWindow(std::uint64_t nowSec, std::uint64_t notBefore,
                                  std::uint64_t notAfter) noexcept
{
    return (notBefore == 0ULL || nowSec >= notBefore) && (notAfter == 0ULL || nowSec <= notAfter);
}

} // namespace

void TlsPinValidator::Clear() noexcept
{
    m_pins.fill(TlsPinEntry{});
    m_pinCount = 0U;
}

bool TlsPinValidator::HasRotationBackup() const noexcept
{
    bool hasPrimary = false;
    bool hasBackup = false;
    for (std::size_t i = 0U; i < m_pinCount; ++i)
    {
        if (!m_pins[i].active)
        {
            continue;
        }
        hasPrimary = hasPrimary || !m_pins[i].isBackup;
        hasBackup = hasBackup || m_pins[i].isBackup;
    }
    return hasPrimary && hasBackup;
}

foundation::Status TlsPinValidator::AddPin(const SpkiSha256Digest& digest, bool isBackup,
                                           std::uint64_t notBeforeEpochSec,
                                           std::uint64_t notAfterEpochSec) noexcept
{
    if (IsAllZero(digest) || (notAfterEpochSec != 0ULL && notBeforeEpochSec > notAfterEpochSec))
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (m_pinCount >= kMaxPins)
    {
        return foundation::StatusCode::OutOfRange;
    }
    m_pins[m_pinCount++] = TlsPinEntry{digest, notBeforeEpochSec, notAfterEpochSec, isBackup, true};
    return foundation::Status::ok();
}

TlsPinCheckResult TlsPinValidator::Validate(const TlsPeerCheckInput& input) const noexcept
{
    if (input.airplaneModeActive)
    {
        return TlsPinCheckResult{TlsPinVerdict::RejectedAirplaneMode, 0U};
    }
    if (m_pinCount == 0U)
    {
        return TlsPinCheckResult{TlsPinVerdict::RejectedNoPins, 0U};
    }
    if (m_requireClockSync && !input.clockSynced)
    {
        return TlsPinCheckResult{TlsPinVerdict::RejectedClockUnsynced, 0U};
    }
    if (input.clockSynced)
    {
        if (input.certNotBeforeEpochSec != 0ULL &&
            input.currentEpochSec < input.certNotBeforeEpochSec)
        {
            return TlsPinCheckResult{TlsPinVerdict::RejectedCertNotYetValid, 0U};
        }
        if (input.certNotAfterEpochSec != 0ULL &&
            input.currentEpochSec > input.certNotAfterEpochSec)
        {
            return TlsPinCheckResult{TlsPinVerdict::RejectedCertExpired, 0U};
        }
    }

    // Evaluate every slot unconditionally to avoid leaking matching pin index.
    bool matchedAny = false;
    bool matchedBackup = false;
    bool matchedWindowOk = false;
    std::uint8_t matchedIndex = 0U;
    for (std::size_t i = 0U; i < m_pinCount; ++i)
    {
        const TlsPinEntry& entry = m_pins[i];
        const bool eq = entry.active && ConstantTimeEquals(entry.digest, input.peerSpki);
        const bool winOk =
            !input.clockSynced ||
            IsWithinWindow(input.currentEpochSec, entry.notBeforeEpochSec, entry.notAfterEpochSec);
        if (eq)
        {
            matchedAny = true;
            matchedBackup = entry.isBackup;
            matchedWindowOk = winOk;
            matchedIndex = static_cast<std::uint8_t>(i);
        }
    }
    if (!matchedAny)
    {
        return TlsPinCheckResult{TlsPinVerdict::RejectedPinMismatch, 0U};
    }
    if (!matchedWindowOk)
    {
        return TlsPinCheckResult{TlsPinVerdict::RejectedPinWindowExpired, matchedIndex};
    }
    return TlsPinCheckResult{matchedBackup ? TlsPinVerdict::AcceptedBackup
                                           : TlsPinVerdict::AcceptedPrimary,
                             matchedIndex};
}

foundation::Status TlsPinValidator::Enforce(const TlsPeerCheckInput& input) const noexcept
{
    switch (Validate(input).verdict)
    {
    case TlsPinVerdict::AcceptedPrimary:
    case TlsPinVerdict::AcceptedBackup:
        return foundation::Status::ok();
    case TlsPinVerdict::RejectedAirplaneMode:
        return foundation::StatusCode::DeviceOffline;
    case TlsPinVerdict::RejectedClockUnsynced:
        return foundation::StatusCode::InvalidState;
    case TlsPinVerdict::RejectedNoPins:
        return foundation::StatusCode::KeyNotFound;
    case TlsPinVerdict::RejectedCertNotYetValid:
    case TlsPinVerdict::RejectedCertExpired:
    case TlsPinVerdict::RejectedPinWindowExpired:
    case TlsPinVerdict::RejectedPinMismatch:
        return foundation::StatusCode::AuthenticationFailed;
    }
    return foundation::StatusCode::InternalError;
}

foundation::Expected<std::size_t>
TlsPinValidator::SealCheckpoint(std::span<std::uint8_t> destination) const noexcept
{
    std::array<std::uint8_t, 4U + (kMaxPins * kPinRecordBytes)> payload{};
    foundation::BinaryWriter writer{payload};
    static_cast<void>(writer.WriteU8(static_cast<std::uint8_t>(m_pinCount)));
    static_cast<void>(writer.WriteU8(m_requireClockSync ? 1U : 0U));
    static_cast<void>(writer.WriteU16(0U));
    for (std::size_t i = 0U; i < m_pinCount; ++i)
    {
        const TlsPinEntry& entry = m_pins[i];
        static_cast<void>(writer.WriteBytes(entry.digest));
        static_cast<void>(writer.WriteU64(entry.notBeforeEpochSec));
        static_cast<void>(writer.WriteU64(entry.notAfterEpochSec));
        static_cast<void>(writer.WriteU8(entry.isBackup ? 1U : 0U));
        static_cast<void>(writer.WriteU8(entry.active ? 1U : 0U));
    }
    if (!writer.GetStatus().is_ok())
    {
        return foundation::unexpected(writer.GetStatus());
    }
    return foundation::CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchema,
                                                writer.WrittenSpan(), destination);
}

foundation::Status
TlsPinValidator::RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept
{
    const auto payload =
        foundation::CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchema, envelopeBytes);
    if (!payload.has_value())
    {
        return payload.error();
    }
    foundation::BinaryReader reader{payload.value()};
    const auto count = reader.ReadU8();
    const auto requireSync = reader.ReadU8();
    const auto reserved = reader.ReadU16();
    if (!count.has_value() || !requireSync.has_value() || !reserved.has_value() ||
        count.value() > kMaxPins || reserved.value() != 0U)
    {
        return foundation::StatusCode::CheckpointCorrupt;
    }
    std::array<TlsPinEntry, kMaxPins> restored{};
    for (std::size_t i = 0U; i < count.value(); ++i)
    {
        TlsPinEntry& entry = restored[i];
        if (!reader.ReadBytes(entry.digest).is_ok())
        {
            return foundation::StatusCode::CheckpointCorrupt;
        }
        const auto notBefore = reader.ReadU64();
        const auto notAfter = reader.ReadU64();
        const auto isBackup = reader.ReadU8();
        const auto active = reader.ReadU8();
        if (!notBefore.has_value() || !notAfter.has_value() || !isBackup.has_value() ||
            !active.has_value() || IsAllZero(entry.digest))
        {
            return foundation::StatusCode::CheckpointCorrupt;
        }
        entry.notBeforeEpochSec = notBefore.value();
        entry.notAfterEpochSec = notAfter.value();
        entry.isBackup = (isBackup.value() != 0U);
        entry.active = (active.value() != 0U);
    }
    if (!reader.IsAtEnd())
    {
        return foundation::StatusCode::CheckpointCorrupt;
    }
    m_pins = restored;
    m_pinCount = count.value();
    m_requireClockSync = (requireSync.value() != 0U);
    return foundation::Status::ok();
}

bool TlsPinValidator::ConstantTimeEquals(std::span<const std::uint8_t> lhs,
                                         std::span<const std::uint8_t> rhs) noexcept
{
    volatile std::size_t diffAcc = lhs.size() ^ rhs.size();
    const std::uint8_t dummy = 0U;
    const std::uint8_t* rhsPtr = rhs.empty() ? &dummy : rhs.data();
    volatile std::uint8_t byteDiff = 0U;
    for (std::size_t i = 0U; i < lhs.size(); ++i)
    {
        const std::size_t mask = 0U - static_cast<std::size_t>(i < rhs.size());
        const auto rhsByte =
            static_cast<std::uint8_t>(rhsPtr[i & mask] & static_cast<std::uint8_t>(mask));
        byteDiff = static_cast<std::uint8_t>(byteDiff | (lhs[i] ^ rhsByte));
    }
    // Memory fence prevents compiler from short-circuiting constant-time XOR accumulation.
    std::atomic_signal_fence(std::memory_order_seq_cst);
    diffAcc = diffAcc | static_cast<std::size_t>(byteDiff);
    return diffAcc == 0U;
}

foundation::Expected<SpkiSha256Digest>
TlsPinValidator::ParsePinHex(std::string_view hexText) noexcept
{
    if (hexText.size() == 71U &&
        foundation::AsciiText::EqualsIgnoreCase(hexText.substr(0U, 7U), "sha256:"))
    {
        hexText.remove_prefix(7U);
    }
    if (hexText.size() != 64U)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    SpkiSha256Digest digest{};
    for (std::size_t i = 0U; i < digest.size(); ++i)
    {
        const int hi = DecodeHexNibble(hexText[i * 2U]);
        const int lo = DecodeHexNibble(hexText[(i * 2U) + 1U]);
        if (hi < 0 || lo < 0)
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::InvalidArgument});
        }
        digest[i] = static_cast<std::uint8_t>((static_cast<unsigned>(hi) << 4U) |
                                              static_cast<unsigned>(lo));
    }
    return digest;
}

bool TlsPinValidator::IsAllZero(const SpkiSha256Digest& digest) noexcept
{
    std::uint8_t acc = 0U;
    for (const std::uint8_t byte : digest)
    {
        acc = static_cast<std::uint8_t>(acc | byte);
    }
    return acc == 0U;
}

} // namespace gbx::api::networking
