/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   SyncSessionClient.hpp
 *
 * Zero-heap companion sync session client driving HELLO authentication,
 * PING/PONG liveness, outbox flushing with retry backoff, and multi-frame
 * inbound digest/chunk decoding over an abstract framed transport.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Companion/BridgeFrameCodec.hpp"
#include "gbx/Api/Companion/BridgeMessageCodec.hpp"
#include "gbx/Environment/CompanionSyncService/BurstSyncFsm.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::companion_sync_service
{
namespace detail
{

inline void SkipJsonWs(std::string_view s, std::size_t& p) noexcept
{
    while (p < s.size() && (s[p] == ' ' || s[p] == '\t' || s[p] == '\r' || s[p] == '\n'))
    {
        ++p;
    }
}

[[nodiscard]] inline bool ReadJsonString(std::string_view s, std::size_t& p,
                                         std::string_view& out) noexcept
{
    if (p >= s.size() || s[p] != '"')
    {
        return false;
    }
    const std::size_t start = ++p;
    while (p < s.size())
    {
        const char ch = s[p++];
        if (ch == '\\' && ++p > s.size())
        {
            return false;
        }
        if (ch == '"')
        {
            out = s.substr(start, p - start - 1U);
            return true;
        }
    }
    return false;
}

[[nodiscard]] inline bool SkipJsonValue(std::string_view s, std::size_t& p) noexcept
{
    SkipJsonWs(s, p);
    std::string_view ign{};
    if (p < s.size() && s[p] == '"')
    {
        return ReadJsonString(s, p, ign);
    }
    if (p < s.size() && (s[p] == '{' || s[p] == '['))
    {
        for (int depth = 0; p < s.size();)
        {
            const char ch = s[p];
            if (ch == '"')
            {
                if (!ReadJsonString(s, p, ign))
                {
                    return false;
                }
                continue;
            }
            if ((ch == '{' || ch == '[') && ++depth > 32)
            {
                return false;
            }
            if ((ch == '}' || ch == ']') && --depth == 0)
            {
                ++p;
                return true;
            }
            ++p;
        }
        return false;
    }
    const std::size_t start = p;
    while (p < s.size() && std::string_view{",}] \t\r\n"}.find(s[p]) == std::string_view::npos)
    {
        ++p;
    }
    return p > start;
}

[[nodiscard]] inline bool IsJsonAckOk(std::span<const std::uint8_t> payload) noexcept
{
    const std::string_view s{reinterpret_cast<const char*>(payload.data()), payload.size()};
    std::size_t p = 0U;
    SkipJsonWs(s, p);
    if (p >= s.size() || s[p] != '{')
    {
        return false;
    }
    ++p;
    bool sawOk = false;
    while (p < s.size())
    {
        std::string_view key{};
        SkipJsonWs(s, p);
        if (!ReadJsonString(s, p, key))
        {
            return false;
        }
        SkipJsonWs(s, p);
        if (p >= s.size() || s[p] != ':')
        {
            return false;
        }
        ++p;
        SkipJsonWs(s, p);
        if (key == "ok")
        {
            if (!s.substr(p).starts_with("true"))
            {
                return false;
            }
            sawOk = true;
            p += 4U;
        }
        else if (!SkipJsonValue(s, p))
        {
            return false;
        }
        SkipJsonWs(s, p);
        if (p >= s.size())
        {
            return false;
        }
        const char sep = s[p++];
        if (sep == '}')
        {
            SkipJsonWs(s, p);
            return p == s.size() && sawOk;
        }
        if (sep != ',')
        {
            return false;
        }
    }
    return false;
}

} // namespace detail

/// Transport abstraction for framed gearbox-bridge links (TLS 1.3 socket or mock).
class ISyncTransport
{
public:
    virtual ~ISyncTransport() = default;

    /// Sends one encoded bridge frame across the underlying transport.
    [[nodiscard]] virtual foundation::Status
    Send(std::span<const std::uint8_t> frameBytes) noexcept = 0;

    /// Receives one encoded bridge frame into destination and returns byte count.
    [[nodiscard]] virtual foundation::Expected<std::size_t>
    Receive(std::span<std::uint8_t> destination) noexcept = 0;
};

/// Optional caller-supplied (e.g. PSRAM) scratch spans matching full GRBX frames.
struct SyncIoBuffers
{
    std::span<std::uint8_t> tx{};
    std::span<std::uint8_t> rx{};
    std::span<std::uint8_t> scratch{};
};

/// Decoded inbound bridge data frame covering all 4 streaming notification types.
struct InboundBridgeMessage
{
    api::companion::BridgeMessageType msgType{api::companion::BridgeMessageType::TelegramDigest};
    std::uint32_t seqId{0U};
    api::companion::TelegramDigestMessage telegram{};
    api::companion::MailDigestMessage mail{};
    api::companion::RssItemMessage rss{};
    api::companion::AiChunkMessage aiChunk{};
};

/// Callback sink for multi-frame inbound bridge notifications.
class ISyncInboundSink
{
public:
    virtual ~ISyncInboundSink() = default;

    virtual void OnTelegramDigest(const api::companion::TelegramDigestMessage& msg) noexcept
    {
        static_cast<void>(msg);
    }
    virtual void OnMailDigest(const api::companion::MailDigestMessage& msg) noexcept
    {
        static_cast<void>(msg);
    }
    virtual void OnRssItem(const api::companion::RssItemMessage& msg) noexcept
    {
        static_cast<void>(msg);
    }
    virtual void OnAiChunk(const api::companion::AiChunkMessage& msg) noexcept
    {
        static_cast<void>(msg);
    }
};

/// Zero-heap companion sync session client driving HELLO auth, PING/PONG,
/// outbox flushing with retry backoff, and multi-frame inbound ingestion.
class SyncSessionClient
{
public:
    static constexpr std::size_t kIoBufferBytes = 512U;
    static constexpr std::size_t kFullPayloadBufferBytes =
        api::companion::BridgeFrameCodec::kMaxPayloadBytes;
    static constexpr std::size_t kFullFrameBufferBytes =
        api::companion::BridgeFrameCodec::kMaxFrameBytes;
    static constexpr std::size_t kDefaultMaxDrainFrames = 64U;

    explicit SyncSessionClient(ISyncTransport& transport, BurstSyncFsm& fsm) noexcept
        : m_transport(transport)
        , m_fsm(fsm)
    {
    }
    SyncSessionClient(ISyncTransport& transport, BurstSyncFsm& fsm,
                      const SyncIoBuffers& ioBuffers) noexcept
        : m_transport(transport)
        , m_fsm(fsm)
        , m_externalBuffers(ioBuffers)
    {
    }

    [[nodiscard]] bool IsAuthenticated() const noexcept { return m_authenticated; }
    [[nodiscard]] std::uint32_t NextSeqId() const noexcept { return m_nextSeqId; }
    [[nodiscard]] std::uint32_t LastAckedSeqId() const noexcept { return m_lastAckedSeqId; }
    [[nodiscard]] std::size_t TxCapacity() const noexcept { return TxBuf().size(); }
    [[nodiscard]] std::size_t RxCapacity() const noexcept { return RxBuf().size(); }
    [[nodiscard]] std::size_t LastDrainedDataFrames() const noexcept
    {
        return m_lastDrainedDataFrames;
    }

    /// Registers an optional sink invoked for data frames drained during transactions.
    void SetInboundSink(ISyncInboundSink* sink) noexcept { m_inboundSink = sink; }

    /// Strictly validates CBOR or JSON OUTBOX_ACK payloads for an explicit ok:true.
    [[nodiscard]] static bool IsAckOk(std::span<const std::uint8_t> ackPayload) noexcept;

    /// Authenticates the session with a bearer token via HELLO/HELLO_ACK.
    [[nodiscard]] foundation::Status HandshakeHello(std::string_view bearerToken,
                                                    std::uint64_t nowMs) noexcept;
    /// Sends a timestamped PING and verifies an exact echoed PONG payload.
    [[nodiscard]] foundation::Status SendPing(std::uint64_t nowMs) noexcept;
    /// Flushes ready outbox entries allowed by the current burst lease and cap.
    [[nodiscard]] foundation::Expected<std::size_t> FlushOutbox(std::uint64_t nowMs) noexcept;

    /// Sends a frame and drains any preceding data frames until the terminal ACK/PONG.
    [[nodiscard]] foundation::Expected<api::companion::BridgeFrame>
    TransactFrame(api::companion::BridgeMessageType msgType, std::uint32_t seqId,
                  std::span<const std::uint8_t> payload) noexcept;

    /// Drains inbound data frames into sink until OUTBOX_ACK, PONG, or HELLO_ACK arrives.
    [[nodiscard]] foundation::Expected<api::companion::BridgeFrame>
    DrainResponseFrames(std::size_t maxFrames = kDefaultMaxDrainFrames,
                        ISyncInboundSink* sink = nullptr, bool stopOnFinalAiChunk = false) noexcept;

    /// Decodes an inbound framed TELEGRAM_DIGEST notification into outDigest.
    [[nodiscard]] foundation::Status
    IngestInboundFrame(std::span<const std::uint8_t> rawFrame,
                       api::companion::TelegramDigestMessage& outDigest) noexcept;
    /// Decodes any supported inbound data frame (Telegram, Mail, RSS, AI) into outMessage.
    [[nodiscard]] foundation::Status IngestInboundFrame(std::span<const std::uint8_t> rawFrame,
                                                        InboundBridgeMessage& outMessage) noexcept;
    /// Decodes any supported inbound data frame and dispatches it to sink.
    [[nodiscard]] foundation::Status IngestInboundFrame(std::span<const std::uint8_t> rawFrame,
                                                        ISyncInboundSink& sink) noexcept;
    /// Clears authentication state and resets sequence tracking counters.
    void Reset() noexcept
    {
        m_authenticated = false;
        m_nextSeqId = 1U;
        m_lastAckedSeqId = 0U;
        m_lastDrainedDataFrames = 0U;
    }

private:
    [[nodiscard]] std::uint32_t AllocateSeqId() noexcept
    {
        const std::uint32_t id = m_nextSeqId;
        m_nextSeqId = (m_nextSeqId == 0xFFFFFFFFU) ? 1U : (m_nextSeqId + 1U);
        return id;
    }
    [[nodiscard]] std::span<std::uint8_t> TxBuf() noexcept
    {
        return m_externalBuffers.tx.empty() ? std::span<std::uint8_t>{m_txBuffer}
                                            : m_externalBuffers.tx;
    }
    [[nodiscard]] std::span<const std::uint8_t> TxBuf() const noexcept
    {
        return m_externalBuffers.tx.empty() ? std::span<const std::uint8_t>{m_txBuffer}
                                            : m_externalBuffers.tx;
    }
    [[nodiscard]] std::span<std::uint8_t> RxBuf() noexcept
    {
        return m_externalBuffers.rx.empty() ? std::span<std::uint8_t>{m_rxBuffer}
                                            : m_externalBuffers.rx;
    }
    [[nodiscard]] std::span<const std::uint8_t> RxBuf() const noexcept
    {
        return m_externalBuffers.rx.empty() ? std::span<const std::uint8_t>{m_rxBuffer}
                                            : m_externalBuffers.rx;
    }
    [[nodiscard]] std::span<std::uint8_t> ScratchBuf() noexcept
    {
        return m_externalBuffers.scratch.empty() ? std::span<std::uint8_t>{m_cborBuffer}
                                                 : m_externalBuffers.scratch;
    }

    ISyncTransport& m_transport;
    BurstSyncFsm& m_fsm;
    SyncIoBuffers m_externalBuffers{};
    ISyncInboundSink* m_inboundSink{nullptr};
    std::uint32_t m_nextSeqId{1U};
    std::uint32_t m_lastAckedSeqId{0U};
    std::size_t m_lastDrainedDataFrames{0U};
    bool m_authenticated{false};
    std::array<std::uint8_t, kIoBufferBytes> m_txBuffer{};
    std::array<std::uint8_t, kIoBufferBytes> m_rxBuffer{};
    std::array<std::uint8_t, kIoBufferBytes> m_cborBuffer{};
};

} // namespace gbx::environment::companion_sync_service
