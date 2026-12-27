/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellRender.cpp
 *
 * Declarative UiTree scene construction, automatic Select/Cancel SoftKeyBar
 * switching whenever any popup or modal is open, and RGB565 frame rendering.
 */

#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

#include <array>

#include "gbx/Api/Graphics/Rgb565Canvas.hpp"
#include "gbx/Api/UserInterface/UiLayoutEngine.hpp"
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell
{
namespace
{

using api::graphics::Rgb565Canvas;
using namespace api::user_interface::tree;

UiTree g_uiTree{};

struct SoftKeySpec
{
    std::string_view left{};
    std::string_view center{};
    std::string_view right{};
    bool dark{false};
    bool shift{false};
};

void FormatClock(std::uint8_t hour, std::uint8_t minute, bool ru24h,
                 std::span<char, 16U> out) noexcept
{
    foundation::BufferWriter w{out};
    const std::uint8_t h =
        ru24h ? hour : ((hour % 12U == 0U) ? 12U : static_cast<std::uint8_t>(hour % 12U));
    if (ru24h && h < 10U)
    {
        w.write("0");
    }
    w.write_u64(h).write(minute < 10U ? ":0" : ":").write_u64(minute);
    if (!ru24h)
    {
        w.write(hour >= 12U ? " pm" : " am");
    }
}

std::string_view FormatHomeDate(const LiveWallClockSnapshot& clk, bool ru,
                                std::span<char, 28U> out) noexcept
{
    constexpr std::array<std::string_view, 7U> kWdEn{"Sun", "Mon", "Tue", "Wed",
                                                     "Thu", "Fri", "Sat"};
    constexpr std::array<std::string_view, 7U> kWdRu{"Вс", "Пн", "Вт", "Ср", "Чт", "Пт", "Сб"};
    const std::size_t wd = clk.weekday % 7U;
    const std::uint8_t day = (clk.day >= 1U && clk.day <= 31U) ? clk.day : 1U;
    const std::uint8_t mon = (clk.month >= 1U && clk.month <= 12U) ? clk.month : 1U;
    const std::uint16_t yr = (clk.year >= 2000U) ? clk.year : 2026U;
    foundation::BufferWriter w{out};
    w.write(ru ? kWdRu[wd] : kWdEn[wd]).write(" ");
    if (day < 10U)
    {
        w.write("0");
    }
    w.write_u64(day).write(ru ? "." : "/");
    if (mon < 10U)
    {
        w.write("0");
    }
    return w.write_u64(mon).write(ru ? "." : "/").write_u64(yr).view();
}

std::int64_t DaysFromCivil(int y, unsigned m, unsigned d) noexcept
{
    y -= (m <= 2U) ? 1 : 0;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153U * (m + (m > 2U ? -3U : 9U)) + 2U) / 5U + d - 1U;
    return static_cast<std::int64_t>(era) * 146097 + yoe * 365U + yoe / 4U - yoe / 100U + doy -
           719468;
}

std::string_view FormatCivilDay(std::int64_t zRaw, unsigned wd, std::span<char, 28U> out) noexcept
{
    constexpr std::array<std::string_view, 7U> kWd{"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    constexpr std::array<std::string_view, 12U> kMo{"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const std::int64_t z = zRaw + 719468;
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460U + doe / 36524U - doe / 146096U) / 365U;
    const int y = static_cast<int>(yoe) + static_cast<int>(era) * 400;
    const unsigned doy = doe - (365U * yoe + yoe / 4U - yoe / 100U);
    const unsigned mp = (5U * doy + 2U) / 153U;
    const unsigned d = doy - (153U * mp + 2U) / 5U + 1U;
    const unsigned m = mp + (mp < 10U ? 3U : -9U);
    const int yr = y + (m <= 2U ? 1 : 0);
    return foundation::BufferWriter{out}
        .write(kWd[wd % 7U])
        .write(" ")
        .write_u64(d)
        .write(" ")
        .write(kMo[m - 1U])
        .write(" ")
        .write_u64(static_cast<std::uint64_t>(yr))
        .view();
}

SoftKeySpec ResolveSoftKeys(const DesktopShell& sh, std::string_view clk) noexcept
{
    if (sh.ActiveModal() != MenuModalKind::None)
    {
        return {sh.Tr("Select", "Выбрать"), clk, sh.Tr("Cancel", "Отмена"), true, false};
    }
    const auto vm = sh.ViewMode();
    if (vm == ShellViewMode::LockScreen)
    {
        return {sh.Tr("Unlock", "Открыть"), clk, sh.Tr("Clear", "Очист."), true, false};
    }
    if (vm == ShellViewMode::OobeWizard)
    {
        const auto step = static_cast<OobeStep>(sh.Security().m_oobe.m_step);
        return {step == OobeStep::Timezone ? sh.Tr("Finish", "Готово") : sh.Tr("Next", "Далее"),
                clk, step == OobeStep::Language ? sh.Tr("Skip", "Пропуск") : sh.Tr("Back", "Назад"),
                true, false};
    }
    if (vm == ShellViewMode::HomeGrid)
    {
        return {sh.Tr("Menu", "Меню"), clk, sh.Tr("Camera", "Камера"), false, true};
    }
    if (vm == ShellViewMode::TaskSwitcher)
    {
        return {sh.Tr("Select", "Выбрать"), "", sh.Tr("Cancel", "Отмена"), true, false};
    }
    if (vm == ShellViewMode::MainMenu || vm == ShellViewMode::UniversalSearch)
    {
        return {sh.Tr("Options", "Функции"), clk, sh.Tr("Exit", "Выйти"),
                vm == ShellViewMode::UniversalSearch, vm == ShellViewMode::MainMenu};
    }
    const ActiveAppId app = sh.CurrentApp();
    const bool dark = (app == ActiveAppId::MailClient || app == ActiveAppId::PocketPim ||
                       app == ActiveAppId::BookReader || app == ActiveAppId::RssReader);
    return {sh.Tr("Options", "Функции"), clk, sh.Tr("Back", "Назад"), dark, false};
}

// Guarantees every open PopupMenu (shell modal OR app-level Options popup) automatically switches
// the SoftKeyBar to dark Select / Cancel per Astra Symbian S60v3 UX spec.
void ApplyPopupSoftKeyOverride(UiTree& tree, bool russian) noexcept
{
    bool hasPopup = false;
    NodeId softBar = kInvalidNode;
    for (std::size_t i = 0U; i < tree.NodeCount(); ++i)
    {
        const auto kind = tree.Node(static_cast<NodeId>(i)).kind;
        if (kind == UiNodeKind::PopupMenu)
        {
            hasPopup = true;
        }
        else if (kind == UiNodeKind::SoftKeyBar)
        {
            softBar = static_cast<NodeId>(i);
        }
    }
    if (hasPopup && softBar != kInvalidNode)
    {
        auto& bar = tree.Node(softBar);
        bar.flags |= kFlagDarkBg;
        bar.text0 = tree.InternText(russian ? "Выбрать" : "Select");
        bar.text2 = tree.InternText(russian ? "Отмена" : "Cancel");
    }
}

void BuildSceneBody(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const auto vm = sh.ViewMode();
    if (vm == ShellViewMode::LockScreen)
    {
        sh.BuildLockScreenNodes(b, body);
    }
    else if (vm == ShellViewMode::OobeWizard)
    {
        sh.BuildOobeNodes(b, body);
    }
    else if (vm == ShellViewMode::HomeGrid)
    {
        sh.BuildHomeNodes(b, body);
    }
    else if (vm == ShellViewMode::MainMenu || vm == ShellViewMode::TaskSwitcher)
    {
        sh.BuildMainMenuNodes(b, body);
    }
    else if (vm == ShellViewMode::UniversalSearch)
    {
        sh.BuildSearchNodes(b, body);
    }
    else
    {
        views::IsCoreApp(sh.CurrentApp()) ? views::BuildCoreViewNodes(sh, b, body)
                                          : views::BuildPocketViewNodes(sh, b, body);
    }
}

} // namespace

namespace views
{

std::string_view FormatLongClockDate(const LiveWallClockSnapshot& c,
                                     std::span<char, 28U> out) noexcept
{
    const unsigned d = (c.day >= 1U && c.day <= 31U) ? c.day : 1U;
    const unsigned m = (c.month >= 1U && c.month <= 12U) ? c.month : 1U;
    const int y = (c.year >= 2000U) ? c.year : 2026;
    return FormatCivilDay(DaysFromCivil(y, m, d), c.weekday, out);
}

std::string_view FormatWeekDayDate(const LiveWallClockSnapshot& c, std::uint8_t monIdx,
                                   std::span<char, 28U> out) noexcept
{
    const unsigned d = (c.day >= 1U && c.day <= 31U) ? c.day : 1U;
    const unsigned m = (c.month >= 1U && c.month <= 12U) ? c.month : 1U;
    const int y = (c.year >= 2000U) ? c.year : 2026;
    const int delta = static_cast<int>(monIdx % 7U) - static_cast<int>((c.weekday + 6U) % 7U);
    return FormatCivilDay(DaysFromCivil(y, m, d) + delta, (monIdx + 1U) % 7U, out);
}

std::string_view FormatClockTzLabel(std::int16_t offMin, std::span<char, 28U> out) noexcept
{
    const std::string_view city =
        (offMin == 180)
            ? "Moscow"
            : ((offMin == 60)
                   ? "Berlin"
                   : ((offMin == -300) ? "New York" : ((offMin == 540) ? "Tokyo" : "UTC")));
    const std::int32_t absM = (offMin < 0) ? -offMin : offMin;
    foundation::BufferWriter w{out};
    w.write(city)
        .write(" \xC2\xB7 UTC")
        .write(offMin < 0 ? "-" : "+")
        .write_u64(static_cast<std::uint64_t>(absM / 60));
    return (absM % 60) ? w.write(":").write_u64(static_cast<std::uint64_t>(absM % 60)).view()
                       : w.view();
}

std::string_view FormatIsoDate(const LiveWallClockSnapshot& clk, std::span<char, 20U> out) noexcept
{
    return foundation::BufferWriter{out}
        .write_u64(clk.year >= 2000U ? clk.year : 2026U)
        .write(clk.month < 10U ? "-0" : "-")
        .write_u64(clk.month ? clk.month : 1U)
        .write(clk.day < 10U ? "-0" : "-")
        .write_u64(clk.day ? clk.day : 1U)
        .view();
}

std::array<std::uint8_t, 16U> DeriveVaultSalt(std::uint64_t epochSec, std::uint64_t nowMs) noexcept
{
    std::array<std::uint8_t, 16U> salt{};
    const std::uint64_t s0 = epochSec ^ 0x9E3779B97F4A7C15ULL;
    const std::uint64_t s1 = nowMs ^ 0xBF58476D1CE4E5B9ULL;
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        salt[i] = static_cast<std::uint8_t>((s0 >> (i * 8U)) & 0xFFU);
        salt[i + 8U] = static_cast<std::uint8_t>((s1 >> (i * 8U)) & 0xFFU);
    }
    return salt;
}

void FormatTotpDigits(std::uint32_t rawCode, std::span<char, 16U> out) noexcept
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

} // namespace views

const api::user_interface::tree::UiTree& DesktopShell::LastUiTree() noexcept
{
    return g_uiTree;
}

void DesktopShell::Render(std::span<std::uint16_t> framebuffer320x240) noexcept
{
    if (framebuffer320x240.size() < kFramebufferPixels)
    {
        return;
    }
    g_uiTree.Reset();
    UiBuilder b{g_uiTree, m_e72Theme};
    const NodeId screen = b.BeginScreen();
    std::array<char, 16U> clkBuf{};
    FormatClock(m_statusBar.m_hour, m_statusBar.m_minute, IsRussian(), clkBuf);
    const std::string_view clk{clkBuf.data()};
    const bool flight = (m_profiles.ActiveProfile() == profiles::ProfileId::Airplane);
    std::array<char, 28U> dateBuf{};
    const std::string_view rightDate = (m_viewMode == ShellViewMode::HomeGrid)
                                           ? FormatHomeDate(m_liveClock, IsRussian(), dateBuf)
                                           : "";
    const std::int32_t statusExtras =
        static_cast<std::int32_t>(m_statusBar.m_unreadCount & 0xFFU) |
        ((m_statusBar.m_wifiMode == api::user_interface::StatusWifiMode::Connected) ? 0x100 : 0) |
        (m_charging ? 0x200 : 0) | ((m_viewMode == ShellViewMode::LockScreen) ? 0x400 : 0);

    b.AddStatusHeader(screen, ActiveTitle(), rightDate, "LoRa", flight, flight ? 0U : 4U,
                      m_batteryPercent, statusExtras);
    const NodeId body = b.AddNode(screen, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    BuildSceneBody(*this, b, body);

    const SoftKeySpec sk = ResolveSoftKeys(*this, clk);
    b.AddSoftKeyBar(screen, sk.left, sk.center, sk.right, sk.dark, sk.shift);
    if (m_viewMode == ShellViewMode::TaskSwitcher)
    {
        BuildTaskSwitcherNodes(b, screen);
    }
    if (m_modalKind == MenuModalKind::PowerMenu)
    {
        BuildPowerMenuNodes(b, screen);
    }
    else if (m_modalKind != MenuModalKind::None)
    {
        BuildModalNodes(b, screen);
    }

    ApplyPopupSoftKeyOverride(g_uiTree, IsRussian());
    UiLayoutEngine::ComputeLayout(g_uiTree, {0, 0, kDisplayWidth, kDisplayHeight});
    Rgb565Canvas canvas{framebuffer320x240, kDisplayWidth, kDisplayHeight};
    UiRenderPipeline::Render(g_uiTree, canvas);
    m_dirty = false;
    m_lastRenderedMinute = m_lastNowMs / 60000ULL;
    m_lastRealtimeRenderMs = m_lastNowMs;
    ++m_frameCounter;
}

} // namespace gbx::apps::desktop_shell
