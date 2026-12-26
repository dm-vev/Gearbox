#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "gbx/Applications/SecurityVault/TotpVaultModel.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using api::graphics::e72::E72FontFace;
using api::graphics::e72::E72IconId;
using api::user_interface::tree::kFlagDarkBg;
using api::user_interface::tree::kFlagSelected;
using security_vault::TotpVaultModel;
using security_vault::VaultState;

struct VaultEntryMeta
{
    std::string_view issuer;
    std::string_view account;
};
constexpr std::array<VaultEntryMeta, 4U> kVaultMeta{{
    {"GitHub", "tikhon"},
    {"MeshNode", "ops"},
    {"BridgeTLS", "tls"},
    {"ServerSSH", "root"},
}};
constexpr std::array<std::string_view, 16U> kKeypadLabels{
    "1", "2", "3", "a", "4", "5", "6", "b", "7", "8", "9", "g", "*", "0", "DEL", "OK"};
constexpr std::array<std::uint8_t, 16U> kVaultDemoSalt{0x11U, 0x22U, 0x33U, 0x44U, 0x55U, 0x66U,
                                                       0x77U, 0x88U, 0x99U, 0xAAU, 0xBBU, 0xCCU,
                                                       0xDDU, 0xEEU, 0xFFU, 0x01U};
constexpr std::string_view kDefaultPass{"gearbox"};
constexpr std::string_view kDemoBase32{"JBSWY3DPEHPK3PXP"};

struct VaultUiState
{
    std::array<char, 24U> passBuf{};
    std::array<std::uint32_t, 4U> codes{};
    std::uint32_t lastUnixSec{0U};
    std::uint8_t passLen{0U};
    std::uint8_t keyFocus{15U};
    std::uint8_t entryCount{0U};
    bool wrongPass{false};
};
static_assert(sizeof(VaultUiState) <= 64U, "VaultUiState must stay <= 64 bytes in .bss");
VaultUiState g_vaultUi{};

void ClearPassBuffer() noexcept
{
    g_vaultUi.passBuf.fill('\0');
    g_vaultUi.passLen = 0U;
}
void AppendPassChar(char ch) noexcept
{
    if ((g_vaultUi.passLen + 1U) < g_vaultUi.passBuf.size())
    {
        g_vaultUi.passBuf[g_vaultUi.passLen++] = ch;
        g_vaultUi.passBuf[g_vaultUi.passLen] = '\0';
        g_vaultUi.wrongPass = false;
    }
}
void PopPassChar() noexcept
{
    if (g_vaultUi.passLen > 0U)
    {
        g_vaultUi.passBuf[--g_vaultUi.passLen] = '\0';
    }
}

void RefreshCodesFromSecret(std::uint64_t unixSec) noexcept
{
    std::array<std::uint8_t, 20U> sec{};
    const auto slen = TotpVaultModel::DecodeBase32(kDemoBase32, sec);
    const auto code = slen.has_value()
                          ? TotpVaultModel::GenerateTotpSha256({sec.data(), slen.value()}, unixSec)
                          : foundation::Expected<std::uint32_t>{foundation::unexpected(
                                foundation::Status{foundation::StatusCode::InvalidArgument})};
    if (code.has_value())
    {
        g_vaultUi.codes.fill(code.value());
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
    foundation::BufferWriter w{out};
    w.write({d.data(), 3U}).write(" ").write({d.data() + 3U, 3U});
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

void HandleLockedInput(TotpVaultModel& v, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    const std::uint8_t f = g_vaultUi.keyFocus;
    if (ev.key >= ShellKey::Up && ev.key <= ShellKey::Right)
    {
        static constexpr std::array<std::uint8_t, 4U> kStep{12U, 4U, 15U, 1U};
        g_vaultUi.keyFocus = static_cast<std::uint8_t>(
            (f + kStep[static_cast<std::size_t>(ev.key) - static_cast<std::size_t>(ShellKey::Up)]) %
            16U);
    }
    else if (ev.key == ShellKey::Backspace)
    {
        PopPassChar();
    }
    else if (ev.key == ShellKey::Char && ev.ascii >= 32 && ev.ascii <= 126)
    {
        AppendPassChar(ev.ascii);
    }
    else if (ev.key == ShellKey::Enter)
    {
        const std::string_view key = kKeypadLabels[f % 16U];
        (key == "OK")    ? AttemptUnlock(v, nowMs)
        : (key == "DEL") ? PopPassChar()
                         : ((key.size() == 1U) ? AppendPassChar(key[0U]) : void());
    }
}

void BuildUnlockedCodes(const DesktopShell& shell, std::size_t count, UiBuilder& b,
                        NodeId body) noexcept
{
    auto& sc = SharedScratch();
    const std::uint64_t unixSec = (shell.LastNowMs() / 1000ULL) + 1700000000ULL;
    const std::uint32_t remSec = static_cast<std::uint32_t>(30ULL - (unixSec % 30ULL));
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    b.Tree().Node(list).padX = 2;
    b.Tree().Node(list).padY = 2;
    b.Tree().Node(list).gap = 1;
    const std::size_t sel = std::min(shell.ActiveCursor(), count > 0U ? count - 1U : 0U);
    for (std::size_t i = 0U; i < count; ++i)
    {
        std::array<char, 16U> cb{};
        FormatTotpCode(g_vaultUi.codes[i], cb);
        (void)sc.labels[i].assign(cb.data());
        const NodeId row = b.AddNode(list, UiNodeKind::SettingRow, 34, UiSizeMode::Fixed);
        b.Tree().Node(row).flags |= static_cast<std::uint8_t>(kFlagDarkBg) |
                                    ((i == sel) ? static_cast<std::uint8_t>(kFlagSelected) : 0U);
        b.SetTexts(row, kVaultMeta[i].issuer, sc.labels[i].view());
    }
    std::array<char, 32U> remBuf{};
    foundation::BufferWriter rw{remBuf};
    rw.write("Next code in ").write_u64(remSec).write("s");
    (void)sc.lines[0U].assign(rw.view());
    const NodeId lbl = b.AddNode(body, UiNodeKind::Label, 14, UiSizeMode::Fixed);
    b.Tree().Node(lbl).font = E72FontFace::Small13;
    b.SetTexts(lbl, sc.lines[0U].view());
    const NodeId bar = b.AddNode(body, UiNodeKind::ProgressBar, 10, UiSizeMode::Fixed);
    b.Tree().Node(bar).i0 = static_cast<std::int32_t>(remSec);
    b.Tree().Node(bar).i1 = 30;
}

void BuildUnlockedDetails(const DesktopShell& shell, std::size_t count, UiBuilder& b,
                          NodeId body) noexcept
{
    const auto& meta = kVaultMeta[std::min(shell.ActiveCursor(), count > 0U ? count - 1U : 0U)];
    const NodeId panel = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    b.Tree().Node(panel).padX = 2;
    b.Tree().Node(panel).padY = 2;
    AddInfoRow(b, panel, "Issuer", meta.issuer, true);
    AddInfoRow(b, panel, "Account", meta.account);
    AddInfoRow(b, panel, "Algo", "SHA-256");
    AddInfoRow(b, panel, "Digits", "6");
    AddInfoRow(b, panel, "Period", "30s");
    AddActionStrip(b, body, {"l:Lock", "Up/Dn:Sel", "Tab:View"});
}

void BuildLockedView(UiBuilder& b, NodeId body) noexcept
{
    auto& sc = SharedScratch();
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 24, UiSizeMode::Fixed);
    b.Tree().Node(hdr).icon = E72IconId::Security;
    b.SetTexts(hdr, "Vault Locked", g_vaultUi.wrongPass ? "Wrong PIN" : "Enter pass");
    std::array<char, 28U> mask{};
    foundation::BufferWriter mw{mask};
    if (g_vaultUi.passLen == 0U)
    {
        mw.write("[gearbox]_");
    }
    else
    {
        for (std::uint8_t i = 0U; i < g_vaultUi.passLen; ++i)
        {
            mw.write_char('*');
        }
        mw.write_char('_');
    }
    (void)sc.lines[0U].assign(mw.view());
    b.SetTexts(b.AddNode(body, UiNodeKind::TextInput, 24, UiSizeMode::Fixed), sc.lines[0U].view());
    sc.keypad = {kKeypadLabels, static_cast<std::uint8_t>(g_vaultUi.keyFocus % 16U)};
    const NodeId kp = b.AddNode(body, UiNodeKind::KeypadGrid, 0, UiSizeMode::Fill);
    b.Tree().Node(kp).userData = &sc.keypad;
}

} // namespace

void InitVaultView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    auto* v = shell.EmplaceActiveState<TotpVaultModel>();
    ClearPassBuffer();
    g_vaultUi.wrongPass = false;
    g_vaultUi.keyFocus = 15U;
    (void)v->Initialize(
        {reinterpret_cast<const std::uint8_t*>(kDefaultPass.data()), kDefaultPass.size()},
        kVaultDemoSalt, 1U, 60000ULL, nowMs);
    std::array<std::uint8_t, 20U> sec{};
    if (const auto slen = TotpVaultModel::DecodeBase32(kDemoBase32, sec); slen.has_value())
    {
        const std::span<const std::uint8_t> sb{sec.data(), slen.value()};
        for (const auto& meta : kVaultMeta)
        {
            (void)v->AddEntry({meta.issuer, meta.account, "demo", sb, 30U, 6U}, nowMs);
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
    if (v->State() != VaultState::Unlocked)
    {
        HandleLockedInput(*v, ev, nowMs);
        return;
    }
    if (ev.key == ShellKey::Tab)
    {
        shell.SetActiveSubTab(static_cast<std::uint8_t>((shell.ActiveSubTab() + 1U) % 3U));
        return;
    }
    const std::uint8_t tab = static_cast<std::uint8_t>(shell.ActiveSubTab() % 3U);
    if ((ev.key == ShellKey::Char && ev.ascii == 'l') || (tab == 2U && ev.key == ShellKey::Enter))
    {
        v->Lock();
        ClearPassBuffer();
        g_vaultUi.wrongPass = false;
        return;
    }
    StepCursor(shell, ev.key, std::min<std::size_t>(v->OccupiedCount(), kVaultMeta.size()));
}

void TickVaultView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    auto* v = shell.ActiveStateAs<TotpVaultModel>();
    if (v == nullptr)
    {
        return;
    }
    if (v->Tick(nowMs))
    {
        ClearPassBuffer();
        return;
    }
    const std::uint64_t unixSec = (nowMs / 1000ULL) + 1700000000ULL;
    if (v->State() == VaultState::Unlocked &&
        (unixSec / 30ULL) != (static_cast<std::uint64_t>(g_vaultUi.lastUnixSec) / 30ULL))
    {
        RefreshCodesFromSecret(unixSec);
    }
}

void BuildVaultNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* v = shell.ActiveStateAs<TotpVaultModel>();
    if (v == nullptr || v->State() != VaultState::Unlocked)
    {
        BuildLockedView(b, body);
        return;
    }
    const std::size_t count = std::min<std::size_t>(v->OccupiedCount(), kVaultMeta.size());
    const std::uint64_t unixSec = (shell.LastNowMs() / 1000ULL) + 1700000000ULL;
    if (g_vaultUi.entryCount == 0U ||
        (unixSec / 30ULL) != (static_cast<std::uint64_t>(g_vaultUi.lastUnixSec) / 30ULL))
    {
        RefreshCodesFromSecret(unixSec);
    }
    const std::uint8_t tab = static_cast<std::uint8_t>(shell.ActiveSubTab() % 3U);
    AddTabStrip(b, body, {"Codes", "Details", "Lock"}, tab);
    if (tab == 1U)
    {
        BuildUnlockedDetails(shell, count, b, body);
    }
    else if (tab == 2U)
    {
        AddDetailPaper(b, body, "Lock Vault?", "AES-256-GCM",
                       "Master key will be wiped from SRAM. Enter passphrase to unlock again.");
        AddActionStrip(b, body, {"Enter:Lock", "Tab:Cancel"});
    }
    else
    {
        BuildUnlockedCodes(shell, count, b, body);
    }
}

} // namespace gbx::apps::desktop_shell::views
