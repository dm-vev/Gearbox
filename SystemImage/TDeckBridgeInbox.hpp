// Gearbox6 OS — inbound Telegram, Mail, RSS and AI reconciliation on Core 0.
#pragma once
#include "TDeckOutboxRecovery.hpp"
#include "gbx/Api/Companion/BridgeMessageCodec.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/Crc32.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::system_image::bridge
{
class LiveInbox final : public Inbox, private svc::ISyncFileStore
{
    using Codec = cmp::BridgeMessageCodec;

public:
    explicit LiveInbox(ShellBridgeDeps& deps) noexcept
        : m_pump(deps.bridgeSync)
        , m_cache(deps)
        , m_sc(deps.storageClock)
        , m_scratch(std::span{deps.psramWorkspace.audioStreamScratch}.subspan(BridgeCache::kOffset,
                                                                              BridgeCache::kSize))
    {
    }
    ~LiveInbox() override { m_pump.AttachInbox(nullptr); }
    void Start(Context& ctx) noexcept
    {
        if (m_ctx)
            return;
        m_ctx = &ctx;
        m_cache.Restore(ctx);
        ctx.telegram->Controller().CloseDialog();
        m_pump.AttachInbox(this);
        // Cache and queue operations are synchronous and serialized on Core 0.
        static_assert(svc::OfflineOutboxStore::kMaxCheckpointBytes +
                          svc::OfflineOutboxStore::kMaxSerializedPayloadBytes <=
                      BridgeCache::kSize);
        m_pump.BindOutbox(*this, m_scratch);
    }
    bool FlushCache() noexcept override { return m_cache.Flush(); }
    void OutboxRestored(const svc::OfflineOutboxStore& store) noexcept override
    {
        RecoverOutbox(*m_ctx, m_cache, store);
    }
    void Refresh(std::uint64_t now) noexcept
    {
        auto& session = m_ctx->ai->Model();
        session.SetOnline(m_pump.IsBridgeConnected());
        m_cache.Retry(now);
    }
    std::uint64_t Cursor(Type type) const noexcept override { return m_cache.Cursor(type); }
    std::uint64_t ReplyTarget(std::int64_t dialog, std::int64_t local) const noexcept
    {
        for (const auto& row : m_cache.index.messages.rows)
            if (row.owner == static_cast<std::uint64_t>(dialog) &&
                row.local == static_cast<std::uint64_t>(local))
                return row.remote;
        return 0;
    }
    void Report(Text message) noexcept override { m_cache.Notify(message); }
    std::uint64_t Position(Type type) const noexcept override { return m_cache.Position(type); }
    void RetryCache(Type type) noexcept { m_cache.Changed(type); }
    std::uint64_t RemoteFeed(std::uint32_t local) const noexcept override
    {
        for (const auto& row : m_cache.index.feeds.rows)
        {
            if (row.local == local)
            {
                return row.remote;
            }
        }
        return 0;
    }
    Subscription NextChange() const noexcept override
    {
        const auto& store = m_ctx->rss->Store();
        for (const auto& row : m_cache.index.feeds.rows)
        {
            if (row.local && !store.FindFeed(row.local))
            {
                return {static_cast<std::uint32_t>(row.local), row.remote, {}};
            }
        }
        for (std::size_t i = 0; i < store.FeedCount(); ++i)
        {
            const auto& feed = *store.FeedAt(i);
            if (!RemoteFeed(feed.feedId) && !feed.url.view().starts_with("bridge:"))
            {
                return {feed.feedId, 0, feed.url.view()};
            }
        }
        return {};
    }
    [[nodiscard]] Status Receive(Request& q, Bytes payload, std::uint64_t now) noexcept override
    {
        Digests digests{m_ctx, m_cache.index};
        Status st = Code::ProtocolError;
        if (q.data == Type::TelegramDigest)
        {
            st = digests.Telegram(q, payload);
        }
        else if (q.data == Type::MailDigest)
        {
            st = digests.Mail(q, payload);
        }
        else if (q.data == Type::RssItem)
        {
            st = digests.Rss(q, payload);
        }
        else if (q.data == Type::AiChunk)
        {
            st = Ai(q, payload, now);
        }
        if (st.is_ok())
        {
            m_cache.Changed(q.data);
        }
        else
        {
            m_cache.Notify("Sync data rejected");
        }
        return st;
    }
    [[nodiscard]] Status Complete(const Request& q, const Ack& ack,
                                  std::uint64_t now) noexcept override
    {
        auto& index = m_cache.index;
        if (q.data == Type::TelegramDigest)
        {
            index.telegramCursor = ack.cursor ? ack.cursor : q.cursor;
            if (ack.next != UINT64_MAX)
                index.telegramPosition = ack.next;
            if (q.count)
            {
                m_cache.Changed(q.data);
            }
        }
        else if (q.data == Type::MailDigest)
        {
            index.mailCursor = q.cursor;
            if (q.count)
            {
                m_cache.Changed(q.data);
            }
        }
        else if (q.data == Type::RssItem && !q.target && ack.next != UINT64_MAX && q.count)
        {
            index.rssPosition = ack.next;
            m_cache.Changed(Type::RssItem);
        }
        else if (q.op == "rss_add_feed")
        {
            Digests{m_ctx, index}.MapFeed(q.localFeed, ack.remote);
            m_cache.Changed(Type::RssItem);
        }
        else if (q.op == "rss_remove_feed")
        {
            for (auto& row : index.feeds.rows)
            {
                if (row.local == q.localFeed)
                {
                    row = {};
                }
            }
            m_cache.Changed(Type::RssItem);
        }
        else if (q.op == "tg_send" || q.op == "mail_send")
        {
            ReconcileReceipt(q, ack, now);
        }
        else if (q.data == Type::AiChunk)
        {
            if (auto st = m_ctx->ai->Model().FinishAssistantStream(); !st.is_ok())
            {
                return st;
            }
            m_ctx->ai->Model().SetAwaitingReply(false);
            m_cache.Notify({});
            m_cache.Changed(Type::AiChunk);
        }
        if (!q.entry)
            (void)m_cache.Flush();
        return Status::ok();
    }
    void Failed(const Request& q) noexcept override
    {
        if (q.data == Type::AiChunk)
        {
            auto& model = m_ctx->ai->Model();
            (void)model.CancelActiveStream();
            if (!m_cache.Pending(q.entry))
            {
                if (const auto* prompt = model.PendingPrompt();
                    prompt && prompt->promptId == q.target)
                    (void)model.DrainNextQueuedPrompt(nullptr);
                model.SetAwaitingReply(m_cache.HasPrompt());
            }
            m_cache.Changed(Type::AiChunk);
        }
        if (q.op == "tg_send")
        {
            (void)m_ctx->telegram->Controller().UpdateReceipt(
                q.target, m_cache.Pending(q.entry) ? tg::DeliveryReceipt::QueuedOffline
                                                   : tg::DeliveryReceipt::Failed);
            m_cache.Changed(Type::TelegramDigest);
        }
        m_cache.Notify(q.data == Type::AiChunk ? "AI reply failed" : "Bridge request failed");
    }

private:
    void ReconcileReceipt(const Request& q, const Ack& ack, std::uint64_t now) noexcept
    {
        auto& index = m_cache.index;
        if (q.op == "tg_send")
        {
            auto& ctrl = m_ctx->telegram->Controller();
            const auto* msg = ctrl.FindMessage(q.target);
            if (msg && msg->outgoing)
            {
                if (!ctrl.UpdateReceipt(q.target, tg::DeliveryReceipt::Delivered).is_ok())
                    Report("Receipt update failed");
                if (ack.remote)
                {
                    Digests{m_ctx, index}.MapMessage(static_cast<std::uint64_t>(msg->dialogId),
                                                     ack.remote, q.target);
                }
                m_cache.Changed(Type::TelegramDigest);
            }
            else
                Report("Sent message missing");
        }
        else if (q.op == "mail_send")
        {
            auto& model = m_ctx->mail->Model();
            const auto id = static_cast<std::uint32_t>(q.target);
            if (!model.HasQueued(id) || !model.ReserveInboxSlot() ||
                !model.MarkQueuedSent(id, now).is_ok())
            {
                (void)model.RemoveQueued(id);
                Report("Mail sent, cache full");
            }
            m_cache.Changed(Type::MailDigest);
        }
    }
    [[nodiscard]] Status Ai(Request& q, Bytes payload, std::uint64_t now) noexcept
    {
        const auto chunk = Codec::DecodeAiChunk(payload);
        if (!chunk || chunk->requestId != q.target || !ValidText(chunk->tokenText.view()) ||
            chunk->chunkIndex > q.count)
        {
            return Code::ProtocolError;
        }
        if (chunk->chunkIndex < q.count)
        {
            if (chunk->chunkIndex + 1 != q.count ||
                foundation::Crc32::Compute(payload) != q.lastChunkCrc)
                return Code::ProtocolError;
            return Status::ok();
        }
        q.lastChunkCrc = foundation::Crc32::Compute(payload);
        auto& model = m_ctx->ai->Model();
        if (!q.count)
        {
            if (const auto* prompt = model.PendingPrompt(); prompt && prompt->promptId == q.target)
            {
                model.SetOnline(true);
                auto sent = model.SubmitUserPrompt(prompt->text.view(), prompt->queuedAtMs);
                if (!sent)
                {
                    return sent.error();
                }
                (void)model.DrainNextQueuedPrompt(nullptr);
            }
            const auto id = model.BeginAssistantStream(now);
            if (!id)
            {
                return id.error();
            }
        }
        ++q.count;
        q.finalChunk = chunk->isFinal;
        const auto text = chunk->tokenText.view();
        return AppendChunk(model, text, now);
    }
    [[nodiscard]] static Status AppendChunk(ai::AiSessionModel& model, Text text,
                                            std::uint64_t now) noexcept
    {
        while (!text.empty())
        {
            const auto* last = model.GetTurnAt(model.TurnCount() - 1);
            const auto n = foundation::utf8::safe_prefix_length(text, 191 - last->text.size());
            if (!n)
            {
                (void)model.FinishAssistantStream();
                auto id = model.BeginAssistantStream(now);
                if (!id)
                    return id.error();
                continue;
            }
            const auto part = text.substr(0, n);
            if (auto st = model.AppendStreamChunk(part, ai::AiSessionModel::EstimateTokens(part));
                !st.is_ok())
                return st;
            text.remove_prefix(n);
        }
        return Status::ok();
    }
    [[nodiscard]] Status WriteFileAtomic(Text path, Bytes bytes) noexcept override
    {
        return detail::WriteVfsFileHelper(m_sc, path, bytes);
    }
    [[nodiscard]] Length ReadFile(Text path, Buffer dest) noexcept override
    {
        return detail::ReadByteFile(m_sc, path, dest);
    }
    Context* m_ctx{};
    TDeckBridgeSyncPump& m_pump;
    BridgeCache m_cache;
    TDeckStorageClock& m_sc;
    Buffer m_scratch;
};
} // namespace gbx::system_image::bridge
