// Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
#include "DesktopShellAppSeeds.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "gbx/Applications/SecurityVault/TotpVaultModel.hpp"
#include "gbx/Applications/SecurityVault/TotpVaultPersistence.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
std::string_view FormatIsoDate(const LiveWallClockSnapshot& clk, std::span<char, 20U> out) noexcept;
std::array<std::uint8_t, 16U> DeriveVaultSalt(std::uint64_t epochSec, std::uint64_t nowMs) noexcept;
void FormatTotpDigits(std::uint32_t rawCode, std::span<char, 16U> out) noexcept;
namespace
{

using namespace api::user_interface::tree;
using security_vault::TotpHashAlgorithm;
using security_vault::TotpVaultModel;
using security_vault::TotpVaultPersistence;
using security_vault::VaultState;

using namespace app_seeds;

constexpr std::uint32_t kLiveKdfIterations = 10000U;

struct VaultLiveBundle
{
    TotpVaultModel vault{};
    std::array<foundation::StaticString<24U>, TotpVaultModel::kMaxEntries> labels{};
    std::array<foundation::StaticString<24U>, TotpVaultModel::kMaxEntries> users{};
    std::array<std::uint32_t, TotpVaultModel::kMaxEntries> codes{};
    std::array<std::uint8_t, TotpVaultModel::kMaxEntries> slots{};
    std::array<char, 24U> addBuf{};
    std::size_t addLen{0U};
    std::uint8_t entryCount{0U};
    bool adding{false};
};
static_assert(sizeof(VaultLiveBundle) <= DesktopShell::kActiveAppStorageBytes,
              "VaultLiveBundle must fit inside DesktopShell active storage");

struct VaultUiState
{
    std::array<char, 24U> passBuf{};
    std::uint32_t lastUnixSec{0U};
    std::uint8_t passLen{0U}, autoLockIdx{1U}, clipIdx{1U}, wipeIdx{1U};
    bool wrongPass{false}, liveMode{false};
};
static_assert(sizeof(VaultUiState) <= 64U, "VaultUiState must stay <= 64 bytes in .bss");
VaultUiState g_vaultUi{};

void WipeBundleDisplay(VaultLiveBundle& vb) noexcept
{
    vb.labels = {}, vb.users = {}, vb.codes.fill(0U), vb.entryCount = 0U, vb.adding = false,
    vb.addLen = 0U;
}

std::uint64_t EffectiveUnixSec(const DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    const std::uint64_t ep = shell.LiveClock().utcEpochSeconds;
    return (ep > 0ULL) ? ep : ((nowMs / 1000ULL) + 1700000000ULL);
}
void ClearPassBuffer() noexcept
{
    g_vaultUi.passBuf.fill('\0'), g_vaultUi.passLen = 0U, g_vaultUi.wrongPass = false;
}

void RefreshCodesFromVault(VaultLiveBundle& vb, std::uint64_t unixSec, std::uint64_t nowMs) noexcept
{
    vb.entryCount = 0U;
    for (std::size_t slot = 0U; slot < TotpVaultModel::kMaxEntries; ++slot)
    {
        security_vault::CredentialRecord rec{};
        if (!vb.vault.ReadEntry(slot, rec, nowMs).is_ok())
        {
            continue;
        }
        const std::size_t idx = vb.entryCount++;
        vb.slots[idx] = static_cast<std::uint8_t>(slot);
        (void)vb.labels[idx].assign(rec.label.view()),
            (void)vb.users[idx].assign(rec.username.view());
        const auto code =
            rec.hasTotp
                ? TotpVaultPersistence::GenerateTotp(
                      {rec.totpSecret.data(), rec.totpSecretLen}, unixSec,
                      g_vaultUi.liveMode ? TotpHashAlgorithm::Sha1 : TotpHashAlgorithm::Sha256,
                      rec.totpPeriodSeconds, rec.totpDigits)
                : foundation::Expected<std::uint32_t>{
                      foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound})};
        vb.codes[idx] = code.value_or(0U), rec.Clear();
    }
    g_vaultUi.lastUnixSec = static_cast<std::uint32_t>(unixSec);
}

void SaveVaultIfLive(const DesktopShell& sh, const TotpVaultModel& v) noexcept
{
    const auto* c = sh.LiveContext();
    (c && c->vaultHooks && v.State() != VaultState::Uninitialized)
        ? (void)TotpVaultPersistence::SaveToFile(v, TotpVaultPersistence::kDefaultVaultPath,
                                                 c->vaultHooks)
        : void();
}

void AttemptUnlock(VaultLiveBundle& vb, std::uint64_t unixSec, std::uint64_t nowMs) noexcept
{
    const std::string_view pass =
        (g_vaultUi.passLen > 0U) ? std::string_view{g_vaultUi.passBuf.data(), g_vaultUi.passLen}
                                 : (g_vaultUi.liveMode ? std::string_view{} : kDefaultPass);
    (void)vb.vault.Unlock({reinterpret_cast<const std::uint8_t*>(pass.data()), pass.size()}, nowMs);
    const bool ok = (vb.vault.State() == VaultState::Unlocked);
    ClearPassBuffer(), g_vaultUi.wrongPass = !ok;
    ok ? RefreshCodesFromVault(vb, unixSec, nowMs) : void();
}

void BuildTotpCodesTab(const DesktopShell& shell, const VaultLiveBundle& vb, UiBuilder& b,
                       NodeId body) noexcept
{
    auto& sc = SharedScratch();
    const std::uint64_t unixSec = EffectiveUnixSec(shell, shell.LastNowMs());
    const std::uint32_t remSec = static_cast<std::uint32_t>(30ULL - (unixSec % 30ULL));
    const std::size_t count = vb.entryCount;
    if (count == 0U)
    {
        if (const NodeId row = b.AddNode(body, UiNodeKind::ListRow, 38, UiSizeMode::Fixed);
            row != kInvalidNode)
        {
            b.Tree().Node(row).font = E72FontFace::Row17;
            b.SetTexts(row, "No vault entries", "Press A to add");
        }
    }
    else
    {
        const std::size_t sel = std::min(shell.ActiveCursor(), count - 1U),
                          vis = std::min<std::size_t>(count, 4U),
                          first = (sel >= vis) ? (sel - vis + 1U) : 0U;
        for (std::size_t v = 0U; v < vis && (first + v) < count; ++v)
        {
            const std::size_t i = first + v;
            std::array<char, 16U> cb{};
            FormatTotpDigits(vb.codes[i], cb), (void)sc.labels[v].assign(cb.data());
            const NodeId row = b.AddNode(body, UiNodeKind::ListRow, 34, UiSizeMode::Fixed);
            auto& rn = b.Tree().Node(row);
            rn.icon = kVaultMeta[i % kVaultMeta.size()].icon, rn.iconSize = E72IconSize::S24,
            rn.font = E72FontFace::Row17, rn.i0 = 1, rn.i1 = 1,
            rn.flags |= (i == sel) ? static_cast<std::uint8_t>(kFlagSelected) : 0U;
            b.SetTexts(row, vb.labels[i].view(), sc.labels[v].view());
        }
        AddAppScrollbar(b, body, 48, 138, vis, count, first);
    }
    if (vb.adding)
    {
        return AddSymbianInput(b, body, {vb.addBuf.data(), vb.addLen}, "New entry title...", true);
    }
    const NodeId foot = b.AddNode(body, UiNodeKind::HStack, 28, UiSizeMode::Fixed);
    b.Tree().Node(foot).padX = 6, b.Tree().Node(foot).gap = 4;
    const NodeId bar = b.AddNode(foot, UiNodeKind::ProgressBar, 24, UiSizeMode::Fixed);
    b.Tree().Node(bar).i0 = static_cast<std::int32_t>(remSec), b.Tree().Node(bar).i1 = 30;
    std::array<char, 16U> remBuf{};
    AddVaultLabel(b, foot, 24,
                  foundation::BufferWriter{remBuf}.write_u64(remSec).write(" s").view(),
                  E72FontFace::Time14, 0U, 0U, E72TextAlign::End, 42);
}

void BuildLoginsTab(const DesktopShell& shell, const VaultLiveBundle& vb, UiBuilder& b,
                    NodeId body) noexcept
{
    const NodeId panel = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    b.Tree().Node(panel).padY = 4, b.Tree().Node(panel).gap = 2;
    if (vb.entryCount == 0U)
    {
        return AddInfoRow(b, panel, "Vault", "No entries saved (press A)", true);
    }
    const std::size_t idx = std::min<std::size_t>(shell.ActiveCursor(), vb.entryCount - 1U);
    std::array<char, 16U> cb{};
    std::array<char, 20U> upd{};
    FormatTotpDigits(vb.codes[idx], cb);
    AddInfoRow(b, panel, "Service", vb.labels[idx].view(), true),
        AddInfoRow(b, panel, "Username", vb.users[idx].view()),
        AddInfoRow(b, panel, "Password",
                   "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2"
                   "\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2"),
        AddInfoRow(b, panel, "TOTP", cb.data()),
        AddInfoRow(b, panel, "Updated", FormatIsoDate(shell.LiveClock(), upd)),
        AddInfoRow(b, panel, "Cipher", "AES-256-GCM");
}

void HandleVaultAddInput(DesktopShell& shell, VaultLiveBundle& vb, const ShellInputEvent& ev,
                         std::uint64_t nowMs) noexcept
{
    if (ev.key == ShellKey::Back)
    {
        return static_cast<void>((vb.adding = false, vb.addLen = 0U));
    }
    if (!EditLineInput(vb.addBuf.data(), vb.addBuf.size(), vb.addLen, ev) &&
        ev.key == ShellKey::Enter)
    {
        if (vb.addLen > 0U)
        {
            const std::uint64_t us = EffectiveUnixSec(shell, nowMs);
            const auto key = DeriveVaultSalt(us, nowMs);
            (void)vb.vault.AddEntry(
                {{vb.addBuf.data(), vb.addLen}, "user@local", "stored", key, 30U, 6U}, nowMs);
            SaveVaultIfLive(shell, vb.vault), RefreshCodesFromVault(vb, us, nowMs);
        }
        vb.adding = false, vb.addLen = 0U;
    }
}

} // namespace

void InitVaultView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    auto* vb = shell.EmplaceActiveState<VaultLiveBundle>();
    ClearPassBuffer();
    const auto* ctx = shell.LiveContext();
    const auto* hooks = ctx ? ctx->vaultHooks : nullptr;
    g_vaultUi.liveMode = (hooks != nullptr || (ctx != nullptr && ctx->vault != nullptr));
    const std::uint64_t unixSec = EffectiveUnixSec(shell, nowMs);
    const auto loadSt = hooks ? TotpVaultPersistence::LoadFromFile(
                                    vb->vault, TotpVaultPersistence::kDefaultVaultPath, hooks)
                              : foundation::Status{foundation::StatusCode::NotFound};
    if (loadSt.is_ok())
    {
        return;
    }
    (void)vb->vault.Initialize(
        {reinterpret_cast<const std::uint8_t*>(kDefaultPass.data()), kDefaultPass.size()},
        DeriveVaultSalt(unixSec, nowMs), g_vaultUi.liveMode ? kLiveKdfIterations : 1U, 60000ULL,
        nowMs);
    if (g_vaultUi.liveMode)
    {
        (loadSt.code() == foundation::StatusCode::NotFound) ? SaveVaultIfLive(shell, vb->vault)
                                                            : void();
        return RefreshCodesFromVault(*vb, unixSec, nowMs);
    }
    for (const auto& meta : kVaultMeta)
    {
        std::array<std::uint8_t, 20U> sec{};
        if (const auto slen = TotpVaultModel::DecodeBase32(meta.secretB32, sec); slen)
        {
            (void)vb->vault.AddEntry(
                {meta.service, meta.username, "demo", {sec.data(), *slen}, 30U, 6U}, nowMs);
        }
    }
    RefreshCodesFromVault(*vb, unixSec, nowMs);
}

void HandleVaultInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* vb = shell.ActiveStateAs<VaultLiveBundle>();
    if (!vb)
        return;
    if (ev.key == ShellKey::Menu)
        return HandleVaultInput(shell, {ShellKey::Enter, 0, true}, nowMs);
    if (vb->adding)
    {
        return HandleVaultAddInput(shell, *vb, ev, nowMs);
    }
    if (ev.key == ShellKey::Back)
        return shell.ReturnHome();
    if (vb->vault.State() != VaultState::Unlocked)
    {
        std::size_t len = g_vaultUi.passLen;
        if (EditLineInput(g_vaultUi.passBuf.data(), g_vaultUi.passBuf.size(), len, ev))
        {
            g_vaultUi.passLen = static_cast<std::uint8_t>(len), g_vaultUi.wrongPass = false;
        }
        else if (ev.key == ShellKey::Enter)
        {
            AttemptUnlock(*vb, EffectiveUnixSec(shell, nowMs), nowMs);
        }
        return;
    }
    const std::uint8_t tab = static_cast<std::uint8_t>(shell.ActiveSubTab() % 3U);
    const std::size_t cnt = vb->entryCount, cur = shell.ActiveCursor();
    const bool ch = (ev.key == ShellKey::Char);
    const bool lockKey =
        (ch && ev.ascii == 'l') || (tab == 2U && ev.key == ShellKey::Enter && (cur % 4U) == 3U);
    if (ev.key == ShellKey::Tab || lockKey || (ch && ev.ascii == 's'))
    {
        return ev.key == ShellKey::Tab
                   ? (shell.SetActiveSubTab(static_cast<std::uint8_t>((tab + 1U) % 3U)),
                      shell.SetActiveCursor(0U))
                   : (lockKey ? (SaveVaultIfLive(shell, vb->vault), vb->vault.Lock(),
                                 WipeBundleDisplay(*vb), ClearPassBuffer())
                              : SaveVaultIfLive(shell, vb->vault));
    }
    if (tab != 2U && ch &&
        (ev.ascii == 'a' || ev.ascii == 'A' || ev.ascii == 'n' || ev.ascii == 'N'))
    {
        return static_cast<void>((vb->adding = true, vb->addLen = 0U));
    }
    if (tab == 0U && ch && ev.ascii == 'd' && cnt > 0U &&
        vb->vault.RemoveEntry(vb->slots[std::min(cur, cnt - 1U)], nowMs).is_ok())
    {
        return SaveVaultIfLive(shell, vb->vault),
               RefreshCodesFromVault(*vb, EffectiveUnixSec(shell, nowMs), nowMs);
    }
    if (tab == 2U && ev.key == ShellKey::Enter)
    {
        auto& slot = ((cur % 4U) == 0U)
                         ? g_vaultUi.autoLockIdx
                         : (((cur % 4U) == 1U) ? g_vaultUi.clipIdx : g_vaultUi.wipeIdx);
        return static_cast<void>(slot = static_cast<std::uint8_t>((slot + 1U) % 3U));
    }
    if (ev.key == ShellKey::Enter && tab != 2)
    {
        if (!cnt)
            return static_cast<void>(vb->adding = true);
        return shell.SetActiveSubTab(tab == 0 ? 1U : 0U);
    }
    StepCursor(shell, ev.key, (tab == 2U) ? 4U : cnt);
}

void TickVaultView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    auto* vb = shell.ActiveStateAs<VaultLiveBundle>();
    if (vb == nullptr || vb->vault.Tick(nowMs))
    {
        return vb ? WipeBundleDisplay(*vb) : void(), ClearPassBuffer();
    }
    const std::uint64_t unixSec = EffectiveUnixSec(shell, nowMs);
    if (vb->vault.State() == VaultState::Unlocked &&
        (unixSec / 30ULL) != (static_cast<std::uint64_t>(g_vaultUi.lastUnixSec) / 30ULL))
    {
        RefreshCodesFromVault(*vb, unixSec, nowMs);
    }
}

void BuildVaultNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* vb = shell.ActiveStateAs<VaultLiveBundle>();
    if (vb == nullptr || vb->vault.State() != VaultState::Unlocked)
    {
        return BuildVaultLockedModal(b, body, g_vaultUi.wrongPass, g_vaultUi.passLen);
    }
    const auto tab = static_cast<std::uint8_t>(shell.ActiveSubTab() % 3U);
    AddTabStrip(b, body, {"2FA", "Logins", "Policy"}, tab);
    tab == 1U ? BuildLoginsTab(shell, *vb, b, body)
              : (tab == 2U ? BuildVaultPolicyTab(shell, b, body, g_vaultUi.autoLockIdx,
                                                 g_vaultUi.clipIdx, g_vaultUi.wipeIdx)
                           : BuildTotpCodesTab(shell, *vb, b, body));
}

} // namespace gbx::apps::desktop_shell::views
