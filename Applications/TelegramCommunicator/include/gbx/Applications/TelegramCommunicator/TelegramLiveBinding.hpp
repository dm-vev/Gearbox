/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: TelegramCommunicator
 * File:   TelegramLiveBinding.hpp
 *
 * Live CompanionBridge IPC, `/sd/cache/telegram.ckpt`, and `/sd/outbox/`
 * persistence binding for `TelegramChatController`, plus dialog/message scroll
 * navigation and media preview cache tracking.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Zero static mutable `.bss`/`.data`; caller supplies checkpoint spans.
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

#include "gbx/Applications/TelegramCommunicator/TelegramChatController.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::telegram_communicator
{

/// @brief Portable CompanionBridge sync + SD cache/outbox port for Telegram.
class ITelegramLivePort
{
public:
    virtual ~ITelegramLivePort() noexcept = default;

    [[nodiscard]] virtual foundation::Status
    EnqueueOutboxMessage(std::int64_t dialogId, std::int64_t messageId,
                         std::string_view textUtf8) noexcept = 0;

    [[nodiscard]] virtual foundation::Status EnqueueReply(std::int64_t dialog, std::int64_t id,
                                                          std::string_view text,
                                                          std::int64_t reply) noexcept
    {
        if (reply)
            return foundation::StatusCode::InvalidArgument;
        return EnqueueOutboxMessage(dialog, id, text);
    }

    [[nodiscard]] virtual foundation::Status
    WriteCache(std::string_view path, std::span<const std::uint8_t> data) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ReadCache(std::string_view path, std::span<std::uint8_t> outData) noexcept = 0;

    [[nodiscard]] virtual bool HasMediaCache(std::uint64_t fileId) const noexcept = 0;
};

/// @brief Connects `TelegramChatController` to `/sd/cache/`, `/sd/outbox/`, and scrolling.
class TelegramLiveBinding
{
public:
    static constexpr std::string_view kCachePath = "/sd/cache/telegram.ckpt";

    TelegramLiveBinding(TelegramChatController& ctrl, ITelegramLivePort& port) noexcept
        : m_ctrl(ctrl)
        , m_port(port)
    {
    }

    /// @brief Queues an outgoing message locally and mirrors it to `/sd/outbox/` for `syncd`.
    [[nodiscard]] foundation::Expected<std::int64_t>
    SendMessage(std::int64_t dialogId, std::string_view textUtf8,
                std::int64_t replyTo = 0LL) noexcept
    {
        if (!m_ctrl.FindDialog(dialogId) || textUtf8.empty() || textUtf8.size() > 159)
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::InvalidArgument});
        if (!m_ctrl.ReserveMessage())
            return foundation::unexpected(foundation::Status{foundation::StatusCode::QueueFull});
        auto msgId = m_ctrl.QueueOutgoing(dialogId, textUtf8, replyTo);
        if (!msgId.has_value())
        {
            return msgId;
        }
        if (const auto st = m_port.EnqueueReply(dialogId, msgId.value(), textUtf8, replyTo);
            !st.is_ok())
        {
            (void)m_ctrl.UpdateReceipt(*msgId, DeliveryReceipt::Failed);
            return foundation::unexpected(st);
        }
        (void)m_ctrl.ClearDraft(dialogId);
        return msgId;
    }

    [[nodiscard]] foundation::Status SaveState(std::span<std::uint8_t> envScratch) noexcept
    {
        const auto n = m_ctrl.SaveCheckpoint(envScratch);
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
        return m_ctrl.LoadCheckpoint(
            envScratch.subspan(0U, std::min(n.value(), envScratch.size())));
    }

    void ScrollDialogs(std::int32_t delta) noexcept
    {
        const std::size_t n = m_ctrl.DialogCount();
        if (n == 0U)
        {
            m_dialogCursor = 0U;
            return;
        }
        m_dialogCursor = static_cast<std::size_t>(
            std::clamp<std::int64_t>(static_cast<std::int64_t>(m_dialogCursor) + delta, 0,
                                     static_cast<std::int64_t>(n - 1U)));
    }

    void ScrollMessages(std::int32_t delta) noexcept
    {
        const std::size_t n = m_ctrl.MessageCount();
        if (n == 0U)
        {
            m_messageCursor = 0U;
            return;
        }
        m_messageCursor = static_cast<std::size_t>(
            std::clamp<std::int64_t>(static_cast<std::int64_t>(m_messageCursor) + delta, 0,
                                     static_cast<std::int64_t>(n - 1U)));
    }

    [[nodiscard]] bool IsMediaCached(std::uint64_t fileId) const noexcept
    {
        return m_port.HasMediaCache(fileId);
    }

    [[nodiscard]] TelegramChatController& Controller() noexcept { return m_ctrl; }
    [[nodiscard]] const TelegramChatController& Controller() const noexcept { return m_ctrl; }
    [[nodiscard]] std::size_t DialogCursor() const noexcept { return m_dialogCursor; }
    [[nodiscard]] std::size_t MessageCursor() const noexcept { return m_messageCursor; }

private:
    TelegramChatController& m_ctrl;
    ITelegramLivePort& m_port;
    std::size_t m_dialogCursor{0U};
    std::size_t m_messageCursor{0U};
};

} // namespace gbx::apps::telegram_communicator
