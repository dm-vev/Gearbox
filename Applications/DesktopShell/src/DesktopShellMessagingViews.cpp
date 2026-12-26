#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>
#include <utility>

#include "gbx/Applications/MeshCommunicator/MeshChatController.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using api::graphics::e72::E72FontFace;
using api::graphics::e72::E72IconId;
using api::graphics::e72::E72IconSize;
using api::mesh_radio::MeshProtocolKind;
using api::mesh_radio::NodeBatteryInfo;
using api::mesh_radio::NodeIdentity;
using api::mesh_radio::NodeRecord;
using api::mesh_radio::NodeRole;
using api::user_interface::tree::kFlagSelected;
using api::user_interface::tree::kInvalidNode;
using mesh_communicator::MeshChatController;

constexpr std::uint8_t kTabChats = 0U;
constexpr std::uint8_t kTabNodes = 1U;
constexpr std::uint8_t kTabRadio = 2U;
constexpr std::size_t kMaxShownNodes = 5U;
constexpr std::size_t kRadioSettingCount = 5U;

void SeedFieldNode(MeshChatController& mesh, std::uint32_t id, MeshProtocolKind proto,
                   std::string_view shortName, std::string_view longName, NodeRole role,
                   std::int16_t rssiDbm, std::int8_t snrQuarterDb, std::uint8_t hops,
                   std::uint8_t batteryPct, bool fav) noexcept
{
    NodeRecord rec{};
    rec.identity = NodeIdentity::from_node_number32(id);
    rec.protocol = proto;
    (void)rec.short_name.assign(shortName);
    (void)rec.long_name.assign(longName);
    rec.role = role;
    rec.last_rssi_dbm = rssiDbm;
    rec.last_snr_quarter_db = snrQuarterDb;
    rec.hops_away = hops;
    rec.battery.emplace(NodeBatteryInfo{batteryPct, 3950U, batteryPct > 100U});
    rec.is_favorite = fav;
    (void)mesh.UpsertNode(rec);
}

void BuildChatsTab(const MeshChatController& mesh, UiBuilder& b, NodeId body) noexcept
{
    AddTabStrip(b, body, {"Chats", "Nodes", "Radio"}, kTabChats);
    std::array<char, 40U> status{};
    foundation::BufferWriter sw{status};
    sw.write(mesh.ActiveProtocol() == MeshProtocolKind::MeshCore ? "MC EU868" : "MT LF")
        .write(" · SW:")
        .write_u64(mesh.SwitchCount())
        .write(" ACK:")
        .write_u64(mesh.PendingAckCount());
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 26, UiSizeMode::Fixed);
    if (hdr != kInvalidNode)
    {
        b.Tree().Node(hdr).icon = E72IconId::Mesh;
        b.SetTexts(hdr, "LoRa Mesh", sw.view());
    }
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    for (std::size_t i = 0U; i < mesh.ThreadCount() && i < 2U; ++i)
    {
        const auto* th = mesh.ThreadAt(i);
        const std::string_view badge =
            th->parked ? "PARKED" : (th->protocol == MeshProtocolKind::MeshCore ? "MC" : "MT");
        const NodeId r = b.AddNode(list, UiNodeKind::ListRow, 34, UiSizeMode::Fixed);
        if (r != kInvalidNode)
        {
            auto& rn = b.Tree().Node(r);
            rn.icon = E72IconId::Mesh;
            rn.iconSize = E72IconSize::S16;
            rn.font = E72FontFace::Title16;
            rn.i0 = 1;
            rn.i1 = 1;
            if (i == mesh.SelectedThreadIndex())
            {
                rn.flags |= kFlagSelected;
            }
            b.SetTexts(r, th->title.view(), badge);
        }
    }
    if (const auto* active = mesh.ActiveThread(); active != nullptr)
    {
        const NodeId msg = b.AddNode(list, UiNodeKind::ChatMessage, 40, UiSizeMode::Fixed);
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

void BuildNodesTab(const DesktopShell& shell, const MeshChatController& mesh, UiBuilder& b,
                   NodeId body) noexcept
{
    AddTabStrip(b, body, {"Chats", "Nodes", "Radio"}, kTabNodes);
    std::array<NodeRecord, kMaxShownNodes> nodes{};
    const std::size_t count = mesh.SnapshotFilteredNodes(nodes);
    std::array<char, 24U> meta{};
    foundation::BufferWriter mw{meta};
    mw.write_u64(mesh.NodeCount()).write(" Online");
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 26, UiSizeMode::Fixed);
    if (hdr != kInvalidNode)
    {
        b.Tree().Node(hdr).icon = E72IconId::Mesh;
        b.SetTexts(hdr, "Node Directory", mw.view());
    }
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    const std::size_t cur = (count > 0U) ? std::min(shell.ActiveCursor(), count - 1U) : 0U;
    for (std::size_t i = 0U; i < count; ++i)
    {
        const NodeRecord& n = nodes[i];
        std::array<char, 32U> left{};
        foundation::BufferWriter lw{left};
        lw.write(n.effective_display_name()).write(" · H").write_u64(n.hops_away);

        std::array<char, 36U> right{};
        foundation::BufferWriter rw{right};
        const std::int32_t snrDb = n.last_snr_quarter_db / 4;
        rw.write_i64(n.last_rssi_dbm).write("dBm ").write(snrDb >= 0 ? "+" : "").write_i64(snrDb);
        if (n.battery.has_value())
        {
            rw.write(" ");
            if (n.battery->charge_percent > 100U)
            {
                rw.write("USB");
            }
            else
            {
                rw.write_u64(n.battery->charge_percent).write("%");
            }
        }
        const NodeId r = b.AddNode(list, UiNodeKind::InfoRow, 28, UiSizeMode::Fixed);
        if (r != kInvalidNode)
        {
            if (i == cur)
            {
                b.Tree().Node(r).flags |= kFlagSelected;
            }
            b.SetTexts(r, left.data(), right.data());
        }
    }
}

void BuildRadioTab(const DesktopShell& shell, const MeshChatController& mesh, UiBuilder& b,
                   NodeId body) noexcept
{
    AddTabStrip(b, body, {"Chats", "Nodes", "Radio"}, kTabRadio);
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 26, UiSizeMode::Fixed);
    if (hdr != kInvalidNode)
    {
        b.Tree().Node(hdr).icon = E72IconId::Mesh;
        b.SetTexts(hdr, "Radio Config", "EU868 · SX1262");
    }
    const std::string_view proto =
        (mesh.ActiveProtocol() == MeshProtocolKind::MeshCore) ? "MeshCore" : "Meshtastic";
    const std::array<std::pair<std::string_view, std::string_view>, kRadioSettingCount> rows{{
        {"Protocol", proto},
        {"Region", "EU868"},
        {"Preset", "LongFast"},
        {"TX Power", "+22 dBm"},
        {"Hop Limit", "3"},
    }};
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    const std::size_t cur = std::min(shell.ActiveCursor(), rows.size() - 1U);
    for (std::size_t i = 0U; i < rows.size(); ++i)
    {
        const NodeId r = b.AddNode(list, UiNodeKind::SettingRow, 28, UiSizeMode::Fixed);
        if (r != kInvalidNode)
        {
            if (i == cur)
            {
                b.Tree().Node(r).flags |= kFlagSelected;
            }
            b.SetTexts(r, rows[i].first, rows[i].second);
        }
    }
}

void HandleChatsInput(DesktopShell& shell, MeshChatController& mesh, const ShellInputEvent& ev,
                      std::uint64_t nowMs) noexcept
{
    const std::size_t sel = mesh.SelectedThreadIndex();
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        const std::size_t next = (ev.key == ShellKey::Up)
                                     ? (sel > 0U ? sel - 1U : 0U)
                                     : (sel + 1U < mesh.ThreadCount() ? sel + 1U : sel);
        (void)mesh.SelectThread(next);
        shell.SetActiveCursor(next);
    }
    else if (ev.key == ShellKey::Enter)
    {
        const auto* th = mesh.ActiveThread();
        if (th != nullptr && !th->draftUtf8.view().empty())
        {
            std::array<std::uint8_t, 256U> wire{};
            (void)mesh.ComposeWireMessage(th->draftUtf8.view(), wire, nowMs);
            mesh.MarkActiveRead();
        }
    }
    else if (const auto* th = mesh.ActiveThread(); th != nullptr)
    {
        std::array<char, mesh_communicator::MeshThreadRecord::kMaxDraftBytes + 1U> buf{};
        std::size_t len = th->draftUtf8.size();
        std::copy_n(th->draftUtf8.view().data(), len, buf.data());
        if (EditLineInput(buf.data(), buf.size(), len, ev))
        {
            (void)mesh.SetThreadDraft(sel, {buf.data(), len});
        }
    }
}

} // namespace

void InitMeshView(DesktopShell& shell, std::uint64_t /*nowMs*/) noexcept
{
    auto* mesh = shell.EmplaceActiveState<MeshChatController>();
    (void)mesh->UpsertThread(0xA1B2C3D4U, MeshProtocolKind::MeshCore, "Relay Alpha EU868");
    (void)mesh->UpsertThread(0xD4C3B2A1U, MeshProtocolKind::Meshtastic, "Camp LongFast");
    SeedFieldNode(*mesh, 0xA1B2C3D4U, MeshProtocolKind::MeshCore, "RLYA", "Relay-A",
                  NodeRole::Repeater, -78, 36, 0U, 94U, true);
    SeedFieldNode(*mesh, 0xB2C3D4E5U, MeshProtocolKind::MeshCore, "BS01", "Base-01",
                  NodeRole::Router, -64, 48, 0U, 101U, true);
    SeedFieldNode(*mesh, 0xC3D4E5F6U, MeshProtocolKind::MeshCore, "SCT3", "Scout-3",
                  NodeRole::Client, -96, 8, 2U, 61U, false);
    SeedFieldNode(*mesh, 0xD4C3B2A1U, MeshProtocolKind::Meshtastic, "CPLF", "Camp-LF",
                  NodeRole::Client, -88, 20, 1U, 78U, false);
    SeedFieldNode(*mesh, 0xE5F60718U, MeshProtocolKind::Meshtastic, "RDG2", "Ridge-2",
                  NodeRole::Repeater, -102, -4, 3U, 43U, false);
}

void BuildMeshNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* mesh = shell.ActiveStateAs<MeshChatController>();
    if (mesh == nullptr)
    {
        const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 26, UiSizeMode::Fixed);
        if (hdr != kInvalidNode)
        {
            b.Tree().Node(hdr).icon = E72IconId::Mesh;
            b.SetTexts(hdr, "LoRa Mesh", "OFF");
        }
        return;
    }
    const std::uint8_t tab = shell.ActiveSubTab();
    if (tab == kTabNodes)
    {
        BuildNodesTab(shell, *mesh, b, body);
    }
    else if (tab == kTabRadio)
    {
        BuildRadioTab(shell, *mesh, b, body);
    }
    else
    {
        BuildChatsTab(*mesh, b, body);
    }
}

void HandleMeshInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* mesh = shell.ActiveStateAs<MeshChatController>();
    if (mesh == nullptr)
    {
        return;
    }
    if (ev.key == ShellKey::Left || ev.key == ShellKey::Right)
    {
        const std::uint8_t delta = (ev.key == ShellKey::Left) ? 2U : 1U;
        shell.SetActiveSubTab(static_cast<std::uint8_t>((shell.ActiveSubTab() + delta) % 3U));
        shell.SetActiveCursor(shell.ActiveSubTab() == kTabChats ? mesh->SelectedThreadIndex() : 0U);
        return;
    }
    if (ev.key == ShellKey::Tab)
    {
        (void)mesh->HotSwitchProtocol();
        return;
    }
    const std::uint8_t tab = shell.ActiveSubTab();
    if (tab == kTabNodes)
    {
        StepCursor(shell, ev.key, std::max<std::size_t>(mesh->NodeCount(), 1U));
    }
    else if (tab == kTabRadio)
    {
        if (ev.key == ShellKey::Enter && shell.ActiveCursor() == 0U)
        {
            (void)mesh->HotSwitchProtocol();
        }
        else
        {
            StepCursor(shell, ev.key, kRadioSettingCount);
        }
    }
    else
    {
        HandleChatsInput(shell, *mesh, ev, nowMs);
    }
}

} // namespace gbx::apps::desktop_shell::views
