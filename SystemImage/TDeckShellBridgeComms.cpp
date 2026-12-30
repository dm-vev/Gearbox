/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckShellBridgeComms.cpp
 *
 * Concrete zero-heap adapters for `telegram`, `mail`, `mesh`, `rss`, and `ai`
 * backed by `TDeckBridgeSyncPump`, `TDeckRadioAudioPump` (SX1262 LoRa), and
 * `VfsRouter` caches. Inbound bridge/mesh sync lives in `TDeckShellBridgeCommsSync.cpp`.
 */

#include "TDeckShellBridgeCommsState.hpp"

#include <new>

#include "gbx/Api/MeshRadio/MeshCoreCodec.hpp"
#include "gbx/Api/MeshRadio/MeshtasticCodec.hpp"

namespace gbx::system_image
{
namespace
{

namespace fnd = gbx::foundation;
namespace ds = gbx::apps::desktop_shell;
namespace mr = gbx::api::mesh_radio;

constexpr std::size_t AlignUp16(std::size_t n) noexcept
{
    return (n + 15U) & ~static_cast<std::size_t>(15U);
}

[[nodiscard]] fnd::Expected<std::size_t> ReadCacheFile(TDeckStorageClock& sc, std::string_view path,
                                                       std::span<std::uint8_t> out) noexcept
{
    std::size_t n = 0U;
    const auto st = detail::ReadVfsFileHelper(sc, path, out, n);
    return st.is_ok() ? fnd::Expected<std::size_t>{n} : fnd::unexpected(st);
}

class BridgeTelegramPort final : public apps::telegram_communicator::ITelegramLivePort
{
public:
    BridgeTelegramPort(TDeckStorageClock& sc, TDeckBridgeSyncPump& bridge) noexcept
        : m_sc(sc)
        , m_bridge(bridge)
    {
    }
    fnd::Status EnqueueOutboxMessage(std::int64_t dialogId, std::int64_t messageId,
                                     std::string_view textUtf8) noexcept override
    {
        return m_bridge.QueueTelegramReply(dialogId, messageId, textUtf8,
                                           m_sc.RtcAdapter().ReadMonotonicRtcUs() / 1000ULL);
    }
    fnd::Status WriteCache(std::string_view p, std::span<const std::uint8_t> d) noexcept override
    {
        return detail::WriteVfsFileHelper(m_sc, p, d);
    }
    fnd::Expected<std::size_t> ReadCache(std::string_view p,
                                         std::span<std::uint8_t> o) noexcept override
    {
        return ReadCacheFile(m_sc, p, o);
    }
    bool HasMediaCache(std::uint64_t fileId) const noexcept override
    {
        fnd::StaticString<64U> path{};
        (void)path.assign("/sd/cache/tg_");
        (void)path.append_unsigned(fileId);
        return m_sc.Vfs().Stat(path.view(), VfsStorageFileAdapter::SystemCaller()).has_value();
    }

private:
    TDeckStorageClock& m_sc;
    TDeckBridgeSyncPump& m_bridge;
};

class BridgeMailPort final : public apps::mail_client::IMailLivePort
{
public:
    BridgeMailPort(TDeckStorageClock& sc, TDeckBridgeSyncPump& bridge) noexcept
        : m_sc(sc)
        , m_bridge(bridge)
    {
    }
    fnd::Status EnqueueOutbox(const apps::mail_client::QueuedMail& mail) noexcept override
    {
        return m_bridge.QueueMailDraft(mail.queueId, mail.recipient.view(), mail.subject.view(),
                                       mail.body.view(), mail.queuedAtMs);
    }
    fnd::Status WriteCache(std::string_view p, std::span<const std::uint8_t> d) noexcept override
    {
        return detail::WriteVfsFileHelper(m_sc, p, d);
    }
    fnd::Expected<std::size_t> ReadCache(std::string_view p,
                                         std::span<std::uint8_t> o) noexcept override
    {
        return ReadCacheFile(m_sc, p, o);
    }

private:
    TDeckStorageClock& m_sc;
    TDeckBridgeSyncPump& m_bridge;
};

class RadioMeshPort final : public apps::mesh_communicator::IMeshLivePort
{
public:
    RadioMeshPort(TDeckStorageClock& sc, TDeckLiveServices& svc, TDeckRadioAudioPump& ra) noexcept
        : m_sc(sc)
        , m_svc(svc)
        , m_ra(ra)
    {
    }
    fnd::Status TransmitWire(mr::MeshProtocolKind proto,
                             std::span<const std::uint8_t> wireBytes) noexcept override
    {
        const std::uint64_t nowMs = m_sc.RtcAdapter().ReadMonotonicRtcUs() / 1000ULL;
        std::uint32_t dstNode = 0xFFFFFFFFU;
        std::string_view text{};
        std::uint8_t hops = 0U;
        if (proto == mr::MeshProtocolKind::MeshCore)
        {
            if (const auto env = mr::MeshCoreCodec::DecodeDirectWire(wireBytes, hops);
                env.has_value())
            {
                dstNode = (env->recipientNode32 != 0U) ? env->recipientNode32 : 0xFFFFFFFFU;
                text = env->TextView();
            }
        }
        else
        {
            mr::MeshtasticPacket pkt{};
            std::uint8_t port = 0U;
            if (const auto body = mr::MeshtasticCodec::DecodePortWire(wireBytes, pkt, port, hops);
                body.has_value() && port == mr::MeshtasticCodec::kPortTextMessage)
            {
                dstNode = (pkt.toNode != 0U) ? pkt.toNode : 0xFFFFFFFFU;
                text = std::string_view{reinterpret_cast<const char*>(body->data()), body->size()};
            }
        }
        if (text.empty())
        {
            text =
                std::string_view{reinterpret_cast<const char*>(wireBytes.data()), wireBytes.size()};
        }
        const auto q =
            m_svc.Mesh().QueueDirectTextForProtocol(proto, dstNode, text, false, 3U, nowMs);
        return q.has_value() ? fnd::Status::ok() : q.error();
    }
    fnd::Status NotifyProtocolSwitch(mr::MeshProtocolKind nextProto) noexcept override
    {
        return m_ra.SwitchMeshProtocol(nextProto, m_sc.RtcAdapter().ReadMonotonicRtcUs() / 1000ULL);
    }
    fnd::Status WriteCache(std::string_view p, std::span<const std::uint8_t> d) noexcept override
    {
        return detail::WriteVfsFileHelper(m_sc, p, d);
    }
    fnd::Expected<std::size_t> ReadCache(std::string_view p,
                                         std::span<std::uint8_t> o) noexcept override
    {
        return ReadCacheFile(m_sc, p, o);
    }
    fnd::Status QueueOutbox(mr::MeshProtocolKind /*proto*/,
                            std::span<const std::uint8_t> wireBytes) noexcept override
    {
        return detail::WriteVfsFileHelper(m_sc, "/sd/outbox/mesh_pending.bin", wireBytes);
    }

private:
    TDeckStorageClock& m_sc;
    TDeckLiveServices& m_svc;
    TDeckRadioAudioPump& m_ra;
};

class BridgeRssPort final : public apps::rss_reader::IRssLivePort
{
public:
    BridgeRssPort(TDeckStorageClock& sc, TDeckBridgeSyncPump& bridge) noexcept
        : m_sc(sc)
        , m_bridge(bridge)
    {
    }
    fnd::Status RequestFeedRefresh(std::uint32_t feedId) noexcept override
    {
        return m_bridge.RequestRssRefresh(feedId);
    }
    fnd::Status WriteCache(std::string_view p, std::span<const std::uint8_t> d) noexcept override
    {
        return detail::WriteVfsFileHelper(m_sc, p, d);
    }
    fnd::Expected<std::size_t> ReadCache(std::string_view p,
                                         std::span<std::uint8_t> o) noexcept override
    {
        return ReadCacheFile(m_sc, p, o);
    }

private:
    TDeckStorageClock& m_sc;
    TDeckBridgeSyncPump& m_bridge;
};

class BridgeAiPort final : public apps::ai_assistant::IAiLivePort
{
public:
    BridgeAiPort(TDeckStorageClock& sc, TDeckBridgeSyncPump& bridge) noexcept
        : m_sc(sc)
        , m_bridge(bridge)
    {
    }
    fnd::Status DispatchPrompt(std::uint32_t promptId, apps::ai_assistant::AiModelPreset preset,
                               std::string_view text) noexcept override
    {
        return m_bridge.QueueAiPrompt(promptId, static_cast<std::uint8_t>(preset), text,
                                      m_sc.RtcAdapter().ReadMonotonicRtcUs() / 1000ULL);
    }
    fnd::Status QueueOfflinePrompt(std::uint32_t promptId, std::string_view text) noexcept override
    {
        return m_bridge.QueueAiPrompt(promptId, 0U, text,
                                      m_sc.RtcAdapter().ReadMonotonicRtcUs() / 1000ULL);
    }
    fnd::Status WriteCache(std::string_view p, std::span<const std::uint8_t> d) noexcept override
    {
        return detail::WriteVfsFileHelper(m_sc, p, d);
    }
    fnd::Expected<std::size_t> ReadCache(std::string_view p,
                                         std::span<std::uint8_t> o) noexcept override
    {
        return ReadCacheFile(m_sc, p, o);
    }

private:
    TDeckStorageClock& m_sc;
    TDeckBridgeSyncPump& m_bridge;
};

struct CommsPortBundle
{
    BridgeTelegramPort telegramPort;
    BridgeMailPort mailPort;
    RadioMeshPort meshPort;
    BridgeRssPort rssPort;
    BridgeAiPort aiPort;
    ShellBridgeCommsState state;

    explicit CommsPortBundle(ShellBridgeDeps& d) noexcept
        : telegramPort(d.storageClock, d.bridgeSync)
        , mailPort(d.storageClock, d.bridgeSync)
        , meshPort(d.storageClock, d.services, d.radioAudio)
        , rssPort(d.storageClock, d.bridgeSync)
        , aiPort(d.storageClock, d.bridgeSync)
        , state(d, telegramPort, mailPort, meshPort, rssPort, aiPort)
    {
    }
};

} // namespace

namespace detail
{

std::size_t CommsBridgeRequiredBytes() noexcept
{
    return AlignUp16(sizeof(CommsPortBundle));
}

ShellBridgeCommsState* PlacementInitCommsBridge(std::span<std::uint8_t> arena,
                                                ShellBridgeDeps& deps) noexcept
{
    if (arena.size() < sizeof(CommsPortBundle))
    {
        return nullptr;
    }
    auto* bundle = new (arena.data()) CommsPortBundle(deps);
    AttachCommsInbound(bundle->state, deps.bridgeSync);
    return &bundle->state;
}

void PopulateCommsBridgeContext(ShellBridgeCommsState& comms,
                                ds::DesktopShellLiveContext& ctx) noexcept
{
    ctx.telegram = &comms.telegram;
    ctx.mail = &comms.mail;
    ctx.mesh = &comms.mesh;
    ctx.rss = &comms.rss;
    ctx.ai = &comms.ai;
}

void DestroyCommsBridge(ShellBridgeCommsState* comms) noexcept
{
    if (comms != nullptr)
    {
        comms->bridgeSync.AttachInboundCallback(nullptr, nullptr);
        comms->~ShellBridgeCommsState();
    }
}

} // namespace detail
} // namespace gbx::system_image
