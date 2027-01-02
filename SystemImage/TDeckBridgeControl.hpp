// Gearbox6 OS — bounded CompanionBridge control messages and live consumer contract.
#pragma once

#include "gbx/Api/Companion/BridgeFrameCodec.hpp"
#include "gbx/Api/Companion/CborMiniCodec.hpp"
#include "gbx/Environment/CompanionSyncService/RssAiBackends.hpp"
#include "gbx/Environment/CompanionSyncService/TelegramMailBackends.hpp"
#include <array>

namespace gbx::system_image::bridge
{
namespace cmp = api::companion;
namespace svc = environment::companion_sync_service;
using Type = cmp::BridgeMessageType;
using Bytes = std::span<const std::uint8_t>;
using Buffer = std::span<std::uint8_t>;
using Length = foundation::Expected<std::size_t>;
using Text = std::string_view;
using Status = foundation::Status;
using Code = foundation::StatusCode;

struct Request
{
    Text op{};
    Type data{Type::OutboxAck};
    std::uint32_t sequence{};
    std::uint64_t entry{};
    std::uint64_t target{};
    std::uint64_t cursor{};
    std::uint32_t count{};
    std::uint32_t localFeed{};
    bool refresh{};
    bool finalChunk{};
    Text client{};
    std::uint64_t after{};
    std::uint32_t lastChunkCrc{};
};

struct Subscription
{
    std::uint32_t local{};
    std::uint64_t remote{};
    Text url{};
};

struct Ack
{
    Text op{};
    std::uint64_t count{UINT64_MAX};
    std::uint64_t remote{};
    bool ok{};
    std::uint64_t cursor{};
    Text client{}, error{};
    std::uint64_t next{UINT64_MAX};
    bool receipt{}, mailUid{};
};

class Inbox
{
public:
    virtual ~Inbox() noexcept = default;
    virtual void OutboxRestored(const svc::OfflineOutboxStore& store) noexcept = 0;
    virtual bool FlushCache() noexcept = 0;
    virtual std::uint64_t Cursor(Type type) const noexcept = 0;
    virtual std::uint64_t Position(Type type) const noexcept = 0;
    virtual void Report(Text message) noexcept = 0;
    virtual Subscription NextChange() const noexcept = 0;
    virtual std::uint64_t RemoteFeed(std::uint32_t local) const noexcept = 0;
    [[nodiscard]] virtual Status Receive(Request& pending, Bytes payload,
                                         std::uint64_t nowMs) noexcept = 0;
    [[nodiscard]] virtual Status Complete(const Request& pending, const Ack& ack,
                                          std::uint64_t nowMs) noexcept = 0;
    virtual void Failed(const Request& pending) noexcept = 0;
};

inline Length BuildControl(const Request& q, Text value, Buffer out) noexcept
{
    std::array<std::uint8_t, 192U> control{};
    cmp::CborWriter w{control};
    Type type = Type::OutboxPush;
    if (q.op == "hello")
    {
        type = Type::Hello;
        (void)w.WriteMapHeader(1);
        (void)w.WriteText("token");
        (void)w.WriteText(value);
    }
    else if (q.data == Type::MailDigest)
    {
        type = q.data;
        (void)w.WriteMapHeader(4);
        (void)w.WriteText("account_id");
        (void)w.WriteUInt(1);
        (void)w.WriteText("since_uid");
        (void)w.WriteUInt(q.cursor);
        (void)w.WriteText("limit");
        (void)w.WriteUInt(16);
        (void)w.WriteText("folder");
        (void)w.WriteText("INBOX");
    }
    else
    {
        (void)w.WriteMapHeader(2);
        (void)w.WriteText("op");
        (void)w.WriteText(q.op);
        if (q.op == "rss_add_feed")
        {
            (void)w.WriteText("url");
            (void)w.WriteText(value);
        }
        else
        {
            (void)w.WriteText("feed_id");
            (void)w.WriteUInt(q.target);
        }
    }
    if (!w.GetStatus().is_ok())
    {
        return foundation::unexpected(w.GetStatus());
    }
    return cmp::BridgeFrameCodec::Encode(type, q.sequence, w.WrittenSpan(), out);
}

// Recover the local correlation ID from the queued control payload, including after a retry.
struct OutgoingFields
{
    Text recipient{}, subject{}, body{}, model{};
    std::uint64_t dialog{};
};
inline bool ReadTarget(const svc::OutboxEntry& item, Request& q,
                       OutgoingFields* fields = nullptr) noexcept
{
    cmp::CborReader r{item.PayloadSpan()};
    auto n = r.ReadMapHeader();
    if (!n)
    {
        return false;
    }
    bool valid = false;
    for (std::size_t i = 0; i < *n; ++i)
    {
        auto key = r.ReadText();
        if (!key)
        {
            return false;
        }
        if (*key == "op")
        {
            const auto op = r.ReadText();
            valid = op && *op == q.op;
        }
        else if (*key == "request_id")
        {
            const auto id = r.ReadUInt();
            if (!id)
            {
                return false;
            }
            q.target = *id;
        }
        else if (*key == "client_msg_id")
        {
            const auto id = r.ReadText();
            if (!id)
            {
                return false;
            }
            if (!q.client.empty() || id->empty())
                return false;
            q.client = *id;
            for (char c : id->substr(0, id->find('.')))
            {
                if (c < '0' || c > '9' || q.target > (UINT64_MAX - 9U) / 10U)
                {
                    return false;
                }
                q.target = q.target * 10U + static_cast<unsigned>(c - '0');
            }
        }
        else if (fields && *key == "model")
        {
            const auto model = r.ReadText();
            if (!model)
                return false;
            fields->model = *model;
        }
        else if (fields && *key == "dialog_id")
        {
            const auto dialog = r.ReadUInt();
            if (!dialog || !*dialog)
                return false;
            fields->dialog = *dialog;
        }
        else if (fields && (*key == "to" || *key == "subject" || *key == "body" || *key == "text" ||
                            *key == "prompt"))
        {
            const auto text = r.ReadText();
            if (!text)
                return false;
            (*key == "to"        ? fields->recipient
             : *key == "subject" ? fields->subject
                                 : fields->body) = *text;
        }
        else if (!r.SkipValue().is_ok())
        {
            return false;
        }
    }
    return valid && r.IsAtEnd() && q.target && (q.op == "ai_complete" || !q.client.empty());
}
} // namespace gbx::system_image::bridge
