// Gearbox6 OS — reconcile independently checkpointed views with durable sends.
#pragma once
#include "TDeckBridgeDigests.hpp"

namespace gbx::system_image::bridge
{
using Kind = svc::OutboxEntryKind;

inline bool ContainsSend(const svc::OfflineOutboxStore& store, Kind kind, std::uint64_t id) noexcept
{
    for (std::size_t i = 0; i < store.Count(); ++i)
    {
        const auto& item = *store.At(i);
        Request q{kind == Kind::MailDraft ? "mail_send" : "tg_send"};
        if (item.kind == kind && ReadTarget(item, q) && q.target == id)
            return true;
    }
    return false;
}

inline void RemoveStaleRows(Context& ctx, BridgeCache& cache,
                            const svc::OfflineOutboxStore& store) noexcept
{
    auto& model = ctx.mail->Model();
    for (auto i = model.OutboxCount(); i > 0; --i)
    {
        const auto& row = *model.QueuedAt(i - 1);
        if (!ContainsSend(store, Kind::MailDraft, row.queueId))
        {
            (void)model.RemoveQueued(row.queueId);
            cache.Changed(Type::MailDigest);
        }
    }
    auto& ctrl = ctx.telegram->Controller();
    for (std::size_t i = 0; i < ctrl.MessageCount(); ++i)
    {
        const auto& msg = *ctrl.MessageAt(i);
        if (msg.queuedOutbox && !ContainsSend(store, Kind::TelegramReply, msg.messageId))
        {
            (void)ctrl.UpdateReceipt(msg.messageId, tg::DeliveryReceipt::Failed);
            cache.Changed(Type::TelegramDigest);
        }
    }
}

inline bool RecoverMail(mail::MailInboxModel& model, const svc::OutboxEntry& item, const Request& q,
                        const OutgoingFields& f) noexcept
{
    if (q.target >= UINT32_MAX)
        return false;
    const auto id = static_cast<std::uint32_t>(q.target);
    if (!model.HasQueued(id))
    {
        // The Sent cache may already have committed before removal of the receipt.
        if (item.confirmed && id < model.NextQueueId())
            return true;
        mail::QueuedMail row{id, item.enqueuedAtMs};
        if (f.recipient.empty() || !row.recipient.assign(f.recipient) ||
            !row.subject.assign(f.subject) || !row.body.assign(f.body) || !model.RecoverQueued(row))
            return false;
    }
    if (!item.confirmed)
        return true;
    if (model.ReserveInboxSlot() && model.MarkQueuedSent(id, item.enqueuedAtMs).is_ok())
        return true;
    (void)model.RemoveQueued(id);
    return false;
}

inline bool RecoverTelegram(Context& ctx, BridgeCache& cache, const svc::OutboxEntry& item,
                            const Request& q, const OutgoingFields& f) noexcept
{
    if (!f.dialog || q.target >= INT64_MAX)
        return false;
    auto& ctrl = ctx.telegram->Controller();
    const auto did = static_cast<std::int64_t>(f.dialog);
    const auto id = static_cast<std::int64_t>(q.target);
    if (!ctrl.FindDialog(did))
    {
        if (!ctrl.AddDialog(did, 0, tg::DialogKind::DirectUser, "Telegram").is_ok())
            return false;
        ctrl.CloseDialog();
    }
    const auto* msg = ctrl.FindMessage(id);
    if (msg ? (!msg->outgoing || msg->dialogId != did || msg->text.view() != f.body)
            : !ctrl.RecoverOutgoing(id, did, f.body))
        return false;
    if (item.confirmed)
        Digests{&ctx, cache.index}.MapMessage(f.dialog, item.remoteId, q.target);
    return ctrl
        .UpdateReceipt(id, item.confirmed ? tg::DeliveryReceipt::Delivered
                                          : tg::DeliveryReceipt::QueuedOffline)
        .is_ok();
}

inline void RecoverOutbox(Context& ctx, BridgeCache& cache,
                          const svc::OfflineOutboxStore& store) noexcept
{
    RemoveStaleRows(ctx, cache, store);
    auto& session = ctx.ai->Model();
    bool awaiting = false;
    for (std::size_t i = 0; i < store.Count(); ++i)
    {
        const auto& item = *store.At(i);
        Request q{item.kind == Kind::MailDraft       ? "mail_send"
                  : item.kind == Kind::TelegramReply ? "tg_send"
                                                     : "ai_complete"};
        OutgoingFields fields{};
        if (!ReadTarget(item, q, &fields) || !ValidText(fields.body) ||
            !ValidText(fields.recipient) || !ValidText(fields.subject))
        {
            cache.Notify("Invalid outbox item");
            continue;
        }
        if (item.kind == Kind::MailDraft)
        {
            if (!RecoverMail(ctx.mail->Model(), item, q, fields))
                cache.Notify("Mail recovery failed");
            cache.Changed(Type::MailDigest);
        }
        else if (item.kind == Kind::TelegramReply)
        {
            if (!RecoverTelegram(ctx, cache, item, q, fields))
                cache.Notify("Telegram recovery failed");
            cache.Changed(Type::TelegramDigest);
        }
        else if (!item.confirmed)
        {
            awaiting = true;
            if (q.target < UINT32_MAX &&
                session.RecoverPrompt(static_cast<std::uint32_t>(q.target), fields.body))
                cache.Changed(Type::AiChunk);
        }
    }
    if (!awaiting && session.PendingPrompt())
    {
        (void)session.DrainNextQueuedPrompt(nullptr);
        cache.Changed(Type::AiChunk);
    }
    session.SetAwaitingReply(awaiting);
}
} // namespace gbx::system_image::bridge
