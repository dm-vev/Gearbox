// Gearbox6 OS — inbound Telegram, Mail, RSS and AI reconciliation on Core 0.
#pragma once
#include "TDeckBridgeDigests.hpp"
#include "gbx/Api/Companion/BridgeMessageCodec.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::system_image::bridge
{
class LiveInbox final : public Inbox
{
    using Codec = cmp::BridgeMessageCodec;

public:
    explicit LiveInbox(ShellBridgeDeps& deps) noexcept
        : m_pump(deps.bridgeSync)
        , m_cache(deps)
    {
    }
    ~LiveInbox() override { m_pump.AttachInbox(nullptr); }
    void Start(Context& ctx) noexcept
    {
        if (m_ctx)
            return;
        m_ctx = &ctx;
        m_cache.Restore(ctx);
        ctx.ai->Model().SetAwaitingReply(m_cache.HasPrompt());
        ctx.telegram->Controller().CloseDialog();
        m_pump.AttachInbox(this);
    }
    void Refresh(std::uint64_t now) noexcept
    {
        auto& session = m_ctx->ai->Model();
        session.SetOnline(m_pump.IsBridgeConnected());
        m_cache.Retry(now);
    }
    std::uint64_t Cursor(Type type) const noexcept override { return m_cache.Cursor(type); }
    [[nodiscard]] Status SaveQueue() noexcept override
    {
        if (m_ctx && m_ctx->ai->Model().AwaitingReply() && !m_cache.HasPrompt())
        {
            auto& model = m_ctx->ai->Model();
            model.SetAwaitingReply(false);
            if (model.PendingPrompt())
                (void)model.DrainNextQueuedPrompt(nullptr);
            m_cache.Notify("AI request failed");
            m_cache.Changed(Type::AiChunk);
        }
        return m_cache.SaveQueue();
    }
    std::uint64_t ReplyTarget(std::int64_t dialog, std::int64_t local) const noexcept
    {
        for (const auto& row : m_cache.index.messages.rows)
            if (row.owner == static_cast<std::uint64_t>(dialog) &&
                row.local == static_cast<std::uint64_t>(local))
                return row.remote;
        return 0;
    }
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
    void MailAccepted(const Request& q) noexcept
    {
        auto& model = m_ctx->mail->Model();
        const auto id = static_cast<std::uint32_t>(q.target);
        for (std::size_t i = 0; i < model.OutboxCount(); ++i)
        {
            const auto& item = *model.QueuedAt(i);
            if (item.queueId != id)
                continue;
            const auto timestamp = item.queuedAtMs;
            if (!model.ReserveInboxSlot() || !model.MarkQueuedSent(id, timestamp).is_ok())
            {
                (void)model.RemoveQueued(id);
                m_cache.Notify("Sent, local history full");
            }
            break;
        }
    }
    [[nodiscard]] Status Complete(const Request& q, const Ack& ack, std::uint64_t) noexcept override
    {
        auto& index = m_cache.index;
        if (q.data == Type::TelegramDigest)
        {
            index.telegramCursor = ack.cursor ? ack.cursor : q.cursor;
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
        else if (q.op == "tg_send")
        {
            auto& ctrl = m_ctx->telegram->Controller();
            const auto* msg = ctrl.FindMessage(q.target);
            if (msg && msg->outgoing)
            {
                (void)ctrl.UpdateReceipt(q.target, tg::DeliveryReceipt::Delivered);
                if (ack.remote)
                {
                    Digests{m_ctx, index}.MapMessage(static_cast<std::uint64_t>(msg->dialogId),
                                                     ack.remote, q.target);
                }
                m_cache.Changed(Type::TelegramDigest);
            }
        }
        else if (q.op == "mail_send")
        {
            MailAccepted(q);
            m_cache.Changed(Type::MailDigest);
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
        (void)m_cache.Flush();
        return Status::ok();
    }
    void Failed(const Request& q) noexcept override
    {
        if (q.data == Type::AiChunk)
        {
            (void)m_ctx->ai->Model().CancelActiveStream();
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
            return Status::ok();
        }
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
    Context* m_ctx{};
    TDeckBridgeSyncPump& m_pump;
    BridgeCache m_cache;
};
} // namespace gbx::system_image::bridge
