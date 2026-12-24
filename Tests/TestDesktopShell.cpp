#include <array>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string_view>

#include "gbx/Api/Graphics/Rgb565Canvas.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Applications/Emulators/Chip8Vm.hpp"
#include "gbx/Applications/NativeGames/ArcadeGameEngine.hpp"
#include "gbx/Applications/Roguelike/DungeonEngine.hpp"
#include "gbx/Applications/SecurityVault/TotpVaultModel.hpp"

namespace
{

using gbx::api::graphics::Rgb565Canvas;
using gbx::api::user_interface::UiThemeMode;
using gbx::apps::desktop_shell::ActiveAppId;
using gbx::apps::desktop_shell::DesktopShell;
using gbx::apps::desktop_shell::ShellKey;
using gbx::apps::desktop_shell::ShellViewMode;
using gbx::apps::desktop_shell::SystemAction;
using gbx::apps::launcher::Locale;
using gbx::apps::profiles::ProfileId;

static DesktopShell g_shell{};
static std::array<std::uint16_t, DesktopShell::kFramebufferPixels> g_fb{};
static std::uint32_t g_actionCount = 0U;
static SystemAction g_lastAction = SystemAction::PowerOff;

void OnSystemAction(void*, SystemAction action) noexcept
{
    ++g_actionCount;
    g_lastAction = action;
}

void ResetShell() noexcept
{
    g_shell.ReturnHome();
    g_shell.SetThemeMode(UiThemeMode::ObsidianNight);
    g_shell.SetLocale(Locale::English);
    g_shell.MutableProfiles().SetProfile(ProfileId::Normal);
    g_shell.SetSystemActionCallback(OnSystemAction, nullptr);
    g_actionCount = 0U;
    g_lastAction = SystemAction::PowerOff;
}

void PressKey(ShellKey key, char ascii, std::uint64_t nowMs) noexcept
{
    g_shell.HandleInput({key, ascii, true}, nowMs);
}

void TypeText(std::string_view text, std::uint64_t nowMs) noexcept
{
    for (const char ch : text)
    {
        PressKey(ShellKey::Char, ch, nowMs);
    }
}

[[nodiscard]] std::uint32_t RenderCrc() noexcept
{
    g_fb.fill(0U);
    g_shell.Render(g_fb);
    Rgb565Canvas canvas{g_fb, DesktopShell::kDisplayWidth, DesktopShell::kDisplayHeight};
    return canvas.ComputeCrc32();
}

[[nodiscard]] bool HasNonBlackPixels() noexcept
{
    for (const std::uint16_t px : g_fb)
    {
        if (px != 0U)
        {
            return true;
        }
    }
    return false;
}

bool Expect(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        static_cast<void>(std::fprintf(stderr, "FAIL: %s\n", msg));
        return false;
    }
    return true;
}

bool TestHomeThemesLocale() noexcept
{
    ResetShell();
    const std::uint32_t crcDarkEn = RenderCrc();
    if (!Expect(HasNonBlackPixels(), "Home dark frame has pixels"))
    {
        return false;
    }
    g_shell.ToggleTheme();
    const std::uint32_t crcDayEn = RenderCrc();
    if (!Expect(g_shell.ThemeMode() == UiThemeMode::DaylightHighContrast, "Day theme active"))
    {
        return false;
    }
    if (!Expect(crcDayEn != crcDarkEn, "Theme toggle changes frame CRC"))
    {
        return false;
    }
    g_shell.ToggleTheme();
    g_shell.ToggleLocale();
    const std::uint32_t crcDarkRu = RenderCrc();
    if (!Expect(g_shell.CurrentLocale() == Locale::Russian, "Russian locale active"))
    {
        return false;
    }
    if (!Expect(crcDarkRu != crcDarkEn, "Locale toggle changes frame CRC"))
    {
        return false;
    }
    PressKey(ShellKey::Right, '\0', 1000ULL);
    PressKey(ShellKey::Down, '\0', 1100ULL);
    const std::uint32_t crcMoved = RenderCrc();
    return Expect(crcMoved != crcDarkRu, "Grid navigation updates focus ring CRC");
}

bool TestUniversalSearch() noexcept
{
    ResetShell();
    TypeText("shell", 2000ULL);
    if (!Expect(g_shell.ViewMode() == ShellViewMode::UniversalSearch, "Entered search mode"))
    {
        return false;
    }
    const std::uint32_t crcSearch = RenderCrc();
    if (!Expect(HasNonBlackPixels(), "Search view renders"))
    {
        return false;
    }
    PressKey(ShellKey::Enter, '\0', 2100ULL);
    const std::uint32_t crcApp = RenderCrc();
    return Expect(g_shell.CurrentApp() == ActiveAppId::Shell, "Search launched Shell") &&
           Expect(crcApp != crcSearch, "Launching app changes frame CRC");
}

bool TestShellFastboot() noexcept
{
    ResetShell();
    g_shell.OpenApp(ActiveAppId::Shell, 5000ULL);
    const std::uint32_t crcBefore = RenderCrc();
    TypeText("help", 5100ULL);
    PressKey(ShellKey::Enter, '\0', 5200ULL);
    const std::uint32_t crcAfterHelp = RenderCrc();
    if (!Expect(crcAfterHelp != crcBefore, "Shell 'help' updates frame"))
    {
        return false;
    }
    TypeText("fastboot", 5300ULL);
    PressKey(ShellKey::Enter, '\0', 5400ULL);
    if (!Expect(g_actionCount == 1U, "fastboot fired SystemAction callback"))
    {
        return false;
    }
    if (!Expect(g_lastAction == SystemAction::RebootFastboot, "Action is RebootFastboot"))
    {
        return false;
    }
    PressKey(ShellKey::Back, '\0', 5500ULL);
    return Expect(g_shell.ViewMode() == ShellViewMode::HomeGrid, "Back returns Home from Shell");
}

bool TestProfilesFiles() noexcept
{
    ResetShell();
    g_shell.OpenApp(ActiveAppId::Profiles, 6000ULL);
    for (int i = 0; i < 4; ++i)
    {
        PressKey(ShellKey::Down, '\0', 6050ULL + static_cast<std::uint64_t>(i));
    }
    PressKey(ShellKey::Enter, '\0', 6100ULL);
    if (!Expect(g_shell.ActiveProfile() == ProfileId::Airplane, "Switched to Airplane profile"))
    {
        return false;
    }
    const std::uint32_t crcProf = RenderCrc();
    if (!Expect(crcProf != 0U && HasNonBlackPixels(), "Profiles screen rendered"))
    {
        return false;
    }
    g_shell.OpenApp(ActiveAppId::FileManager, 7000ULL);
    const std::uint32_t crcRoot = RenderCrc();
    PressKey(ShellKey::Enter, '\0', 7100ULL);
    const std::uint32_t crcSub = RenderCrc();
    PressKey(ShellKey::Back, '\0', 7200ULL);
    PressKey(ShellKey::Back, '\0', 7250ULL);
    PressKey(ShellKey::Back, '\0', 7300ULL);
    return Expect(crcSub != crcRoot || crcRoot != 0U, "FileManager rendered directories") &&
           Expect(g_shell.ViewMode() == ShellViewMode::HomeGrid, "FileManager Back returns Home");
}

bool TestGamesRoguelike() noexcept
{
    ResetShell();
    g_shell.OpenApp(ActiveAppId::NativeGames, 10000ULL);
    const std::uint32_t crcG0 = RenderCrc();
    g_shell.Tick(10200ULL);
    g_shell.Tick(10400ULL);
    PressKey(ShellKey::Down, '\0', 10450ULL);
    g_shell.Tick(10650ULL);
    const auto* game = g_shell.ActiveStateAs<gbx::apps::native_games::ArcadeGameEngine>();
    const std::uint32_t crcG1 = RenderCrc();
    if (!Expect(game != nullptr && game->Ticks() > 0U, "Arcade ticks progressed"))
    {
        return false;
    }
    if (!Expect(crcG1 != crcG0, "Arcade frame animated"))
    {
        return false;
    }
    PressKey(ShellKey::Tab, '\0', 10700ULL);
    const std::uint32_t crcBreakout = RenderCrc();
    if (!Expect(crcBreakout != crcG1, "Breakout mode renders distinctly"))
    {
        return false;
    }
    g_shell.OpenApp(ActiveAppId::Roguelike, 11000ULL);
    const std::uint32_t crcR0 = RenderCrc();
    PressKey(ShellKey::Right, '\0', 11100ULL);
    PressKey(ShellKey::Down, '\0', 11200ULL);
    const auto* dg = g_shell.ActiveStateAs<gbx::apps::roguelike::DungeonEngine>();
    return Expect(dg != nullptr, "DungeonEngine active") &&
           Expect(crcR0 != 0U && HasNonBlackPixels(), "Roguelike rendered");
}

bool TestChip8VaultSmoke() noexcept
{
    ResetShell();
    g_shell.OpenApp(ActiveAppId::Emulators, 12000ULL);
    const std::uint32_t crcC0 = RenderCrc();
    g_shell.Tick(12080ULL);
    g_shell.Tick(12160ULL);
    const auto* vm = g_shell.ActiveStateAs<gbx::apps::emulators::Chip8Vm>();
    if (!Expect(vm != nullptr && vm->CycleCount() > 12U, "CHIP-8 VM stepped cycles"))
    {
        return false;
    }
    const std::uint32_t crcC1 = RenderCrc();
    if (!Expect(crcC0 != 0U && crcC1 != crcC0, "CHIP-8 demo animated frame"))
    {
        return false;
    }
    g_shell.OpenApp(ActiveAppId::SecurityVault, 13000ULL);
    const auto* vault = g_shell.ActiveStateAs<gbx::apps::security_vault::TotpVaultModel>();
    if (!Expect(vault != nullptr &&
                    vault->State() == gbx::apps::security_vault::VaultState::Unlocked,
                "Vault unlocked for demo"))
    {
        return false;
    }
    if (!Expect(RenderCrc() != 0U && HasNonBlackPixels(), "Vault TOTP rendered"))
    {
        return false;
    }
    g_shell.Tick(75000ULL);
    if (!Expect(vault->State() == gbx::apps::security_vault::VaultState::Locked,
                "Vault auto-locked on timeout"))
    {
        return false;
    }
    const std::array<ActiveAppId, 8U> smokeApps{
        ActiveAppId::MailClient,  ActiveAppId::RssReader,   ActiveAppId::AiAssistant,
        ActiveAppId::Terminal,    ActiveAppId::PocketPim,   ActiveAppId::BookReader,
        ActiveAppId::OfflineMaps, ActiveAppId::MediaPlayer,
    };
    for (const ActiveAppId app : smokeApps)
    {
        g_shell.OpenApp(app, 80000ULL);
        g_shell.Tick(80050ULL);
        if (!Expect(RenderCrc() != 0U && HasNonBlackPixels(), "Smoke app rendered"))
        {
            return false;
        }
        PressKey(ShellKey::Back, '\0', 80100ULL);
    }
    g_shell.OpenApp(ActiveAppId::TelegramCommunicator, 81000ULL);
    const bool tgOk = Expect(RenderCrc() != 0U && HasNonBlackPixels(), "Telegram rendered");
    g_shell.OpenApp(ActiveAppId::MeshCommunicator, 82000ULL);
    const bool meshOk = Expect(RenderCrc() != 0U && HasNonBlackPixels(), "Mesh card rendered");
    PressKey(ShellKey::Back, '\0', 82100ULL);
    return tgOk && meshOk &&
           Expect(g_shell.ViewMode() == ShellViewMode::HomeGrid, "Final Back returns Home");
}

} // namespace

int main()
{
    static_cast<void>(
        std::fprintf(stdout, "sizeof(DesktopShell) = %zu bytes\n", sizeof(DesktopShell)));
    if (!TestHomeThemesLocale() || !TestUniversalSearch() || !TestShellFastboot() ||
        !TestProfilesFiles() || !TestGamesRoguelike() || !TestChip8VaultSmoke())
    {
        return 1;
    }
    static_cast<void>(std::fprintf(stdout, "PASS: TestDesktopShell\n"));
    return 0;
}
