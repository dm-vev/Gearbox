/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: MeshCommunicator
 * File:   MeshLiveBinding.hpp
 *
 * Live radio/IPC, `/sd/cache/mesh.ckpt`, and `/sd/outbox/` binding for
 * `MeshChatController`. Enforces strict return-value checking on
 * `ComposeWireMessage()` before transmitting or marking threads read, persists
 * protocol hot-switches, queues offline packets, and tracks scroll cursors.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Zero static mutable `.bss`/`.data`; caller provides scratch spans.
 *   - Never transmits empty/malformed frames or ignores compose errors.
 *
 * Concurrency:
 *   - Single-threaded UI/app-loop ownership.
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/MeshCommunicator/MeshChatController.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::mesh_communicator
{

/// @brief Portable LoRa radio/IPC + SD cache port for MeshCommunicator.
class IMeshLivePort
{
public:
    virtual ~IMeshLivePort() noexcept = default;

    virtual void Changed() noexcept {}
    [[nodiscard]] virtual foundation::Status
    TransmitWire(api::mesh_radio::MeshProtocolKind proto,
                 std::span<const std::uint8_t> wireBytes) noexcept = 0;

    [[nodiscard]] virtual foundation::Status
    NotifyProtocolSwitch(api::mesh_radio::MeshProtocolKind nextProto) noexcept = 0;

    [[nodiscard]] virtual foundation::Status
    WriteCache(std::string_view path, std::span<const std::uint8_t> data) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ReadCache(std::string_view path, std::span<std::uint8_t> outData) noexcept = 0;

    [[nodiscard]] virtual foundation::Status
    QueueOutbox(api::mesh_radio::MeshProtocolKind proto,
                std::span<const std::uint8_t> wireBytes) noexcept = 0;
};

/// @brief Live session controller adding checked TX, SD cache/outbox, and scrolling to Mesh.
class MeshLiveBinding
{
public:
    static constexpr std::string_view kCachePath = "/sd/cache/mesh.ckpt";
    static constexpr std::string_view kOutboxDir = "/sd/outbox";

    MeshLiveBinding(MeshChatController& ctrl, IMeshLivePort& port) noexcept
        : m_ctrl(ctrl)
        , m_port(port)
    {
    }

    /// @brief Checks `ComposeWireMessage()` strictly before TX; queues to `/sd/outbox/` on failure.
    [[nodiscard]] foundation::Expected<WireComposeResult>
    ComposeTransmit(std::string_view text, std::span<std::uint8_t> wireScratch,
                    std::uint64_t nowMs) noexcept
    {
        if (!m_ctrl.ActiveThread())
            return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
        const auto previous = *m_ctrl.ActiveThread();
        const auto tracker = m_ctrl.AckState();
        const auto tx = m_ctrl.ComposeWireMessage(text, wireScratch, nowMs);
        if (!tx.has_value())
        {
            return foundation::unexpected(tx.error());
        }
        if (tx->wireBytes == 0U || tx->wireBytes > wireScratch.size())
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::MalformedPayload});
        }
        const auto frame = wireScratch.subspan(0U, tx->wireBytes);
        const auto sendSt = m_port.TransmitWire(tx->protocol, frame);
        if (!sendSt.is_ok())
        {
            if (const auto qSt = m_port.QueueOutbox(tx->protocol, frame); !qSt.is_ok())
            {
                m_ctrl.UndoTransmit(previous, tracker, false);
                return foundation::unexpected(qSt);
            }
            m_ctrl.UndoTransmit(previous, tracker, true);
            m_port.Changed();
            ++m_outboxQueued;
            return foundation::unexpected(sendSt);
        }
        m_ctrl.MarkActiveRead();
        ++m_txSentCount;
        return tx.value();
    }

    /// @brief Hot-switches between MeshCore and Meshtastic and notifies `meshd` port.
    [[nodiscard]] foundation::Expected<api::mesh_radio::MeshProtocolKind> SwitchProtocol() noexcept
    {
        const auto next = m_ctrl.HotSwitchProtocol();
        if (const auto st = m_port.NotifyProtocolSwitch(next); !st.is_ok())
        {
            (void)m_ctrl.HotSwitchProtocol();
            return foundation::unexpected(st);
        }
        return next;
    }

    /// @brief Persists full controller checkpoint to `/sd/cache/mesh.ckpt`.
    [[nodiscard]] foundation::Status SaveState(std::span<std::uint8_t> envScratch,
                                               std::span<std::uint8_t> scratch) noexcept
    {
        const auto n = m_ctrl.SaveCheckpoint(envScratch, scratch);
        if (!n.has_value())
        {
            return n.error();
        }
        return m_port.WriteCache(kCachePath,
                                 envScratch.subspan(0U, std::min(n.value(), envScratch.size())));
    }

    /// @brief Restores controller state from `/sd/cache/mesh.ckpt`.
    [[nodiscard]] foundation::Status LoadState(std::span<std::uint8_t> envScratch) noexcept
    {
        const auto n = m_port.ReadCache(kCachePath, envScratch);
        if (!n.has_value())
        {
            return n.error();
        }
        return m_ctrl.RestoreCheckpoint(
            envScratch.subspan(0U, std::min(n.value(), envScratch.size())));
    }

    /// @brief Scrolls the active thread cursor safely and selects the highlighted thread.
    void Changed() noexcept { m_port.Changed(); }
    void ScrollThread(std::int32_t delta) noexcept
    {
        const std::size_t count = m_ctrl.ThreadCount();
        if (count == 0U)
        {
            return;
        }
        const std::int64_t next = std::clamp<std::int64_t>(
            static_cast<std::int64_t>(m_ctrl.SelectedThreadIndex()) + delta, 0,
            static_cast<std::int64_t>(count - 1U));
        (void)m_ctrl.SelectThread(static_cast<std::size_t>(next));
    }

    /// @brief Scrolls the filtered node list cursor safely.
    void ScrollNodeCursor(std::int32_t delta) noexcept
    {
        const std::size_t count = m_ctrl.NodeCount();
        if (count == 0U)
        {
            m_nodeCursor = 0U;
            return;
        }
        const std::int64_t next =
            std::clamp<std::int64_t>(static_cast<std::int64_t>(m_nodeCursor) + delta, 0,
                                     static_cast<std::int64_t>(count - 1U));
        m_nodeCursor = static_cast<std::size_t>(next);
    }

    [[nodiscard]] MeshChatController& Controller() noexcept { return m_ctrl; }
    [[nodiscard]] const MeshChatController& Controller() const noexcept { return m_ctrl; }
    [[nodiscard]] std::uint32_t TxSentCount() const noexcept { return m_txSentCount; }
    [[nodiscard]] std::uint32_t OutboxQueuedCount() const noexcept { return m_outboxQueued; }
    [[nodiscard]] std::size_t NodeCursor() const noexcept { return m_nodeCursor; }

private:
    MeshChatController& m_ctrl;
    IMeshLivePort& m_port;
    std::uint32_t m_txSentCount{0U};
    std::uint32_t m_outboxQueued{0U};
    std::size_t m_nodeCursor{0U};
};

} // namespace gbx::apps::mesh_communicator
