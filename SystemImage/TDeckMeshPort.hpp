#pragma once

#include "TDeckBridgeIndex.hpp"
#include "TDeckMeshQueue.hpp"
#include "TDeckShellBridge.hpp"
#include "gbx/Applications/MeshCommunicator/MeshLiveBinding.hpp"
#include "gbx/Foundation/Format.hpp"
#include <memory>

namespace gbx::system_image::detail
{
namespace mr = api::mesh_radio;
namespace fnd = foundation;
namespace ds = apps::desktop_shell;

class RadioMeshPort final : public apps::mesh_communicator::IMeshLivePort
{
    struct Pending
    {
        std::uint32_t daemonId{};
        std::uint32_t uiId{};
        std::uint32_t target{};
        mr::MeshProtocolKind protocol{};
        std::uint64_t sentMs{};
    };

public:
    explicit RadioMeshPort(ShellBridgeDeps& deps) noexcept
        : m_sc(deps.storageClock)
        , m_daemon(deps.services.Mesh())
        , m_ra(deps.radioAudio)
        , m_scratch(std::span{deps.psramWorkspace.audioStreamScratch}.subspan(
              bridge::BridgeCache::kOffset, kCheckpointBytes))
    {
    }

    fnd::Status TransmitWire(mr::MeshProtocolKind proto,
                             std::span<const std::uint8_t> wire) noexcept override
    {
        std::uint8_t hops = 0U, port = 0U;
        if (proto == mr::MeshProtocolKind::MeshCore)
        {
            const auto env = mr::MeshCoreCodec::DecodeDirectWire(wire, hops);
            if (env.has_value() && !env->IsAck() && env->senderNode32 == m_daemon.LocalNodeNumber())
            {
                return Submit(proto, env->packetId, env->recipientNode32, env->TextView(),
                              env->WantAck(), 3U);
            }
        }
        else if (proto == mr::MeshProtocolKind::Meshtastic)
        {
            mr::MeshtasticPacket pkt{};
            const auto body = mr::MeshtasticCodec::DecodePortWire(wire, pkt, port, hops);
            if (body.has_value() && port == mr::MeshtasticCodec::kPortTextMessage &&
                pkt.fromNode == m_daemon.LocalNodeNumber())
            {
                return Submit(proto, pkt.packetId, pkt.toNode,
                              {reinterpret_cast<const char*>(body->data()), body->size()},
                              pkt.flags.wantAck, pkt.flags.hopLimit);
            }
        }
        return fnd::StatusCode::MalformedPayload;
    }

    fnd::Status NotifyProtocolSwitch(mr::MeshProtocolKind next) noexcept override
    {
        const auto st = m_ra.SwitchMeshProtocol(next, m_nowMs);
        if (st.is_ok())
            m_replay.m_checkQueue = true;
        m_dirty |= st.is_ok();
        return st;
    }

    fnd::Status WriteCache(std::string_view path,
                           std::span<const std::uint8_t> data) noexcept override
    {
        return WriteVfsFileHelper(m_sc, path, data);
    }

    fnd::Expected<std::size_t> ReadCache(std::string_view path,
                                         std::span<std::uint8_t> out) noexcept override
    {
        return ReadByteFile(m_sc, path, out);
    }

    void Changed() noexcept override { m_dirty = true; }
    fnd::Status QueueOutbox(mr::MeshProtocolKind protocol,
                            std::span<const std::uint8_t> wire) noexcept override
    {
        MeshQueue queue{m_sc, m_cache, protocol};
        const auto st = queue.Load();
        m_replay.m_checkQueue = true;
        return st.is_ok() ? queue.Push(wire) : st;
    }

    void Start(apps::mesh_communicator::MeshLiveBinding& binding) noexcept
    {
        auto& ctrl = binding.Controller();
        if (m_loaded)
        {
            return;
        }
        m_loaded = true;
        (void)binding.LoadState(std::span{m_cache}.first(kCheckpointBytes));
        ctrl.SetLocalNodeNumber(m_daemon.LocalNodeNumber());
        (void)ctrl.UpsertThread(mr::kBroadcastNodeNumber32, mr::MeshProtocolKind::MeshCore,
                                "Public MC");
        (void)ctrl.UpsertThread(mr::kBroadcastNodeNumber32, mr::MeshProtocolKind::Meshtastic,
                                "Public MT");
    }

    void Refresh(ds::DesktopShellLiveContext& ctx, std::uint64_t nowMs) noexcept
    {
        m_nowMs = nowMs;
        auto& ctrl = ctx.mesh->Controller();
        if (!m_ra.TryWithRadio(
                [&]() noexcept
                {
                    ctx.meshReceiving = m_ra.RadioReady();
                    if (m_errors != m_ra.RadioErrors())
                    {
                        m_errors = m_ra.RadioErrors();
                        (void)ctx.meshStatus.assign("Radio timeout or I/O error");
                        ctx.meshChanged = true;
                    }
                    const auto stats = m_daemon.Telemetry(nowMs);
                    ctx.airtimeMs = stats.rollingTxAirtimeMs;
                    ctx.budgetMs = stats.remainingTxBudgetMs;
                    ctx.radio.preset = m_daemon.ActivePreset();
                    if (stats.directoryNodeCount != m_nodeCount ||
                        stats.rxFramesAccepted != m_accepted)
                    {
                        ImportNodes(ctx, ctrl);
                        m_nodeCount = stats.directoryNodeCount;
                        m_accepted = stats.rxFramesAccepted;
                    }
                    Ingest(ctx, ctrl);
                    mr::DeliveryReceipt receipt{};
                    for (unsigned i = 0U; i < 8U && m_daemon.PopReceipt(receipt); ++i)
                    {
                        if (!m_replay.Observe(receipt))
                            Complete(ctx, ctrl, receipt);
                    }
                }))
        {
            return;
        }
        m_replay.Replay([this](auto p, auto frame) noexcept { return TransmitWire(p, frame); },
                        nowMs, m_sc, m_cache, ctx, ctx.mesh->Controller().ActiveProtocol());

        mr::DeliveryReceipt expired{};
        for (unsigned i = 0U;
             i < 8U && ctrl.PollAckRetry(nowMs, expired) != mr::AckPollAction::None; ++i)
        {
        }
        for (auto& entry : m_pending)
        {
            if (entry.daemonId && nowMs >= entry.sentMs && nowMs - entry.sentMs >= 15000U)
            {
                Report(ctx, entry, "Timeout", 0U);
                entry = {};
            }
        }
        if (m_dirty && nowMs >= m_retryMs)
        {
            const auto cache = std::span{m_cache};
            m_dirty = !ctx.mesh->SaveState(cache.first(kCheckpointBytes), m_scratch).is_ok();
            m_retryMs = m_dirty ? nowMs + 5000U : 0U;
            if (m_dirty)
                (void)ctx.meshStatus.assign("Radio cache write failed");
        }
    }

private:
    fnd::Status Submit(mr::MeshProtocolKind proto, std::uint32_t uiId, std::uint32_t target,
                       std::string_view text, bool wantAck, std::uint8_t hopLimit) noexcept
    {
        const auto lock = m_ra.LockRadio();
        if (!m_ra.RadioReady() || proto != m_daemon.ActiveProtocol())
        {
            return fnd::StatusCode::DeviceOffline;
        }
        Pending* slot = nullptr;
        if (m_replay.m_submitting)
        {
            m_replay.m_target = target;
            m_replay.m_needsAck = wantAck && target != mr::kBroadcastNodeNumber32;
        }
        else if (wantAck && target != mr::kBroadcastNodeNumber32)
        {
            for (auto& entry : m_pending)
            {
                if (!entry.daemonId)
                {
                    slot = &entry;
                    break;
                }
            }
            if (!slot)
                return fnd::StatusCode::QueueFull;
        }
        const auto sent =
            m_daemon.QueueDirectTextForProtocol(proto, target, text, wantAck, hopLimit, m_nowMs,
                                                m_replay.m_submitting ? m_replay.m_packet : 0);
        if (!sent.has_value())
        {
            return sent.error();
        }
        if (slot)
            *slot = {sent->raw(), uiId, target, proto, m_nowMs};
        m_dirty = true;
        return fnd::Status::ok();
    }

    void ImportNodes(ds::DesktopShellLiveContext& ctx,
                     apps::mesh_communicator::MeshChatController& ctrl) noexcept
    {
        // Snapshot and checkpoint never overlap. Both run on Core 0.
        const auto nodes = m_daemon.NodeDirectory().Records();
        const auto count = nodes.size();
        ctx.meshHeardMs = 0;
        ctx.meshRssiDbm = 0;
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto& node = nodes[i];
            // MeshDaemon timestamps received frames with monotonic seconds.
            const auto heard = node.last_heard_utc.unix_seconds;
            if (node.protocol == m_daemon.ActiveProtocol() && heard >= 0 &&
                static_cast<std::uint64_t>(heard) <= m_nowMs / 1000U &&
                static_cast<std::uint64_t>(heard) * 1000U >= ctx.meshHeardMs &&
                node.last_rssi_dbm > -140 && node.last_rssi_dbm < 0)
            {
                ctx.meshHeardMs = static_cast<std::uint64_t>(heard) * 1000U;
                ctx.meshRssiDbm = node.last_rssi_dbm;
            }
            if (!ctrl.UpsertNode(node).has_value())
            {
                (void)ctx.meshStatus.assign("Node import failed");
            }
        }

        ctx.meshChanged = true;
        m_dirty = true;
    }

    void Ingest(ds::DesktopShellLiveContext& ctx,
                apps::mesh_communicator::MeshChatController& ctrl) noexcept
    {
        environment::mesh_radio_service::MeshReceivedText msg{};
        for (unsigned i = 0U; i < 4U && m_daemon.PopReceivedMessage(msg); ++i)
        {
            const auto* node =
                m_daemon.NodeDirectory().FindByNodeNumber32(mr::NodeNumber32{msg.senderNode32});
            fnd::StaticString<32U> title{"Node "};
            (void)title.append_unsigned(msg.senderNode32);
            if (node)
            {
                if (!node->short_name.empty())
                {
                    (void)title.assign(node->short_name.view());
                }
            }
            std::array<std::uint8_t, 256U> wire{};
            const auto text = msg.utf8Text.view();
            const auto local =
                msg.broadcast ? mr::kBroadcastNodeNumber32 : m_daemon.LocalNodeNumber();
            const auto n =
                msg.protocol == mr::MeshProtocolKind::MeshCore
                    ? mr::MeshCoreCodec::EncodeDirectWire(msg.senderNode32, local, msg.packetId,
                                                          text, msg.wantAck, false, wire)
                    : mr::MeshtasticCodec::EncodePortWire(
                          msg.senderNode32, local, msg.packetId, 3U, msg.wantAck,
                          mr::MeshtasticCodec::kPortTextMessage,
                          {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, true,
                          wire);
            if (!n.has_value() ||
                (!msg.broadcast &&
                 !ctrl.UpsertThread(msg.senderNode32, msg.protocol, title.view()).is_ok()) ||
                !ctrl.IngestWireMessage(msg.protocol, {wire.data(), *n}, m_nowMs).has_value())
            {
                (void)ctx.meshStatus.assign("RX failed or thread list full");
            }
            else
                ++ctx.bridgeStatus.commsVersion;
            m_dirty = true;
            ctx.meshChanged = true;
        }
    }

    void Complete(ds::DesktopShellLiveContext& ctx,
                  apps::mesh_communicator::MeshChatController& ctrl,
                  const mr::DeliveryReceipt& receipt) noexcept
    {
        for (auto& entry : m_pending)
        {
            if (entry.daemonId != receipt.packet_id.raw() || entry.protocol != receipt.protocol)
            {
                continue;
            }
            if (receipt.is_confirmed_delivered())
            {
                if (entry.target == mr::kBroadcastNodeNumber32 ||
                    receipt.reporting_node.node_number_32().raw() != entry.target)
                {
                    return;
                }
                (void)ctrl.AcknowledgePacket(entry.uiId, receipt.reporting_node,
                                             receipt.ack_rssi_dbm, receipt.ack_snr_quarter_db,
                                             m_nowMs);
                Report(ctx, entry, "Receipt", receipt.round_trip_time_ms);
            }
            else
            {
                Report(ctx, entry, "Timeout", 0U);
            }
            entry = {};
            return;
        }
    }

    static void Report(ds::DesktopShellLiveContext& ctx, const Pending& entry,
                       std::string_view result, std::uint32_t elapsed) noexcept
    {
        std::array<char, 64U> buf{};
        fnd::BufferWriter w{buf};
        w.write(result).write(" #").write_u64(entry.uiId).write(" to ").write_u64(entry.target);
        if (result == "Receipt")
        {
            w.write(" ").write_u64(elapsed).write(" ms");
        }
        (void)ctx.meshStatus.assign(w.view());
        ctx.meshChanged = true;
    }
    TDeckStorageClock& m_sc;
    environment::mesh_radio_service::MeshDaemon& m_daemon;
    TDeckRadioAudioPump& m_ra;
    std::array<Pending, mr::AckTracker::kCapacity> m_pending{};
    static constexpr std::size_t kCheckpointBytes = 11264U;
    std::array<std::uint8_t, kCheckpointBytes> m_cache{};
    // Core 0 serializes app and radio checkpoints. Their encoding workspaces never overlap in time.
    std::span<std::uint8_t> m_scratch;
    std::uint64_t m_accepted{};
    std::uint16_t m_nodeCount{};
    std::uint32_t m_errors{};
    bool m_loaded{};
    std::uint64_t m_nowMs{}, m_retryMs{};
    bool m_dirty{};
    MeshReplay m_replay{};
};
} // namespace gbx::system_image::detail
