#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "gbx/Applications/MeshCommunicator/MeshChatController.hpp"
#include "gbx/Applications/TelegramCommunicator/TelegramChatController.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using api::graphics::e72::E72FontFace;
using api::graphics::e72::E72IconId;
using api::graphics::e72::E72IconSize;
using api::user_interface::tree::kFlagSelected;
using api::user_interface::tree::kInvalidNode;

} // namespace

void BuildTelegramNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* tg = shell.ActiveStateAs<telegram_communicator::TelegramChatController>();
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 26, UiSizeMode::Fixed);
    if (hdr != kInvalidNode)
    {
        b.Tree().Node(hdr).icon = E72IconId::Telegram;
        b.SetTexts(hdr, "Telegram", "MTProto");
    }
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    if (tg == nullptr)
    {
        return;
    }
    for (std::size_t i = 0U; i < tg->DialogCount() && i < 4U; ++i)
    {
        const auto* dlg = tg->DialogAt(i);
        if (dlg == nullptr)
        {
            continue;
        }
        const NodeId r = b.AddNode(list, UiNodeKind::ListRow, 38, UiSizeMode::Fixed);
        if (r != kInvalidNode)
        {
            auto& rn = b.Tree().Node(r);
            rn.icon = E72IconId::Telegram;
            rn.iconSize = E72IconSize::S32;
            rn.font = E72FontFace::Row17;
            rn.i0 = 1;
            rn.i1 = 1;
            if (i == shell.ActiveCursor())
            {
                rn.flags |= kFlagSelected;
            }
            b.SetTexts(r, dlg->title.view(), dlg->unreadCount > 0U ? "NEW" : "OK");
        }
    }
}

void BuildMeshNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    using api::mesh_radio::MeshProtocolKind;
    const auto* mesh = shell.ActiveStateAs<mesh_communicator::MeshChatController>();
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 26, UiSizeMode::Fixed);
    if (mesh == nullptr)
    {
        if (hdr != kInvalidNode)
        {
            b.Tree().Node(hdr).icon = E72IconId::Mesh;
            b.SetTexts(hdr, "LoRa Mesh", "OFF");
        }
        return;
    }
    std::array<char, 40U> status{};
    foundation::BufferWriter sw{status};
    sw.write(mesh->ActiveProtocol() == MeshProtocolKind::MeshCore ? "MC EU868" : "MT LF")
        .write(" · SW:")
        .write_u64(mesh->SwitchCount())
        .write(" ACK:")
        .write_u64(mesh->PendingAckCount());
    if (hdr != kInvalidNode)
    {
        b.Tree().Node(hdr).icon = E72IconId::Mesh;
        b.SetTexts(hdr, "LoRa Mesh", sw.view());
    }
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    for (std::size_t i = 0U; i < mesh->ThreadCount() && i < 3U; ++i)
    {
        const auto* th = mesh->ThreadAt(i);
        const std::string_view badge =
            th->parked ? "PARKED" : (th->protocol == MeshProtocolKind::MeshCore ? "MC" : "MT");
        const NodeId r = b.AddNode(list, UiNodeKind::ListRow, 36, UiSizeMode::Fixed);
        if (r != kInvalidNode)
        {
            auto& rn = b.Tree().Node(r);
            rn.icon = E72IconId::Mesh;
            rn.iconSize = E72IconSize::S16;
            rn.font = E72FontFace::Title16;
            rn.i0 = 1;
            rn.i1 = 1;
            if (i == mesh->SelectedThreadIndex())
            {
                rn.flags |= kFlagSelected;
            }
            b.SetTexts(r, th->title.view(), badge);
        }
    }
    if (const auto* active = mesh->ActiveThread(); active != nullptr)
    {
        const NodeId msg = b.AddNode(list, UiNodeKind::ChatMessage, 38, UiSizeMode::Fixed);
        b.SetTexts(msg, active->title.view(), active->parked ? "PARKED" : "LAST",
                   active->lastPreview.view().empty() ? "(no messages)"
                                                      : active->lastPreview.view());
        std::array<char, 80U> inpBuf{};
        foundation::BufferWriter iw{inpBuf};
        iw.write(active->parked
                     ? "PARK> "
                     : (active->protocol == MeshProtocolKind::MeshCore ? "MC> " : "MT> "))
            .write(active->draftUtf8.view())
            .write("_");
        const NodeId inp = b.AddNode(body, UiNodeKind::TextInput, 26, UiSizeMode::Fixed);
        b.SetTexts(inp, iw.view());
    }
}

void HandleMeshInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* mesh = shell.ActiveStateAs<mesh_communicator::MeshChatController>();
    if (mesh == nullptr)
    {
        return;
    }
    const std::size_t sel = mesh->SelectedThreadIndex();
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        const std::size_t next = (ev.key == ShellKey::Up)
                                     ? (sel > 0U ? sel - 1U : 0U)
                                     : (sel + 1U < mesh->ThreadCount() ? sel + 1U : sel);
        (void)mesh->SelectThread(next);
        shell.SetActiveCursor(next);
    }
    else if (ev.key == ShellKey::Tab)
    {
        (void)mesh->HotSwitchProtocol();
    }
    else if (ev.key == ShellKey::Enter)
    {
        const auto* th = mesh->ActiveThread();
        if (th != nullptr && !th->draftUtf8.view().empty())
        {
            std::array<std::uint8_t, 256U> wire{};
            (void)mesh->ComposeWireMessage(th->draftUtf8.view(), wire, nowMs);
            mesh->MarkActiveRead();
        }
    }
    else if (const auto* th = mesh->ActiveThread(); th != nullptr)
    {
        std::array<char, mesh_communicator::MeshThreadRecord::kMaxDraftBytes + 1U> buf{};
        std::size_t len = th->draftUtf8.size();
        std::copy_n(th->draftUtf8.view().data(), len, buf.data());
        if (EditLineInput(buf.data(), buf.size(), len, ev))
        {
            (void)mesh->SetThreadDraft(sel, {buf.data(), len});
        }
    }
}

} // namespace gbx::apps::desktop_shell::views
