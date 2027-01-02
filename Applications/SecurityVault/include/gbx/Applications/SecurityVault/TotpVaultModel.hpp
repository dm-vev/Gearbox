/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   TotpVaultModel.hpp
 *
 * Layer 4 Security Vault model combining RFC 6238 TOTP (HMAC-SHA-256),
 * RFC 4648 Base32 decoding, AES-256-GCM encrypted credential slots, decoy
 * unlock mode, inactivity auto-lock, and volatile memory scrubbing.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Security/Aes256Cipher.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::security_vault
{
/// Lifecycle state of the encrypted credential vault.
enum class VaultState : std::uint8_t
{
    Uninitialized = 0U, ///< No master passphrase configured yet.
    Locked = 1U,        ///< Key material wiped; encrypted slots retained.
    Unlocked = 2U,      ///< Master key active; real entries accessible.
    DecoyUnlocked = 3U, ///< Decoy passphrase accepted; real entries hidden.
};

/// Plaintext input descriptor passed to `TotpVaultModel::AddEntry()`.
struct CredentialInput
{
    std::string_view label{};
    std::string_view username{};
    std::string_view secret{};
    std::span<const std::uint8_t> totpSecret{};
    std::uint32_t totpPeriodSeconds{30U};
    std::uint8_t totpDigits{6U};
};

/// Decrypted credential record; destructor scrubs all fields via `secure_zero_memory`.
struct CredentialRecord
{
    static constexpr std::size_t kMaxLabelBytes = 24U;
    static constexpr std::size_t kMaxUsernameBytes = 24U;
    static constexpr std::size_t kMaxSecretBytes = 32U;
    static constexpr std::size_t kMaxTotpSecretBytes = 32U;
    foundation::StaticString<kMaxLabelBytes> label{};
    foundation::StaticString<kMaxUsernameBytes> username{};
    foundation::StaticString<kMaxSecretBytes> secret{};
    std::array<std::uint8_t, kMaxTotpSecretBytes> totpSecret{};
    std::size_t totpSecretLen{0U};
    std::uint32_t totpPeriodSeconds{30U};
    std::uint8_t totpDigits{6U};
    bool hasTotp{false};
    ~CredentialRecord() noexcept { Clear(); }
    void Clear() noexcept { api::security::secure_zero_memory(this, sizeof(*this)); }
};

/// Fixed-size AES-256-GCM ciphertext slot stored in the vault checkpoint.
struct EncryptedVaultSlot
{
    static constexpr std::size_t kNonceBytes = api::security::Aes256Cipher::kNonceBytes;
    static constexpr std::size_t kTagBytes = api::security::Aes256Cipher::kTagBytes;
    static constexpr std::size_t kMaxPayloadBytes = 136U;
    std::array<std::uint8_t, kNonceBytes> nonce{};
    std::array<std::uint8_t, kTagBytes> tag{};
    std::array<std::uint8_t, kMaxPayloadBytes> ciphertext{};
    std::uint16_t ciphertextLen{0U};
    bool occupied{false};
    bool hasTotp{false};
};

/// Encrypted credential vault with TOTP generation, decoy unlock, and auto-lock.
class TotpVaultModel
{
public:
    static constexpr std::uint32_t kCheckpointMagic = 0x564C5436U; // "VLT6"
    static constexpr std::uint32_t kCheckpointVersion = 1U;
    static constexpr std::size_t kSaltBytes = 16U;
    static constexpr std::size_t kKeyBytes = api::security::Aes256Cipher::kKeyBytes;
    static constexpr std::size_t kVerifierBytes = 32U;
    static constexpr std::size_t kMaxEntries = 8U;
    static constexpr std::size_t kCheckpointBufferBytes = 2048U;
    static constexpr std::uint32_t kDefaultTotpPeriodSeconds = 30U;

    TotpVaultModel() noexcept = default;
    ~TotpVaultModel() noexcept { PanicScrub(); }
    TotpVaultModel(const TotpVaultModel&) = delete;
    TotpVaultModel& operator=(const TotpVaultModel&) = delete;
    TotpVaultModel(TotpVaultModel&&) = delete;
    TotpVaultModel& operator=(TotpVaultModel&&) = delete;

    [[nodiscard]] static foundation::Expected<std::size_t>
    DecodeBase32(std::string_view encoded, std::span<std::uint8_t> outBytes) noexcept;
    [[nodiscard]] static foundation::Expected<std::uint32_t>
    GenerateTotpSha256(std::span<const std::uint8_t> secret, std::uint64_t unixSeconds,
                       std::uint32_t periodSeconds = kDefaultTotpPeriodSeconds,
                       std::uint8_t digits = 6U) noexcept;

    [[nodiscard]] foundation::Status Initialize(std::span<const std::uint8_t> masterPassphrase,
                                                std::span<const std::uint8_t> salt,
                                                std::uint32_t kdfIterations,
                                                std::uint64_t autoLockTimeoutMs,
                                                std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status
    ConfigureDecoyPassphrase(std::span<const std::uint8_t> decoyPassphrase,
                             std::span<const std::uint8_t> decoySalt,
                             std::uint32_t kdfIterations) noexcept;
    [[nodiscard]] foundation::Status Unlock(std::span<const std::uint8_t> passphrase,
                                            std::uint64_t nowMs) noexcept;
    void Lock() noexcept
    {
        m_cipher.Wipe();
        m_lastActivityMs = 0ULL;
        if (m_state != VaultState::Uninitialized)
        {
            m_state = VaultState::Locked;
        }
    }
    void PanicScrub() noexcept
    {
        m_cipher.Wipe();
        api::security::secure_zero_memory(&m_master, sizeof(m_master));
        api::security::secure_zero_memory(&m_decoy, sizeof(m_decoy));
        api::security::secure_zero_memory(m_slots.data(), sizeof(m_slots));
        m_master.iterations = 1U;
        m_decoy.iterations = 1U;
        m_decoyConfigured = false;
        m_lastActivityMs = 0ULL;
        m_nonceCounter = 1ULL;
        m_state = VaultState::Uninitialized;
    }
    [[nodiscard]] bool Tick(std::uint64_t nowMs) noexcept
    {
        const bool open = (m_state == VaultState::Unlocked || m_state == VaultState::DecoyUnlocked);
        if (!open || m_autoLockTimeoutMs == 0ULL || nowMs < m_lastActivityMs ||
            (nowMs - m_lastActivityMs) < m_autoLockTimeoutMs)
        {
            return false;
        }
        Lock();
        return true;
    }
    void TouchActivity(std::uint64_t nowMs) noexcept
    {
        if (m_state == VaultState::Unlocked || m_state == VaultState::DecoyUnlocked)
        {
            m_lastActivityMs = nowMs;
        }
    }

    [[nodiscard]] foundation::Expected<std::size_t> AddEntry(const CredentialInput& input,
                                                             std::uint64_t nowMs) noexcept;
    void SetAutoLockTimeout(std::uint64_t timeoutMs) noexcept { m_autoLockTimeoutMs = timeoutMs; }
    void RequireRandomNonces() noexcept { m_randomNonces = true; }
    [[nodiscard]] foundation::Status UpdateEntry(std::size_t index, const CredentialInput& input,
                                                 std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status PeekEntry(std::size_t slotIndex,
                                               CredentialRecord& outRecord) const noexcept;
    [[nodiscard]] foundation::Status RekeyInto(TotpVaultModel& next,
                                               std::span<const std::uint8_t> pin,
                                               std::span<const std::uint8_t> salt,
                                               std::uint64_t nowMs) const noexcept;
    [[nodiscard]] foundation::Status ReadEntry(std::size_t slotIndex, CredentialRecord& outRecord,
                                               std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Expected<std::uint32_t>
    ComputeEntryTotp(std::size_t slotIndex, std::uint64_t unixSeconds, std::uint64_t nowMs) noexcept
    {
        CredentialRecord rec{};
        if (const auto st = ReadEntry(slotIndex, rec, nowMs); !st.is_ok())
        {
            return foundation::unexpected(st);
        }
        const auto code =
            rec.hasTotp ? GenerateTotpSha256(std::span<const std::uint8_t>{rec.totpSecret.data(),
                                                                           rec.totpSecretLen},
                                             unixSeconds, rec.totpPeriodSeconds, rec.totpDigits)
                        : foundation::Expected<std::uint32_t>{foundation::unexpected(
                              foundation::Status{foundation::StatusCode::NotFound})};
        rec.Clear();
        return code;
    }
    [[nodiscard]] foundation::Status RemoveEntry(std::size_t slotIndex,
                                                 std::uint64_t nowMs) noexcept
    {
        if (m_state != VaultState::Unlocked)
        {
            return foundation::StatusCode::AccessDenied;
        }
        if (slotIndex >= kMaxEntries || !m_slots[slotIndex].occupied)
        {
            return foundation::StatusCode::NotFound;
        }
        api::security::secure_zero_memory(&m_slots[slotIndex], sizeof(m_slots[slotIndex]));
        m_lastActivityMs = nowMs;
        return foundation::Status::ok();
    }

    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept;

    [[nodiscard]] VaultState State() const noexcept { return m_state; }
    [[nodiscard]] std::size_t OccupiedCount() const noexcept
    {
        std::size_t count = 0U;
        for (const auto& s : m_slots)
        {
            count += s.occupied ? 1U : 0U;
        }
        return count;
    }
    [[nodiscard]] std::size_t VisibleEntryCount() const noexcept
    {
        return (m_state == VaultState::Unlocked) ? OccupiedCount() : 0U;
    }
    [[nodiscard]] std::uint64_t AutoLockTimeoutMs() const noexcept { return m_autoLockTimeoutMs; }
    [[nodiscard]] bool HasDecoyConfigured() const noexcept { return m_decoyConfigured; }

private:
    struct AuthProfile
    {
        std::array<std::uint8_t, kSaltBytes> salt{};
        std::array<std::uint8_t, kVerifierBytes> verifier{};
        std::uint32_t iterations{1U};
    };

    [[nodiscard]] static foundation::Status
    SetupProfile(AuthProfile& profile, std::span<const std::uint8_t> passphrase,
                 std::span<const std::uint8_t> salt, std::uint32_t iterations,
                 std::string_view tagLabel, std::span<std::uint8_t, kKeyBytes> outKey) noexcept;
    [[nodiscard]] static bool VerifyProfile(const AuthProfile& profile,
                                            std::span<const std::uint8_t> passphrase,
                                            std::string_view tagLabel,
                                            std::span<std::uint8_t, kKeyBytes> outKey) noexcept;
    static void BuildSlotAad(std::size_t slotIndex, std::array<std::uint8_t, 8U>& outAad) noexcept
    {
        foundation::write_little_endian_u32(outAad.data(), kCheckpointVersion);
        foundation::write_little_endian_u32(outAad.data() + 4U,
                                            static_cast<std::uint32_t>(slotIndex));
    }
    void BuildNextNonce(std::size_t slotIndex,
                        std::array<std::uint8_t, EncryptedVaultSlot::kNonceBytes>& out) noexcept
    {
        foundation::write_little_endian_u64(out.data(), m_nonceCounter++);
        foundation::write_little_endian_u32(out.data() + 8U, static_cast<std::uint32_t>(slotIndex));
    }

    [[nodiscard]] foundation::Status SealSlot(std::size_t idx, const CredentialInput& input,
                                              std::uint64_t nowMs) noexcept;
    bool m_randomNonces{false};
    VaultState m_state{VaultState::Uninitialized};
    api::security::Aes256Cipher m_cipher{};
    AuthProfile m_master{};
    AuthProfile m_decoy{};
    bool m_decoyConfigured{false};
    std::uint64_t m_autoLockTimeoutMs{60000ULL};
    std::uint64_t m_lastActivityMs{0ULL};
    std::uint64_t m_nonceCounter{1ULL};
    std::array<EncryptedVaultSlot, kMaxEntries> m_slots{};
};
} // namespace gbx::apps::security_vault
