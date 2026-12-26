/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   TotpVaultCodec.cpp
 *
 * PBKDF2/HMAC key-tag derivation and two-phase sealed checkpoint codec for
 * `TotpVaultModel`. Scrubs transient key/tag buffers on every exit path.
 */

#include "gbx/Applications/SecurityVault/TotpVaultModel.hpp"

#include <array>
#include <cstring>

#include "gbx/Api/Security/HmacEngine.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::apps::security_vault
{
using api::security::HmacEngine;
using api::security::ScopedMemoryZeroizer;
using foundation::BinaryReader;
using foundation::BinaryWriter;
using foundation::CheckpointEnvelope;
using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;
using foundation::unexpected;

namespace
{

template <typename T> [[nodiscard]] bool ReadInto(Expected<T> value, T& out) noexcept
{
    if (!value.has_value())
    {
        return false;
    }
    out = value.value();
    return true;
}

template <typename Auth> [[nodiscard]] bool WriteAuth(BinaryWriter& w, const Auth& p) noexcept
{
    return w.WriteU32(p.iterations).is_ok() && w.WriteBytes(p.salt).is_ok() &&
           w.WriteBytes(p.verifier).is_ok();
}

template <typename Auth> [[nodiscard]] bool ReadAuth(BinaryReader& r, Auth& p) noexcept
{
    return ReadInto(r.ReadU32(), p.iterations) && r.ReadBytes(p.salt).is_ok() &&
           r.ReadBytes(p.verifier).is_ok();
}

[[nodiscard]] bool ValidateSlot(BinaryReader& r) noexcept
{
    std::uint8_t occ = 0U;
    if (!ReadInto(r.ReadU8(), occ) || occ > 1U)
    {
        return false;
    }
    if (occ == 0U)
    {
        return true;
    }
    std::uint8_t totp = 0U;
    std::uint16_t len = 0U;
    if (!ReadInto(r.ReadU8(), totp) || totp > 1U || !ReadInto(r.ReadU16(), len) ||
        len > EncryptedVaultSlot::kMaxPayloadBytes)
    {
        return false;
    }
    const std::size_t skipBytes =
        static_cast<std::size_t>(EncryptedVaultSlot::kNonceBytes + EncryptedVaultSlot::kTagBytes) +
        len;
    return r.SliceBytes(skipBytes).has_value();
}

[[nodiscard]] bool DecodeSlot(BinaryReader& r, EncryptedVaultSlot& s) noexcept
{
    std::uint8_t occ = 0U;
    std::uint8_t totp = 0U;
    if (!ReadInto(r.ReadU8(), occ))
    {
        return false;
    }
    s.occupied = (occ != 0U);
    if (!s.occupied)
    {
        s.hasTotp = false;
        s.ciphertextLen = 0U;
        return true;
    }
    if (!ReadInto(r.ReadU8(), totp) || !ReadInto(r.ReadU16(), s.ciphertextLen) ||
        s.ciphertextLen > EncryptedVaultSlot::kMaxPayloadBytes)
    {
        return false;
    }
    s.hasTotp = (totp != 0U);
    return r.ReadBytes(s.nonce).is_ok() && r.ReadBytes(s.tag).is_ok() &&
           r.ReadBytes({s.ciphertext.data(), s.ciphertextLen}).is_ok();
}

[[nodiscard]] Status DeriveKeyTag(std::span<const std::uint8_t> passphrase,
                                  std::span<const std::uint8_t> salt, std::uint32_t iterations,
                                  std::string_view tagLabel, std::span<std::uint8_t, 32U> outKey,
                                  std::span<std::uint8_t, 32U> outTag) noexcept
{
    if (const auto st = HmacEngine::Pbkdf2Derive(passphrase, salt, iterations, outKey); !st.is_ok())
    {
        return st;
    }
    // Derive domain-separated HMAC tag so verifier comparison never leaks the raw AES key.
    auto tag = HmacEngine::Compute(
        outKey, std::span<const std::uint8_t>{
                    reinterpret_cast<const std::uint8_t*>(tagLabel.data()), tagLabel.size()});
    if (!tag.has_value())
    {
        api::security::secure_zero_bytes(outKey);
        return tag.error();
    }
    ScopedMemoryZeroizer guard{std::span<std::uint8_t>{tag.value()}};
    std::memcpy(outTag.data(), tag.value().data(), outTag.size());
    return Status::ok();
}

} // namespace

Status TotpVaultModel::SetupProfile(AuthProfile& profile, std::span<const std::uint8_t> passphrase,
                                    std::span<const std::uint8_t> salt, std::uint32_t iterations,
                                    std::string_view tagLabel,
                                    std::span<std::uint8_t, kKeyBytes> outKey) noexcept
{
    if (passphrase.empty() || salt.size() != kSaltBytes || iterations == 0U)
    {
        return StatusCode::InvalidArgument;
    }
    if (const auto st =
            DeriveKeyTag(passphrase, salt, iterations, tagLabel, outKey, profile.verifier);
        !st.is_ok())
    {
        return st;
    }
    std::memcpy(profile.salt.data(), salt.data(), kSaltBytes);
    profile.iterations = iterations;
    return Status::ok();
}

bool TotpVaultModel::VerifyProfile(const AuthProfile& profile,
                                   std::span<const std::uint8_t> passphrase,
                                   std::string_view tagLabel,
                                   std::span<std::uint8_t, kKeyBytes> outKey) noexcept
{
    std::array<std::uint8_t, kVerifierBytes> tag{};
    ScopedMemoryZeroizer guard{std::span<std::uint8_t>{tag}};
    return DeriveKeyTag(passphrase, profile.salt, profile.iterations, tagLabel, outKey, tag)
               .is_ok() &&
           api::security::constant_time_equals(tag, profile.verifier);
}

Expected<std::size_t>
TotpVaultModel::SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept
{
    if (m_state == VaultState::Uninitialized)
    {
        return unexpected(Status{StatusCode::InvalidState});
    }
    std::array<std::uint8_t, kCheckpointBufferBytes> scratch{};
    BinaryWriter w{scratch};
    bool ok = WriteAuth(w, m_master) && w.WriteU8(m_decoyConfigured ? 1U : 0U).is_ok() &&
              WriteAuth(w, m_decoy) && w.WriteU64(m_autoLockTimeoutMs).is_ok() &&
              w.WriteU64(m_nonceCounter).is_ok();
    for (const auto& s : m_slots)
    {
        ok = ok && w.WriteU8(s.occupied ? 1U : 0U).is_ok() &&
             (!s.occupied ||
              (w.WriteU8(s.hasTotp ? 1U : 0U).is_ok() && w.WriteU16(s.ciphertextLen).is_ok() &&
               w.WriteBytes(s.nonce).is_ok() && w.WriteBytes(s.tag).is_ok() &&
               w.WriteBytes({s.ciphertext.data(), s.ciphertextLen}).is_ok()));
    }
    if (!ok)
    {
        return unexpected(w.GetStatus());
    }
    return CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointVersion, w.WrittenSpan(),
                                    destination);
}

Status TotpVaultModel::RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept
{
    const auto payload =
        CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointVersion, envelopeBytes);
    if (!payload.has_value())
    {
        return payload.error();
    }
    BinaryReader check{payload.value()};
    AuthProfile tmpMaster{};
    AuthProfile tmpDecoy{};
    std::uint8_t decoyFlag = 0U;
    std::uint64_t tmpTimeout = 0ULL;
    std::uint64_t tmpNonce = 0ULL;
    // Validate the entire envelope before scrubbing existing in-memory vault state.
    constexpr std::uint32_t kMaxKdfIterations = 1000000U;
    bool valid = ReadAuth(check, tmpMaster) && tmpMaster.iterations > 0U &&
                 tmpMaster.iterations <= kMaxKdfIterations && ReadInto(check.ReadU8(), decoyFlag) &&
                 decoyFlag <= 1U && ReadAuth(check, tmpDecoy) &&
                 (decoyFlag == 0U ||
                  (tmpDecoy.iterations > 0U && tmpDecoy.iterations <= kMaxKdfIterations)) &&
                 ReadInto(check.ReadU64(), tmpTimeout) && ReadInto(check.ReadU64(), tmpNonce) &&
                 tmpNonce > 0ULL;
    for (std::size_t i = 0U; valid && i < kMaxEntries; ++i)
    {
        valid = ValidateSlot(check);
    }
    if (!valid || !check.IsAtEnd())
    {
        return StatusCode::CheckpointCorrupt;
    }

    PanicScrub();
    BinaryReader r{payload.value()};
    bool ok = ReadAuth(r, m_master) && ReadInto(r.ReadU8(), decoyFlag) && ReadAuth(r, m_decoy) &&
              ReadInto(r.ReadU64(), m_autoLockTimeoutMs) && ReadInto(r.ReadU64(), m_nonceCounter);
    m_decoyConfigured = (decoyFlag != 0U);
    for (auto& s : m_slots)
    {
        ok = ok && DecodeSlot(r, s);
    }
    if (!ok || !r.IsAtEnd())
    {
        PanicScrub();
        return StatusCode::CheckpointCorrupt;
    }
    m_state = VaultState::Locked;
    return Status::ok();
}

} // namespace gbx::apps::security_vault
