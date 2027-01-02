// Gearbox6 OS — use the same controls for tap and keyboard actions.
#pragma once
#include "DesktopShellMailLayout.hpp"
namespace gbx::apps::desktop_shell::views
{
inline bool CommsTap(DesktopShell& sh, const api::user_interface::tree::UiTree& tree, int x, int y,
                     std::uint64_t now) noexcept
{
    using A = ActiveAppId;
    using namespace api::user_interface::tree;
    const auto* ctx = sh.LiveContext();
    if (!ctx)
        return false;
    const auto key = [&](ShellKey k) noexcept { sh.HandleInput({k, 0, true}, now); };
    if (sh.CurrentApp() == A::MailClient && ctx->mail)
    {
        auto* state = sh.ActiveStateAs<mail_detail::InboxState>();
        if (!state)
            return false;
        if (state->folders)
        {
            if (x >= 25 && x < 217 && y >= 25 && y < 185)
            {
                state->folderCursor = (y - 25) / 32;
                key(ShellKey::Enter);
            }
            else
                key(ShellKey::Back);
            return true;
        }
        if (!state->composeOpen && !sh.ActiveDetailOpen() && y < 48)
        {
            sh.HandleInput({ShellKey::Char, 'f', true}, now);
            return true;
        }
        if (!state->composeOpen)
            return false;
        for (auto i = tree.NodeCount(); i > 0; --i)
        {
            const auto& node = tree.Node(static_cast<NodeId>(i - 1));
            if (node.kind != UiNodeKind::TextInput || y < node.y || y >= node.y + node.h)
                continue;
            if (node.flags & kFlagExpanded)
            {
                state->suggestion = (node.y - 70) / 23;
                key(ShellKey::Right);
            }
            else
            {
                state->composeField = node.i0;
                sh.MarkDirty();
            }
            return true;
        }
    }
    if (sh.CurrentApp() == A::TelegramCommunicator && ctx->telegram)
    {
        const auto* state = sh.ActiveStateAs<live_comms::TelegramLiveBox>();
        if (state && state->state.inThread && x >= 278 && y >= 184)
        {
            key(ShellKey::Enter);
            return true;
        }
    }
    return false;
}
} // namespace gbx::apps::desktop_shell::views
