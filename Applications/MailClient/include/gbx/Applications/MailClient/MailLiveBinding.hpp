/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: MailClient
 * File:   MailLiveBinding.hpp
 *
 * Live `/sd/cache/mail.ckpt` and `/sd/outbox/` persistence binding for
 * `MailInboxModel` with SMTP outbox dispatch hook and list/reader scroll state.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Zero static mutable `.bss`/`.data`; caller provides checkpoint spans.
 *
 * Concurrency:
 *   - Single-threaded app-loop ownership.
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/MailClient/MailInboxModel.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::mail_client
{

/// @brief Portable IMAP/SMTP + SD cache/outbox port for MailClient.
class IMailLivePort
{
public:
    virtual ~IMailLivePort() noexcept = default;

    virtual bool Cancel(std::uint32_t) noexcept { return false; }
    virtual bool RequestSync() noexcept { return false; }
    [[nodiscard]] virtual foundation::Status EnqueueOutbox(const QueuedMail& mail) noexcept = 0;
    [[nodiscard]] virtual foundation::Status
    WriteCache(std::string_view path, std::span<const std::uint8_t> data) noexcept = 0;
    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ReadCache(std::string_view path, std::span<std::uint8_t> outData) noexcept = 0;
};

/// @brief Connects `MailInboxModel` to `/sd/cache/mail.ckpt`, `/sd/outbox/`, and scrolling.
class MailLiveBinding
{
public:
    static constexpr std::string_view kCachePath = "/sd/cache/mail.ckpt";

    MailLiveBinding(MailInboxModel& model, IMailLivePort& port) noexcept
        : m_model(model)
        , m_port(port)
    {
    }

    /// @brief Sets the active compose draft on the underlying inbox model.
    [[nodiscard]] foundation::Status SetDraft(std::string_view recipient, std::string_view subject,
                                              std::string_view body) noexcept
    {
        return m_model.SetDraft(recipient, subject, body);
    }

    /// @brief Queues the active draft locally and persists that exact item to `/sd/outbox/`.
    [[nodiscard]] foundation::Expected<std::uint32_t>
    SendDraftToOutbox(std::uint64_t nowMs) noexcept
    {
        const MailDraft draftSnapshot = m_model.GetDraft();
        auto qId = m_model.QueueDraftForSend(nowMs);
        if (!qId.has_value())
        {
            return qId;
        }
        QueuedMail item{};
        item.queueId = qId.value();
        item.queuedAtMs = nowMs;
        item.recipient = draftSnapshot.recipient;
        item.subject = draftSnapshot.subject;
        item.body = draftSnapshot.body;
        if (const auto st = m_port.EnqueueOutbox(item); !st.is_ok())
        {
            (void)m_model.RemoveQueued(*qId);
            m_model.RestoreDraft(draftSnapshot);
            return foundation::unexpected(st);
        }
        return qId;
    }

    bool Cancel(std::uint32_t id) noexcept { return m_port.Cancel(id) && m_model.RemoveQueued(id); }
    bool RequestSync() noexcept { return m_port.RequestSync(); }
    [[nodiscard]] foundation::Status SaveState(std::span<std::uint8_t> envScratch) noexcept
    {
        const auto n = m_model.SaveCheckpoint(envScratch);
        if (!n.has_value())
        {
            return n.error();
        }
        return m_port.WriteCache(kCachePath,
                                 envScratch.subspan(0U, std::min(n.value(), envScratch.size())));
    }

    [[nodiscard]] foundation::Status LoadState(std::span<std::uint8_t> envScratch) noexcept
    {
        const auto n = m_port.ReadCache(kCachePath, envScratch);
        if (!n.has_value())
        {
            return n.error();
        }
        return m_model.RestoreCheckpoint(
            envScratch.subspan(0U, std::min(n.value(), envScratch.size())));
    }

    void ScrollList(std::int32_t delta) noexcept
    {
        const std::size_t n = m_model.MessageCount();
        if (n == 0U)
        {
            m_listCursor = 0U;
            return;
        }
        m_listCursor = static_cast<std::size_t>(std::clamp<std::int64_t>(
            static_cast<std::int64_t>(m_listCursor) + delta, 0, static_cast<std::int64_t>(n - 1U)));
    }

    void ScrollReader(std::int32_t deltaLines) noexcept
    {
        const std::int64_t next = static_cast<std::int64_t>(m_readerScrollLine) + deltaLines;
        m_readerScrollLine = static_cast<std::size_t>((next < 0) ? 0 : next);
    }

    [[nodiscard]] MailInboxModel& Model() noexcept { return m_model; }
    [[nodiscard]] const MailInboxModel& Model() const noexcept { return m_model; }
    [[nodiscard]] std::size_t ListCursor() const noexcept { return m_listCursor; }
    [[nodiscard]] std::size_t ReaderScrollLine() const noexcept { return m_readerScrollLine; }

private:
    MailInboxModel& m_model;
    IMailLivePort& m_port;
    std::size_t m_listCursor{0U};
    std::size_t m_readerScrollLine{0U};
};

} // namespace gbx::apps::mail_client
