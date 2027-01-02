/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellOobe.cpp
 *
 * Six-step First-Boot OOBE Wizard (Language RU/EN, Wi-Fi setup, CompanionBridge
 * pairing, PIN configuration, LoRa region EU868/US915, and Timezone).
 */

#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

#include <algorithm>
#include <array>

#include "DesktopShellWifiSetup.hpp"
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
constexpr std::array<std::string_view, 6U> kTzChoices{
    "UTC+3 Moscow",   "UTC+0 London", "UTC+1 Berlin",
    "UTC-5 New York", "UTC+9 Tokyo",  "UTC+0 Universal",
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
           : step == OobeStep::Timezone ? kTzChoices.size()
                                        : 2U;
}

bool ApplySetupRegion(DesktopShell& shell, OobeConfig& ob) noexcept
{
    const auto id = kRegionIds[ob.m_cursor];
    if (auto* ctx = shell.LiveContext(); ctx && ctx->configureRadio)
    {
        auto cfg = ctx->radio;
        cfg.region = static_cast<std::uint8_t>(id);
        if (!ctx->configureRadio(ctx->hostCtx, cfg))
        {
            (void)ctx->meshStatus.assign("Radio busy or unavailable");
            return false;
        }
        ctx->meshStatus.clear();
    }
    ob.m_loraRegion = id;
    return true;
}

void CommitOobeStep(DesktopShell& shell, OobeConfig& ob, OobeStep step,
                    std::uint64_t nowMs) noexcept
{
    switch (step)
    {
    case OobeStep::Language:
        ob.m_russianLocale = (ob.m_cursor == 1U);
        shell.SetLocale(ob.m_russianLocale ? DesktopShell::Locale::Russian
                                           : DesktopShell::Locale::English);
        break;
    case OobeStep::Wifi:
        ob.m_wifiSsid = ob.m_ssidDraft;
        ob.m_wifiPassword = ob.m_keyDraft;
        break;
    case OobeStep::Bridge:
        if (ob.m_cursor == 1U)
        {
            ob.m_bridgeHost.clear();
            ob.m_bridgeToken.clear();
        }
        else if (ob.m_bridgeHost.empty())
        {
            (void)ob.m_bridgeHost.assign(kDefaultBridgeHost);
        }
        (void)ob.m_bridgeSpkiPin.assign(kDefaultBridgeSpkiPin);
        if (auto* ctx = shell.LiveContext(); ctx != nullptr)
        {
            (void)ctx->bridgeStatus.endpoint.assign(ob.m_bridgeHost.view());
            if (ctx->configureBridge != nullptr)
            {
                (void)ctx->configureBridge(ctx->hostCtx, ob.m_bridgeHost.view(),
                                           ob.m_bridgeToken.view());
            }
        }
        break;
    case OobeStep::Pin:
        if (ob.m_pin.size() >= 4U)
        {
            const auto panic = shell.Security().m_lock.m_panicPin;
            shell.ConfigurePins(ob.m_pin.view(), panic.view());
        }
        break;
    case OobeStep::LoraRegion:
        if (!ApplySetupRegion(shell, ob))
        {
            return;
        }
        break;
    case OobeStep::Timezone:
        ob.m_timezone = static_cast<TimezoneId>(ob.m_cursor % kTzChoices.size());
        ob.m_completed = true;
        shell.NotifySettingsChanged();
        if (shell.LiveContext() && !shell.LiveContext()->settingsSaved)
        {
            ob.m_completed = false;
            return;
        }
        shell.ReturnHome();
        shell.SyncStatusBar(nowMs);
        return;
    }
    if (step != OobeStep::Pin)
    {
        shell.NotifySettingsChanged();
    }
    if (shell.LiveContext() && !shell.LiveContext()->settingsSaved)
    {
        return;
    }
    ++ob.m_step;
    ob.m_cursor = 0U;
    if (step == OobeStep::Language)
    {
        setup::ResetDraft(ob);
    }
    if (step == OobeStep::Pin)
    {
        const auto it = std::find(kRegionIds.begin(), kRegionIds.end(), ob.m_loraRegion);
        ob.m_cursor =
            it == kRegionIds.end() ? 0U : static_cast<std::uint8_t>(it - kRegionIds.begin());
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
        const NodeId r = b.AddNode(paper, UiNodeKind::ListRow, 26, UiSizeMode::Fixed);
        tr.Node(r).font = E72FontFace::Title16;
        tr.Node(r).flags |= static_cast<std::uint8_t>(
            kFlagDarkBg | ((first + i) == cursor ? kFlagSelected : kFlagNone));
        b.SetTexts(r, list[first + i]);
    }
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
    if (s.unlockPin.size() >= 4U && s.unlockPin.size() <= 8U)
    {
        (void)lk.m_unlockPin.assign(s.unlockPin.view()), (void)ob.m_pin.assign(s.unlockPin.view());
    }
    if (s.panicPin.size() >= 4U && s.panicPin.size() <= 8U &&
        s.panicPin.view() != lk.m_unlockPin.view())
    {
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

void DesktopShell::StartOobe(std::uint64_t nowMs) noexcept
{
    auto& ob = m_security.m_oobe;
    ob.m_completed = false;
    ob.m_step = 0U;
    ob.m_cursor = IsRussian() ? 1U : 0U;
    ob.m_editingText = false;
    m_modalKind = MenuModalKind::None;
    m_viewMode = ShellViewMode::OobeWizard;
    m_lastNowMs = nowMs;
    m_dirty = true;
    SyncStatusBar(nowMs);
}

void DesktopShell::HandleOobeInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto& ob = m_security.m_oobe;
    const auto step = static_cast<OobeStep>(ob.m_step % kOobeStepCount);

    if (ev.key == ShellKey::Back)
    {
        if (ob.m_step > 0U)
        {
            --ob.m_step;
            ob.m_cursor = 0U;
            if (step == OobeStep::Bridge || step == OobeStep::Wifi)
            {
                setup::ResetDraft(ob);
                if (step == OobeStep::Wifi)
                {
                    ob.m_cursor = ob.m_russianLocale ? 1U : 0U;
                }
            }
        }
        return;
    }
    if (step == OobeStep::Wifi)
    {
        if (setup::HandleWifi(*this, ob, ev))
        {
            CommitOobeStep(*this, ob, step, nowMs);
        }
        return;
    }
    if ((step == OobeStep::Bridge && setup::AppendOrBackspace(ob.m_bridgeToken, ev, false)) ||
        (step == OobeStep::Pin && setup::AppendOrBackspace(ob.m_pin, ev, true)))
    {
        return;
    }

    const std::size_t count = OptionCountForStep(step);
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        const std::size_t delta = (ev.key == ShellKey::Up) ? (count - 1U) : 1U;
        ob.m_cursor = static_cast<std::uint8_t>((ob.m_cursor + delta) % count);
        if (step == OobeStep::Language)
        {
            ob.m_russianLocale = (ob.m_cursor == 1U);
            SetLocale(ob.m_russianLocale ? Locale::Russian : Locale::English);
        }
        return;
    }
    if (ev.key == ShellKey::Enter || ev.key == ShellKey::Right || ev.key == ShellKey::Tab)
    {
        CommitOobeStep(*this, ob, step, nowMs);
    }
}

void DesktopShell::BuildOobeNodes(UiBuilder& b, NodeId body) const noexcept
{
    const auto& ob = m_security.m_oobe;
    auto& tr = b.Tree();
    const auto step = static_cast<OobeStep>(ob.m_step % kOobeStepCount);

    std::array<char, 32U> stepBuf{};
    foundation::BufferWriter sw{stepBuf};
    sw.write(Tr("Setup ", "Настройка "))
        .write_u64(static_cast<std::uint64_t>(ob.m_step + 1U))
        .write("/")
        .write_u64(kOobeStepCount);

    const NodeId prog = b.AddNode(body, UiNodeKind::ProgressBar, 34, UiSizeMode::Fixed);
    tr.Node(prog).flags |= kFlagExpanded;
    tr.Node(prog).i0 = static_cast<std::int32_t>(ob.m_step + 1U);
    tr.Node(prog).i1 = kOobeStepCount;
    b.SetTexts(prog, sw.view(), setup::Caption(*this, step));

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
    else if (step == OobeStep::Bridge)
    {
        views::AddFormRow(b, paper, Tr("Host:", "Сервер:"), ob.m_bridgeHost.view(),
                          kDefaultBridgeHost, ob.m_cursor == 0U, 54, true, 26);
        views::AddSymbianInput(b, paper, ob.m_bridgeToken.view(),
                               Tr("Pairing token...", "Код сопряжения..."), ob.m_cursor == 0U);
        const NodeId skip = b.AddNode(paper, UiNodeKind::ListRow, 28, UiSizeMode::Fixed);
        tr.Node(skip).flags |= static_cast<std::uint8_t>(
            kFlagDarkBg | (ob.m_cursor == 1U ? kFlagSelected : kFlagNone));
        b.SetTexts(skip, Tr("Skip Bridge Pairing", "Пропустить"));
    }
    else if (step == OobeStep::Pin)
    {
        views::AddFormRow(b, paper, "PIN:", ob.m_pin.view(), "1234", true, 54, true, 28),
            views::AddInfoRow(b, paper, Tr("Panic PIN", "Тревож. PIN"),
                              m_security.m_lock.m_panicPin.view(), false, true);
    }
    else
    {
        BuildOobeListStep(b, paper,
                          (step == OobeStep::LoraRegion)
                              ? std::span<const std::string_view>{kLoraChoices}
                              : std::span<const std::string_view>{kTzChoices},
                          ob.m_cursor);
    }
}

} // namespace gbx::apps::desktop_shell
