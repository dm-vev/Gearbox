// Gearbox6 OS — render measured node telemetry.
#pragma once
#include "DesktopShellMeshState.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
namespace gbx::apps::desktop_shell::views::mesh_detail
{
using namespace api::user_interface::tree;
using namespace api::graphics::e72;
inline void BuildNodesTab(const DesktopShell& shell, const MeshViewState& st, UiBuilder& b,
                          NodeId body) noexcept
{
    const auto* ctx = shell.LiveContext();
    const bool isLive = (ctx != nullptr && ctx->mesh != nullptr);
    auto& nodes = st.nodes;
    const auto count = st.Controller().SnapshotFilteredNodes(nodes);
    if (isLive && count == 0U)
    {
        const NodeId r = b.AddNode(body, UiNodeKind::Label, 40, UiSizeMode::Fixed);
        b.Tree().Node(r).align = E72TextAlign::Center;
        b.SetTexts(r, shell.Tr("No LoRa nodes heard", "Нет LoRa узлов"));
        return;
    }
    const std::size_t cur = count ? std::min(shell.ActiveCursor(), count - 1U) : 0U;
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    b.Tree().Node(list).wMode = UiSizeMode::Fixed;
    b.Tree().Node(list).fixedW = 310;
    const auto first = cur >= kMaxNodes ? cur - kMaxNodes + 1U : 0U;
    for (std::size_t i = first; i < count && i < first + kMaxNodes; ++i)
    {
        const NodeRecord& n = nodes[i];
        const NodeId r = b.AddNode(list, UiNodeKind::ListRow, 41, UiSizeMode::Fixed);
        if (r == kInvalidNode)
        {
            continue;
        }
        auto& rn = b.Tree().Node(r);
        rn.icon =
            (n.role == NodeRole::Router)
                ? E72IconId::Mesh
                : ((n.role == NodeRole::Repeater) ? E72IconId::Internet : E72IconId::ChatIcon);
        rn.iconSize = E72IconSize::S24, rn.font = E72FontFace::Bold14, rn.i0 = rn.i1 = 1;
        rn.flags |= (i == cur) ? kFlagSelected : kFlagNone;
        std::array<char, 16U> idBuf{};
        const SV call = n.short_name.empty() ? foundation::BufferWriter{idBuf}
                                                   .write_u64(n.identity.node_number_32().raw())
                                                   .view()
                                             : n.short_name.view();
        const SV roleStr = (n.role == NodeRole::Router)
                               ? "Router"
                               : ((n.role == NodeRole::Repeater) ? "Relay" : "Client");
        std::array<char, 24U> dBuf{};
        const SV dist = isLive ? foundation::BufferWriter{dBuf}
                                     .write_i64(n.last_rssi_dbm)
                                     .write(" dBm · ")
                                     .write_u64(n.hops_away)
                                     .write(" hop")
                                     .view()
                               : (call == "K3PL"   ? "1.4 km · 2m"
                                  : call == "N7CW" ? "620 m · 4m"
                                  : call == "W6DX" ? "3.2 km · 7m"
                                                   : "5.8 km · 13m");
        std::array<char, 28U> tBuf{};
        std::array<char, 36U> sBuf{};
        foundation::BufferWriter sw{sBuf};
        // NOLINTNEXTLINE(bugprone-signed-char-misuse,cert-str34-c)
        const std::int32_t q = n.last_snr_quarter_db, aq = (q >= 0) ? q : -q;
        sw.write(q >= 0 ? "+" : "-")
            .write_i64(aq / 4)
            .write(std::array<SV, 4>{".0 dB", ".25 dB", ".5 dB", ".75 dB"}[aq % 4]);
        if (n.battery.has_value())
        {
            sw.write(" · ").write_u64(n.battery->charge_percent).write("%");
        }
        b.SetTexts(r, foundation::BufferWriter{tBuf}.write(call).write("  ").write(roleStr).view(),
                   dist, sw.view());
    }
    AddAppScrollbar(b, body, 46, 166, kMaxNodes, count, first);
}

} // namespace gbx::apps::desktop_shell::views::mesh_detail
