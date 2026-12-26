/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   TotpVaultModel.cpp
 *
 * RFC 4648 Base32 decoding, RFC 6238 HMAC-SHA-256 TOTP generation, decoy
 * unlock handling, and AES-256-GCM encrypted slot access for `TotpVaultModel`.
 */

#include "gbx/Applications/SecurityVault/TotpVaultModel.hpp"

#include <cstring>

#include "gbx/Api/Security/HmacEngine.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::apps::security_vault
{
using api::security::HmacEngine;
using api::security::ScopedMemoryZeroizer;
using foundation::AsciiText;
using foundation::BinaryReader;
using foundation::BinaryWriter;
using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;
using foundation::unexpected;

namespace
{
constexpr std::string_view kMasterDomain = "gbx.vault.master.v1";
constexpr std::string_view kDecoyDomain = "gbx.vault.decoy.v1";

template <typename T> [[nodiscard]] bool ReadInto(Expected<T> value, T& out) noexcept
{
    if (!value.has_value())
    {
        return false;
    }
    out = value.value();
    return true;
}

[[nodiscard]] Status SerializeCredential(const CredentialInput& in, std::span<std::uint8_t> out,
                                         std::size_t& outLen) noexcept
{
    const bool hasTotp = !in.totpSecret.empty();
    if (in.label.empty() || in.label.size() > CredentialRecord::kMaxLabelBytes ||
        in.username.size() > CredentialRecord::kMaxUsernameBytes ||
        in.secret.size() > CredentialRecord::kMaxSecretBytes ||
        in.totpSecret.size() > CredentialRecord::kMaxTotpSecretBytes)
    {
        return StatusCode::OutOfRange;
    }
    if (hasTotp && (in.totpPeriodSeconds == 0U || (in.totpDigits != 6U && in.totpDigits != 8U)))
    {
        return StatusCode::InvalidArgument;
    }
    BinaryWriter w{out};
    const bool ok = w.WriteLengthPrefixedString(in.label).is_ok() &&
                    w.WriteLengthPrefixedString(in.username).is_ok() &&
                    w.WriteLengthPrefixedString(in.secret).is_ok() &&
                    w.WriteU8(hasTotp ? 1U : 0U).is_ok() &&
                    w.WriteU32(in.totpPeriodSeconds).is_ok() && w.WriteU8(in.totpDigits).is_ok() &&
                    w.WriteU8(static_cast<std::uint8_t>(in.totpSecret.size())).is_ok() &&
                    (!hasTotp || w.WriteBytes(in.totpSecret).is_ok());
    outLen = ok ? w.BytesWritten() : 0U;
    return ok ? Status::ok() : w.GetStatus();
}

[[nodiscard]] Status DeserializeCredential(std::span<const std::uint8_t> data,
                                           CredentialRecord& rec) noexcept
{
    rec.Clear();
    BinaryReader r{data};
    std::string_view lbl{}, usr{}, sec{};
    std::uint8_t hasT = 0U, tlen = 0U;
    const bool ok =
        ReadInto(r.ReadLengthPrefixedString(), lbl) &&
        ReadInto(r.ReadLengthPrefixedString(), usr) &&
        ReadInto(r.ReadLengthPrefixedString(), sec) && ReadInto(r.ReadU8(), hasT) &&
        ReadInto(r.ReadU32(), rec.totpPeriodSeconds) && ReadInto(r.ReadU8(), rec.totpDigits) &&
        ReadInto(r.ReadU8(), tlen) && tlen <= CredentialRecord::kMaxTotpSecretBytes &&
        rec.label.assign(lbl) && rec.username.assign(usr) && rec.secret.assign(sec) &&
        (tlen == 0U || r.ReadBytes(std::span<std::uint8_t>{rec.totpSecret.data(), tlen}).is_ok()) &&
        r.IsAtEnd();
    if (!ok)
    {
        rec.Clear();
        return StatusCode::MalformedPayload;
    }
    rec.hasTotp = (hasT != 0U);
    rec.totpSecretLen = tlen;
    return Status::ok();
}
} // namespace

Expected<std::size_t> TotpVaultModel::DecodeBase32(std::string_view encoded,
                                                   std::span<std::uint8_t> outBytes) noexcept
{
    std::uint32_t acc = 0U, bits = 0U;
    std::size_t written = 0U;
    bool pad = false;
    for (const char raw : encoded)
    {
        if (raw == ' ' || raw == '\t' || raw == '-' || raw == '\r' || raw == '\n')
        {
            continue;
        }
        if (raw == '=')
        {
            pad = true;
            continue;
        }
        const char ch = AsciiText::ToUpper(raw);
        const int v =
            pad ? -1
                : ((ch >= 'A' && ch <= 'Z') ? (ch - 'A')
                                            : ((ch >= '2' && ch <= '7') ? (ch - '2' + 26) : -1));
        if (v < 0)
        {
            return unexpected(Status{StatusCode::MalformedPayload});
        }
        acc = (acc << 5U) | static_cast<std::uint32_t>(v);
        bits += 5U;
        if (bits >= 8U)
        {
            bits -= 8U;
            if (written >= outBytes.size())
            {
                return unexpected(Status{StatusCode::BufferTooSmall});
            }
            outBytes[written++] = static_cast<std::uint8_t>((acc >> bits) & 0xFFU);
        }
    }
    // Reject non-zero trailing pad bits per RFC 4648 canonical Base32 decoding rules.
    return (bits < 5U && (acc & ((1U << bits) - 1U)) == 0U)
               ? Expected<std::size_t>{written}
               : Expected<std::size_t>{unexpected(Status{StatusCode::MalformedPayload})};
}

Expected<std::uint32_t> TotpVaultModel::GenerateTotpSha256(std::span<const std::uint8_t> secret,
                                                           std::uint64_t unixSeconds,
                                                           std::uint32_t periodSeconds,
                                                           std::uint8_t digits) noexcept
{
    if (secret.empty() || periodSeconds == 0U || (digits != 6U && digits != 8U))
    {
        return unexpected(Status{StatusCode::InvalidArgument});
    }
    std::array<std::uint8_t, 8U> counter{};
    foundation::write_big_endian_u64(counter.data(), unixSeconds / periodSeconds);
    auto mac = HmacEngine::Compute(secret, counter);
    if (!mac.has_value())
    {
        return unexpected(mac.error());
    }
    ScopedMemoryZeroizer guard{std::span<std::uint8_t>{mac.value()}};
    const std::size_t off = static_cast<std::size_t>(mac.value()[31U] & 0x0FU);
    const std::uint32_t raw = (static_cast<std::uint32_t>(mac.value()[off] & 0x7FU) << 24U) |
                              (static_cast<std::uint32_t>(mac.value()[off + 1U]) << 16U) |
                              (static_cast<std::uint32_t>(mac.value()[off + 2U]) << 8U) |
                              static_cast<std::uint32_t>(mac.value()[off + 3U]);
    return raw % ((digits == 8U) ? 100000000U : 1000000U);
}

Status TotpVaultModel::Initialize(std::span<const std::uint8_t> masterPassphrase,
                                  std::span<const std::uint8_t> salt, std::uint32_t kdfIterations,
                                  std::uint64_t autoLockTimeoutMs, std::uint64_t nowMs) noexcept
{
    if (masterPassphrase.empty() || salt.size() != kSaltBytes || kdfIterations == 0U)
    {
        return StatusCode::InvalidArgument;
    }
    PanicScrub();
    std::array<std::uint8_t, kKeyBytes> key{};
    ScopedMemoryZeroizer guard{std::span<std::uint8_t>{key}};
    if (const auto st =
            SetupProfile(m_master, masterPassphrase, salt, kdfIterations, kMasterDomain, key);
        !st.is_ok())
    {
        return st;
    }
    if (const auto kst = m_cipher.SetKey(key); !kst.is_ok())
    {
        PanicScrub();
        return kst;
    }
    m_autoLockTimeoutMs = autoLockTimeoutMs;
    m_lastActivityMs = nowMs;
    m_state = VaultState::Unlocked;
    return Status::ok();
}

Status TotpVaultModel::ConfigureDecoyPassphrase(std::span<const std::uint8_t> decoyPassphrase,
                                                std::span<const std::uint8_t> decoySalt,
                                                std::uint32_t kdfIterations) noexcept
{
    if (m_state != VaultState::Unlocked)
    {
        return StatusCode::InvalidState;
    }
    std::array<std::uint8_t, kKeyBytes> key{};
    ScopedMemoryZeroizer guard{std::span<std::uint8_t>{key}};
    AuthProfile nextDecoy{};
    const auto st =
        SetupProfile(nextDecoy, decoyPassphrase, decoySalt, kdfIterations, kDecoyDomain, key);
    if (st.is_ok())
    {
        m_decoy = nextDecoy;
        m_decoyConfigured = true;
    }
    return st;
}

Status TotpVaultModel::Unlock(std::span<const std::uint8_t> passphrase,
                              std::uint64_t nowMs) noexcept
{
    if (m_state == VaultState::Uninitialized || passphrase.empty())
    {
        return (m_state == VaultState::Uninitialized) ? StatusCode::InvalidState
                                                      : StatusCode::InvalidArgument;
    }
    // Always drop the active key before re-authenticating so failed attempts leave the vault
    // locked.
    Lock();
    std::array<std::uint8_t, kKeyBytes> key{};
    ScopedMemoryZeroizer guard{std::span<std::uint8_t>{key}};
    if (VerifyProfile(m_master, passphrase, kMasterDomain, key))
    {
        if (const auto kst = m_cipher.SetKey(key); !kst.is_ok())
        {
            return kst;
        }
        m_lastActivityMs = nowMs;
        m_state = VaultState::Unlocked;
        return Status::ok();
    }
    if (m_decoyConfigured && VerifyProfile(m_decoy, passphrase, kDecoyDomain, key))
    {
        m_lastActivityMs = nowMs;
        m_state = VaultState::DecoyUnlocked;
        return Status::ok();
    }
    return StatusCode::AuthenticationFailed;
}

Expected<std::size_t> TotpVaultModel::AddEntry(const CredentialInput& input,
                                               std::uint64_t nowMs) noexcept
{
    if (m_state != VaultState::Unlocked)
    {
        return unexpected(Status{StatusCode::AccessDenied});
    }
    std::size_t idx = 0U;
    while (idx < kMaxEntries && m_slots[idx].occupied)
    {
        ++idx;
    }
    std::array<std::uint8_t, EncryptedVaultSlot::kMaxPayloadBytes> plain{};
    ScopedMemoryZeroizer guard{std::span<std::uint8_t>{plain}};
    std::size_t plainLen = 0U;
    if (idx == kMaxEntries)
    {
        return unexpected(Status{StatusCode::QueueFull});
    }
    if (const auto st = SerializeCredential(input, plain, plainLen); !st.is_ok())
    {
        return unexpected(st);
    }
    auto& s = m_slots[idx];
    std::array<std::uint8_t, 8U> aad{};
    BuildSlotAad(idx, aad);
    BuildNextNonce(idx, s.nonce);
    const auto st = m_cipher.SealGcm(s.nonce, aad, {plain.data(), plainLen},
                                     {s.ciphertext.data(), plainLen}, s.tag);
    if (!st.is_ok())
    {
        api::security::secure_zero_memory(&s, sizeof(s));
        return unexpected(st);
    }
    s.ciphertextLen = static_cast<std::uint16_t>(plainLen);
    s.hasTotp = !input.totpSecret.empty();
    s.occupied = true;
    m_lastActivityMs = nowMs;
    return idx;
}

Status TotpVaultModel::ReadEntry(std::size_t slotIndex, CredentialRecord& outRecord,
                                 std::uint64_t nowMs) noexcept
{
    outRecord.Clear();
    if (m_state != VaultState::Unlocked)
    {
        return StatusCode::AccessDenied;
    }
    if (slotIndex >= kMaxEntries || !m_slots[slotIndex].occupied)
    {
        return StatusCode::NotFound;
    }
    const auto& s = m_slots[slotIndex];
    std::array<std::uint8_t, EncryptedVaultSlot::kMaxPayloadBytes> plain{};
    ScopedMemoryZeroizer guard{std::span<std::uint8_t>{plain}};
    std::array<std::uint8_t, 8U> aad{};
    BuildSlotAad(slotIndex, aad);
    if (const auto st = m_cipher.OpenGcm(s.nonce, aad, {s.ciphertext.data(), s.ciphertextLen},
                                         s.tag, {plain.data(), s.ciphertextLen});
        !st.is_ok())
    {
        return st;
    }
    m_lastActivityMs = nowMs;
    return DeserializeCredential({plain.data(), s.ciphertextLen}, outRecord);
}

} // namespace gbx::apps::security_vault
