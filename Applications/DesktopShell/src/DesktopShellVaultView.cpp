/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications | Module: GbxApplications (DesktopShell)
 * File:   DesktopShellVaultView.cpp — Vault unlock, TOTP 2FA, logins & policy tabs.
 */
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

struct VaultUiState
{
    std::array<char, 24U> passBuf{};
    std::array<std::uint32_t, 4U> codes{};
    std::uint32_t lastUnixSec{0U};
    std::uint8_t passLen{0U}, entryCount{0U}, autoLockIdx{1U}, clipIdx{1U}, wipeIdx{1U};
    bool wrongPass{false}, liveMode{false};
};
static_assert(sizeof(VaultUiState) <= 64U, "VaultUiState must stay <= 64 bytes in .bss");
VaultUiState g_vaultUi{};

std::uint64_t EffectiveUnixSec(const DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    const std::uint64_t ep = shell.LiveClock().utcEpochSeconds;
    return (ep > 0ULL) ? ep : ((nowMs / 1000ULL) + 1700000000ULL);
}
void ClearPassBuffer() noexcept
{
    g_vaultUi.passBuf.fill('\0'), g_vaultUi.passLen = 0U, g_vaultUi.wrongPass = false;
}
void AddStyledLabel(UiBuilder& b, NodeId parent, std::int16_t h, std::string_view txt,
                    E72FontFace font, std::uint8_t flags = 0U, std::uint16_t col = 0U,
                    E72TextAlign align = E72TextAlign::Start, std::int16_t fixedW = 0) noexcept
{
    auto& n = b.Tree().Node(b.AddNode(parent, UiNodeKind::Label, h, UiSizeMode::Fixed));
    n.font = font, n.flags |= flags, n.customColor = col, n.align = align;
    n.wMode = (fixedW > 0) ? UiSizeMode::Fixed : UiSizeMode::Fill, n.fixedW = fixedW;
    b.SetTexts(static_cast<NodeId>(&n - &b.Tree().Node(0U)), txt);
}

void RefreshCodesForTime(std::uint64_t unixSec) noexcept
{
    for (std::size_t i = 0U; i < kVaultMeta.size(); ++i)
    {
        std::array<std::uint8_t, 20U> sec{};
        if (const auto slen = TotpVaultModel::DecodeBase32(kVaultMeta[i].secretB32, sec);
            slen.has_value())
        {
            const auto code = TotpVaultPersistence::GenerateTotp(
                {sec.data(), slen.value()}, unixSec,
                g_vaultUi.liveMode ? TotpHashAlgorithm::Sha1 : TotpHashAlgorithm::Sha256);
            g_vaultUi.codes[i] = code.has_value() ? code.value() : 0U;
        }
    }
    g_vaultUi.lastUnixSec = static_cast<std::uint32_t>(unixSec);
}

void RefreshCodesFromVault(TotpVaultModel& v, std::uint64_t unixSec, std::uint64_t nowMs) noexcept
{
    const std::size_t n = std::min<std::size_t>(v.OccupiedCount(), kVaultMeta.size());
    g_vaultUi.entryCount = static_cast<std::uint8_t>(n);
    for (std::size_t i = 0U; i < n; ++i)
    {
        const auto code = v.ComputeEntryTotp(i, unixSec, nowMs);
        g_vaultUi.codes[i] = code.has_value() ? code.value() : 0U;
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

void AttemptUnlock(TotpVaultModel& v, std::uint64_t unixSec, std::uint64_t nowMs) noexcept
{
    const std::string_view pass =
        (g_vaultUi.passLen > 0U) ? std::string_view{g_vaultUi.passBuf.data(), g_vaultUi.passLen}
                                 : (g_vaultUi.liveMode ? std::string_view{} : kDefaultPass);
    (void)v.Unlock({reinterpret_cast<const std::uint8_t*>(pass.data()), pass.size()}, nowMs);
    const bool ok = (v.State() == VaultState::Unlocked);
    ClearPassBuffer(), g_vaultUi.wrongPass = !ok;
    ok ? RefreshCodesFromVault(v, unixSec, nowMs) : void();
}

void BuildLockedModal(UiBuilder& b, NodeId body) noexcept
{
    auto& tr = b.Tree();
    const NodeId dim = b.AddNode(body, UiNodeKind::Panel, 0, UiSizeMode::Fill);
    tr.Node(dim).flags |= kFlagDarkBg, tr.Node(dim).alpha = 110U;
    (void)b.AddAbsolute(body, UiNodeKind::SelectionCard, 20, 44, 280, 150);
    const NodeId card = b.AddAbsolute(body, UiNodeKind::Paper, 22, 46, 276, 146);
    tr.Node(card).padX = 12, tr.Node(card).padY = 10, tr.Node(card).gap = 4;
    const NodeId hdr = b.AddNode(card, UiNodeKind::HStack, 36, UiSizeMode::Fixed);
    tr.Node(hdr).gap = 10;
    auto& in = tr.Node(b.AddNode(hdr, UiNodeKind::Icon, 32, UiSizeMode::Fixed));
    in.wMode = UiSizeMode::Fixed, in.fixedW = 32;
    in.icon = E72IconId::Security, in.iconSize = E72IconSize::S32;
    const NodeId titles = b.AddNode(hdr, UiNodeKind::VStack, 36, UiSizeMode::Fixed);
    AddStyledLabel(b, titles, 18, "Unlock Vault", E72FontFace::Bold14, kFlagDarkBg);
    AddStyledLabel(b, titles, 16,
                   g_vaultUi.wrongPass ? "Wrong PIN · Retry" : "AES-256-GCM · Encrypted",
                   E72FontFace::Small13, 0U, g_vaultUi.wrongPass ? 0xC800U : 0x52AAU);
    (void)b.AddNode(card, UiNodeKind::DottedDivider, 2, UiSizeMode::Fixed);
    AddStyledLabel(b, card, 16, "Master PIN", E72FontFace::Small13, 0U, 0x52AAU);
    std::array<char, 40U> mask{};
    foundation::BufferWriter mw{mask};
    for (std::uint8_t i = 0U; i < std::min<std::uint8_t>(g_vaultUi.passLen, 10U); ++i)
    {
        mw.write("\xE2\x80\xA2");
    }
    AddSymbianInput(b, card, mw.view(), "Enter master PIN", true);
    (void)b.AddNode(card, UiNodeKind::DottedDivider, 2, UiSizeMode::Fixed);
    const NodeId keys = b.AddNode(card, UiNodeKind::HStack, 20, UiSizeMode::Fixed);
    AddStyledLabel(b, keys, 20, "Unlock", E72FontFace::Bold14, kFlagDarkBg);
    AddStyledLabel(b, keys, 20, "Exit", E72FontFace::Bold14, 0U, 0x52AAU, E72TextAlign::End);
}

void BuildTotpCodesTab(const DesktopShell& shell, std::size_t count, UiBuilder& b,
                       NodeId body) noexcept
{
    auto& sc = SharedScratch();
    const std::uint64_t unixSec = EffectiveUnixSec(shell, shell.LastNowMs());
    const std::uint32_t remSec = static_cast<std::uint32_t>(30ULL - (unixSec % 30ULL));
    const std::size_t sel = std::min(shell.ActiveCursor(), count > 0U ? count - 1U : 0U);
    for (std::size_t i = 0U; i < count; ++i)
    {
        std::array<char, 16U> cb{};
        FormatTotpDigits(g_vaultUi.codes[i], cb), (void)sc.labels[i].assign(cb.data());
        const NodeId row = b.AddNode(body, UiNodeKind::ListRow, 34, UiSizeMode::Fixed);
        auto& rn = b.Tree().Node(row);
        rn.icon = kVaultMeta[i].icon, rn.iconSize = E72IconSize::S24, rn.font = E72FontFace::Row17;
        rn.i0 = 1, rn.i1 = 1,
        rn.flags |= (i == sel) ? static_cast<std::uint8_t>(kFlagSelected) : 0U;
        b.SetTexts(row, g_vaultUi.liveMode ? "Entry" : kVaultMeta[i].service, sc.labels[i].view());
    }
    const NodeId foot = b.AddNode(body, UiNodeKind::HStack, 28, UiSizeMode::Fixed);
    b.Tree().Node(foot).padX = 6, b.Tree().Node(foot).gap = 4;
    const NodeId bar = b.AddNode(foot, UiNodeKind::ProgressBar, 24, UiSizeMode::Fixed);
    b.Tree().Node(bar).i0 = static_cast<std::int32_t>(remSec), b.Tree().Node(bar).i1 = 30;
    std::array<char, 16U> remBuf{};
    const auto remTxt = foundation::BufferWriter{remBuf}.write_u64(remSec).write(" s").view();
    AddStyledLabel(b, foot, 24, remTxt, E72FontFace::Time14, 0U, 0U, E72TextAlign::End, 42);
    auto& sn = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 48, 6, 138));
    sn.i0 = 4, sn.i1 = 10, sn.i2 = 0;
}

void BuildLoginsTab(const DesktopShell& shell, std::size_t count, UiBuilder& b,
                    NodeId body) noexcept
{
    const NodeId panel = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    b.Tree().Node(panel).padY = 4, b.Tree().Node(panel).gap = 2;
    if (count == 0U)
    {
        return AddInfoRow(b, panel, "Vault", "No entries saved", true);
    }
    const std::size_t idx = std::min(shell.ActiveCursor(), count - 1U);
    const auto& meta = kVaultMeta[idx];
    const bool live = g_vaultUi.liveMode;
    std::array<char, 16U> cb{};
    std::array<char, 20U> upd{};
    FormatTotpDigits(g_vaultUi.codes[idx], cb);
    AddInfoRow(b, panel, "Service", live ? "Vault entry" : meta.service, true),
        AddInfoRow(b, panel, "Username", live ? "Stored in vault" : meta.username),
        AddInfoRow(b, panel, "Password",
                   "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2"
                   "\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2"),
        AddInfoRow(b, panel, "TOTP", cb.data()),
        AddInfoRow(b, panel, "Updated", FormatIsoDate(shell.LiveClock(), upd)),
        AddInfoRow(b, panel, "Notes", live ? "AES-256-GCM" : meta.notes);
}
void BuildPolicyTab(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const std::array<std::pair<std::string_view, std::string_view>, 4U> rows{{
        {"Auto-lock", kAutoLockOpts[g_vaultUi.autoLockIdx % 3U]},
        {"Clipboard clear", kClipOpts[g_vaultUi.clipIdx % 3U]},
        {"Wipe on fail", kWipeOpts[g_vaultUi.wipeIdx % 3U]},
        {"Device key", "ESP32 HMAC"},
    }};
    const std::size_t cur = std::min(shell.ActiveCursor(), rows.size() - 1U);
    for (std::size_t i = 0U; i < rows.size(); ++i)
    {
        const NodeId r = b.AddNode(body, UiNodeKind::SettingRow, 42, UiSizeMode::Fixed);
        b.Tree().Node(r).flags |= (i == cur) ? static_cast<std::uint8_t>(kFlagSelected) : 0U;
        b.SetTexts(r, rows[i].first, rows[i].second);
    }
    auto& sn = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 48, 6, 166));
    sn.i0 = 4, sn.i1 = 8, sn.i2 = 0;
}

} // namespace

void InitVaultView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    auto* v = shell.EmplaceActiveState<TotpVaultModel>();
    ClearPassBuffer();
    const auto* ctx = shell.LiveContext();
    const auto* hooks = (ctx != nullptr) ? ctx->vaultHooks : nullptr;
    g_vaultUi.liveMode = (hooks != nullptr || (ctx != nullptr && ctx->vault != nullptr));
    const std::uint64_t unixSec = EffectiveUnixSec(shell, nowMs);
    const auto loadSt =
        (hooks != nullptr)
            ? TotpVaultPersistence::LoadFromFile(*v, TotpVaultPersistence::kDefaultVaultPath, hooks)
            : foundation::Status{foundation::StatusCode::NotFound};
    if (loadSt.is_ok())
    {
        g_vaultUi.entryCount =
            static_cast<std::uint8_t>(std::min<std::size_t>(v->OccupiedCount(), kVaultMeta.size()));
        return;
    }
    const auto salt = DeriveVaultSalt(unixSec, nowMs);
    (void)v->Initialize(
        {reinterpret_cast<const std::uint8_t*>(kDefaultPass.data()), kDefaultPass.size()}, salt, 1U,
        60000ULL, nowMs);
    if (g_vaultUi.liveMode)
    {
        return (loadSt.code() == foundation::StatusCode::NotFound ? SaveVaultIfLive(shell, *v)
                                                                  : void()),
               RefreshCodesFromVault(*v, unixSec, nowMs);
    }
    for (const auto& meta : kVaultMeta)
    {
        std::array<std::uint8_t, 20U> sec{};
        if (const auto slen = TotpVaultModel::DecodeBase32(meta.secretB32, sec); slen)
        {
            (void)v->AddEntry({meta.service, meta.username, "demo", {sec.data(), *slen}, 30U, 6U},
                              nowMs);
        }
    }
    RefreshCodesFromVault(*v, unixSec, nowMs);
}

void HandleVaultInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* v = shell.ActiveStateAs<TotpVaultModel>();
    if (!v)
    {
        return;
    }
    if (ev.key == ShellKey::Back ||
        (ev.key == ShellKey::Backspace && v->State() == VaultState::Unlocked))
    {
        return shell.ReturnHome();
    }
    if (v->State() != VaultState::Unlocked)
    {
        std::size_t len = g_vaultUi.passLen;
        if (EditLineInput(g_vaultUi.passBuf.data(), g_vaultUi.passBuf.size(), len, ev))
        {
            g_vaultUi.passLen = static_cast<std::uint8_t>(len), g_vaultUi.wrongPass = false;
        }
        else if (ev.key == ShellKey::Enter)
        {
            AttemptUnlock(*v, EffectiveUnixSec(shell, nowMs), nowMs);
        }
        return;
    }
    const std::uint8_t tab = static_cast<std::uint8_t>(shell.ActiveSubTab() % 3U);
    const std::size_t cnt = v->OccupiedCount(), cur = shell.ActiveCursor();
    const bool ch = (ev.key == ShellKey::Char);
    const bool lockKey =
        (ch && ev.ascii == 'l') || (tab == 2U && ev.key == ShellKey::Enter && (cur % 4U) == 3U);
    if (ev.key == ShellKey::Tab || lockKey || (ch && ev.ascii == 's'))
    {
        return ev.key == ShellKey::Tab
                   ? (shell.SetActiveSubTab(static_cast<std::uint8_t>((tab + 1U) % 3U)),
                      shell.SetActiveCursor(0U))
                   : (lockKey ? (SaveVaultIfLive(shell, *v), v->Lock(), ClearPassBuffer())
                              : SaveVaultIfLive(shell, *v));
    }
    if (tab == 0U && ch && ev.ascii == 'd' && cnt > 0U &&
        v->RemoveEntry(std::min(cur, cnt - 1U), nowMs).is_ok())
    {
        return SaveVaultIfLive(shell, *v),
               RefreshCodesFromVault(*v, EffectiveUnixSec(shell, nowMs), nowMs);
    }
    if (tab == 2U && ev.key == ShellKey::Enter)
    {
        auto& slot = ((cur % 4U) == 0U)
                         ? g_vaultUi.autoLockIdx
                         : (((cur % 4U) == 1U) ? g_vaultUi.clipIdx : g_vaultUi.wipeIdx);
        slot = static_cast<std::uint8_t>((slot + 1U) % 3U);
        return;
    }
    StepCursor(shell, ev.key, (tab == 2U) ? 4U : std::min<std::size_t>(cnt, kVaultMeta.size()));
}

void TickVaultView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    auto* v = shell.ActiveStateAs<TotpVaultModel>();
    if (v == nullptr || v->Tick(nowMs))
    {
        return ClearPassBuffer();
    }
    const std::uint64_t unixSec = EffectiveUnixSec(shell, nowMs);
    if (v->State() == VaultState::Unlocked &&
        (unixSec / 30ULL) != (static_cast<std::uint64_t>(g_vaultUi.lastUnixSec) / 30ULL))
    {
        g_vaultUi.liveMode ? RefreshCodesFromVault(*v, unixSec, nowMs)
                           : RefreshCodesForTime(unixSec);
    }
}

void BuildVaultNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* v = shell.ActiveStateAs<TotpVaultModel>();
    if (v == nullptr || v->State() != VaultState::Unlocked)
    {
        return BuildLockedModal(b, body);
    }
    const std::size_t cnt = std::min<std::size_t>(v->OccupiedCount(), kVaultMeta.size());
    const std::uint64_t us = EffectiveUnixSec(shell, shell.LastNowMs());
    (!g_vaultUi.liveMode &&
     (g_vaultUi.entryCount == 0U || (us / 30ULL) != (std::uint64_t(g_vaultUi.lastUnixSec) / 30ULL)))
        ? RefreshCodesForTime(us)
        : void();
    const auto tab = static_cast<std::uint8_t>(shell.ActiveSubTab() % 3U);
    AddTabStrip(b, body, {"2FA", "Logins", "Policy"}, tab);
    tab == 1U
        ? BuildLoginsTab(shell, cnt, b, body)
        : (tab == 2U ? BuildPolicyTab(shell, b, body) : BuildTotpCodesTab(shell, cnt, b, body));
}

} // namespace gbx::apps::desktop_shell::views
