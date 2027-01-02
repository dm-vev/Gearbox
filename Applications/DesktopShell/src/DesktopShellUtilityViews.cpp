// Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
#include "DesktopShellAppSeeds.hpp"
#include "DesktopShellPower.hpp"
#include "DesktopShellSeeds.hpp"
#include "DesktopShellSettings.hpp"
#include "gbx/Api/Power/WakeReasonReport.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/FileManager/FileBrowserLiveVfs.hpp"
#include "gbx/Applications/SecurityVault/TotpVaultPersistence.hpp"
#include "gbx/Applications/Shell/ShellLiveBindings.hpp"
#include "gbx/Foundation/Format.hpp"
#include <algorithm>
#include <array>
namespace gbx::apps::desktop_shell::views
{
namespace
{
using namespace api::user_interface::tree;
using profiles::ProfileId;
constexpr std::array<std::string_view, 3U> kE72ThemeNames{"Zodium Graphite", "Topaz Brown",
                                                          "Silver White"};

void AddIconListRow(UiBuilder& b, NodeId parent, std::int16_t h, E72IconId icon,
                    std::string_view label, bool selected, bool checked = false) noexcept
{
    if (const NodeId row = b.AddNode(parent, UiNodeKind::ListRow, h, UiSizeMode::Fixed);
        row != kInvalidNode)
    {
        auto& rn = b.Tree().Node(row);
        rn.icon = icon, rn.iconSize = E72IconSize::S24, rn.font = E72FontFace::Row17,
        rn.i0 = rn.i1 = 1,
        rn.flags |= (selected ? static_cast<std::uint8_t>(kFlagSelected) : 0U) |
                    (checked ? static_cast<std::uint8_t>(kFlagExpanded) : 0U);
        b.SetTexts(row, label);
    }
}

void BuildProfilesListTab(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    auto& sc = SharedScratch();
    const ProfileId active = shell.Profiles().ActiveProfile();
    const bool timed = shell.Profiles().IsTimedOverrideActive();
    const std::uint64_t remSec = shell.Profiles().RemainingOverrideMs(shell.LastNowMs()) / 1000ULL;
    const std::size_t cur = std::min(shell.ActiveCursor(), kProfileRows.size() - 1U);
    for (std::size_t i = 0U; i < kProfileRows.size(); ++i)
    {
        const auto& spec = kProfileRows[i];
        std::string_view label = shell.IsRussian() ? spec.ru : spec.en;
        if (spec.id == ProfileId::Silent && timed)
        {
            std::array<char, 32U> tb{};
            (void)sc.labels[i].assign(foundation::BufferWriter{tb}
                                          .write(shell.Tr("Silent (", "Без звука ("))
                                          .write_u64(remSec / 60ULL)
                                          .write((remSec % 60ULL) < 10ULL ? ":0" : ":")
                                          .write_u64(remSec % 60ULL)
                                          .write(")")
                                          .view());
            label = sc.labels[i].view();
        }
        AddIconListRow(b, body, 34, E72IconId::Profiles, label, i == cur, spec.id == active);
    }
}

void BuildControlPanelTab(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto& active = kProfileRows[RowIndexForProfile(shell.Profiles().ActiveProfile())];
    const SettingsRows<4> rows{{
        {shell.Tr("Active profile", "Профиль"), shell.Tr(active.en, active.ru)},
        {shell.Tr("Theme", "Тема"),
         kE72ThemeNames[static_cast<std::size_t>(shell.E72Theme()) % 3U]},
        {shell.Tr("Effects", "Эффекты"),
         shell.ThemeEffectsEnabled() ? shell.Tr("On", "Вкл.") : shell.Tr("Off", "Выкл.")},
        {shell.Tr("Language", "Язык"), shell.Tr("English", "Русский")},
    }};
    DrawSettingsRows(b, body, rows, shell.ActiveCursor());
}
void AddReading(const DesktopShell& shell, UiBuilder& b, NodeId body, std::string_view label,
                std::string_view value) noexcept
{
    // The System tab has 170 pixels for ten readings once a wake reason is available.
    const bool showWake = shell.ActiveSubTab() % 5U == 2U && shell.PowerTelemetry().wakeReason;
    const auto id = b.AddNode(body, UiNodeKind::InfoRow, showWake ? 17 : 18, UiSizeMode::Fixed);
    b.SetTexts(id, label, value.empty() ? shell.Tr("Unavailable", "Нет данных") : value);
}
void BuildTelemetryTab(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* ctx = shell.LiveContext();
    const auto data = ctx ? ctx->telemetry : LiveTelemetry{};
    std::array<char, 48> buf{};
    if (ctx && !data.dram.totalBytes && ctx->sysStats.sramTotalKb)
        BuildLiveSramBar(ctx, b, body);
    else
        AddReading(shell, b, body, shell.Tr("Static SRAM", "Статич. SRAM"),
                   app_seeds::FormatUsage(data.dram, buf, {}));
    AddReading(shell, b, body, shell.Tr("Core 0 stack free", "Стек ядра 0, своб."),
               data.stackFreeBytes != UINT32_MAX
                   ? foundation::BufferWriter{buf}.write_u64(data.stackFreeBytes).write(" B").view()
                   : "");
    AddReading(shell, b, body, shell.Tr("App PSRAM", "PSRAM прилож."),
               app_seeds::FormatUsage(data.psram, buf, {}));
    AddReading(shell, b, body, "/flash", app_seeds::FormatUsage(data.flash, buf, {}));
    AddReading(shell, b, body, "/sd", app_seeds::FormatUsage(data.sd, buf, {}));
    if (!ctx)
    {
        return;
    }
    const auto& bs = ctx->bridgeStatus;
    foundation::BufferWriter link{buf};
    link.write(bs.wifiConnected ? "Wi-Fi OK" : shell.Tr("Wi-Fi Off", "Wi-Fi выкл."));
    AddReading(shell, b, body, shell.Tr("Connectivity", "Соединение"),
               link.write(bs.bridgeConnected ? shell.Tr(" · Bridge OK", " · Мост ОК")
                                             : shell.Tr(" · Offline", " · Нет сети"))
                   .view());
    const auto& t = shell.PowerTelemetry();
    static constexpr std::array<std::string_view, 6U> kTiers{"Act", "Idle", "Dim",
                                                             "Slp", "Deep", "Standby"};
    foundation::BufferWriter cpu{buf};
    cpu.write_u64(t.cpuFreqMhz)
        .write(" MHz · ")
        .write(kTiers[std::min<std::size_t>(t.powerTier, kTiers.size() - 1U)]);
    AddReading(shell, b, body, "CPU", cpu.view());
    AddReading(shell, b, body, shell.Tr("Battery", "Батарея"), BatteryText(shell, buf));
    foundation::BufferWriter power{buf};
    power.write_u64(t.estimatedDrawMa).write(" mA · BL ").write_u64(t.backlightPercent);
    power.write("% · GPS ").write(t.gpsSleeping ? "Off" : "On");
    AddReading(shell, b, body, shell.Tr("Power", "Питание"), power.view());
    if (t.wakeReason)
        AddReading(shell, b, body, shell.Tr("Last wake", "Пробуждение"),
                   api::power::wake_source_name(static_cast<api::power::WakeSource>(t.wakeReason)));
}
void BuildBootControlTab(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* ctx = shell.LiveContext();
    auto boot = ctx ? ctx->telemetry.boot : LiveBootStatus{};
    if (ctx && !boot.slot && ctx->sysStats.bootVerified)
    {
        boot.slot = ctx->sysStats.activeSlot == 0 ? 'A' : 'B';
        boot.confirmed = true;
        boot.rollbacks = ctx->sysStats.rollbackIndex;
    }
    std::array<char, 24> buf{};
    AddReading(shell, b, body, shell.Tr("Active slot", "Активный слот"),
               boot.slot ? foundation::BufferWriter{buf}
                               .write(shell.Tr("Slot ", "Слот "))
                               .write_char(boot.slot)
                               .view()
                         : "");
    AddReading(shell, b, body, shell.Tr("Boot status", "Загрузка"),
               !boot.slot       ? ""
               : boot.confirmed ? shell.Tr("Verified", "Проверено")
               : boot.pending ? shell.Tr("Pending verification", "Ожидает проверки")
                              : shell.Tr("Unconfirmed", "Не подтверждено"));
    AddReading(shell, b, body, shell.Tr("Slot rollbacks", "Откаты слота"),
               boot.slot ? foundation::BufferWriter{buf}.write_u64(boot.rollbacks).view() : "");
    AddReading(shell, b, body, shell.Tr("Bootloader", "Загрузчик"), boot.lockState);
    AddReading(shell, b, body, shell.Tr("Bridge", "Мост"),
               ctx ? ctx->bridgeStatus.endpoint.view() : "");
    foundation::BufferWriter version{buf};
    if (ctx && ctx->telemetry.abiMajor)
    {
        version.write("ABI ").write_u64(ctx->telemetry.abiMajor);
        version.write(".").write_u64(ctx->telemetry.abiMinor);
    }
#if defined(__XTENSA__)
    AddReading(shell, b, body, "ESP32-S3 T-Deck", version.view());
#else
    AddReading(shell, b, body, shell.Tr("Host Simulator", "Симулятор"), version.view());
#endif
    const std::size_t cur = shell.ActiveCursor() % 2U;
    AddIconListRow(b, body, 31, E72IconId::ControlPanel,
                   shell.Tr("Reboot to Recovery", "Перейти в Recovery"), cur == 0U);
    AddIconListRow(b, body, 31, E72IconId::Terminal,
                   shell.Tr("Enter Fastboot", "Перейти в Fastboot"), cur == 1U);
}

void HandleControlPanelEnter(DesktopShell& shell) noexcept
{
    const std::size_t cur = shell.ActiveCursor() % 4U;
    (cur == 0U) ? shell.MutableProfiles().SetProfile(
                      kProfileRows[(RowIndexForProfile(shell.Profiles().ActiveProfile()) + 1U) %
                                   kProfileRows.size()]
                          .id)
    : (cur == 1U) ? shell.CycleE72Theme()
    : (cur == 2U) ? shell.SetThemeEffectsEnabled(!shell.ThemeEffectsEnabled())
                  : shell.ToggleLocale();
    shell.NotifySettingsChanged();
}
} // namespace

void HandleProfilesInput(DesktopShell& shell, const ShellInputEvent& ev,
                         std::uint64_t nowMs) noexcept
{
    if (ev.key == ShellKey::Menu)
        return HandleProfilesInput(
            shell, {shell.ActiveSubTab() == 2 ? ShellKey::Tab : ShellKey::Enter, 0, true}, nowMs);
    if (ev.key == ShellKey::Back || (ev.key == ShellKey::Backspace && shell.ActiveSubTab() != 4U))
    {
        return shell.ReturnHome();
    }
    if (ev.key == ShellKey::Tab || ev.key == ShellKey::Right || ev.key == ShellKey::Left)
    {
        const auto next = static_cast<std::uint8_t>(
            (shell.ActiveSubTab() + (ev.key == ShellKey::Left ? 4U : 1U)) % 5U);
        return shell.SetActiveSubTab(next),
               shell.SetActiveCursor(
                   (next == 0U) ? RowIndexForProfile(shell.Profiles().ActiveProfile()) : 0U);
    }
    const std::uint8_t tab = static_cast<std::uint8_t>(shell.ActiveSubTab() % 5U);
    if (tab == 4U)
        return HandleWifiSettingsInput(shell, ev, nowMs);
    if (tab == 1U && shell.LiveContext())
        return HandleSettingsTabInput(shell, ev, nowMs);
    if (tab == 0U)
    {
        (ev.key == ShellKey::Enter)
            ? (shell.MutableProfiles().SetProfile(
                   kProfileRows[shell.ActiveCursor() % kProfileRows.size()].id),
               shell.NotifySettingsChanged())
        : (ev.key == ShellKey::Char && ev.ascii == 't')
            ? static_cast<void>(
                  shell.MutableProfiles().ActivateTimedSilent(nowMs, 30ULL * 60ULL * 1000ULL))
            : StepCursor(shell, ev.key, kProfileRows.size());
    }
    else if (tab == 1U || tab == 3U)
    {
        if (tab == 1U)
        {
            return (ev.key == ShellKey::Enter) ? HandleControlPanelEnter(shell)
                                               : StepCursor(shell, ev.key, 4U);
        }
        const bool keyAct = (ev.key == ShellKey::Char && (ev.ascii == 'f' || ev.ascii == 'r'));
        (ev.key == ShellKey::Enter || keyAct)
            ? shell.RequestSystemAction(((ev.ascii == 'f') || (ev.key == ShellKey::Enter &&
                                                               (shell.ActiveCursor() % 2U) == 1U))
                                            ? SystemAction::RebootFastboot
                                            : SystemAction::RebootRecovery)
            : StepCursor(shell, ev.key, 2U);
    }
}

void BuildProfilesNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const std::uint8_t tab = static_cast<std::uint8_t>(shell.ActiveSubTab() % 5U);
    AddTabStrip(b, body,
                {shell.Tr("Profiles", "Профили"), shell.Tr("Control", "Настройки"),
                 shell.Tr("System", "Система"), shell.Tr("Boot", "Загрузка"), "Wi-Fi"},
                tab);
    if (tab == 4U)
        return BuildWifiSettingsNodes(shell, b, body);
    if (tab == 1U && shell.LiveContext())
        return BuildSettingsTabNodes(shell, b, body);
    (tab == 1U)   ? BuildControlPanelTab(shell, b, body)
    : (tab == 2U) ? BuildTelemetryTab(shell, b, body)
    : (tab == 3U) ? BuildBootControlTab(shell, b, body)
                  : BuildProfilesListTab(shell, b, body);
}

void InitUtilityView(DesktopShell& sh, ActiveAppId id, std::uint64_t ms) noexcept
{
    (id == ActiveAppId::PocketPim)                                ? InitPimView(sh, ms)
    : (id == ActiveAppId::BookReader)                             ? InitBooksView(sh, ms)
    : (id == ActiveAppId::SecurityVault)                          ? InitVaultView(sh, ms)
    : (id == ActiveAppId::OfflineMaps)                            ? InitMapsView(sh, ms)
    : (id == ActiveAppId::MediaPlayer)                            ? InitMediaView(sh, ms)
    : (id == ActiveAppId::Calculator || id == ActiveAppId::Clock) ? InitCalcClockView(sh, id, ms)
                                                                  : void();
}
void HandleUtilityInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t ms) noexcept
{
    const ActiveAppId id = sh.CurrentApp();
    (id == ActiveAppId::PocketPim)                                ? HandlePimInput(sh, ev, ms)
    : (id == ActiveAppId::BookReader)                             ? HandleBooksInput(sh, ev, ms)
    : (id == ActiveAppId::SecurityVault)                          ? HandleVaultInput(sh, ev, ms)
    : (id == ActiveAppId::OfflineMaps)                            ? HandleMapsInput(sh, ev, ms)
    : (id == ActiveAppId::MediaPlayer)                            ? HandleMediaInput(sh, ev, ms)
    : (id == ActiveAppId::Calculator || id == ActiveAppId::Clock) ? HandleCalcClockInput(sh, ev, ms)
                                                                  : StepCursor(sh, ev.key, 4U);
}
void TickUtilityView(DesktopShell& sh, std::uint64_t ms) noexcept
{
    const ActiveAppId id = sh.CurrentApp();
    (id == ActiveAppId::MediaPlayer)                              ? TickMediaView(sh, ms)
    : (id == ActiveAppId::SecurityVault)                          ? TickVaultView(sh, ms)
    : (id == ActiveAppId::Calculator || id == ActiveAppId::Clock) ? TickCalcClockView(sh, ms)
                                                                  : void();
}
void BuildUtilityViewNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const ActiveAppId id = sh.CurrentApp();
    (id == ActiveAppId::PocketPim)                                ? BuildPimNodes(sh, b, body)
    : (id == ActiveAppId::BookReader)                             ? BuildBooksNodes(sh, b, body)
    : (id == ActiveAppId::SecurityVault)                          ? BuildVaultNodes(sh, b, body)
    : (id == ActiveAppId::OfflineMaps)                            ? BuildMapsNodes(sh, b, body)
    : (id == ActiveAppId::MediaPlayer)                            ? BuildMediaNodes(sh, b, body)
    : (id == ActiveAppId::Calculator || id == ActiveAppId::Clock) ? BuildCalcClockNodes(sh, b, body)
                                                                  : void();
}
void LoadFilePreviewLines(DesktopShell& shell, std::span<foundation::StaticString<46U>> dst,
                          std::size_t& outCount) noexcept
{
    outCount = 0U;
    const auto* ctx = shell.LiveContext();
    auto* vfs = ctx ? ctx->files : nullptr;
    const auto* ent = vfs ? vfs->SelectedEntry() : nullptr;
    if (!vfs || !ent || ent->kind == file_manager::FileKind::Directory)
    {
        return static_cast<void>(dst[outCount++].assign(
            !vfs ? "Open a live VFS file to preview"
                 : (ent ? "Directory — press Enter to open" : "No file selected")));
    }
    if (ctx->vaultHooks && ctx->vaultHooks->readFile)
    {
        std::array<std::uint8_t, 256U> raw{};
        const auto n =
            ctx->vaultHooks->readFile(ctx->vaultHooks->userContext, ent->path.view(), raw);
        if (n && *n > 0U)
        {
            return seeds::FillPreviewLines(dst, outCount,
                                           {reinterpret_cast<const char*>(raw.data()), *n});
        }
    }
    if (ctx->shell)
    {
        std::array<char, 80U> cmd{};
        std::array<char, 256U> out{};
        const auto n = ctx->shell->ExecuteLive(
            foundation::BufferWriter{cmd}.write("cat ").write(ent->path.view()).view(), out);
        if (n && *n > 0U)
        {
            return seeds::FillPreviewLines(dst, outCount, {out.data(), *n});
        }
    }
    std::array<char, 192U> info{};
    const auto n = vfs->FormatSelectedInfo(info);
    n ? seeds::FillPreviewLines(dst, outCount, {info.data(), *n})
      : static_cast<void>(dst[outCount++].assign("Empty or unreadable file"));
}

} // namespace gbx::apps::desktop_shell::views
