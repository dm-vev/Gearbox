// Layer: Applications | Security Vault authentication
#include "gbx/Applications/SecurityVault/TotpVaultModel.hpp"
#include "gbx/Applications/SecurityVault/VaultEntropy.hpp"

namespace gbx::apps::security_vault
{
using api::security::ScopedMemoryZeroizer;
using foundation::Status;
using foundation::StatusCode;
namespace
{
constexpr std::string_view kMasterDomain = "gbx.vault.master.v1";
constexpr std::string_view kDecoyDomain = "gbx.vault.decoy.v1";

} // namespace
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

Status TotpVaultModel::RekeyInto(TotpVaultModel& next, std::span<const std::uint8_t> pin,
                                 std::span<const std::uint8_t> salt,
                                 std::uint64_t nowMs) const noexcept
{
    if (&next == this || m_state != VaultState::Unlocked)
        return StatusCode::InvalidState;
    next.m_randomNonces = m_randomNonces;
    auto st = next.Initialize(pin, salt, kLiveKdfIterations, m_autoLockTimeoutMs, nowMs);
    for (std::size_t i = 0; st.is_ok() && i < kMaxEntries; ++i)
    {
        if (!m_slots[i].occupied)
            continue;
        CredentialRecord r{};
        st = PeekEntry(i, r);
        if (st.is_ok())
        {
            st = next.SealSlot(i,
                               {r.label.view(),
                                r.username.view(),
                                r.secret.view(),
                                {r.totpSecret.data(), r.totpSecretLen},
                                r.totpPeriodSeconds,
                                r.totpDigits},
                               nowMs);
        }
    }
    if (!st.is_ok())
    {
        next.PanicScrub();
        return st;
    }
    next.m_decoy = m_decoy;
    next.m_decoyConfigured = m_decoyConfigured;
    return Status::ok();
}
} // namespace gbx::apps::security_vault
