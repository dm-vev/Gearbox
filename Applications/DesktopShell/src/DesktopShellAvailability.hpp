// Gearbox6 OS — unavailable live services must never open a demo.
#pragma once
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
namespace gbx::apps::desktop_shell::views
{
inline bool IsCommunication(ActiveAppId app) noexcept
{
    using A = ActiveAppId;
    return app == A::MailClient || app == A::TelegramCommunicator || app == A::MeshCommunicator ||
           app == A::RssReader || app == A::AiAssistant;
}

inline bool NeedsRebind(ActiveAppId app) noexcept
{
    using A = ActiveAppId;
    return IsCommunication(app) || app == A::Terminal || app == A::Shell || app == A::Emulators ||
           app == A::NativeGames || app == A::Roguelike || app == A::SecurityVault;
}
inline bool BindingMissing(const DesktopShell& shell) noexcept
{
    const auto* ctx = shell.LiveContext();
    using A = ActiveAppId;
    if (!ctx)
        return false;
    switch (shell.CurrentApp())
    {
    case A::MailClient:
        return !ctx->mail;
    case A::TelegramCommunicator:
        return !ctx->telegram;
    case A::MeshCommunicator:
        return !ctx->mesh;
    case A::RssReader:
        return !ctx->rss;
    case A::AiAssistant:
        return !ctx->ai;
    default:
        return false;
    }
}

} // namespace gbx::apps::desktop_shell::views
