/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckShellBridgeComms.cpp
 *
 * Concrete zero-heap adapters for `telegram`, `mail`, `mesh`, `rss`, and `ai`
 * backed by `TDeckBridgeSyncPump` (`198.244.165.114:8443`), `TDeckRadioAudioPump`
 * (SX1262 LoRa), and `VfsRouter` caches.
 */

#include "TDeckShellBridge.hpp"

#include <new>

#include "gbx/Applications/AiAssistant/AiLiveBinding.hpp"
#include "gbx/Applications/MailClient/MailLiveBinding.hpp"
#include "gbx/Applications/MeshCommunicator/MeshLiveBinding.hpp"
#include "gbx/Applications/RssReader/RssLiveBinding.hpp"
#include "gbx/Applications/TelegramCommunicator/TelegramLiveBinding.hpp"

namespace gbx::system_image
{
namespace
{

namespace fnd = gbx::foundation;
namespace ds = gbx::apps::desktop_shell;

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
    fnd::Status TransmitWire(api::mesh_radio::MeshProtocolKind proto,
                             std::span<const std::uint8_t> wireBytes) noexcept override
    {
        const std::uint64_t nowMs = m_sc.RtcAdapter().ReadMonotonicRtcUs() / 1000ULL;
        const std::string_view text{reinterpret_cast<const char*>(wireBytes.data()),
                                    wireBytes.size()};
        const auto q =
            m_svc.Mesh().QueueDirectTextForProtocol(proto, 0xFFFFFFFFU, text, false, 3U, nowMs);
        return q.has_value() ? fnd::Status::ok() : q.error();
    }
    fnd::Status NotifyProtocolSwitch(api::mesh_radio::MeshProtocolKind nextProto) noexcept override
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
    fnd::Status QueueOutbox(api::mesh_radio::MeshProtocolKind /*proto*/,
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

} // namespace

struct ShellBridgeCommsState
{
    BridgeTelegramPort telegramPort;
    BridgeMailPort mailPort;
    RadioMeshPort meshPort;
    BridgeRssPort rssPort;
    BridgeAiPort aiPort;

    apps::telegram_communicator::TelegramChatController telegramCtrl{};
    apps::mail_client::MailInboxModel mailModel{};
    apps::mesh_communicator::MeshChatController meshCtrl{};
    apps::rss_reader::RssFeedStore rssStore{};
    apps::ai_assistant::AiSessionModel aiModel{};

    apps::telegram_communicator::TelegramLiveBinding telegram;
    apps::mail_client::MailLiveBinding mail;
    apps::mesh_communicator::MeshLiveBinding mesh;
    apps::rss_reader::RssLiveBinding rss;
    apps::ai_assistant::AiLiveBinding ai;

    explicit ShellBridgeCommsState(ShellBridgeDeps& d) noexcept
        : telegramPort(d.storageClock, d.bridgeSync)
        , mailPort(d.storageClock, d.bridgeSync)
        , meshPort(d.storageClock, d.services, d.radioAudio)
        , rssPort(d.storageClock, d.bridgeSync)
        , aiPort(d.storageClock, d.bridgeSync)
        , telegram(telegramCtrl, telegramPort)
        , mail(mailModel, mailPort)
        , mesh(meshCtrl, meshPort)
        , rss(rssStore, rssPort)
        , ai(aiModel, aiPort)
    {
    }
};

namespace detail
{

std::size_t CommsBridgeRequiredBytes() noexcept
{
    return AlignUp16(sizeof(ShellBridgeCommsState));
}

ShellBridgeCommsState* PlacementInitCommsBridge(std::span<std::uint8_t> arena,
                                                ShellBridgeDeps& deps) noexcept
{
    return (arena.size() >= sizeof(ShellBridgeCommsState)) ? new (arena.data())
                                                                 ShellBridgeCommsState(deps)
                                                           : nullptr;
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
        comms->~ShellBridgeCommsState();
    }
}

} // namespace detail
} // namespace gbx::system_image
