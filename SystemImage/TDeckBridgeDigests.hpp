// Gearbox6 OS — bounded, idempotent ingestion of bridge digests and RSS items.
#pragma once
#include "TDeckBridgeIndex.hpp"
#include "gbx/Api/Companion/BridgeMessageCodec.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/Utf8.hpp"
namespace gbx::system_image::bridge
{
inline bool ValidText(Text input) noexcept
{
    while (!input.empty())
    {
        const auto ch = foundation::utf8::decode_one(input);
        if (!ch.valid || !ch.codepoint)
        {
            return false;
        }
        input.remove_prefix(ch.byte_length);
    }
    return true;
}
struct Digests
{
    using Codec = cmp::BridgeMessageCodec;
    Context* m_ctx;
    Index& index;
    static Text Preview(Text text, std::size_t max) noexcept
    {
        return text.substr(0, foundation::utf8::safe_prefix_length(text, max));
    }
    void MapMessage(std::uint64_t dialog, std::uint64_t remote, std::uint64_t local) noexcept
    {
        index.messages.Put({dialog, remote, local},
                           [&](auto id) { return m_ctx->telegram->Controller().FindMessage(id); });
    }
    [[nodiscard]] Status Telegram(Request& q, Bytes payload) noexcept
    {
        const auto d = Codec::DecodeTelegramDigest(payload);
        if (!d || !d->dialogId || !d->messageId || !ValidText(d->sender.view()) ||
            !ValidText(d->preview.view()) || (d->flags & ~15U) || (d->flags & 12U) == 12U ||
            ++q.count > 10)
        {
            return Code::MalformedPayload;
        }
        auto& ctrl = m_ctx->telegram->Controller();
        q.cursor = std::max(q.cursor, d->messageId);
        if (ctrl.FindMessage(index.messages.Find(d->dialogId, d->messageId)))
        {
            return Status::ok();
        }
        const auto did = static_cast<std::int64_t>(d->dialogId);
        const auto sender = foundation::AsciiText::TrimWhitespace(d->sender.view());
        if (!ctrl.FindDialog(did))
        {
            const auto active = ctrl.ActiveDialogId();
            const auto folder = static_cast<std::uint16_t>(d->flags & 4U   ? 2
                                                           : d->flags & 8U ? 1
                                                                           : 0);
            if (folder)
                (void)ctrl.AddFolder(folder, folder == 1 ? "Groups" : "Channels");
            const auto kind = folder == 1   ? tg::DialogKind::Group
                              : folder == 2 ? tg::DialogKind::Channel
                                            : tg::DialogKind::DirectUser;
            const auto st = ctrl.AddDialog(
                did, folder, kind, sender.empty() ? "Telegram" : Preview(sender, 47), false, false);
            if (!active)
                ctrl.CloseDialog();
            if (!st.is_ok())
            {
                return st;
            }
        }
        const auto text =
            d->preview.empty() ? Text{"[No preview]"} : Preview(d->preview.view(), 159);
        const bool outgoing = d->flags & cmp::TelegramDigestMessage::kFlagOutgoing;
        if (!ctrl.ReserveMessage())
        {
            return Code::QueueFull;
        }
        auto id = outgoing ? ctrl.QueueOutgoing(did, text)
                           : ctrl.IngestIncoming(did, Preview(sender, 31), text);
        if (!id)
        {
            return id.error();
        }
        if (outgoing)
        {
            (void)ctrl.UpdateReceipt(*id, tg::DeliveryReceipt::Delivered);
        }
        MapMessage(d->dialogId, d->messageId, *id);
        return Status::ok();
    }
    [[nodiscard]] Status Mail(Request& q, Bytes payload) noexcept
    {
        using D = cmp::MailDigestMessage;
        auto d = Codec::DecodeMailDigest(payload);
        if (!d || d->accountId != 1 || !d->messageUid || !ValidText(d->sender.view()) ||
            !ValidText(d->subject.view()) || !ValidText(d->snippet.view()) || (d->flags & ~7U) ||
            d->timestampUtcSec > UINT64_MAX / 1000 || ++q.count > 16)
        {
            return Code::MalformedPayload;
        }
        auto& model = m_ctx->mail->Model();
        auto& letters = index.letters;
        q.cursor = std::max(q.cursor, d->messageUid);
        if (model.FindMessage(letters.Find(d->accountId, d->messageUid)))
        {
            return Status::ok();
        }
        mail::MailMessage msg{};
        msg.id = model.NextMessageId();
        msg.timestampMs = d->timestampUtcSec * 1000;
        if (d->flags & D::kFlagSeen)
        {
            msg.flags |= static_cast<std::uint8_t>(mail::MailFlag::Read);
        }
        if (d->flags & D::kFlagFlagged)
        {
            msg.flags |= static_cast<std::uint8_t>(mail::MailFlag::Starred);
        }
        (void)msg.sender.assign(Preview(d->sender.view(), msg.sender.capacity()));
        (void)msg.subject.assign(Preview(d->subject.view(), msg.subject.capacity()));
        if (d->flags & D::kFlagHasAttachment)
        {
            (void)msg.snippet.assign("[Attachment] ");
        }
        (void)msg.snippet.append(
            Preview(d->snippet.view(), msg.snippet.capacity() - msg.snippet.size()));
        if (!model.ReserveInboxSlot())
        {
            return Code::QueueFull;
        }
        const auto st = model.AddMessage(msg);
        if (st.is_ok())
        {
            letters.Put({d->accountId, d->messageUid, msg.id},
                        [&](auto id) { return model.FindMessage(id); });
        }
        return st;
    }
    void MapFeed(std::uint32_t local, std::uint64_t remote) noexcept
    {
        index.feeds.Put({0, remote, local},
                        [&](auto id) { return m_ctx->rss->Store().FindFeed(id); });
    }
    [[nodiscard]] Status Rss(Request& q, Bytes payload) noexcept
    {
        auto d = Codec::DecodeRssItem(payload);
        if (!d || !d->feedId || !d->articleId || !ValidText(d->title.view()) ||
            !ValidText(d->summary.view()) || !ValidText(d->url.view()) ||
            (q.target && q.target != d->feedId) || d->publishedUtcSec > UINT64_MAX / 1000 ||
            ++q.count > 16)
        {
            return Code::MalformedPayload;
        }
        auto& store = m_ctx->rss->Store();

        auto feed = static_cast<std::uint32_t>(index.feeds.Find(0, d->feedId));
        if (feed && !store.FindFeed(feed))
        {
            return Code::NotFound;
        }
        if (!feed)
        {
            foundation::StaticString<40> name{"Feed "}, url{"bridge:feed/"};
            (void)name.append_unsigned(d->feedId);
            (void)url.append_unsigned(d->feedId);
            auto f = store.SubscribeFeed(name.view(), url.view());
            if (!f)
            {
                return f.error();
            }
            feed = *f;
            MapFeed(feed, d->feedId);
        }
        if (store.FindArticle(index.articles.Find(d->feedId, d->articleId)))
        {
            return Status::ok();
        }
        const auto title = Preview(foundation::AsciiText::TrimWhitespace(d->title.view()), 63);
        if (title.empty())
        {
            return Code::MalformedPayload;
        }
        if (!store.ReserveArticle())
        {
            return Code::QueueFull;
        }
        const auto id = store.PushArticle(feed, title, d->summary.view(), d->publishedUtcSec * 1000,
                                          d->url.view());
        if (!id)
        {
            return id.error();
        }
        index.articles.Put({d->feedId, d->articleId, *id},
                           [&](auto i) { return store.FindArticle(i); });
        return Status::ok();
    }
};
} // namespace gbx::system_image::bridge
