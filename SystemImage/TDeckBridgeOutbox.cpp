// Gearbox6 OS — durable queue and retry bookkeeping on Core 0.
#include "TDeckBridgeEndpoint.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include <algorithm>

namespace gbx::system_image
{
namespace fnd = foundation;
namespace cmp = api::companion;
namespace sync_svc = bridge::svc;
using Code = fnd::StatusCode;
using Kind = sync_svc::OutboxEntryKind;
using Store = sync_svc::OfflineOutboxStore;

namespace
{
constexpr std::string_view kRefreshPath = "/sd/outbox/rss.gbx";
constexpr std::uint32_t kRefreshMagic = 0x31535352U;
} // namespace

fnd::Status TDeckBridgeSyncPump::SaveRefresh() noexcept
{
    std::array<std::uint8_t, sizeof(m_refresh)> data{};
    for (std::size_t i = 0; i < m_rssRefreshCount; ++i)
        fnd::write_little_endian_u32(data.data() + i * 4, m_refresh[i]);
    const auto n = fnd::CheckpointEnvelope::Seal(
        kRefreshMagic, 1, std::span{data}.first(m_rssRefreshCount * 4), m_diskBuffer);
    const auto st = n ? m_disk->WriteFileAtomic(kRefreshPath, m_diskBuffer.first(*n)) : n.error();
    m_refreshDirty = !st.is_ok();
    if (m_refreshDirty)
        m_diskRetry = m_nowMs + 5000;
    return st;
}

void TDeckBridgeSyncPump::RestoreRefresh() noexcept
{
    const auto n = m_disk->ReadFile(kRefreshPath, m_diskBuffer);
    if (!n && n.error().code() == Code::NotFound)
        return;
    if (n && *n <= m_diskBuffer.size())
    {
        const auto data = fnd::CheckpointEnvelope::Verify(kRefreshMagic, 1, m_diskBuffer.first(*n));
        if (data && data->size() <= sizeof(m_refresh) && data->size() % 4 == 0)
        {
            m_rssRefreshCount = static_cast<std::uint16_t>(data->size() / 4);
            for (std::size_t i = 0; i < m_rssRefreshCount; ++i)
                m_refresh[i] = fnd::read_little_endian_u32(data->data() + i * 4);
            return;
        }
    }
    if (m_inbox)
        m_inbox->Report("RSS queue read failed");
}

void TDeckBridgeSyncPump::BindOutbox(sync_svc::ISyncFileStore& disk, bridge::Buffer buffer) noexcept
{
    m_disk = &disk;
    m_diskBuffer = buffer;
    m_diskRetry = 0;
    m_loaded = m_dirty = m_refreshDirty = false;
    m_confirming = 0;
    m_rssRefreshCount = 0;
    ServiceDisk(m_nowMs);
}

void TDeckBridgeSyncPump::ServiceDisk(std::uint64_t now) noexcept
{
    if (!m_disk || now < m_diskRetry)
        return;
    if (!m_loaded)
    {
        auto& store = m_services.Outbox();
        const auto st = sync_svc::OutboxDiskPersistence{*m_disk}.LoadOutbox(store, m_diskBuffer);
        if (!st.is_ok() && st.code() != Code::NotFound)
        {
            m_diskRetry = now + 5000;
            if (m_inbox)
                m_inbox->Report("Outbox read failed");
            return;
        }
        store.RebaseRetries(now);
        m_loaded = true;
        RestoreRefresh();
        if (m_inbox)
            m_inbox->OutboxRestored(store);
        for (std::size_t i = 0; i < store.Count(); ++i)
            if (store.At(i)->confirmed)
                m_confirming = store.At(i)->id;
    }
    if (m_refreshDirty)
        (void)SaveRefresh();
    if (m_dirty && !SaveOutbox().is_ok())
        return;
    if (m_confirming && m_inbox)
    {
        if (!m_inbox->FlushCache())
        {
            m_diskRetry = now + 5000;
            return;
        }
        (void)m_services.Outbox().Acknowledge(m_confirming);
        m_confirming = 0;
        (void)SaveOutbox();
    }
}

fnd::Status TDeckBridgeSyncPump::SaveOutbox() noexcept
{
    if (!m_loaded ||
        m_diskBuffer.size() < Store::kMaxCheckpointBytes + Store::kMaxSerializedPayloadBytes)
        return Code::InvalidState;
    const auto st = sync_svc::OutboxDiskPersistence{*m_disk}.SaveOutbox(
        m_services.Outbox(), m_diskBuffer.first(Store::kMaxCheckpointBytes),
        m_diskBuffer.subspan(Store::kMaxCheckpointBytes));
    m_dirty = !st.is_ok();
    if (m_dirty)
    {
        m_diskRetry = m_nowMs + 5000;
        if (m_inbox)
            m_inbox->Report("Outbox write failed");
    }
    return st;
}

fnd::Status TDeckBridgeSyncPump::CommitEntry(fnd::Expected<std::uint64_t> result) noexcept
{
    if (!result)
        return result.error();
    auto st = SaveOutbox();
    if (!st.is_ok())
        (void)m_services.Outbox().Acknowledge(*result);
    return st;
}

void TDeckBridgeSyncPump::ItemFailed(std::uint64_t nowMs, bool rejected) noexcept
{
    auto& store = m_services.Outbox();
    const auto entry = m_pending.entry;
    if (!entry)
        return;
    // A disconnect is not evidence of rejection. Mail keeps the cancelable original
    // even on permanent server errors, since it has no separate failed folder.
    const bool retain = !rejected || m_pending.op == "mail_send";
    if (!m_syncFsm.OnItemFailed(entry, nowMs, retain).is_ok())
        (void)store.RecordFailure(entry, nowMs, retain);
    if (m_inbox)
    {
        m_inbox->Failed(m_pending);
        if (store.FindById(entry) && m_pending.op == "tg_send")
            m_inbox->Report("Telegram retry queued");
        if (!store.FindById(entry))
            m_inbox->Report("Retry limit reached");
    }
    (void)SaveOutbox();
}

namespace
{
// Persist the key inside the CBOR payload. The prefix links the local model after reboot.
// The suffix keeps fresh submissions distinct across devices and local model resets.
using ClientKey = fnd::StaticString<48>;
bool PrepareKey(const Store& store, Kind kind, std::uint64_t local, std::uint64_t now,
                ClientKey& key) noexcept
{
    for (std::size_t i = 0; i < store.Count(); ++i)
    {
        const auto& item = *store.At(i);
        if (item.kind != kind)
            continue;
        bridge::Request req{kind == Kind::MailDraft  ? "mail_send"
                            : kind == Kind::AiPrompt ? "ai_complete"
                                                     : "tg_send"};
        if (bridge::ReadTarget(item, req) && req.target == local)
            return false;
    }
    std::array<std::uint8_t, 8> random{};
    bridge::FillTrngBytes(now ^ store.NextId(), random);
    (void)key.append_unsigned(local);
    (void)key.append(".");
    (void)key.append_unsigned(fnd::read_little_endian_u64(random.data()));
    return true;
}
} // namespace
fnd::Status TDeckBridgeSyncPump::QueueTelegramReply(std::int64_t dialogId, std::int64_t messageId,
                                                    std::string_view textUtf8, std::uint64_t nowMs,
                                                    std::uint64_t reply) noexcept
{
    if (!m_loaded)
        return Code::DeviceOffline;
    if (!dialogId || messageId <= 0 || textUtf8.empty())
        return Code::InvalidArgument;
    auto& store = m_services.Outbox();
    ClientKey key{};
    if (!PrepareKey(store, Kind::TelegramReply, messageId, nowMs, key))
        return Code::AlreadyExists;
    return CommitEntry(sync_svc::TelegramSyncBackend::QueueOfflineSend(
        store, static_cast<std::uint64_t>(dialogId), textUtf8, key.view(), nowMs, reply));
}
bool TDeckBridgeSyncPump::CancelMail(std::uint32_t id) noexcept
{
    if (!m_loaded || !id)
        return false;
    auto& store = m_services.Outbox();
    for (std::size_t i = 0; i < store.Count(); ++i)
    {
        const auto& item = *store.At(i);
        bridge::Request request{"mail_send"};
        if (item.kind != Kind::MailDraft || item.confirmed || item.id == m_pending.entry ||
            !bridge::ReadTarget(item, request) || request.target != id)
            continue;
        if (!store.Cancel(item.id, [this]() noexcept { return SaveOutbox(); }))
            return false;
        // Removing an earlier entry may move the payload backing the in-flight client ID.
        if (const auto* pending = store.FindById(m_pending.entry))
        {
            bridge::Request current{m_pending.op};
            if (bridge::ReadTarget(*pending, current))
                m_pending.client = current.client;
        }
        return true;
    }
    return false;
}
fnd::Status TDeckBridgeSyncPump::QueueMailDraft(std::uint32_t queueId, std::string_view recipient,
                                                std::string_view subject, std::string_view body,
                                                std::uint64_t nowMs) noexcept
{
    if (!m_loaded)
        return Code::DeviceOffline;
    if (!queueId)
        return Code::InvalidArgument;
    auto& store = m_services.Outbox();
    ClientKey key{};
    if (!PrepareKey(store, Kind::MailDraft, queueId, nowMs, key))
        return Code::AlreadyExists;
    return CommitEntry(sync_svc::MailSyncBackend::QueueOfflineDraft(store, 1U, recipient, subject,
                                                                    body, nowMs, key.view()));
}
fnd::Status TDeckBridgeSyncPump::QueueAiPrompt(std::uint32_t promptId, std::uint8_t modelPreset,
                                               std::string_view promptText,
                                               std::uint64_t nowMs) noexcept
{
    if (!promptId || modelPreset > 2)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    std::array<std::uint8_t, 512> frame{};
    const auto model = apps::ai_assistant::AiSessionModel::ModelPresetTag(
        static_cast<apps::ai_assistant::AiModelPreset>(modelPreset));
    if (!m_loaded)
        return Code::DeviceOffline;
    const auto& store = m_services.Outbox();
    for (std::size_t i = 0; i < store.Count(); ++i)
    {
        const auto& item = *store.At(i);
        bridge::Request request{"ai_complete"};
        bridge::OutgoingFields fields{};
        if (item.kind == Kind::AiPrompt && bridge::ReadTarget(item, request, &fields) &&
            request.target == promptId)
        {
            if (fields.body == promptText && fields.model == model)
                return fnd::Status::ok();
            return Code::AlreadyExists;
        }
    }
    ClientKey key{};
    if (!PrepareKey(store, Kind::AiPrompt, promptId, nowMs, key))
        return Code::AlreadyExists;
    const auto n = bridge::svc::AiSyncBackend::BuildCompleteRequestFrame(0, promptId, promptText,
                                                                         model, frame, key.view());
    if (!n)
        return n.error();
    const auto decoded = api::companion::BridgeFrameCodec::Decode(std::span{frame}.first(*n));
    if (!decoded)
        return decoded.error();
    auto q =
        m_syncFsm.QueueOffline(bridge::svc::OutboxEntryKind::AiPrompt, decoded->payload, nowMs);
    return CommitEntry(q);
}

fnd::Status TDeckBridgeSyncPump::FlushPendingOutbox(std::uint64_t nowMs) noexcept
{

    const auto* item = m_syncFsm.NextPendingToFlush(nowMs);
    if (!item)
    {
        return m_syncFsm.CompleteFlushIfEmpty(nowMs);
    }
    const bool ai = item->kind == Kind::AiPrompt;
    m_pending = {ai                              ? "ai_complete"
                 : item->kind == Kind::MailDraft ? "mail_send"
                                                 : "tg_send",
                 ai ? bridge::Type::AiChunk : bridge::Type::OutboxAck, m_nextSeqId++, item->id};
    if (!bridge::ReadTarget(*item, m_pending))
    {
        return fnd::StatusCode::MalformedPayload;
    }
    return Send(cmp::BridgeFrameCodec::Encode(bridge::Type::OutboxPush, m_pending.sequence,
                                              item->PayloadSpan(), TxFrame()),
                nowMs);
}

} // namespace gbx::system_image
