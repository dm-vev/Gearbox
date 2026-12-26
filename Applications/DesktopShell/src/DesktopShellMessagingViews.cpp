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

using namespace api::graphics::e72;
using namespace api::mesh_radio;
using namespace api::user_interface::tree;
using mesh_communicator::MeshChatController;
using SV = std::string_view;

constexpr std::uint8_t kTabChats = 0U, kTabNodes = 1U, kTabRadio = 2U;
constexpr std::size_t kMaxNodes = 4U, kRadioCount = 4U;
constexpr std::array<SV, 7U> kMeshOpts{"Broadcast ping", "Traceroute node", "Switch channel",
                                       "Node details",   "Channel QR",      "Duty stats",
                                       "Radio settings"};
constexpr std::array<SV, 4U> kRegions{"EU868", "US915", "ANZ", "JP920"};
constexpr std::array<SV, 3U> kPresets{"LongFast SF11", "MedFast SF9", "ShortFast SF7"};
constexpr std::array<SV, 3U> kTxPowers{"22 dBm", "17 dBm", "14 dBm"};

struct MeshFeedLine
{
    foundation::StaticString<28U> header{};
    foundation::StaticString<8U> time{};
    foundation::StaticString<64U> body{};
};

struct MeshUiOverlayState
{
    std::uint8_t channelTab{0U}, regionIdx{0U}, presetIdx{0U}, txPowerIdx{0U};
    std::uint32_t dutyPermille{4U};
    bool optionsOpen{false};
    std::size_t optionsCursor{2U}, feedCount{0U};
    std::array<MeshFeedLine, 3U> feed{};
};

MeshUiOverlayState g_meshUi{};

void PushFeed(SV hdr, SV tm, SV msg) noexcept
{
    if (g_meshUi.feedCount >= g_meshUi.feed.size())
    {
        g_meshUi.feed[0U] = g_meshUi.feed[1U];
        g_meshUi.feed[1U] = g_meshUi.feed[2U];
        g_meshUi.feedCount = 2U;
    }
    auto& d = g_meshUi.feed[g_meshUi.feedCount++];
    (void)d.header.assign(hdr);
    (void)d.time.assign(tm);
    (void)d.body.assign(msg);
}

void SeedNode(MeshChatController& mesh, std::uint32_t id, MeshProtocolKind proto, SV name,
              NodeRole role, std::int16_t rssi, std::int8_t snrQdb, std::uint8_t hops,
              std::uint8_t bat, bool fav) noexcept
{
    NodeRecord rec{};
    rec.identity = NodeIdentity::from_node_number32(id);
    rec.protocol = proto;
    (void)rec.short_name.assign(name);
    (void)rec.long_name.assign(name);
    rec.role = role;
    rec.last_rssi_dbm = rssi;
    rec.last_snr_quarter_db = snrQdb;
    rec.hops_away = hops;
    rec.battery.emplace(NodeBatteryInfo{bat, 3950U, bat > 100U});
    rec.is_favorite = fav;
    (void)mesh.UpsertNode(rec);
}

void BuildChatsTab(const MeshChatController& mesh, UiBuilder& b, NodeId body) noexcept
{
    AddTabStrip(b, body, {"Public #0", "Ops #1", "Direct"}, g_meshUi.channelTab, false);
    const NodeId feed = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    for (std::size_t i = 0U; i < g_meshUi.feedCount; ++i)
    {
        const NodeId c = b.AddNode(feed, UiNodeKind::ChatMessage, 46, UiSizeMode::Fixed);
        b.Tree().Node(c).flags |= static_cast<std::uint8_t>(
            kFlagActive | ((i + 1U == g_meshUi.feedCount) ? kFlagSelected : kFlagNone));
        b.SetTexts(c, g_meshUi.feed[i].header.view(), g_meshUi.feed[i].time.view(),
                   g_meshUi.feed[i].body.view());
    }
    const auto* th = mesh.ActiveThread();
    AddSymbianInput(b, body, th ? th->draftUtf8.view() : "", "LoRa message...", true,
                    (mesh.ActiveProtocol() == MeshProtocolKind::MeshCore) ? "200 B" : "232 B");
}

void BuildNodesTab(const DesktopShell& shell, const MeshChatController& mesh, UiBuilder& b,
                   NodeId body) noexcept
{
    std::array<NodeRecord, kMaxNodes> nodes{};
    const std::size_t count = mesh.SnapshotFilteredNodes(nodes);
    const std::size_t cur = count ? std::min(shell.ActiveCursor(), count - 1U) : 0U;
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    for (std::size_t i = 0U; i < count; ++i)
    {
        const NodeRecord& n = nodes[i];
        const NodeId r = b.AddNode(list, UiNodeKind::ListRow, 48, UiSizeMode::Fixed);
        if (r == kInvalidNode)
        {
            continue;
        }
        auto& rn = b.Tree().Node(r);
        rn.icon =
            (n.role == NodeRole::Router)
                ? E72IconId::Mesh
                : ((n.role == NodeRole::Repeater) ? E72IconId::Internet : E72IconId::ChatIcon);
        rn.iconSize = E72IconSize::S24;
        rn.font = E72FontFace::Bold14;
        rn.i0 = rn.i1 = 1;
        rn.flags |= (i == cur) ? kFlagSelected : kFlagNone;
        const SV call = n.short_name.view();
        const SV roleStr = (n.role == NodeRole::Router)
                               ? "Router"
                               : ((n.role == NodeRole::Repeater) ? "Relay" : "Client");
        const SV dist = (call == "K3PL")
                            ? "1.4 km · 2m"
                            : (call == "N7CW" ? "620 m · 4m"
                                              : (call == "W6DX" ? "3.2 km · 7m" : "5.8 km · 13m"));
        std::array<char, 28U> tBuf{};
        std::array<char, 36U> sBuf{};
        foundation::BufferWriter sw{sBuf};
        // NOLINTNEXTLINE(bugprone-signed-char-misuse,cert-str34-c)
        const std::int32_t q = n.last_snr_quarter_db, aq = (q >= 0) ? q : -q;
        sw.write(q >= 0 ? "+" : "-").write_i64(aq / 4).write((aq % 4) == 2 ? ".5 dB" : ".0 dB");
        if (n.battery.has_value())
        {
            sw.write(" · ").write_u64(n.battery->charge_percent).write("%");
        }
        b.SetTexts(r, foundation::BufferWriter{tBuf}.write(call).write("  ").write(roleStr).view(),
                   dist, sw.view());
    }
}

void BuildRadioTab(const DesktopShell& shell, const MeshChatController& mesh, UiBuilder& b,
                   NodeId body) noexcept
{
    const std::array<std::pair<SV, SV>, kRadioCount> rows{{
        {"Protocol",
         mesh.ActiveProtocol() == MeshProtocolKind::MeshCore ? "MeshCore" : "Meshtastic"},
        {"Region", kRegions[g_meshUi.regionIdx % kRegions.size()]},
        {"Preset", kPresets[g_meshUi.presetIdx % kPresets.size()]},
        {"TX Power", kTxPowers[g_meshUi.txPowerIdx % kTxPowers.size()]},
    }};
    const std::size_t cur = std::min(shell.ActiveCursor(), rows.size() - 1U);
    for (std::size_t i = 0U; i < rows.size(); ++i)
    {
        const NodeId r = b.AddAbsolute(body, UiNodeKind::SettingRow, 0,
                                       static_cast<std::int16_t>(24 + i * 38U), 312, 41);
        b.Tree().Node(r).flags |= (i == cur) ? kFlagSelected : kFlagNone;
        b.SetTexts(r, rows[i].first, rows[i].second);
    }
    const NodeId pb = b.AddAbsolute(body, UiNodeKind::ProgressBar, 0, 180, 320, 36);
    auto& pn = b.Tree().Node(pb);
    pn.flags |= kFlagExpanded;
    pn.i0 = static_cast<std::int32_t>(std::min<std::uint32_t>(g_meshUi.dutyPermille, 10U));
    pn.i1 = 10;
    std::array<char, 20U> dBuf{};
    b.SetTexts(pb, "Duty cycle",
               foundation::BufferWriter{dBuf}
                   .write_u64(g_meshUi.dutyPermille / 10U)
                   .write(".")
                   .write_u64(g_meshUi.dutyPermille % 10U)
                   .write("% / 1.0%")
                   .view());
}

void ExecMeshOption(DesktopShell& shell, MeshChatController& mesh) noexcept
{
    const std::size_t p = g_meshUi.optionsCursor;
    g_meshUi.optionsOpen = false;
    if (p == 0U || p == 1U || p == 4U)
    {
        if (p == 1U)
        {
            (void)mesh.RecordTracerouteSummary(
                {true, true, mesh.ActiveProtocol(), 0xA1B2C3D4U, 142U, 26, 1U, 1U});
        }
        PushFeed(p == 0U ? "LOCAL · Ping" : (p == 1U ? "TRACE · K3PL" : "CHANNEL · QR"), "10:12",
                 p == 0U
                     ? "Ping sent on EU868 (3 nodes ACK)"
                     : (p == 1U ? "1 hop · RTT 142 ms · +6.5 dB" : "Public #0 PSK: AQ== EU868"));
        shell.SetActiveSubTab(kTabChats);
    }
    else if (p == 2U)
    {
        g_meshUi.channelTab = static_cast<std::uint8_t>((g_meshUi.channelTab + 1U) % 3U);
        (void)mesh.SelectThread(g_meshUi.channelTab %
                                std::max<std::size_t>(mesh.ThreadCount(), 1U));
        shell.SetActiveSubTab(kTabChats);
    }
    else
    {
        shell.SetActiveSubTab(p == 3U ? kTabNodes : kTabRadio);
        shell.SetActiveCursor(0U);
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
        g_meshUi.channelTab = static_cast<std::uint8_t>(next);
        shell.SetActiveCursor(next);
    }
    else if (ev.key == ShellKey::Enter)
    {
        if (const auto* th = mesh.ActiveThread(); th && !th->draftUtf8.view().empty())
        {
            const foundation::StaticString<64U> sent{th->draftUtf8.view()};
            std::array<std::uint8_t, 256U> wire{};
            (void)mesh.ComposeWireMessage(th->draftUtf8.view(), wire, nowMs);
            mesh.MarkActiveRead();
            PushFeed("YOU · Direct TX", "10:12", sent.view());
            g_meshUi.dutyPermille = std::min<std::uint32_t>(g_meshUi.dutyPermille + 1U, 10U);
        }
    }
    else if (const auto* th = mesh.ActiveThread(); th)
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
    g_meshUi = MeshUiOverlayState{};
    PushFeed("K3PL · 1 hop · +6.5 dB", "10:06", "Can you hear me from the ridge?");
    PushFeed("N7CW · Direct · +9.0 dB", "10:08", "Loud and clear at base camp.");
    PushFeed("K3PL · 1 hop · +6.5 dB", "10:10", "Relay is up. Switching to Ops.");
    auto* mesh = shell.EmplaceActiveState<MeshChatController>();
    (void)mesh->UpsertThread(0xA1B2C3D4U, MeshProtocolKind::MeshCore, "Public #0");
    (void)mesh->UpsertThread(0xD4C3B2A1U, MeshProtocolKind::Meshtastic, "Ops #1");
    SeedNode(*mesh, 0xA1B2C3D4U, MeshProtocolKind::MeshCore, "K3PL", NodeRole::Router, -74, 26, 1U,
             86U, true);
    SeedNode(*mesh, 0xB2C3D4E5U, MeshProtocolKind::MeshCore, "N7CW", NodeRole::Client, -64, 36, 0U,
             74U, true);
    SeedNode(*mesh, 0xC3D4E5F6U, MeshProtocolKind::MeshCore, "W6DX", NodeRole::Repeater, -88, 8, 1U,
             98U, false);
    SeedNode(*mesh, 0xD4C3B2A1U, MeshProtocolKind::Meshtastic, "K7MT", NodeRole::Client, -102, -18,
             2U, 42U, false);
}

void BuildMeshNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* mesh = shell.ActiveStateAs<MeshChatController>();
    if (!mesh)
    {
        return;
    }
    const std::uint8_t tab = shell.ActiveSubTab();
    tab == kTabNodes
        ? BuildNodesTab(shell, *mesh, b, body)
        : (tab == kTabRadio ? BuildRadioTab(shell, *mesh, b, body) : BuildChatsTab(*mesh, b, body));
    if (g_meshUi.optionsOpen)
    {
        AddPopupOverlay(b, body, kMeshOpts, g_meshUi.optionsCursor, 4, 177);
    }
}

void HandleMeshInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* mesh = shell.ActiveStateAs<MeshChatController>();
    if (!mesh)
    {
        return;
    }
    const auto k = ev.key;
    if (g_meshUi.optionsOpen)
    {
        (k == ShellKey::Back || k == ShellKey::Menu)
            ? static_cast<void>(g_meshUi.optionsOpen = false)
            : (k == ShellKey::Enter
                   ? ExecMeshOption(shell, *mesh)
                   : (k == ShellKey::Up || k == ShellKey::Down
                          ? static_cast<void>(
                                g_meshUi.optionsCursor =
                                    (g_meshUi.optionsCursor + (k == ShellKey::Up ? 6U : 1U)) % 7U)
                          : static_cast<void>(0)));
        return;
    }
    const std::uint8_t tab = shell.ActiveSubTab();
    if (k == ShellKey::Menu || (tab != kTabChats && k == ShellKey::Char && (ev.ascii | 32) == 'o'))
    {
        g_meshUi.optionsOpen = true;
    }
    else if (k == ShellKey::Left || k == ShellKey::Right)
    {
        shell.SetActiveSubTab(
            static_cast<std::uint8_t>((tab + (k == ShellKey::Left ? 2U : 1U)) % 3U));
        shell.SetActiveCursor(shell.ActiveSubTab() == kTabChats ? mesh->SelectedThreadIndex() : 0U);
    }
    else if (k == ShellKey::Tab)
    {
        (void)mesh->HotSwitchProtocol();
    }
    else if (tab == kTabNodes)
    {
        StepCursor(shell, k, std::max<std::size_t>(mesh->NodeCount(), 1U));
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
            (void)mesh->HotSwitchProtocol();
        }
        else
        {
            std::uint8_t* p = (cur == 1U)
                                  ? &g_meshUi.regionIdx
                                  : (cur == 2U ? &g_meshUi.presetIdx : &g_meshUi.txPowerIdx);
            *p = static_cast<std::uint8_t>((*p + 1U) % (cur == 1U ? 4U : 3U));
        }
    }
    else
    {
        HandleChatsInput(shell, *mesh, ev, nowMs);
    }
}

} // namespace gbx::apps::desktop_shell::views
