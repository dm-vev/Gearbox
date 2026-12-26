#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

namespace gbx::apps::desktop_shell::views
{

void InitUtilityView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept
{
    switch (appId)
    {
    case ActiveAppId::PocketPim:
        InitPimView(shell, nowMs);
        break;
    case ActiveAppId::BookReader:
        InitBooksView(shell, nowMs);
        break;
    case ActiveAppId::SecurityVault:
        InitVaultView(shell, nowMs);
        break;
    case ActiveAppId::OfflineMaps:
        InitMapsView(shell, nowMs);
        break;
    case ActiveAppId::MediaPlayer:
        InitMediaView(shell, nowMs);
        break;
    case ActiveAppId::Calculator:
    case ActiveAppId::Clock:
        InitCalcClockView(shell, appId, nowMs);
        break;
    default:
        break;
    }
}

void HandleUtilityInput(DesktopShell& shell, const ShellInputEvent& ev,
                        std::uint64_t nowMs) noexcept
{
    switch (shell.CurrentApp())
    {
    case ActiveAppId::PocketPim:
        HandlePimInput(shell, ev, nowMs);
        break;
    case ActiveAppId::BookReader:
        HandleBooksInput(shell, ev, nowMs);
        break;
    case ActiveAppId::SecurityVault:
        HandleVaultInput(shell, ev, nowMs);
        break;
    case ActiveAppId::OfflineMaps:
        HandleMapsInput(shell, ev, nowMs);
        break;
    case ActiveAppId::MediaPlayer:
        HandleMediaInput(shell, ev, nowMs);
        break;
    case ActiveAppId::Calculator:
    case ActiveAppId::Clock:
        HandleCalcClockInput(shell, ev, nowMs);
        break;
    default:
        StepCursor(shell, ev.key, 4U);
        break;
    }
}

void TickUtilityView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    switch (shell.CurrentApp())
    {
    case ActiveAppId::MediaPlayer:
        TickMediaView(shell, nowMs);
        break;
    case ActiveAppId::SecurityVault:
        TickVaultView(shell, nowMs);
        break;
    case ActiveAppId::Calculator:
    case ActiveAppId::Clock:
        TickCalcClockView(shell, nowMs);
        break;
    default:
        break;
    }
}

void BuildUtilityViewNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    switch (shell.CurrentApp())
    {
    case ActiveAppId::PocketPim:
        BuildPimNodes(shell, b, body);
        break;
    case ActiveAppId::BookReader:
        BuildBooksNodes(shell, b, body);
        break;
    case ActiveAppId::SecurityVault:
        BuildVaultNodes(shell, b, body);
        break;
    case ActiveAppId::OfflineMaps:
        BuildMapsNodes(shell, b, body);
        break;
    case ActiveAppId::MediaPlayer:
        BuildMediaNodes(shell, b, body);
        break;
    case ActiveAppId::Calculator:
    case ActiveAppId::Clock:
        BuildCalcClockNodes(shell, b, body);
        break;
    default:
        break;
    }
}

} // namespace gbx::apps::desktop_shell::views
