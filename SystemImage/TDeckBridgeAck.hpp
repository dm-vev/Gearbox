// Gearbox6 OS — bounded CompanionBridge receipt and rejection envelopes.
#pragma once
#include "TDeckBridgeControl.hpp"
namespace gbx::system_image::bridge
{
// Legacy server errors are flat JSON objects. Never accept JSON as a delivery receipt.
inline void SkipSpaces(Text& s) noexcept
{
    const auto pos = s.find_first_not_of(" \t\n\r");
    s.remove_prefix(pos == Text::npos ? s.size() : pos);
}
inline bool Consume(Text& s, Text token) noexcept
{
    SkipSpaces(s);
    if (!s.starts_with(token))
        return false;
    s.remove_prefix(token.size());
    return true;
}
inline bool ReadString(Text& s, Text& out) noexcept
{
    if (!Consume(s, "\""))
        return false;
    for (std::size_t i = 0; i < s.size(); ++i)
    {
        if (static_cast<unsigned char>(s[i]) < 32)
            return false;
        if (s[i] == '"')
        {
            out = s.substr(0, i);
            s.remove_prefix(i + 1);
            return true;
        }
        if (s[i] == '\\')
        {
            if (++i >= s.size() || Text{"\"\\/bfnrtu"}.find(s[i]) == Text::npos)
                return false;
            if (s[i] == 'u')
                for (unsigned j = 0; j < 4; ++j)
                    if (++i >= s.size() || Text{"0123456789abcdefABCDEF"}.find(s[i]) == Text::npos)
                        return false;
        }
    }
    return false;
}
inline bool JsonError(Text s, Ack& ack) noexcept
{
    if (!Consume(s, "{"))
        return false;
    bool rejected = false;
    do
    {
        Text key{}, value{};
        if (!ReadString(s, key) || !Consume(s, ":"))
            return false;
        if (key == "ok")
        {
            if (rejected || !Consume(s, "false"))
                return false;
            rejected = true;
        }
        else if (key == "request_id")
        {
            SkipSpaces(s);
            auto n = s.find_first_not_of("0123456789");
            if (!n || n == Text::npos)
                return false;
            s.remove_prefix(n);
        }
        else
        {
            if (!ReadString(s, value))
                return false;
            if (key == "error")
            {
                if (!ack.error.empty() || value.empty())
                    return false;
                ack.error = value;
            }
            else if (key == "op")
                ack.op = value;
        }
    } while (Consume(s, ","));
    if (!Consume(s, "}"))
        return false;
    SkipSpaces(s);
    return rejected && !ack.error.empty() && s.empty();
}

inline bool ReadRemote(cmp::CborReader& r, Text field, Ack& ack) noexcept
{
    const bool receipt = field == "receipt";
    if (ack.remote || ack.receipt)
        return false;
    bool confirmed = false;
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
        if (*key == (receipt ? "message_id" : "feed_id") || (receipt && *key == "message_uid"))
        {
            const auto id = r.ReadUInt();
            if (!id || !*id || ack.remote)
            {
                return false;
            }
            ack.remote = *id;
            ack.mailUid = *key == "message_uid";
        }
        else if (*key == "ok")
        {
            const auto ok = r.ReadBool();
            if (!ok || !*ok || confirmed)
            {
                return false;
            }
            confirmed = true;
        }
        else if (*key == "client_msg_id")
        {
            const auto id = r.ReadText();
            if (!id || id->empty() || !ack.client.empty())
                return false;
            ack.client = *id;
        }
        else if (!r.SkipValue().is_ok())
        {
            return false;
        }
    }
    ack.receipt = receipt;
    return ack.remote && (!receipt || (confirmed && !ack.client.empty()));
}

inline bool ReadAckText(cmp::CborReader& reader, Text& field) noexcept
{
    const auto value = reader.ReadText();
    if (!value || value->empty() || !field.empty())
        return false;
    field = *value;
    return true;
}

// All requests use CBOR. A JSON error or a legacy echo can never confirm a send.
inline bool DecodeAck(Bytes payload, Ack& ack) noexcept
{
    if (!payload.empty() && payload.front() == '{')
        return JsonError({reinterpret_cast<const char*>(payload.data()), payload.size()}, ack);
    cmp::CborReader r{payload};
    const auto n = r.ReadMapHeader();
    if (!n)
    {
        return false;
    }
    bool seenOk = false, seenCursor = false;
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
        else if (*key == "op" || *key == "error")
        {
            if (!ReadAckText(r, *key == "op" ? ack.op : ack.error))
                return false;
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
        else if (*key == "cursor")
        {
            const auto value = r.ReadUInt();
            if (!value || seenCursor)
                return false;
            ack.cursor = *value;
            seenCursor = true;
        }
        else if (*key == "next_cursor")
        {
            auto value = r.ReadUInt();
            if (!value || *value == UINT64_MAX || ack.next != UINT64_MAX)
                return false;
            ack.next = *value;
        }
        else if (*key == "feed" || *key == "receipt")
        {
            if (!ReadRemote(r, *key, ack))
            {
                return false;
            }
        }
        else if (!r.SkipValue().is_ok())
        {
            return false;
        }
    }
    return seenOk && r.IsAtEnd() && (!ack.ok || ack.error.empty());
}

} // namespace gbx::system_image::bridge
