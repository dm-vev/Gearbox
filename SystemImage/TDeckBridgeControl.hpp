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
};

class Inbox
{
public:
    virtual ~Inbox() noexcept = default;
    [[nodiscard]] virtual Status SaveQueue() noexcept = 0;
    virtual std::uint64_t Cursor(Type type) const noexcept = 0;
    virtual Subscription NextChange() const noexcept = 0;
    virtual std::uint64_t RemoteFeed(std::uint32_t local) const noexcept = 0;
    [[nodiscard]] virtual Status Receive(Request& pending, Bytes payload,
                                         std::uint64_t nowMs) noexcept = 0;
    [[nodiscard]] virtual Status Complete(const Request& pending, const Ack& ack,
                                          std::uint64_t nowMs) noexcept = 0;
    virtual void Failed(const Request& pending) noexcept = 0;
};

inline bool ReadRemote(cmp::CborReader& r, Text field, Ack& ack) noexcept
{
    auto n = r.ReadMapHeader();
    if (!n)
    {
        return false;
    }
    for (std::size_t i = 0; i < *n; ++i)
    {
        const auto key = r.ReadText();
        if (!key)
        {
            return false;
        }
        if (*key == field)
        {
            const auto id = r.ReadUInt();
            if (!id || !*id || ack.remote)
            {
                return false;
            }
            ack.remote = *id;
        }
        else if (*key == "ok")
        {
            const auto ok = r.ReadBool();
            if (!ok || !*ok)
            {
                return false;
            }
        }
        else if (!r.SkipValue().is_ok())
        {
            return false;
        }
    }
    return true;
}

// All requests use CBOR. A JSON error or a legacy echo can never confirm a send.
inline bool DecodeAck(Bytes payload, Ack& ack) noexcept
{
    cmp::CborReader r{payload};
    const auto n = r.ReadMapHeader();
    if (!n)
    {
        return false;
    }
    bool seenOk = false;
    for (std::size_t i = 0; i < *n; ++i)
    {
        const auto key = r.ReadText();
        if (!key)
        {
            return false;
        }
        if (*key == "ok")
        {
            const auto ok = r.ReadBool();
            if (!ok || seenOk)
            {
                return false;
            }
            ack.ok = *ok;
            seenOk = true;
        }
        else if (*key == "op")
        {
            const auto op = r.ReadText();
            if (!op || op->empty() || !ack.op.empty())
            {
                return false;
            }
            ack.op = *op;
        }
        else if (*key == "cursor")
        {
            const auto cursor = r.ReadUInt();
            if (!cursor)
                return false;
            ack.cursor = *cursor;
        }
        else if (*key == "count")
        {
            const auto count = r.ReadUInt();
            if (!count || *count > UINT32_MAX || ack.count != UINT64_MAX)
            {
                return false;
            }
            ack.count = *count;
        }
        else if (*key == "feed" || *key == "receipt")
        {
            if (!ReadRemote(r, *key == "feed" ? "feed_id" : "message_id", ack))
            {
                return false;
            }
        }
        else if (!r.SkipValue().is_ok())
        {
            return false;
        }
    }
    return seenOk && r.IsAtEnd();
}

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
inline bool ReadTarget(const svc::OutboxEntry& item, Request& q) noexcept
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
            for (char c : *id)
            {
                if (c < '0' || c > '9' || q.target > (UINT64_MAX - 9U) / 10U)
                {
                    return false;
                }
                q.target = q.target * 10U + static_cast<unsigned>(c - '0');
            }
        }
        else if (!r.SkipValue().is_ok())
        {
            return false;
        }
    }
    return valid && r.IsAtEnd() && (q.target || q.op == "mail_send");
}
} // namespace gbx::system_image::bridge
