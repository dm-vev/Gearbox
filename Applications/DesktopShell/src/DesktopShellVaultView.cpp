// Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
// Layer: Applications | DesktopShell Security Vault navigation
#include "DesktopShellAppSeeds.hpp"
#include "DesktopShellVault.hpp"
#include "gbx/Foundation/AsciiText.hpp"

namespace gbx::apps::desktop_shell::views
{
using namespace vault_ui;
namespace
{
void InitDemo(DesktopShell& sh, Bundle& vb, std::uint64_t now) noexcept
{
    constexpr std::array<std::uint8_t, 16> salt{1};
    if (!vb.vault.Initialize(Bytes(app_seeds::kDefaultPass), salt, 1, 60000, now).is_ok())
        return;
    for (const auto& sample : app_seeds::kVaultMeta)
    {
        std::array<std::uint8_t, 20> key{};
        const auto n = TotpVaultModel::DecodeBase32(sample.secretB32, key);
        if (n)
            (void)vb.vault.AddEntry({sample.service, sample.username, "demo", {key.data(), *n}},
                                    now);
    }
    Refresh(sh, vb);
}

void PolicyAction(DesktopShell& sh, Bundle& vb) noexcept
{
    auto policy = sh.Security().policy;
    switch (sh.ActiveCursor())
    {
    case 0:
        policy.lockMinutes = policy.lockMinutes == 1 ? 2 : (policy.lockMinutes == 2 ? 5 : 1);
        break;
    case 1:
        policy.clipboardSeconds =
            policy.clipboardSeconds == 15 ? 30 : (policy.clipboardSeconds == 30 ? 60 : 15);
        break;
    case 2:
        if (!policy.wipeFailures && vb.mode != Mode::EnableWipe)
            return vb.Show(Mode::EnableWipe);
        policy.wipeFailures = policy.wipeFailures == 0 ? 5 : (policy.wipeFailures == 5 ? 10 : 0);
        break;
    case 3:
        if (sh.LiveContext())
        {
            Lock(sh, vb);
            vb.mode = Mode::Current;
        }
        return;
    default:
        return Lock(sh, vb);
    }
    if (!sh.SetSecurityPolicy(policy))
        return vb.Show(Mode::List, sh.Tr("Settings save failed", "Сбой сохранения настроек"));
    vb.vault.SetAutoLockTimeout(policy.LockMs());
    vb.Show(Mode::List, sh.Tr("Policy saved", "Политика сохранена"));
}

void Browse(DesktopShell& sh, Bundle& vb, const ShellInputEvent& ev, std::uint64_t now) noexcept
{
    const auto tab = sh.ActiveSubTab();
    const bool enter = ev.key == Key::Enter || ev.key == Key::Menu;
    if (ev.key == Key::Tab)
    {
        sh.SetActiveSubTab(static_cast<std::uint8_t>((tab + 1U) % 3U));
        sh.SetActiveCursor(0);
        vb.message = {};
        return;
    }
    const char c = ev.key == Key::Char ? foundation::AsciiText::ToLower(ev.ascii) : 0;
    if (c == 'l')
        return Lock(sh, vb);
    if (c == 'p' && sh.LiveContext())
    {
        Lock(sh, vb);
        vb.mode = Mode::Current;
        return;
    }
    if (c == 'i' && sh.LiveContext())
        return vb.Show(Mode::Import);
    if (c == 'x' && sh.LiveContext())
        return vb.Show(Mode::Export);
    if (tab == 2 && enter)
        return PolicyAction(sh, vb);
    if (tab != 2)
    {
        if (c == 'a' || c == 'n' || (enter && !vb.count))
            return StartEditor(sh, vb, false);
        if (c == 'e' && vb.count)
            return StartEditor(sh, vb, true);
        if (c == 'd' && vb.count)
            return vb.Show(Mode::Delete);
        if (enter)
        {
            vb.message = {};
            return sh.SetActiveSubTab(tab == 0 ? 1U : 0U);
        }
        if (c == 'c' || c == 't')
            return Copy(sh, vb, c == 't' || tab == 0, now);
    }
    vb.message = {};
    StepCursor(sh, ev.key, tab == 2 ? 5U : vb.count);
}

void Cancel(DesktopShell& sh, Bundle& vb) noexcept
{
    if (vb.mode == Mode::NewPin || vb.mode == Mode::Repeat || vb.mode == Mode::Current)
        return Lock(sh, vb);
    if (vb.mode == Mode::List || vb.vault.State() != VaultState::Unlocked)
        return sh.ReturnHome();
    vb.Show(Mode::List);
}
} // namespace

void InitVaultView(DesktopShell& sh, std::uint64_t now) noexcept
{
    auto& vb = *sh.EmplaceActiveState<Bundle>();
    const auto* ctx = sh.LiveContext();
    if (!ctx)
        return InitDemo(sh, vb, now);
    vb.vault.RequireRandomNonces();
    const auto st = vb.store.Load(vb.vault, ctx->vaultHooks);
    if (st.is_ok())
        return vb.Show(Mode::Unlock);
    if (st.code() == foundation::StatusCode::NotFound)
        return vb.Show(Mode::Setup);
    vb.Block("SD unavailable or vault damaged");
}

void HandleVaultInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t now) noexcept
{
    auto* state = sh.ActiveStateAs<Bundle>();
    if (!state)
        return;
    auto& vb = *state;
    if (vb.vault.Tick(now))
        return Lock(sh, vb);
    if (ev.key == Key::Back)
        return Cancel(sh, vb);
    vb.vault.TouchActivity(now);
    const bool confirm = ev.key == Key::Enter || ev.key == Key::Menu;
    switch (vb.mode)
    {
    case Mode::List:
        return Browse(sh, vb, ev, now);
    case Mode::Editor:
        return HandleEditor(sh, vb, ev, now);
    case Mode::Delete:
        if (confirm && vb.vault.RemoveEntry(vb.Slot(sh), now).is_ok())
            Commit(sh, vb);
        return;
    case Mode::EnableWipe:
        if (confirm)
            PolicyAction(sh, vb);
        return;
    case Mode::Import:
    case Mode::Export:
    case Mode::Replace:
        return HandleExchange(sh, vb, ev, now);
    default:
        return HandleAuth(sh, vb, ev, now);
    }
}

void TickVaultView(DesktopShell& sh, std::uint64_t now) noexcept
{
    auto* vb = sh.ActiveStateAs<Bundle>();
    if (vb && vb->vault.Tick(now))
    {
        Lock(sh, *vb);
        sh.MarkDirty();
    }
}
} // namespace gbx::apps::desktop_shell::views
