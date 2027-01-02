// Layer: Applications | Security Vault guarded persistence
#pragma once
#include "gbx/Applications/SecurityVault/TotpVaultPersistence.hpp"
namespace gbx::apps::security_vault
{
// One writer per shell. Keep the exact last-read encrypted image for replacement checks.
class VaultStore
{
public:
    static constexpr std::string_view kPath = TotpVaultPersistence::kDefaultVaultPath;
    static constexpr std::string_view kLegacy = "/sd/sys/vault.enc";
    static constexpr std::string_view kExchange = "/sd/vault/vault.kdbx";
    [[nodiscard]] foundation::Status Load(TotpVaultModel& model,
                                          const VaultFileHooks* hooks) noexcept;
    [[nodiscard]] bool Save(const TotpVaultModel& model) noexcept;
    [[nodiscard]] bool Wipe() noexcept;
    [[nodiscard]] bool Legacy() const noexcept { return m_path == kLegacy; }
    [[nodiscard]] bool HasImage() const noexcept { return m_length != 0U; }
    [[nodiscard]] bool Restore(TotpVaultModel& model) const noexcept;

private:
    bool Matches() noexcept;
    bool Absent(std::string_view path) noexcept;
    using Buffer = std::array<std::uint8_t, TotpVaultPersistence::kMaxEnvelopeBytes>;
    Buffer m_image{}, m_scratch{};
    std::size_t m_length{};
    const VaultFileHooks* m_hooks{};
    std::string_view m_path{kPath};
    bool m_ready{};
};
} // namespace gbx::apps::security_vault
