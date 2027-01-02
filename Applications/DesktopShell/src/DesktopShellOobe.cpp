// Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

#include <algorithm>
#include <array>

#include "DesktopShellSetupFields.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell
{
namespace
{

using namespace api::graphics::e72;
using namespace api::user_interface::tree;

constexpr std::uint8_t kOobeStepCount = 6U;
constexpr std::array<LoraRegionId, 5U> kRegionIds{LoraRegionId::Eu868, LoraRegionId::Us915,
                                                  LoraRegionId::As923, LoraRegionId::Anz915,
                                                  LoraRegionId::Ru868};
constexpr std::array<std::string_view, 5U> kLoraChoices{
    "EU868 (868 MHz)", "US915 (915 MHz)", "AS923 (923 MHz)", "ANZ915 (915 MHz)", "RU868 (868 MHz)",
};
constexpr std::array<std::int16_t, 6U> kTzOffsets{180, 0, 60, -300, 540, 0};

[[nodiscard]] TimezoneId TzFromOffset(std::int16_t off) noexcept
{
    for (std::size_t i = 0U; i < kTzOffsets.size(); ++i)
    {
        if (kTzOffsets[i] == off)
        {
            return static_cast<TimezoneId>(i);
        }
    }
    return TimezoneId::UtcPlus3Moscow;
}

std::size_t OptionCountForStep(OobeStep step) noexcept
{
    return step == OobeStep::LoraRegion ? kLoraChoices.size()
           : step == OobeStep::Timezone ? kTzOffsets.size()
           : step == OobeStep::Bridge   ? 3U
                                        : 2U;
}

bool ApplySetupRegion(DesktopShell& shell, OobeConfig& ob) noexcept
{
    const auto id = kRegionIds[ob.m_cursor];
    if (auto* ctx = shell.LiveContext())
    {
        auto cfg = ctx->radio;
        cfg.region = static_cast<std::uint8_t>(id);
        if (!ctx->configureRadio || !ctx->configureRadio(ctx->hostCtx, cfg))
        {
            (void)ctx->meshStatus.assign("Radio busy or unavailable");
            return false;
        }
        ctx->meshStatus.clear();
    }
    ob.m_loraRegion = id;
    return true;
}

void EnterStep(DesktopShell& shell, OobeConfig& ob, OobeStep step) noexcept
{
    ob.m_step = static_cast<std::uint8_t>(step);
    ob.m_invalid = false;
    ob.m_cursor = 0U;
    if (step == OobeStep::Wifi)
    {
        setup::ResetDraft(ob);
        setup::RequestScan(shell);
    }
    if (step == OobeStep::Language)
    {
        ob.m_cursor = ob.m_russianLocale ? 1U : 0U;
    }
    if (step == OobeStep::Timezone)
    {
        ob.m_cursor = static_cast<std::uint8_t>(ob.m_timezone);
    }
    if (step == OobeStep::LoraRegion)
    {
        const auto it = std::find(kRegionIds.begin(), kRegionIds.end(), ob.m_loraRegion);
        if (it != kRegionIds.end())
        {
            ob.m_cursor = static_cast<std::uint8_t>(it - kRegionIds.begin());
        }
    }
}

bool CommitChoice(DesktopShell& shell, OobeConfig& ob, OobeStep step) noexcept
{
    auto* live = shell.LiveContext();
    switch (step)
    {
    case OobeStep::Language:
        ob.m_russianLocale = ob.m_cursor == 1U;
        shell.SetLocale(ob.m_russianLocale ? DesktopShell::Locale::Russian
                                           : DesktopShell::Locale::English);
        return true;
    case OobeStep::LoraRegion:
        return ApplySetupRegion(shell, ob);
    case OobeStep::Timezone:
    {
        const auto minutes = kTzOffsets[ob.m_cursor];
        if (live && (!live->applyTimeZone || !live->applyTimeZone(live->hostCtx, minutes)))
        {
            ob.m_invalid = true;
            return false;
        }
        ob.m_timezone = static_cast<TimezoneId>(ob.m_cursor);
        auto clock = shell.LiveClock();
        clock.tzOffsetMinutes = minutes;
        shell.SetLiveWallClock(clock);
        return true;
    }
    case OobeStep::Pin:
        ob.m_invalid = !ValidSetupPins(ob.m_pin.view(), ob.m_panicDraft.view());
        return !ob.m_invalid;
    default:
        return false;
    }
}

void BuildOobeListStep(UiBuilder& b, NodeId paper, std::span<const std::string_view> list,
                       std::uint8_t cursor) noexcept
{
    auto& tr = b.Tree();
    const std::size_t vis = std::min<std::size_t>(list.size(), 5U);
    const std::size_t first = (cursor >= vis) ? (cursor - vis + 1U) : 0U;
    for (std::size_t i = 0U; i < vis && (first + i) < list.size(); ++i)
    {
        const NodeId r = b.AddNode(paper, UiNodeKind::ListRow, 29, UiSizeMode::Fixed);
        tr.Node(r).wMode = UiSizeMode::Fixed;
        tr.Node(r).fixedW = 305;
        tr.Node(r).font = E72FontFace::Title16;
        tr.Node(r).flags |= static_cast<std::uint8_t>(
            kFlagDarkBg | ((first + i) == cursor ? kFlagSelected : kFlagNone));
        b.SetTexts(r, list[first + i]);
    }
    if (list.size() > vis)
        views::AddAppScrollbar(b, paper, 66, 145, vis, list.size(), first);
}

} // namespace

void DesktopShell::ApplyPersistedSettings(const LiveSettingsSnapshot& s) noexcept
{
    const std::string_view th = s.theme.view();
    SetE72Theme((th == "silver" || th == "day" || th == "daylight")
                    ? E72ThemeId::SilverWhite
                    : ((th == "topaz") ? E72ThemeId::TopazBrown : E72ThemeId::ZodiumGraphite));
    auto& ob = m_security.m_oobe;
    auto& lk = m_security.m_lock;
    ob.m_russianLocale = (s.language.view() == "ru");
    m_launcher.SetLocale(ob.m_russianLocale ? Locale::Russian : Locale::English);
    RestoreSecurity(s);
    if (!m_liveCtx && ValidSetupPins(s.unlockPin.view(), s.panicPin.view()))
    {
        (void)lk.m_unlockPin.assign(s.unlockPin.view());
        (void)lk.m_panicPin.assign(s.panicPin.view());
    }
    (void)ob.m_bridgeHost.assign(s.bridgeHost.empty() ? kDefaultBridgeHost : s.bridgeHost.view());
    (void)ob.m_bridgeSpkiPin.assign(kDefaultBridgeSpkiPin);
    (void)ob.m_bridgeToken.assign(s.bridgeToken.view());
    (void)ob.m_wifiSsid.assign(s.wifiSsid.view());
    (void)ob.m_wifiPassword.assign(s.wifiPassword.view());
    ob.m_loraRegion = static_cast<LoraRegionId>((s.loraRegion <= 5U) ? s.loraRegion : 0U);
    ob.m_timezone = TzFromOffset(s.tzOffsetMinutes);
    m_liveClock.tzOffsetMinutes = s.tzOffsetMinutes;
    ob.m_completed = s.oobeCompleted;
    if (m_liveCtx != nullptr)
    {
        (void)m_liveCtx->bridgeStatus.endpoint.assign(ob.m_bridgeHost.view());
    }
    m_dirty = true;
    SyncStatusBar(m_lastNowMs);
}

void DesktopShell::StartWifiPicker(std::uint64_t nowMs) noexcept
{
    auto& ob = m_security.m_oobe;
    m_activeFolder = e72_ui::E72FolderId::ControlPanel;
    ob.m_wifiOnly = true;
    EnterStep(*this, ob, OobeStep::Wifi);
    m_viewMode = ShellViewMode::OobeWizard;
    m_lastNowMs = nowMs;
    MarkDirty();
}

void DesktopShell::StartOobe(std::uint64_t nowMs) noexcept
{
    auto& ob = m_security.m_oobe;
    ob.m_completed = false;
    ob.m_wifiOnly = false;
    ob.m_russianLocale = IsRussian();
    ob.m_pin.clear();
    ob.m_panicDraft.clear();
    EnterStep(*this, ob, OobeStep::Language);
    m_modalKind = MenuModalKind::None;
    m_viewMode = ShellViewMode::OobeWizard;
    m_lastNowMs = nowMs;
    MarkDirty();
    SyncStatusBar(nowMs);
}

static ShellViewMode WifiReturnMode(e72_ui::E72FolderId folder) noexcept
{
    return folder == e72_ui::E72FolderId::ControlPanel ? ShellViewMode::MainMenu
                                                       : ShellViewMode::HomeGrid;
}
void DesktopShell::HandleOobeInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto& ob = m_security.m_oobe;
    const auto step = static_cast<OobeStep>(ob.m_step);
    ob.m_invalid = false;
    if (ev.key == ShellKey::Back)
    {
        if (step == OobeStep::Wifi)
        {
            setup::LeaveWifi(*this);
            setup::ResetDraft(ob);
        }
        if (ob.m_wifiOnly)
        {
            ob.m_wifiOnly = false;
            m_viewMode = WifiReturnMode(m_activeFolder);
        }
        else if (ob.m_step > 0U)
        {
            EnterStep(*this, ob, static_cast<OobeStep>(ob.m_step - 1U));
        }
        return;
    }
    if (step == OobeStep::Wifi)
    {
        if (!setup::AcceptWifi(*this, ob, ev))
            return;
        if (ob.m_wifiOnly)
        {
            ob.m_wifiOnly = false;
            m_viewMode = WifiReturnMode(m_activeFolder);
        }
        else
        {
            EnterStep(*this, ob, OobeStep::LoraRegion);
        }
        return;
    }
    if (setup::EditFields(ob, step, ev))
    {
        return;
    }
    const auto count = OptionCountForStep(step);
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down || ev.key == ShellKey::Tab)
    {
        ob.m_cursor = static_cast<std::uint8_t>(
            (ob.m_cursor + (ev.key == ShellKey::Up ? count - 1U : 1U)) % count);
        if (step == OobeStep::Language)
        {
            (void)CommitChoice(*this, ob, step);
        }
        return;
    }
    if (ev.key != ShellKey::Enter && ev.key != ShellKey::Right)
    {
        return;
    }
    if ((step == OobeStep::Pin || step == OobeStep::Bridge) && ob.m_cursor == 0U)
    {
        ob.m_cursor = 1U;
        return;
    }
    if (step != OobeStep::Bridge)
    {
        if (CommitChoice(*this, ob, step))
        {
            EnterStep(*this, ob, static_cast<OobeStep>(ob.m_step + 1U));
        }
        return;
    }
    if (!setup::CompleteSetup(*this, m_security))
    {
        return;
    }
    ReturnHome();
    SyncStatusBar(nowMs);
}

void DesktopShell::BuildOobeNodes(UiBuilder& b, NodeId body) const noexcept
{
    const auto& ob = m_security.m_oobe;
    auto& tr = b.Tree();
    const auto step = static_cast<OobeStep>(ob.m_step % kOobeStepCount);

    std::array<char, 32U> stepBuf{};
    foundation::BufferWriter sw{stepBuf};
    sw.write(setup::StepTitle(*this, step))
        .write(" ")
        .write_u64(static_cast<std::uint64_t>(ob.m_step + 1U))
        .write("/")
        .write_u64(kOobeStepCount);

    const NodeId prog = b.AddNode(body, UiNodeKind::ProgressBar, 38, UiSizeMode::Fixed);
    tr.Node(prog).flags |= kFlagExpanded;
    tr.Node(prog).i0 = ob.m_wifiOnly ? kOobeStepCount : static_cast<std::int32_t>(ob.m_step + 1U);
    tr.Node(prog).i1 = kOobeStepCount;
    b.SetTexts(prog, ob.m_wifiOnly ? "Wi-Fi" : sw.view(), setup::Caption(*this, step));

    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    tr.Node(paper).padX = 4;
    tr.Node(paper).padY = 4;

    if (step == OobeStep::Language)
    {
        BuildOobeListStep(b, paper,
                          std::array<std::string_view, 2U>{"English (EN)", "Русский (RU)"},
                          ob.m_cursor);
    }
    else if (step == OobeStep::Wifi)
    {
        setup::BuildWifi(*this, ob, b, paper);
    }
    else if (step == OobeStep::Bridge || step == OobeStep::Pin)
    {
        setup::BuildFields(*this, ob, step, b, paper);
    }
    else
    {
        BuildOobeListStep(b, paper,
                          (step == OobeStep::LoraRegion)
                              ? std::span<const std::string_view>{kLoraChoices}
                              : setup::TimezoneChoices(IsRussian()),
                          ob.m_cursor);
    }
}

} // namespace gbx::apps::desktop_shell
