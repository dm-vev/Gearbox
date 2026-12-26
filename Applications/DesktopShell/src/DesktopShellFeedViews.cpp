#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

namespace gbx::apps::desktop_shell::views
{

void InitFeedView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept
{
    switch (appId)
    {
    case ActiveAppId::MailClient:
        InitMailView(shell, nowMs);
        break;
    case ActiveAppId::RssReader:
    case ActiveAppId::AiAssistant:
        InitRssAiView(shell, appId, nowMs);
        break;
    case ActiveAppId::TelegramCommunicator:
        InitTelegramView(shell, nowMs);
        break;
    case ActiveAppId::MeshCommunicator:
        InitMeshView(shell, nowMs);
        break;
    default:
        break;
    }
}

void HandleFeedInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    switch (shell.CurrentApp())
    {
    case ActiveAppId::MailClient:
        HandleMailInput(shell, ev, nowMs);
        break;
    case ActiveAppId::RssReader:
    case ActiveAppId::AiAssistant:
        HandleRssAiInput(shell, ev, nowMs);
        break;
    case ActiveAppId::TelegramCommunicator:
        HandleTelegramInput(shell, ev, nowMs);
        break;
    case ActiveAppId::MeshCommunicator:
        HandleMeshInput(shell, ev, nowMs);
        break;
    default:
        if (ev.key == ShellKey::Back)
        {
            shell.ReturnHome();
        }
        break;
    }
}

void BuildFeedViewNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    switch (shell.CurrentApp())
    {
    case ActiveAppId::MailClient:
        BuildMailNodes(shell, b, body);
        break;
    case ActiveAppId::RssReader:
        BuildRssNodes(shell, b, body);
        break;
    case ActiveAppId::AiAssistant:
        BuildAiNodes(shell, b, body);
        break;
    case ActiveAppId::TelegramCommunicator:
        BuildTelegramNodes(shell, b, body);
        break;
    case ActiveAppId::MeshCommunicator:
        BuildMeshNodes(shell, b, body);
        break;
    default:
        break;
    }
}

} // namespace gbx::apps::desktop_shell::views
