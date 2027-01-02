// Layer: Applications | Vault enrollment, migration and authentication
#include "DesktopShellAppSeeds.hpp"
#include "DesktopShellVault.hpp"

namespace gbx::apps::desktop_shell::views::vault_ui
{
void Refresh(DesktopShell& sh, Bundle& vb, Text status) noexcept
{
    vb.count = 0;
    for (std::size_t i = 0; i < TotpVaultModel::kMaxEntries; ++i)
    {
        CredentialRecord rec{};
        const auto st = vb.vault.PeekEntry(i, rec);
        if (st.is_ok())
            vb.slots[vb.count++] = i;
        else if (st.code() != foundation::StatusCode::NotFound)
            return vb.Block("Unreadable entry. File preserved");
    }
    if (sh.ActiveSubTab() != 2U && sh.ActiveCursor() >= vb.count)
        sh.SetActiveCursor(vb.count ? vb.count - 1 : 0);
    vb.Show(Mode::List, status);
}

void Commit(DesktopShell& sh, Bundle& vb) noexcept
{
    if (sh.LiveContext() && !vb.store.Save(vb.vault))
        return vb.Block("Save failed or file changed. Reopen");
    Refresh(sh, vb, "Saved");
}

void Lock(DesktopShell& sh, Bundle& vb) noexcept
{
    vb.vault.Lock();
    vb.next.PanicScrub();
    vb.count = 0;
    sh.ScrubClipboard();
    vb.Show(Mode::Unlock);
}

namespace
{
void Reject(DesktopShell& sh, Bundle& vb, std::uint64_t now) noexcept
{
    auto& a = sh.Attempts();
    if (a.failures < 250U)
        ++a.failures;
    a.untilMs = now + LockBackoffMsForAttempts(a.failures);
    const auto threshold = sh.Security().policy.wipeFailures;
    Lock(sh, vb);
    if (sh.LiveContext() && threshold && a.failures >= threshold)
    {
        const bool erased = vb.store.Wipe();
        if (erased)
            a = {};
        return vb.Block(erased ? "Vault erased" : "Wipe failed. Check SD");
    }
    vb.message = "Wrong PIN";
}

void Authenticate(DesktopShell& sh, Bundle& vb, Text pin, std::uint64_t now) noexcept
{
    const bool changing = vb.mode == Mode::Current;
    if (!sh.LiveContext() && pin.empty())
        pin = app_seeds::kDefaultPass;
    if (pin.empty())
        return;
    const auto st = vb.vault.Unlock(Bytes(pin), now);
    if (st.code() == foundation::StatusCode::AuthenticationFailed)
        return Reject(sh, vb, now);
    if (!st.is_ok() || vb.vault.State() != VaultState::Unlocked)
        return Lock(sh, vb);
    sh.Attempts() = {};
    vb.vault.SetAutoLockTimeout(sh.Security().policy.LockMs());
    if (changing || vb.store.Legacy())
        return vb.Show(Mode::NewPin, vb.store.Legacy() ? "Migrate vault with a new PIN" : "");
    Refresh(sh, vb);
}

void FinishPin(DesktopShell& sh, Bundle& vb, Text pin, std::uint64_t now) noexcept
{
    const bool creating = vb.mode == Mode::Confirm;
    if (!api::security::constant_time_equals_text(pin, vb.draft.first.View()))
        return vb.Show(creating ? Mode::Setup : Mode::NewPin, "PIN mismatch. Retry");
    std::array<std::uint8_t, TotpVaultModel::kSaltBytes> salt{};
    if (!FillRandom(salt))
        return vb.Block("Device randomness unavailable");
    auto& candidate = creating ? vb.vault : vb.next;
    const auto st = creating ? candidate.Initialize(Bytes(pin), salt, kLiveKdfIterations,
                                                    sh.Security().policy.LockMs(), now)
                             : vb.vault.RekeyInto(candidate, Bytes(pin), salt, now);
    if (!st.is_ok() || !vb.store.Save(candidate))
        return vb.Block("Could not save PIN. Reopen vault");
    sh.Attempts() = {};
    if (creating)
        return Refresh(sh, vb, "Vault created");
    vb.next.PanicScrub();
    if (!vb.store.Restore(vb.vault))
        return vb.Block("Reload required");
    sh.ScrubClipboard();
    vb.Show(Mode::Unlock, "PIN saved. Unlock again");
}
} // namespace

void HandleAuth(DesktopShell& sh, Bundle& vb, const ShellInputEvent& ev, std::uint64_t now) noexcept
{
    if (vb.mode == Mode::Blocked || sh.Attempts().untilMs > now)
        return;
    auto& input = vb.draft.input;
    const bool choose = vb.mode == Mode::Setup || vb.mode == Mode::NewPin;
    const bool verify = vb.mode == Mode::Unlock || vb.mode == Mode::Current;
    if (ev.key != Key::Enter && ev.key != Key::Menu)
    {
        if (!verify && ev.key == Key::Char &&
            (ev.ascii < '0' || ev.ascii > '9' || input.length >= 8U))
        {
            input.Reset();
            vb.message = "Use 4-8 digits. Retry";
            return;
        }
        if (EditLineInput(input.data.data(), verify ? input.data.size() : 9U, input.length, ev))
            vb.message = {};
        return;
    }
    if (verify)
        return Authenticate(sh, vb, input.View(), now);
    if (!choose)
        return FinishPin(sh, vb, input.View(), now);
    if (input.length < 4U)
    {
        vb.message = "Choose 4-8 digits";
        return;
    }
    vb.draft.first.Set(input.View());
    input.Reset();
    vb.mode = vb.mode == Mode::Setup ? Mode::Confirm : Mode::Repeat;
    vb.message = {};
}
} // namespace gbx::apps::desktop_shell::views::vault_ui
