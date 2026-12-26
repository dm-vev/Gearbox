#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "gbx/Applications/SecurityVault/TotpVaultModel.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using namespace api::user_interface::tree;
using security_vault::TotpVaultModel;
using security_vault::VaultState;

struct VaultEntryMeta
{
    std::string_view service, username, notes, secretB32;
    E72IconId icon;
};

constexpr std::array<VaultEntryMeta, 4U> kVaultMeta{{
    {"GitHub", "ops@gearbox.local", "SSH key on SD", "JBSWY3DPEHPK3PXP", E72IconId::Terminal},
    {"Proton Mail", "ops@proton.me", "PGP hardware key", "KRSXG5CTMVRXEZLU", E72IconId::Email},
    {"Gearbox Bridge", "bridge@local", "TLS client cert", "MFRGGZDFMZTWQ2LK", E72IconId::Internet},
    {"Cloudflare", "dns@gearbox.local", "Zero Trust API", "NB2W45DFOIZA443U", E72IconId::Security},
}};

constexpr std::array<std::uint8_t, 16U> kVaultDemoSalt{0x11U, 0x22U, 0x33U, 0x44U, 0x55U, 0x66U,
                                                       0x77U, 0x88U, 0x99U, 0xAAU, 0xBBU, 0xCCU,
                                                       0xDDU, 0xEEU, 0xFFU, 0x01U};
constexpr std::string_view kDefaultPass{"gearbox"};
constexpr std::array<std::string_view, 3U> kAutoLockOpts{"1 minute", "2 minutes", "5 minutes"};
constexpr std::array<std::string_view, 3U> kClipOpts{"15 seconds", "30 seconds", "60 seconds"};
constexpr std::array<std::string_view, 3U> kWipeOpts{"5 tries", "10 tries", "Off"};

struct VaultUiState
{
    std::array<char, 24U> passBuf{};
    std::array<std::uint32_t, 4U> codes{};
    std::uint32_t lastUnixSec{0U};
    std::uint8_t passLen{0U}, entryCount{0U}, autoLockIdx{1U}, clipIdx{1U}, wipeIdx{1U};
    bool wrongPass{false};
};
static_assert(sizeof(VaultUiState) <= 64U, "VaultUiState must stay <= 64 bytes in .bss");
VaultUiState g_vaultUi{};

void ClearPassBuffer() noexcept
{
    g_vaultUi.passBuf.fill('\0');
    g_vaultUi.passLen = 0U;
    g_vaultUi.wrongPass = false;
}

void AddStyledLabel(UiBuilder& b, NodeId parent, std::int16_t h, std::string_view txt,
                    E72FontFace font, std::uint8_t flags = 0U, std::uint16_t col = 0U,
                    E72TextAlign align = E72TextAlign::Start, std::int16_t fixedW = 0) noexcept
{
    const NodeId id = b.AddNode(parent, UiNodeKind::Label, h, UiSizeMode::Fixed);
    auto& n = b.Tree().Node(id);
    n.font = font;
    n.flags |= flags;
    n.customColor = col;
    n.align = align;
    n.wMode = (fixedW > 0) ? UiSizeMode::Fixed : UiSizeMode::Fill;
    n.fixedW = fixedW;
    b.SetTexts(id, txt);
}

void RefreshCodesForTime(std::uint64_t unixSec) noexcept
{
    for (std::size_t i = 0U; i < kVaultMeta.size(); ++i)
    {
        std::array<std::uint8_t, 20U> sec{};
        if (const auto slen = TotpVaultModel::DecodeBase32(kVaultMeta[i].secretB32, sec);
            slen.has_value())
        {
            const auto code =
                TotpVaultModel::GenerateTotpSha256({sec.data(), slen.value()}, unixSec);
            g_vaultUi.codes[i] = code.has_value() ? code.value() : 0U;
        }
    }
    g_vaultUi.lastUnixSec = static_cast<std::uint32_t>(unixSec);
}

void RefreshCodesFromVault(TotpVaultModel& v, std::uint64_t nowMs) noexcept
{
    const std::uint64_t unixSec = (nowMs / 1000ULL) + 1700000000ULL;
    const std::size_t n = std::min<std::size_t>(v.OccupiedCount(), kVaultMeta.size());
    g_vaultUi.entryCount = static_cast<std::uint8_t>(n);
    for (std::size_t i = 0U; i < n; ++i)
    {
        const auto code = v.ComputeEntryTotp(i, unixSec, nowMs);
        g_vaultUi.codes[i] = code.has_value() ? code.value() : 0U;
    }
    g_vaultUi.lastUnixSec = static_cast<std::uint32_t>(unixSec);
}

void FormatTotpCode(std::uint32_t rawCode, std::span<char, 16U> out) noexcept
{
    std::uint32_t v = rawCode % 1000000U;
    std::array<char, 6U> d{};
    for (std::size_t i = 0U; i < 6U; ++i)
    {
        d[5U - i] = static_cast<char>('0' + (v % 10U));
        v /= 10U;
    }
    foundation::BufferWriter{out}.write({d.data(), 3U}).write(" ").write({d.data() + 3U, 3U});
}

void AttemptUnlock(TotpVaultModel& v, std::uint64_t nowMs) noexcept
{
    const std::string_view pass =
        (g_vaultUi.passLen > 0U) ? std::string_view{g_vaultUi.passBuf.data(), g_vaultUi.passLen}
                                 : kDefaultPass;
    const auto st =
        v.Unlock({reinterpret_cast<const std::uint8_t*>(pass.data()), pass.size()}, nowMs);
    ClearPassBuffer();
    g_vaultUi.wrongPass = !st.is_ok();
    if (st.is_ok())
    {
        RefreshCodesFromVault(v, nowMs);
    }
}

void BuildLockedModal(UiBuilder& b, NodeId body) noexcept
{
    const NodeId dim = b.AddNode(body, UiNodeKind::Panel, 0, UiSizeMode::Fill);
    b.Tree().Node(dim).flags |= kFlagDarkBg;
    b.Tree().Node(dim).alpha = 110U;
    (void)b.AddAbsolute(body, UiNodeKind::SelectionCard, 20, 44, 280, 150);
    const NodeId card = b.AddAbsolute(body, UiNodeKind::Paper, 22, 46, 276, 146);
    auto& cn = b.Tree().Node(card);
    cn.padX = 12;
    cn.padY = 10;
    cn.gap = 4;

    const NodeId hdr = b.AddNode(card, UiNodeKind::HStack, 36, UiSizeMode::Fixed);
    b.Tree().Node(hdr).gap = 10;
    const NodeId ic = b.AddNode(hdr, UiNodeKind::Icon, 32, UiSizeMode::Fixed);
    auto& in = b.Tree().Node(ic);
    in.wMode = UiSizeMode::Fixed;
    in.fixedW = 32;
    in.icon = E72IconId::Security;
    in.iconSize = E72IconSize::S32;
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
    const std::uint64_t unixSec = (shell.LastNowMs() / 1000ULL) + 1700000000ULL;
    const std::uint32_t remSec = static_cast<std::uint32_t>(30ULL - (unixSec % 30ULL));
    const std::size_t sel = std::min(shell.ActiveCursor(), count > 0U ? count - 1U : 0U);
    for (std::size_t i = 0U; i < count; ++i)
    {
        std::array<char, 16U> cb{};
        FormatTotpCode(g_vaultUi.codes[i], cb);
        (void)sc.labels[i].assign(cb.data());
        const NodeId row = b.AddNode(body, UiNodeKind::ListRow, 34, UiSizeMode::Fixed);
        auto& rn = b.Tree().Node(row);
        rn.icon = kVaultMeta[i].icon, rn.iconSize = E72IconSize::S24, rn.font = E72FontFace::Row17;
        rn.i0 = 1, rn.i1 = 1,
        rn.flags |= (i == sel) ? static_cast<std::uint8_t>(kFlagSelected) : 0U;
        b.SetTexts(row, kVaultMeta[i].service, sc.labels[i].view());
    }
    const NodeId foot = b.AddNode(body, UiNodeKind::HStack, 28, UiSizeMode::Fixed);
    b.Tree().Node(foot).padX = 6;
    b.Tree().Node(foot).gap = 4;
    const NodeId bar = b.AddNode(foot, UiNodeKind::ProgressBar, 24, UiSizeMode::Fixed);
    b.Tree().Node(bar).i0 = static_cast<std::int32_t>(remSec);
    b.Tree().Node(bar).i1 = 30;
    std::array<char, 16U> remBuf{};
    foundation::BufferWriter rw{remBuf};
    rw.write_u64(remSec).write(" s");
    AddStyledLabel(b, foot, 24, rw.view(), E72FontFace::Time14, 0U, 0U, E72TextAlign::End, 42);
    auto& sn = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 48, 6, 138));
    sn.i0 = 4, sn.i1 = 10, sn.i2 = 0;
}

void BuildLoginsTab(const DesktopShell& shell, std::size_t count, UiBuilder& b,
                    NodeId body) noexcept
{
    const std::size_t idx = std::min(shell.ActiveCursor(), count > 0U ? count - 1U : 0U);
    const auto& meta = kVaultMeta[idx];
    std::array<char, 16U> cb{};
    FormatTotpCode(g_vaultUi.codes[idx], cb);
    const NodeId panel = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    b.Tree().Node(panel).padY = 4;
    b.Tree().Node(panel).gap = 2;
    AddInfoRow(b, panel, "Service", meta.service, true);
    AddInfoRow(b, panel, "Username", meta.username);
    AddInfoRow(b, panel, "Password",
               "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2"
               "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2");
    AddInfoRow(b, panel, "TOTP", cb.data());
    AddInfoRow(b, panel, "Updated", "12 Dec 2026");
    AddInfoRow(b, panel, "Notes", meta.notes);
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
    (void)v->Initialize(
        {reinterpret_cast<const std::uint8_t*>(kDefaultPass.data()), kDefaultPass.size()},
        kVaultDemoSalt, 1U, 60000ULL, nowMs);
    for (const auto& meta : kVaultMeta)
    {
        std::array<std::uint8_t, 20U> sec{};
        if (const auto slen = TotpVaultModel::DecodeBase32(meta.secretB32, sec); slen.has_value())
        {
            (void)v->AddEntry(
                {meta.service, meta.username, "demo", {sec.data(), slen.value()}, 30U, 6U}, nowMs);
        }
    }
    RefreshCodesFromVault(*v, nowMs);
}

void HandleVaultInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* v = shell.ActiveStateAs<TotpVaultModel>();
    if (v == nullptr)
    {
        return;
    }
    if (ev.key == ShellKey::Back)
        return shell.ReturnHome();
    if (v->State() != VaultState::Unlocked)
    {
        std::size_t len = g_vaultUi.passLen;
        if (EditLineInput(g_vaultUi.passBuf.data(), g_vaultUi.passBuf.size(), len, ev))
        {
            g_vaultUi.passLen = static_cast<std::uint8_t>(len);
            g_vaultUi.wrongPass = false;
        }
        else if (ev.key == ShellKey::Enter)
        {
            AttemptUnlock(*v, nowMs);
        }
        return;
    }
    const std::uint8_t tab = static_cast<std::uint8_t>(shell.ActiveSubTab() % 3U);
    if (ev.key == ShellKey::Tab)
    {
        shell.SetActiveSubTab(static_cast<std::uint8_t>((tab + 1U) % 3U));
        shell.SetActiveCursor(0U);
    }
    else if ((ev.key == ShellKey::Char && ev.ascii == 'l') ||
             (tab == 2U && ev.key == ShellKey::Enter && (shell.ActiveCursor() % 4U) == 3U))
    {
        v->Lock();
        ClearPassBuffer();
    }
    else if (tab == 2U && ev.key == ShellKey::Enter)
    {
        const std::size_t cur = shell.ActiveCursor() % 4U;
        auto& slot = (cur == 0U) ? g_vaultUi.autoLockIdx
                                 : ((cur == 1U) ? g_vaultUi.clipIdx : g_vaultUi.wipeIdx);
        slot = static_cast<std::uint8_t>((slot + 1U) % 3U);
    }
    else
    {
        StepCursor(shell, ev.key,
                   (tab == 2U) ? 4U : std::min<std::size_t>(v->OccupiedCount(), kVaultMeta.size()));
    }
}

void TickVaultView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    auto* v = shell.ActiveStateAs<TotpVaultModel>();
    if (v == nullptr || v->Tick(nowMs))
    {
        ClearPassBuffer();
        return;
    }
    const std::uint64_t unixSec = (nowMs / 1000ULL) + 1700000000ULL;
    if (v->State() == VaultState::Unlocked &&
        (unixSec / 30ULL) != (static_cast<std::uint64_t>(g_vaultUi.lastUnixSec) / 30ULL))
    {
        RefreshCodesForTime(unixSec);
    }
}

void BuildVaultNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* v = shell.ActiveStateAs<TotpVaultModel>();
    if (v == nullptr || v->State() != VaultState::Unlocked)
    {
        BuildLockedModal(b, body);
        return;
    }
    const std::size_t count = std::min<std::size_t>(v->OccupiedCount(), kVaultMeta.size());
    const std::uint64_t unixSec = (shell.LastNowMs() / 1000ULL) + 1700000000ULL;
    if (g_vaultUi.entryCount == 0U ||
        (unixSec / 30ULL) != (static_cast<std::uint64_t>(g_vaultUi.lastUnixSec) / 30ULL))
    {
        RefreshCodesForTime(unixSec);
    }
    const std::uint8_t tab = static_cast<std::uint8_t>(shell.ActiveSubTab() % 3U);
    AddTabStrip(b, body, {"2FA", "Logins", "Policy"}, tab);
    (tab == 1U)   ? BuildLoginsTab(shell, count, b, body)
    : (tab == 2U) ? BuildPolicyTab(shell, b, body)
                  : BuildTotpCodesTab(shell, count, b, body);
}

} // namespace gbx::apps::desktop_shell::views
