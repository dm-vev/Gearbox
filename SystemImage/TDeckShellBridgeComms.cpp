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

#include "TDeckBridgeInbox.hpp"
#include "TDeckMeshPort.hpp"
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

template <typename Interface, bridge::Type Type> class CachePort : public Interface
{
public:
    CachePort(ShellBridgeDeps& d, bridge::LiveInbox& inbox) noexcept
        : m_sc(d.storageClock)
        , m_bridge(d.bridgeSync)
        , m_inbox(inbox)
    {
    }
    [[nodiscard]] fnd::Status WriteCache(std::string_view path,
                                         std::span<const std::uint8_t> data) noexcept final
    {
        auto st = detail::WriteVfsFileHelper(m_sc, path, data);
        if (!st.is_ok())
        {
            m_inbox.RetryCache(Type);
        }
        return st;
    }
    [[nodiscard]] fnd::Expected<std::size_t> ReadCache(std::string_view path,
                                                       std::span<std::uint8_t> out) noexcept final
    {
        return detail::ReadByteFile(m_sc, path, out);
    }

protected:
    TDeckStorageClock& m_sc;
    TDeckBridgeSyncPump& m_bridge;
    bridge::LiveInbox& m_inbox;
};

class BridgeTelegramPort final
    : public CachePort<bridge::tg::ITelegramLivePort, bridge::Type::TelegramDigest>
{
public:
    using CachePort::CachePort;
    [[nodiscard]] fnd::Status EnqueueOutboxMessage(std::int64_t dialogId, std::int64_t messageId,
                                                   std::string_view textUtf8) noexcept override
    {
        return m_bridge.QueueTelegramReply(dialogId, messageId, textUtf8, m_bridge.NowMs());
    }
    fnd::Status EnqueueReply(std::int64_t dialog, std::int64_t id, std::string_view text,
                             std::int64_t reply) noexcept override
    {
        const auto remote = reply ? m_inbox.ReplyTarget(dialog, reply) : 0;
        if (reply && !remote)
            return fnd::StatusCode::NotFound;
        return m_bridge.QueueTelegramReply(dialog, id, text, m_bridge.NowMs(), remote);
    }
    bool HasMediaCache(std::uint64_t fileId) const noexcept override
    {
        fnd::StaticString<64U> path{"/sd/cache/tg_"};
        (void)path.append_unsigned(fileId);
        return m_sc.Vfs().Stat(path.view(), VfsStorageFileAdapter::SystemCaller()).has_value();
    }
};

class BridgeMailPort final : public CachePort<bridge::mail::IMailLivePort, bridge::Type::MailDigest>
{
public:
    using CachePort::CachePort;
    bool Cancel(std::uint32_t id) noexcept override { return m_bridge.CancelMail(id); }
    bool RequestSync() noexcept override
    {
        m_bridge.RequestSync();
        return true;
    }
    [[nodiscard]] fnd::Status EnqueueOutbox(const bridge::mail::QueuedMail& mail) noexcept override
    {
        return m_bridge.QueueMailDraft(mail.queueId, mail.recipient.view(), mail.subject.view(),
                                       mail.body.view(), m_bridge.NowMs());
    }
};

class BridgeRssPort final : public CachePort<bridge::rss::IRssLivePort, bridge::Type::RssItem>
{
public:
    using CachePort::CachePort;
    [[nodiscard]] fnd::Status RequestFeedRefresh(std::uint32_t feedId) noexcept override
    {
        return m_bridge.RequestRssRefresh(feedId);
    }
};

class BridgeAiPort final : public CachePort<bridge::ai::IAiLivePort, bridge::Type::AiChunk>
{
public:
    BridgeAiPort(ShellBridgeDeps& d, bridge::LiveInbox& inbox,
                 bridge::ai::AiSessionModel& model) noexcept
        : CachePort(d, inbox)
        , m_model(model)
    {
    }
    [[nodiscard]] fnd::Status DispatchPrompt(std::uint32_t promptId,
                                             bridge::ai::AiModelPreset preset,
                                             std::string_view text) noexcept override
    {
        return m_bridge.QueueAiPrompt(promptId, static_cast<std::uint8_t>(preset), text,
                                      m_bridge.NowMs());
    }
    [[nodiscard]] fnd::Status QueueOfflinePrompt(std::uint32_t promptId,
                                                 std::string_view text) noexcept override
    {
        return DispatchPrompt(promptId, m_model.GetModelPreset(), text);
    }

private:
    bridge::ai::AiSessionModel& m_model;
};

} // namespace

struct ShellBridgeCommsState
{
    bridge::LiveInbox inbox;
    apps::ai_assistant::AiSessionModel aiModel{};
    BridgeTelegramPort telegramPort;
    BridgeMailPort mailPort;
    detail::RadioMeshPort meshPort;
    BridgeRssPort rssPort;
    BridgeAiPort aiPort;

    apps::telegram_communicator::TelegramChatController telegramCtrl{};
    apps::mail_client::MailInboxModel mailModel{};
    apps::mesh_communicator::MeshChatController meshCtrl{};
    apps::rss_reader::RssFeedStore rssStore{};

    apps::telegram_communicator::TelegramLiveBinding telegram;
    apps::mail_client::MailLiveBinding mail;
    apps::mesh_communicator::MeshLiveBinding mesh;
    apps::rss_reader::RssLiveBinding rss;
    apps::ai_assistant::AiLiveBinding ai;

    explicit ShellBridgeCommsState(ShellBridgeDeps& d) noexcept
        : inbox(d)
        , telegramPort(d, inbox)
        , mailPort(d, inbox)
        , meshPort(d)
        , rssPort(d, inbox)
        , aiPort(d, inbox, aiModel)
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
    comms.meshPort.Start(comms.mesh);
    ctx.rss = &comms.rss;
    ctx.ai = &comms.ai;
    comms.inbox.Start(ctx);
}

void RefreshCommsBridge(ShellBridgeCommsState& comms, ds::DesktopShellLiveContext& ctx,
                        std::uint64_t nowMs) noexcept
{
    comms.inbox.Refresh(nowMs);
    comms.meshPort.Refresh(ctx, nowMs);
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
