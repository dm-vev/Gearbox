// Layer: Applications | Security policy, PIN enrollment and clipboard lifetime
#include "gbx/Api/Security/HmacEngine.hpp"
#include "gbx/Api/UserInterface/ClipboardBuffer.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Applications/SecurityVault/TotpVaultPersistence.hpp"
#include "gbx/Applications/SecurityVault/VaultEntropy.hpp"

namespace gbx::apps::desktop_shell
{
const ShellPowerTelemetry& DesktopShell::PowerTelemetry() const noexcept
{
    return m_powerTelemetry;
}

LiveSettingsSnapshot DesktopShell::BuildSettingsSnapshot() const noexcept
{
    constexpr std::array<std::int16_t, 6U> kTzOffsets{180, 0, 60, -300, 540, 0};
    LiveSettingsSnapshot snap{};
    const auto& ob = m_security.m_oobe;
    (void)snap.theme.assign((m_e72Theme == E72ThemeId::SilverWhite)
                                ? "silver"
                                : ((m_e72Theme == E72ThemeId::TopazBrown) ? "topaz" : "obsidian"));
    (void)snap.language.assign(IsRussian() ? "ru" : "en");
    snap.policy = m_security.policy;
    snap.pins = m_security.pins;
    (void)snap.bridgeHost.assign(ob.m_bridgeHost.view());
    (void)snap.bridgeToken.assign(ob.m_bridgeToken.view());
    (void)snap.wifiSsid.assign(ob.m_wifiSsid.view());
    (void)snap.wifiPassword.assign(ob.m_wifiPassword.view());
    snap.loraRegion = static_cast<std::uint8_t>(ob.m_loraRegion);
    snap.tzOffsetMinutes = kTzOffsets[static_cast<std::size_t>(ob.m_timezone) % kTzOffsets.size()];
    snap.oobeCompleted = ob.m_completed;
    return snap;
}
void DesktopShell::SaveRadioRegion(std::uint8_t region) noexcept
{
    m_security.m_oobe.m_loraRegion = static_cast<LoraRegionId>(region);
    NotifySettingsChanged();
}

void DesktopShell::NotifySettingsChanged() noexcept
{
    if (m_liveCtx != nullptr && m_liveCtx->persistSettings != nullptr)
    {
        m_liveCtx->persistSettings(m_liveCtx->hostCtx, BuildSettingsSnapshot());
    }
}

namespace
{
using api::user_interface::ClipboardBuffer;
bool Derive(std::string_view pin, std::span<const std::uint8_t> salt,
            std::span<std::uint8_t> tag) noexcept
{
    if (pin.size() < 4U || pin.size() > 8U ||
        pin.find_first_not_of("0123456789") != std::string_view::npos)
        return false;
    return api::security::HmacEngine::Pbkdf2Derive(
               {reinterpret_cast<const std::uint8_t*>(pin.data()), pin.size()}, salt,
               security_vault::kLiveKdfIterations, tag)
        .is_ok();
}

security_vault::VaultClipboardHooks Clipboard(const DesktopShellLiveContext* ctx) noexcept
{
    return ctx && ctx->vaultHooks ? ctx->vaultHooks->clipboard
                                  : security_vault::VaultClipboardHooks{};
}
} // namespace

bool DevicePins::Enroll(std::string_view pin, std::string_view panicPin) noexcept
{
    DevicePins next{};
    if (pin == panicPin || !security_vault::FillRandom(next.salt) ||
        !Derive(pin, next.salt, next.unlock))
        return false;
    next.panicEnabled = !panicPin.empty();
    if (next.panicEnabled && !Derive(panicPin, next.salt, next.panic))
        return false;
    next.configured = true;
    *this = next;
    return true;
}

bool DevicePins::Verify(std::string_view pin, bool& panicMatch) const noexcept
{
    std::array<std::uint8_t, 32> tag{};
    api::security::ScopedMemoryZeroizer guard{tag};
    panicMatch = false;
    if (!configured || !Derive(pin, salt, tag))
        return false;
    panicMatch = panicEnabled && api::security::constant_time_equals(tag, panic);
    return api::security::constant_time_equals(tag, unlock);
}

void DesktopShell::ConfigurePins(std::string_view pin, std::string_view panic) noexcept
{
    if (!m_liveCtx)
    {
        auto& lk = m_security.m_lock;
        if (pin.size() >= 4U && pin.size() <= 8U)
            (void)lk.m_unlockPin.assign(pin);
        if (panic.size() >= 4U && panic.size() <= 8U && panic != pin)
            (void)lk.m_panicPin.assign(panic);
        return;
    }
    const auto old = m_security.pins;
    m_liveCtx->settingsSaved = false;
    if (m_liveCtx->persistSettings && m_security.pins.Enroll(pin, panic))
    {
        m_liveCtx->settingsSaved = true;
        NotifySettingsChanged();
        if (!m_liveCtx->settingsSaved)
            m_security.pins = old;
    }
    auto& draft = m_security.m_oobe.m_pin;
    api::security::secure_zero_memory(&draft, sizeof(draft));
}

void DesktopShell::RestoreSecurity(const LiveSettingsSnapshot& snapshot) noexcept
{
    m_security.policy = snapshot.policy.Valid() ? snapshot.policy : SecurityPolicy{};
    m_security.pins = snapshot.pins;
    m_security.lastActivityMs = m_lastNowMs;
}

bool DesktopShell::SetSecurityPolicy(SecurityPolicy policy) noexcept
{
    if (!policy.Valid() || (m_liveCtx && !m_liveCtx->persistSettings))
        return false;
    const auto prior = m_security.policy;
    m_security.policy = policy;
    if (m_liveCtx)
    {
        m_liveCtx->settingsSaved = true;
        NotifySettingsChanged();
        if (!m_liveCtx->settingsSaved)
        {
            m_security.policy = prior;
            return false;
        }
    }
    if (policy.clipboardSeconds < prior.clipboardSeconds)
        ScrubClipboard();
    return true;
}

bool DesktopShell::CopySensitive(std::string_view text, std::uint64_t nowMs) noexcept
{
    if (text.empty())
        return false;
    const auto ttl = m_security.policy.clipboardSeconds * 1000ULL;
    const auto cb = Clipboard(m_liveCtx);
    if (cb.copy)
        return cb.expire && cb.lock && cb.copy(cb.context, text, nowMs, ttl);
    ClipboardBuffer::scrub_zero();
    ClipboardBuffer::write(text);
    m_security.localExpiryMs = nowMs + ttl;
    return true;
}

void DesktopShell::ScrubClipboard() noexcept
{
    ClipboardBuffer::scrub_zero();
    m_security.localExpiryMs = 0;
    const auto cb = Clipboard(m_liveCtx);
    if (cb.lock)
        cb.lock(cb.context);
}

void DesktopShell::TickSecurity(std::uint64_t nowMs, bool activity) noexcept
{
    const auto cb = Clipboard(m_liveCtx);
    if (cb.expire)
        cb.expire(cb.context, nowMs);
    if (m_security.localExpiryMs && nowMs >= m_security.localExpiryMs)
    {
        ClipboardBuffer::scrub_zero();
        m_security.localExpiryMs = 0;
    }
    auto& last = m_security.lastActivityMs;
    if (m_liveCtx && !IsLocked() && !IsOobeActive() && m_security.pins.configured &&
        nowMs >= last && nowMs - last >= m_security.policy.LockMs())
        LockScreen(nowMs);
    if (activity)
        last = nowMs;
}
} // namespace gbx::apps::desktop_shell
