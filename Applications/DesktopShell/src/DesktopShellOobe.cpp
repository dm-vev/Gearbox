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

#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell
{
namespace
{

using namespace api::graphics::e72;
using namespace api::user_interface::tree;

constexpr std::uint8_t kOobeStepCount = 6U;
constexpr std::array<std::string_view, 3U> kWifiChoices{
    "FieldNet-2.4G",
    "HomeMesh-WPA3",
    "Skip (Offline)",
};
constexpr std::array<std::string_view, 4U> kLoraChoices{
    "EU868 (868 MHz)",
    "US915 (915 MHz)",
    "AS923 (923 MHz)",
    "RU864 (864 MHz)",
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
    switch (step)
    {
    case OobeStep::Language:
        return 2U;
    case OobeStep::Wifi:
        return kWifiChoices.size();
    case OobeStep::Bridge:
    case OobeStep::Pin:
        return 2U;
    case OobeStep::LoraRegion:
        return kLoraChoices.size();
    case OobeStep::Timezone:
        return kTzChoices.size();
    }
    return 1U;
}

template <std::size_t Cap>
bool AppendOrBackspace(foundation::StaticString<Cap>& field, const ShellInputEvent& ev,
                       bool digitsOnly) noexcept
{
    if (ev.key == ShellKey::Backspace && !field.empty())
    {
        return (void)field.assign(field.view().substr(0U, field.size() - 1U)), true;
    }
    if (ev.key == ShellKey::Backspace)
    {
        return true;
    }
    if (ev.key != ShellKey::Char)
    {
        return false;
    }
    const bool ok =
        digitsOnly ? (ev.ascii >= '0' && ev.ascii <= '9') : (ev.ascii >= 32 && ev.ascii <= 126);
    if (ok && field.size() < Cap)
    {
        (void)field.append_char(ev.ascii);
    }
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
        shell.NotifySettingsChanged();
        break;
    case OobeStep::Wifi:
        (void)ob.m_wifiSsid.assign(kWifiChoices[ob.m_cursor % kWifiChoices.size()]);
        shell.NotifySettingsChanged();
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
        shell.NotifySettingsChanged();
        break;
    case OobeStep::Pin:
        if (ob.m_pin.size() >= 4U)
        {
            shell.ConfigurePins(ob.m_pin.view(), shell.Security().m_lock.m_panicPin.view());
        }
        break;
    case OobeStep::LoraRegion:
        ob.m_loraRegion = static_cast<LoraRegionId>(ob.m_cursor % kLoraChoices.size());
        shell.NotifySettingsChanged();
        break;
    case OobeStep::Timezone:
        ob.m_timezone = static_cast<TimezoneId>(ob.m_cursor % kTzChoices.size());
        ob.m_completed = true;
        shell.NotifySettingsChanged();
        shell.ReturnHome();
        shell.SyncStatusBar(nowMs);
        return;
    }
    ++ob.m_step;
    ob.m_cursor = 0U;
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
    ob.m_loraRegion = static_cast<LoraRegionId>((s.loraRegion < 4U) ? s.loraRegion : 0U);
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

LiveSettingsSnapshot DesktopShell::BuildSettingsSnapshot() const noexcept
{
    LiveSettingsSnapshot snap{};
    const auto& ob = m_security.m_oobe;
    (void)snap.theme.assign((m_e72Theme == E72ThemeId::SilverWhite)
                                ? "silver"
                                : ((m_e72Theme == E72ThemeId::TopazBrown) ? "topaz" : "obsidian"));
    (void)snap.language.assign(IsRussian() ? "ru" : "en");
    (void)snap.unlockPin.assign(m_security.m_lock.m_unlockPin.view());
    (void)snap.panicPin.assign(m_security.m_lock.m_panicPin.view());
    (void)snap.bridgeHost.assign(ob.m_bridgeHost.view());
    (void)snap.bridgeToken.assign(ob.m_bridgeToken.view());
    (void)snap.wifiSsid.assign(ob.m_wifiSsid.view());
    (void)snap.wifiPassword.assign(ob.m_wifiPassword.view());
    snap.loraRegion = static_cast<std::uint8_t>(ob.m_loraRegion);
    snap.tzOffsetMinutes = kTzOffsets[static_cast<std::size_t>(ob.m_timezone) % kTzOffsets.size()];
    snap.oobeCompleted = ob.m_completed;
    return snap;
}

void DesktopShell::NotifySettingsChanged() noexcept
{
    if (m_liveCtx != nullptr && m_liveCtx->persistSettings != nullptr)
        m_liveCtx->persistSettings(m_liveCtx->hostCtx, BuildSettingsSnapshot());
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
        }
        return;
    }
    if ((step == OobeStep::Wifi && AppendOrBackspace(ob.m_wifiPassword, ev, false)) ||
        (step == OobeStep::Bridge && AppendOrBackspace(ob.m_bridgeToken, ev, false)) ||
        (step == OobeStep::Pin && AppendOrBackspace(ob.m_pin, ev, true)))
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
    b.SetTexts(prog, sw.view(), Tr("First-Boot Wizard", "Первый запуск"));

    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    tr.Node(paper).padX = 4;
    tr.Node(paper).padY = 4;

    if (step == OobeStep::Language)
        BuildOobeListStep(b, paper,
                          std::array<std::string_view, 2U>{"English (EN)", "Русский (RU)"},
                          ob.m_cursor);
    else if (step == OobeStep::Wifi)
        BuildOobeListStep(b, paper, kWifiChoices, ob.m_cursor),
            views::AddSymbianInput(b, paper, ob.m_wifiPassword.view(),
                                   Tr("Wi-Fi password...", "Пароль Wi-Fi..."), true);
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
        views::AddFormRow(b, paper, "PIN:", ob.m_pin.view(), "1234", true, 54, true, 28),
            views::AddInfoRow(b, paper, Tr("Panic PIN", "Тревож. PIN"),
                              m_security.m_lock.m_panicPin.view(), false, true);
    else
        BuildOobeListStep(b, paper,
                          (step == OobeStep::LoraRegion)
                              ? std::span<const std::string_view>{kLoraChoices}
                              : std::span<const std::string_view>{kTzChoices},
                          ob.m_cursor);
}

} // namespace gbx::apps::desktop_shell
