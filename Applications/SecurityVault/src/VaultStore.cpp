// Layer: Applications | Security Vault guarded persistence
#include "gbx/Applications/SecurityVault/VaultStore.hpp"
#include <algorithm>

namespace gbx::apps::security_vault
{
using foundation::Status;
using foundation::StatusCode;

Status VaultStore::Load(TotpVaultModel& model, const VaultFileHooks* hooks) noexcept
{
    m_ready = false;
    m_length = 0;
    model.PanicScrub();
    if (!hooks || !hooks->readFile || !hooks->writeFile)
        return StatusCode::DeviceOffline;
    m_hooks = hooks;
    for (const auto path : {kPath, kLegacy})
    {
        const auto n = hooks->readFile(hooks->userContext, path, m_image);
        if (!n)
        {
            if (n.error().code() == StatusCode::NotFound)
                continue;
            return n.error();
        }
        if (*n == 0 || *n > m_image.size())
            return StatusCode::CheckpointCorrupt;
        const auto st = model.RestoreCheckpoint({m_image.data(), *n});
        if (!st.is_ok())
            return st;
        m_length = *n;
        m_path = path;
        m_ready = true;
        return Status::ok();
    }
    m_path = kPath;
    m_ready = true;
    return StatusCode::NotFound;
}

bool VaultStore::Absent(std::string_view path) noexcept
{
    const auto n = m_hooks->readFile(m_hooks->userContext, path, m_scratch);
    return !n && n.error().code() == StatusCode::NotFound;
}

bool VaultStore::Matches() noexcept
{
    if (!m_ready)
        return false;
    if (!HasImage())
        return Absent(kPath) && Absent(kLegacy);
    const auto n = m_hooks->readFile(m_hooks->userContext, m_path, m_scratch);
    return n && *n == m_length &&
           std::equal(m_scratch.begin(), m_scratch.begin() + m_length, m_image.begin());
}

bool VaultStore::Save(const TotpVaultModel& model) noexcept
{
    if (model.State() != VaultState::Unlocked || !Matches() ||
        (Legacy() && (!m_hooks->scrubFile || !Absent(kPath))))
        return false;
    const auto len = model.SaveCheckpoint(m_scratch);
    if (!len)
        return false;
    // Hooks publish via WriteFileAtomic. A late sync failure is ambiguous: require a reload.
    m_ready = false;
    if (!m_hooks->writeFile(m_hooks->userContext, kPath, {m_scratch.data(), *len}).is_ok())
        return false;
    Buffer& check = m_image;
    const auto read = m_hooks->readFile(m_hooks->userContext, kPath, check);
    if (!read || *read != *len ||
        !std::equal(m_scratch.begin(), m_scratch.begin() + *len, check.begin()))
        return false;
    if (Legacy() && !m_hooks->scrubFile(m_hooks->userContext, kLegacy).is_ok())
        return false;
    m_length = *len;
    m_path = kPath;
    m_ready = true;
    return true;
}

bool VaultStore::Restore(TotpVaultModel& model) const noexcept
{
    return m_ready && HasImage() && model.RestoreCheckpoint({m_image.data(), m_length}).is_ok();
}

bool VaultStore::Wipe() noexcept
{
    if (!HasImage() || !Matches() || !m_hooks->scrubFile)
        return false;
    m_ready = false;
    return m_hooks->scrubFile(m_hooks->userContext, m_path).is_ok() && Absent(m_path);
}
} // namespace gbx::apps::security_vault
