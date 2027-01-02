/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Messaging)
 * Module: GbxKernelMessaging
 * File:   RpcChannelBroker.hpp
 *
 * Declares RpcChannelBroker, a bounded World0 RPC broker with endpoint
 * registration, generation-tagged token correlation, and deadline expiry.
 * Static SRAM arrays guarded by SpinLock; zero heap allocation.
 */

#pragma once
#include "gbx/Kernel/Messaging/IpcWait.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/Messaging/CapabilityScopeMatcher.hpp"

namespace gbx::kernel::messaging
{

using RpcEndpointId = std::uint32_t;
using RpcCallToken = std::uint64_t;

inline constexpr RpcEndpointId kInvalidRpcEndpointId = 0U;
inline constexpr RpcCallToken kInvalidRpcCallToken = 0U;

/// Lifecycle state of a single pending or completed RPC call slot.
enum class RpcCallState : std::uint8_t
{
    Empty = 0U,      ///< Slot is free for reuse.
    Pending = 1U,    ///< Submitted by client, awaiting ReceiveRequest.
    Delivered = 2U,  ///< Handed to server, awaiting SendReply.
    Replied = 3U,    ///< Reply stored, awaiting client PollReply.
    TimedOut = 4U,   ///< Deadline elapsed before completion.
    PeerClosed = 5U, ///< Server endpoint unregistered while call was active.
};

/// Access-control configuration for a registered RPC endpoint.
struct RpcEndpointConfig
{
    GbxSecurityDomainId ownerDomain{GBX_SECURITY_DOMAIN_SYSTEM}; ///< Owning security domain.
    GbxCapabilityMask bindCap{GBX_CAP_IPC_ENDPOINT_BIND};        ///< Cap required to bind.
    GbxCapabilityMask connectCap{GBX_CAP_IPC_ENDPOINT_CONNECT};  ///< Cap required to call.
    bool isolateDomains{true};                                   ///< Enforce domain isolation.
};

/// Bounded World0 RPC broker with endpoint registration, token correlation, and timeout expiry.
class RpcChannelBroker
{
public:
    void BindWait(IpcWait wait) noexcept { m_wait = wait; }
    static constexpr std::size_t kMaxEndpoints = 16U;
    static constexpr std::size_t kMaxPendingCalls = 32U;
    static constexpr std::size_t kMaxEndpointNameBytes = 47U;
    static constexpr std::size_t kMaxRpcPayloadBytes = 256U;

    struct RequestEnvelope
    {
        RpcCallToken callToken{kInvalidRpcCallToken};
        std::uint32_t transactionId{0U};
        std::uint16_t methodId{0U};
        GbxProcessId clientProcessId{0U};
        GbxSecurityDomainId clientDomain{GBX_SECURITY_DOMAIN_DEFAULT};
        std::uint64_t deadlineNs{0U};
        std::uint32_t payloadCrc32{0U};
        std::size_t payloadLength{0U};
        std::array<std::uint8_t, kMaxRpcPayloadBytes> payload{};
    };

    struct ReplyEnvelope
    {
        RpcCallToken callToken{kInvalidRpcCallToken};
        std::uint32_t transactionId{0U};
        foundation::Status status{foundation::Status::ok()};
        std::uint32_t payloadCrc32{0U};
        std::size_t payloadLength{0U};
        std::array<std::uint8_t, kMaxRpcPayloadBytes> payload{};
    };

    RpcChannelBroker() noexcept = default;
    RpcChannelBroker(const RpcChannelBroker&) = delete;
    RpcChannelBroker& operator=(const RpcChannelBroker&) = delete;

    [[nodiscard]] foundation::Expected<RpcEndpointId>
    RegisterEndpoint(std::string_view name, const RpcEndpointConfig& config,
                     const CallerIdentity& serverCaller) noexcept;
    [[nodiscard]] foundation::Status UnregisterEndpoint(RpcEndpointId endpointId,
                                                        GbxProcessId callerProcessId,
                                                        bool privilegedOverride = false) noexcept;
    [[nodiscard]] foundation::Expected<RpcEndpointId>
    FindEndpoint(std::string_view name, const CallerIdentity& caller) const noexcept;
    [[nodiscard]] foundation::Expected<RpcCallToken>
    BeginCall(RpcEndpointId endpointId, const CallerIdentity& clientCaller,
              std::uint32_t transactionId, std::uint16_t methodId,
              std::span<const std::uint8_t> requestPayload, foundation::Deadline deadline) noexcept;
    [[nodiscard]] foundation::Expected<RequestEnvelope>
    ReceiveRequest(RpcEndpointId endpointId, GbxProcessId serverProcessId,
                   foundation::MonotonicTime now) noexcept;
    [[nodiscard]] foundation::Status SendReply(RpcCallToken callToken, GbxProcessId serverProcessId,
                                               foundation::Status replyStatus,
                                               std::span<const std::uint8_t> replyPayload) noexcept;
    [[nodiscard]] foundation::Expected<ReplyEnvelope>
    PollReply(RpcCallToken callToken, GbxProcessId clientProcessId,
              foundation::MonotonicTime now) noexcept;

    [[nodiscard]] foundation::Status WaitForReply(RpcCallToken token, GbxProcessId pid,
                                                  std::uint8_t core) noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        auto* slot = ResolveCallLocked(token);
        if (!slot)
            return foundation::StatusCode::StaleHandle;
        if (slot->clientProcessId != pid)
            return foundation::StatusCode::AccessDenied;
        if (!IsActiveCall(slot->state))
            return foundation::Status::ok();
        return m_wait.Park(core, IpcWait::kReply | slot->generation, GBX_THREAD_BLOCKED_IPC_REPLY,
                           foundation::Deadline{slot->deadlineNs});
    }

    [[nodiscard]] foundation::Status WaitForRequest(RpcEndpointId id, GbxProcessId pid,
                                                    std::uint8_t core,
                                                    foundation::Deadline deadline) noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        auto* ep = FindEndpointLocked(id);
        if (!ep || ep->ownerProcessId != pid)
            return foundation::StatusCode::AccessDenied;
        for (const auto& call : m_calls)
            if (call.endpointId == id && call.state == RpcCallState::Pending)
                return foundation::Status::ok();
        return m_wait.Park(core, IpcWait::kRequest | id, GBX_THREAD_BLOCKED_IPC_RECEIVE, deadline);
    }

    std::size_t ExpireTimedOutCalls(foundation::MonotonicTime now) noexcept
    {
        std::size_t expired = 0U;
        foundation::ScopedInterruptLock guard(m_lock);
        for (CallSlot& call : m_calls)
        {
            if (IsActiveCall(call.state) && foundation::Deadline{call.deadlineNs}.is_expired(now))
            {
                call.state = RpcCallState::TimedOut;
                m_wait.Signal(IpcWait::kReply | call.generation);
                ++expired;
            }
        }
        return expired;
    }

    std::size_t CleanupProcess(GbxProcessId exitingProcessId) noexcept;

    [[nodiscard]] std::size_t ActiveEndpointCount() const noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        std::size_t count = 0U;
        for (const EndpointSlot& endpoint : m_endpoints)
        {
            count += endpoint.active ? 1U : 0U;
        }
        return count;
    }

    [[nodiscard]] std::size_t PendingCallCount() const noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        std::size_t count = 0U;
        for (const CallSlot& call : m_calls)
        {
            count += IsActiveCall(call.state) ? 1U : 0U;
        }
        return count;
    }

private:
    struct EndpointSlot
    {
        bool active{false};
        RpcEndpointId endpointId{kInvalidRpcEndpointId};
        GbxProcessId ownerProcessId{0U};
        foundation::StaticString<kMaxEndpointNameBytes> name{};
        RpcEndpointConfig config{};
    };

    struct CallSlot
    {
        RpcCallState state{RpcCallState::Empty};
        std::uint32_t generation{0U};
        RpcEndpointId endpointId{kInvalidRpcEndpointId};
        GbxProcessId serverProcessId{0U};
        GbxProcessId clientProcessId{0U};
        GbxSecurityDomainId clientDomain{GBX_SECURITY_DOMAIN_DEFAULT};
        std::uint32_t transactionId{0U};
        std::uint16_t methodId{0U};
        std::uint64_t deadlineNs{0U};
        std::uint32_t requestCrc32{0U};
        std::size_t requestLength{0U};
        std::array<std::uint8_t, kMaxRpcPayloadBytes> requestPayload{};
        foundation::Status replyStatus{foundation::Status::ok()};
        std::uint32_t replyCrc32{0U};
        std::size_t replyLength{0U};
        std::array<std::uint8_t, kMaxRpcPayloadBytes> replyPayload{};
    };

    [[nodiscard]] static constexpr RpcCallToken MakeToken(std::uint32_t generation,
                                                          std::size_t slotIndex) noexcept
    {
        return (static_cast<RpcCallToken>(generation) << 32U) |
               static_cast<RpcCallToken>(slotIndex & 0xFFFFFFFFULL);
    }

    [[nodiscard]] static constexpr bool IsActiveCall(RpcCallState state) noexcept
    {
        return state == RpcCallState::Pending || state == RpcCallState::Delivered;
    }

    [[nodiscard]] EndpointSlot* FindEndpointLocked(RpcEndpointId endpointId) noexcept
    {
        for (EndpointSlot& slot : m_endpoints)
        {
            if (endpointId != kInvalidRpcEndpointId && slot.active && slot.endpointId == endpointId)
            {
                return &slot;
            }
        }
        return nullptr;
    }

    [[nodiscard]] CallSlot* ResolveCallLocked(RpcCallToken callToken) noexcept
    {
        const std::uint32_t gen = static_cast<std::uint32_t>(callToken >> 32U);
        const std::size_t idx = static_cast<std::size_t>(callToken & 0xFFFFFFFFULL);
        if (callToken == kInvalidRpcCallToken || idx >= kMaxPendingCalls)
        {
            return nullptr;
        }
        CallSlot& slot = m_calls[idx];
        return (slot.state != RpcCallState::Empty && slot.generation == gen) ? &slot : nullptr;
    }

    void ClearEndpointLocked(EndpointSlot& endpoint) noexcept
    {
        for (CallSlot& call : m_calls)
        {
            if (call.endpointId == endpoint.endpointId && IsActiveCall(call.state))
            {
                call.state = RpcCallState::PeerClosed;
                m_wait.Signal(IpcWait::kReply | call.generation);
            }
        }
        m_wait.Signal(IpcWait::kRequest | endpoint.endpointId);
        endpoint = EndpointSlot{};
    }

    IpcWait m_wait{};
    mutable foundation::InterruptSafeSpinLock m_lock{};
    std::array<EndpointSlot, kMaxEndpoints> m_endpoints{};
    std::array<CallSlot, kMaxPendingCalls> m_calls{};
    std::uint32_t m_nextEndpointId{1U};
    std::uint32_t m_nextGeneration{1U};
};

} // namespace gbx::kernel::messaging
