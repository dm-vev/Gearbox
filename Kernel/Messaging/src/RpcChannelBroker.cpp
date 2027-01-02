/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Messaging)
 * Module: GbxKernelMessaging
 * File:   RpcChannelBroker.cpp
 *
 * Implements RpcChannelBroker endpoint management, generation-tagged call
 * tokens, CRC-32 payload sealing, deadline expiration, and process cleanup.
 */
#include "gbx/Kernel/Messaging/RpcChannelBroker.hpp"

#include <cstring>

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::kernel::messaging
{
namespace
{

bool IsValidEndpointName(std::string_view name) noexcept
{
    if (name.empty() || name.size() > RpcChannelBroker::kMaxEndpointNameBytes ||
        name.find('\0') != std::string_view::npos)
    {
        return false;
    }
    const std::string_view trimmed = foundation::AsciiText::TrimWhitespace(name);
    return !trimmed.empty() && trimmed.size() == name.size();
}

std::uint32_t ComputePayloadCrc(std::span<const std::uint8_t> payload) noexcept
{
    return payload.empty() ? 0U : foundation::Crc32::Compute(payload);
}

} // namespace

foundation::Expected<RpcEndpointId>
RpcChannelBroker::RegisterEndpoint(std::string_view name, const RpcEndpointConfig& config,
                                   const CallerIdentity& serverCaller) noexcept
{
    if (!IsValidEndpointName(name))
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    const foundation::Status access = CapabilityScopeMatcher::CheckScopedDomainAccess(
        serverCaller, config.ownerDomain, config.isolateDomains, config.bindCap,
        GBX_SCOPE_IPC_ENDPOINT_NAME, name, GBX_CAP_SCOPE_ACCESS_BIND);
    if (!access.is_ok())
    {
        return access;
    }
    foundation::ScopedInterruptLock guard(m_lock);
    for (const EndpointSlot& existing : m_endpoints)
    {
        if (existing.active && existing.name.view() == name)
        {
            return foundation::Status{foundation::StatusCode::EndpointAlreadyBound};
        }
    }
    for (EndpointSlot& slot : m_endpoints)
    {
        if (!slot.active)
        {
            slot.active = true;
            slot.endpointId = m_nextEndpointId++;
            slot.ownerProcessId = serverCaller.processId;
            if (!slot.name.assign(name))
            {
                slot = EndpointSlot{};
                return foundation::Status{foundation::StatusCode::InvalidArgument};
            }
            slot.config = config;
            return slot.endpointId;
        }
    }
    return foundation::Status{foundation::StatusCode::QuotaExceeded};
}

foundation::Status RpcChannelBroker::UnregisterEndpoint(RpcEndpointId endpointId,
                                                        GbxProcessId callerProcessId,
                                                        bool privilegedOverride) noexcept
{
    foundation::ScopedInterruptLock guard(m_lock);
    EndpointSlot* endpoint = FindEndpointLocked(endpointId);
    if (endpoint == nullptr)
    {
        return foundation::StatusCode::EndpointNotFound;
    }
    if (!privilegedOverride && endpoint->ownerProcessId != callerProcessId)
    {
        return foundation::StatusCode::AccessDenied;
    }
    ClearEndpointLocked(*endpoint);
    return foundation::Status::ok();
}

foundation::Expected<RpcEndpointId>
RpcChannelBroker::FindEndpoint(std::string_view name, const CallerIdentity& caller) const noexcept
{
    foundation::ScopedInterruptLock guard(m_lock);
    for (const EndpointSlot& endpoint : m_endpoints)
    {
        if (!endpoint.active || endpoint.name.view() != name)
        {
            continue;
        }
        const foundation::Status access = CapabilityScopeMatcher::CheckScopedDomainAccess(
            caller, endpoint.config.ownerDomain, endpoint.config.isolateDomains,
            endpoint.config.connectCap, GBX_SCOPE_IPC_ENDPOINT_NAME, endpoint.name.view(),
            GBX_CAP_SCOPE_ACCESS_CONNECT);
        return access.is_ok() ? foundation::Expected<RpcEndpointId>{endpoint.endpointId}
                              : foundation::Expected<RpcEndpointId>{access};
    }
    return foundation::Status{foundation::StatusCode::EndpointNotFound};
}

foundation::Expected<RpcCallToken>
RpcChannelBroker::BeginCall(RpcEndpointId endpointId, const CallerIdentity& clientCaller,
                            std::uint32_t transactionId, std::uint16_t methodId,
                            std::span<const std::uint8_t> requestPayload,
                            foundation::Deadline deadline) noexcept
{
    if (requestPayload.size() > kMaxRpcPayloadBytes)
    {
        return foundation::Status{foundation::StatusCode::MessageTooLarge};
    }
    if (!requestPayload.empty() && requestPayload.data() == nullptr)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    foundation::ScopedInterruptLock guard(m_lock);
    EndpointSlot* endpoint = FindEndpointLocked(endpointId);
    if (endpoint == nullptr)
    {
        return foundation::Status{foundation::StatusCode::EndpointNotFound};
    }
    const foundation::Status access = CapabilityScopeMatcher::CheckScopedDomainAccess(
        clientCaller, endpoint->config.ownerDomain, endpoint->config.isolateDomains,
        endpoint->config.connectCap, GBX_SCOPE_IPC_ENDPOINT_NAME, endpoint->name.view(),
        GBX_CAP_SCOPE_ACCESS_CONNECT);
    if (!access.is_ok())
    {
        return access;
    }
    for (std::size_t i = 0U; i < kMaxPendingCalls; ++i)
    {
        CallSlot& call = m_calls[i];
        if (call.state != RpcCallState::Empty)
        {
            continue;
        }
        call.state = RpcCallState::Pending;
        call.generation = m_nextGeneration++;
        call.endpointId = endpointId;
        call.serverProcessId = endpoint->ownerProcessId;
        call.clientProcessId = clientCaller.processId;
        call.clientDomain = clientCaller.securityDomainId;
        call.transactionId = transactionId;
        call.methodId = methodId;
        call.deadlineNs = deadline.absolute_nanoseconds();
        call.requestLength = requestPayload.size();
        call.requestCrc32 = ComputePayloadCrc(requestPayload);
        if (!requestPayload.empty())
        {
            std::memcpy(call.requestPayload.data(), requestPayload.data(), requestPayload.size());
        }
        m_wait.Signal(IpcWait::kRequest | endpointId);
        return MakeToken(call.generation, i);
    }
    return foundation::Status{foundation::StatusCode::QueueFull};
}

foundation::Expected<RpcChannelBroker::RequestEnvelope>
RpcChannelBroker::ReceiveRequest(RpcEndpointId endpointId, GbxProcessId serverProcessId,
                                 foundation::MonotonicTime now) noexcept
{
    foundation::ScopedInterruptLock guard(m_lock);
    EndpointSlot* endpoint = FindEndpointLocked(endpointId);
    if (endpoint == nullptr)
    {
        return foundation::Status{foundation::StatusCode::EndpointNotFound};
    }
    if (endpoint->ownerProcessId != serverProcessId)
    {
        return foundation::Status{foundation::StatusCode::AccessDenied};
    }
    std::size_t oldest = kMaxPendingCalls;
    for (std::size_t i = 0U; i < kMaxPendingCalls; ++i)
    {
        CallSlot& call = m_calls[i];
        if (call.endpointId != endpointId || call.state != RpcCallState::Pending)
        {
            continue;
        }
        if (foundation::Deadline{call.deadlineNs}.is_expired(now))
        {
            call.state = RpcCallState::TimedOut;
            m_wait.Signal(IpcWait::kReply | call.generation);
            continue;
        }
        if (oldest == kMaxPendingCalls ||
            m_nextGeneration - call.generation > m_nextGeneration - m_calls[oldest].generation)
            oldest = i;
    }
    if (oldest == kMaxPendingCalls)
        return foundation::Status{foundation::StatusCode::QueueEmpty};
    auto& call = m_calls[oldest];
    call.state = RpcCallState::Delivered;
    RequestEnvelope req{MakeToken(call.generation, oldest),
                        call.transactionId,
                        call.methodId,
                        call.clientProcessId,
                        call.clientDomain,
                        call.deadlineNs,
                        call.requestCrc32,
                        call.requestLength,
                        {}};
    if (call.requestLength > 0U)
    {
        std::memcpy(req.payload.data(), call.requestPayload.data(), call.requestLength);
    }
    return req;
}

foundation::Status RpcChannelBroker::SendReply(RpcCallToken callToken, GbxProcessId serverProcessId,
                                               foundation::Status replyStatus,
                                               std::span<const std::uint8_t> replyPayload) noexcept
{
    if (replyPayload.size() > kMaxRpcPayloadBytes)
    {
        return foundation::StatusCode::MessageTooLarge;
    }
    foundation::ScopedInterruptLock guard(m_lock);
    CallSlot* call = ResolveCallLocked(callToken);
    if (call == nullptr)
    {
        return foundation::StatusCode::StaleHandle;
    }
    if (call->serverProcessId != serverProcessId)
    {
        return foundation::StatusCode::AccessDenied;
    }
    if (call->state == RpcCallState::TimedOut)
    {
        return foundation::StatusCode::TimedOut;
    }
    if (call->state == RpcCallState::PeerClosed)
    {
        return foundation::StatusCode::PeerClosed;
    }
    if (call->state == RpcCallState::Delivered && m_wait.nowNs &&
        m_wait.nowNs(m_wait.context) >= call->deadlineNs)
    {
        call->state = RpcCallState::TimedOut;
        m_wait.Signal(IpcWait::kReply | call->generation);
        return foundation::StatusCode::TimedOut;
    }
    if (call->state != RpcCallState::Delivered)
    {
        return foundation::StatusCode::InvalidState;
    }
    call->replyStatus = replyStatus;
    call->replyLength = replyPayload.size();
    call->replyCrc32 = ComputePayloadCrc(replyPayload);
    if (!replyPayload.empty())
    {
        std::memcpy(call->replyPayload.data(), replyPayload.data(), replyPayload.size());
    }
    call->state = RpcCallState::Replied;
    m_wait.Signal(IpcWait::kReply | call->generation);
    return foundation::Status::ok();
}

foundation::Expected<RpcChannelBroker::ReplyEnvelope>
RpcChannelBroker::PollReply(RpcCallToken callToken, GbxProcessId clientProcessId,
                            foundation::MonotonicTime now) noexcept
{
    foundation::ScopedInterruptLock guard(m_lock);
    CallSlot* call = ResolveCallLocked(callToken);
    if (call == nullptr)
    {
        return foundation::Status{foundation::StatusCode::StaleHandle};
    }
    if (call->clientProcessId != clientProcessId)
    {
        return foundation::Status{foundation::StatusCode::AccessDenied};
    }
    if ((IsActiveCall(call->state) && foundation::Deadline{call->deadlineNs}.is_expired(now)) ||
        call->state == RpcCallState::TimedOut)
    {
        *call = CallSlot{};
        return foundation::Status{foundation::StatusCode::TimedOut};
    }
    if (call->state == RpcCallState::PeerClosed)
    {
        *call = CallSlot{};
        return foundation::Status{foundation::StatusCode::PeerClosed};
    }
    if (call->state != RpcCallState::Replied)
    {
        return foundation::Status{foundation::StatusCode::WouldBlock};
    }
    ReplyEnvelope out{callToken,        call->transactionId, call->replyStatus,
                      call->replyCrc32, call->replyLength,   {}};
    if (call->replyLength > 0U)
    {
        std::memcpy(out.payload.data(), call->replyPayload.data(), call->replyLength);
    }
    *call = CallSlot{};
    return out;
}

std::size_t RpcChannelBroker::CleanupProcess(GbxProcessId exitingProcessId) noexcept
{
    std::size_t cleaned = 0U;
    foundation::ScopedInterruptLock guard(m_lock);
    for (EndpointSlot& endpoint : m_endpoints)
    {
        if (endpoint.active && endpoint.ownerProcessId == exitingProcessId)
        {
            ClearEndpointLocked(endpoint);
            ++cleaned;
        }
    }
    for (CallSlot& call : m_calls)
    {
        if (call.state != RpcCallState::Empty && call.clientProcessId == exitingProcessId)
        {
            call = CallSlot{};
            ++cleaned;
        }
    }
    return cleaned;
}

} // namespace gbx::kernel::messaging
