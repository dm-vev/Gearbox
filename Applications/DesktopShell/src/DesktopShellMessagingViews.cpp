// Gearbox6 OS — local message editor and live LoRa mesh views.
#include "DesktopShellMeshNodes.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

#include "DesktopShellCommsLive.hpp"
#include "DesktopShellMeshState.hpp"
#include "DesktopShellRadio.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using namespace api::graphics::e72;
using namespace api::user_interface::tree;
using live_comms::MeshLiveBox;
using namespace mesh_detail;

void BuildChatsTab(const DesktopShell& sh, const MeshViewState& st, UiBuilder& b,
                   NodeId body) noexcept
{
    const auto& mesh = st.Controller();
    const auto& ui = st.ui;
    if (st.live)
    {
        BuildLiveMesh(sh, mesh, b, body);
        return;
    }
    AddTabStrip(b, body, {"Public #0", "Ops #1", "Direct"}, ui.channelTab, false);
    const NodeId feed = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    b.Tree().Node(feed).wMode = UiSizeMode::Fixed;
    b.Tree().Node(feed).fixedW = 310;
    const std::size_t vis = 3U, maxSc = (ui.feedCount > vis) ? (ui.feedCount - vis) : 0U;
    const std::size_t endIdx = ui.feedCount - std::min(ui.feedScroll, maxSc);
    const std::size_t startIdx = (endIdx > vis) ? (endIdx - vis) : 0U;
    for (std::size_t i = startIdx; i < endIdx; ++i)
    {
        const NodeId c = b.AddNode(feed, UiNodeKind::ChatMessage, 46, UiSizeMode::Fixed);
        b.Tree().Node(c).flags |= static_cast<std::uint8_t>(
            kFlagActive | ((i + 1U == endIdx) ? kFlagSelected : kFlagNone));
        b.SetTexts(c, ui.feed[i].header.view(), ui.feed[i].time.view(), ui.feed[i].body.view());
    }
    AddAppScrollbar(b, body, 49, 134, vis, ui.feedCount, startIdx);
    const auto* th = mesh.ActiveThread();
    AddSymbianInput(b, body, th ? th->draftUtf8.view() : "", "LoRa message...", true,
                    (mesh.ActiveProtocol() == MeshProtocolKind::MeshCore) ? "200 B" : "232 B");
}

void ExecMeshOption(DesktopShell& shell, MeshLiveBox& box, std::uint64_t nowMs) noexcept
{
    auto& st = box.state;
    auto& mesh = st.Controller();
    auto& ui = st.ui;
    const std::size_t p = ui.optionsCursor;
    ui.optionsOpen = false;
    if (p == 4U)
        return ShowDelivery(shell, st);
    if (p == 0U || p == 1U)
    {
        if (st.live)
        {
            const auto* th = mesh.ActiveThread();
            if (!th || th->parked || th->peerNode32 == kBroadcastNodeNumber32)
            {
                (void)shell.LiveContext()->meshStatus.assign("Select a direct peer first");
            }
            else
            {
                const auto draft = th->draftUtf8;
                live_comms::DispatchMeshTx(shell, box, p == 0U ? "PING" : "TRACE", nowMs);
                (void)mesh.SetThreadDraft(mesh.SelectedThreadIndex(), draft.view());
            }
        }
        else
        {
            PushFeed(ui, "Radio", "", "No live radio");
        }
        shell.SetActiveSubTab(kTabChats);
    }
    else if (p == 2U)
    {
        if (st.live)
        {
            SelectRadioThread(shell, mesh, false);
            shell.SetActiveSubTab(kTabChats);
            return;
        }
        ui.channelTab = static_cast<std::uint8_t>((mesh.SelectedThreadIndex() + 1U) %
                                                  std::max<std::size_t>(mesh.ThreadCount(), 1U));
        (void)mesh.SelectThread(ui.channelTab % std::max<std::size_t>(mesh.ThreadCount(), 1U));
        shell.SetActiveSubTab(kTabChats);
    }
    else
    {
        shell.SetActiveSubTab(p == 3U ? kTabNodes : kTabRadio);
        shell.SetActiveCursor(0U);
    }
}

void HandleChatsInput(DesktopShell& shell, MeshLiveBox& box, const ShellInputEvent& ev,
                      std::uint64_t nowMs) noexcept
{
    auto& mesh = box.state.Controller();
    auto& ui = box.state.ui;
    const std::size_t sel = mesh.SelectedThreadIndex();
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        if (box.state.live && mesh.ThreadCount())
        {
            SelectRadioThread(shell, mesh, ev.key == ShellKey::Up);
            return;
        }
        if (ev.key == ShellKey::Up)
        {
            const std::size_t maxSc = (ui.feedCount > 3U) ? (ui.feedCount - 3U) : 0U;
            ui.feedScroll = std::min(ui.feedScroll + 1U, maxSc);
        }
        else if (ui.feedScroll > 0U)
        {
            --ui.feedScroll;
        }
        else if (sel + 1U < mesh.ThreadCount())
        {
            (void)mesh.SelectThread(sel + 1U);
            ui.channelTab = static_cast<std::uint8_t>(sel + 1U);
        }
    }
    else if (ev.key == ShellKey::Enter)
    {
        if (const auto* th = mesh.ActiveThread(); th && !th->draftUtf8.view().empty())
        {
            const auto sent = th->draftUtf8;
            live_comms::DispatchMeshTx(shell, box, sent.view(), nowMs);
        }
    }
    else if (const auto* th = mesh.ActiveThread(); th)
    {
        std::array<char, mesh_communicator::MeshThreadRecord::kMaxDraftBytes + 1U> buf{};
        std::size_t len = th->draftUtf8.size();
        std::copy_n(th->draftUtf8.view().data(), len, buf.data());
        if (EditLineInput(buf.data(), buf.size(), len, ev, th->draftUtf8.view().data()) &&
            std::string_view{buf.data(), len} != th->draftUtf8.view())
        {
            const auto changed = mesh.SetThreadDraft(sel, {buf.data(), len});
            if (box.state.live)
            {
                if (changed.is_ok())
                    shell.LiveContext()->mesh->Changed();
                else
                    (void)shell.LiveContext()->meshStatus.assign("Message too long");
            }
        }
    }
}

} // namespace

void BuildSmsNodes(UiBuilder& b, NodeId body, std::string_view recipient, std::string_view message,
                   bool editingBody) noexcept
{
    auto& icon = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Icon, 28, -3, 24, 24));
    icon.icon = E72IconId::Messaging;
    icon.iconSize = E72IconSize::S24;
    const auto id = b.AddAbsolute(body, UiNodeKind::TextInput, 0, 21, 320, 198);
    b.Tree().Node(id).icon = E72IconId::Messaging;
    b.Tree().Node(id).flags |= kFlagActive | (editingBody ? kFlagSelected : kFlagNone);
    b.SetTexts(id, recipient, message);
}

void InitMeshView(DesktopShell& shell, std::uint64_t /*nowMs*/) noexcept
{
    auto* box = shell.EmplaceActiveState<MeshLiveBox>();
    if (live_comms::SyncMeshFromLive(shell, *box))
    {
        return;
    }
    if (shell.LiveContext())
        return;
    auto* st = &box->state;
    PushFeed(st->ui, "OPS · Beacon", "10:02", "Ridge solar relay online at 84%.");
    PushFeed(st->ui, "K3PL · 1 hop · +6.5 dB", "10:06", "Can you hear me from the ridge?");
    PushFeed(st->ui, "N7CW · Direct · +9.0 dB", "10:08", "Loud and clear at base camp.");
    PushFeed(st->ui, "K3PL · 1 hop · +6.5 dB", "10:10", "Relay is up. Switching to Ops.");
    auto& mesh = st->Controller();
    (void)mesh.UpsertThread(0xA1B2C3D4U, MeshProtocolKind::MeshCore, "Public #0");
    (void)mesh.UpsertThread(0xD4C3B2A1U, MeshProtocolKind::Meshtastic, "Ops #1");
    SeedNode(mesh, 0xA1B2C3D4U, MeshProtocolKind::MeshCore, "K3PL", NodeRole::Router, -74, 26, 1U,
             86U, true);
    SeedNode(mesh, 0xB2C3D4E5U, MeshProtocolKind::MeshCore, "N7CW", NodeRole::Client, -64, 36, 0U,
             74U, true);
    SeedNode(mesh, 0xC3D4E5F6U, MeshProtocolKind::MeshCore, "W6DX", NodeRole::Repeater, -88, 8, 1U,
             98U, false);
    SeedNode(mesh, 0xD4C3B2A1U, MeshProtocolKind::Meshtastic, "K7MT", NodeRole::Client, -102, -18,
             2U, 42U, false);
}

void BuildMeshNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* box = shell.ActiveStateAs<MeshLiveBox>();
    if (!box)
    {
        return;
    }
    const auto* st = &box->state;
    const std::uint8_t tab = shell.ActiveSubTab();
    if (st->live)
        AddTabStrip(b, body, {"Chats", "Nodes", "Radio"}, tab, false);
    tab == kTabNodes ? BuildNodesTab(shell, *st, b, body)
                     : (tab == kTabRadio ? BuildRadioTab(shell, *st, b, body)
                                         : BuildChatsTab(shell, *st, b, body));
    if (st->ui.optionsOpen)
    {
        AddPopupOverlay(b, body, kMeshOpts, st->ui.optionsCursor, 4, 177);
    }
}

void HandleMeshInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* box = shell.ActiveStateAs<MeshLiveBox>();
    if (!box)
    {
        return;
    }
    auto* st = &box->state;
    auto& mesh = st->Controller();
    auto& ui = st->ui;
    const auto k = ev.key;
    if (ui.optionsOpen)
    {
        (k == ShellKey::Back || k == ShellKey::Menu)
            ? static_cast<void>(ui.optionsOpen = false)
            : (k == ShellKey::Enter
                   ? ExecMeshOption(shell, *box, nowMs)
                   : (k == ShellKey::Up || k == ShellKey::Down
                          ? static_cast<void>(
                                ui.optionsCursor =
                                    (ui.optionsCursor + (k == ShellKey::Up ? 6U : 1U)) % 7U)
                          : static_cast<void>(0)));
        return;
    }
    const std::uint8_t tab = shell.ActiveSubTab();
    if (k == ShellKey::Back)
    {
        shell.ReturnHome();
    }
    else if (k == ShellKey::Menu ||
             (tab != kTabChats && k == ShellKey::Char && (ev.ascii | 32) == 'o'))
    {
        ui.optionsOpen = true;
    }
    else if (k == ShellKey::Left || k == ShellKey::Right)
    {
        const auto* thread = mesh.ActiveThread();
        if (tab == kTabChats && ev.edit.apply && thread && !thread->draftUtf8.view().empty())
            return HandleChatsInput(shell, *box, ev, nowMs);
        shell.SetActiveSubTab(
            static_cast<std::uint8_t>((tab + (k == ShellKey::Left ? 2U : 1U)) % 3U));
        shell.SetActiveCursor(shell.ActiveSubTab() == kTabChats ? mesh.SelectedThreadIndex() : 0U);
    }
    else if (k == ShellKey::Tab)
    {
        live_comms::ToggleMeshProtocol(shell, mesh);
    }
    else if (tab == kTabNodes)
    {
        NodeInput(shell, *st, k);
    }
    else if (tab == kTabRadio)
    {
        const std::size_t cur = std::min(shell.ActiveCursor(), kRadioCount - 1U);
        if (k != ShellKey::Enter)
        {
            StepCursor(shell, k, kRadioCount);
        }
        else if (cur == 0U)
        {
            live_comms::ToggleMeshProtocol(shell, mesh);
        }
        else
        {
            ui.radioFailed = !StepRadio(shell, cur);
        }
    }
    else
    {
        HandleChatsInput(shell, *box, ev, nowMs);
    }
}

} // namespace gbx::apps::desktop_shell::views
