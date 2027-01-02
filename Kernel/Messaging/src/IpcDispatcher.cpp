/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Messaging (World0)
 * Module: GbxKernelMessaging
 * File:   IpcDispatcher.cpp
 *
 * Implementation of core kernel topic registration, core-affinity routed
 * pub/sub and RPC dispatch, timeout sweeps, and per-process teardown.
 */

#include "gbx/Kernel/Messaging/IpcDispatcher.hpp"

namespace gbx::kernel::messaging
{

namespace
{

struct StaticRouteSpec
{
    std::string_view topicName;
    std::uint8_t targetCore;
    std::uint32_t schemaTypeId;
};

constexpr std::array<StaticRouteSpec, IpcDispatcher::kCoreRouteCount> kCoreTopicSpecs{{
    {"sys.power", 0U, 0x1001U},
    {"sys.timer", 0U, 0x1002U},
    {"sys.fault", 0U, 0x1003U},
    {"sys.storage", 0U, 0x1004U},
    {"sys.radio", 0U, 0x1005U},
    {"sys.input", 1U, 0x1006U},
    {"sys.display", 1U, 0x1007U},
}};

} // namespace

IpcDispatcher::IpcDispatcher(PubSubBroker& pubSub, RpcChannelBroker& rpc, CoreNotifyFn notifyFn,
                             void* notifyContext) noexcept
    : m_pubSub(pubSub)
    , m_rpc(rpc)
    , m_notifyFn(notifyFn)
    , m_notifyContext(notifyContext)
{
}

void IpcDispatcher::SetCoreNotifier(CoreNotifyFn notifyFn, void* notifyContext) noexcept
{
    foundation::ScopedInterruptLock guard(m_lock);
    m_notifyFn = notifyFn;
    m_notifyContext = notifyContext;
}

foundation::Status IpcDispatcher::RegisterCoreTopics(const CallerIdentity& kernelOwner) noexcept
{
    foundation::ScopedInterruptLock guard(m_lock);
    if (m_coreTopicsReady)
        return foundation::StatusCode::AlreadyExists;
    for (std::size_t i = 0U; i < kCoreRouteCount; ++i)
    {
        const StaticRouteSpec& spec = kCoreTopicSpecs[i];
        TopicConfig cfg{};
        cfg.schemaTypeId = spec.schemaTypeId;
        cfg.ownerDomain = kernelOwner.securityDomainId;
        cfg.publishCap = GBX_CAP_IPC_ENDPOINT_BIND;
        cfg.subscribeCap = GBX_CAP_IPC_ENDPOINT_CONNECT;
        cfg.isolateDomains = false;
        cfg.policy = BackpressurePolicy::DropOldest;

        auto reg = m_pubSub.RegisterTopic(spec.topicName, cfg, kernelOwner);
        if (!reg.has_value())
        {
            ClearRoutesLocked();
            return reg.error();
        }
        m_routes[i] = TopicRouteDescriptor{
            spec.topicName,
            reg.value(),
            spec.targetCore,
            spec.schemaTypeId,
        };
    }
    m_coreTopicsReady = true;
    return foundation::Status::ok();
}

foundation::Expected<std::size_t>
IpcDispatcher::PublishRouted(KernelTopicRouteKind routeKind, const CallerIdentity& caller,
                             std::span<const std::uint8_t> payload,
                             foundation::MonotonicTime now) noexcept
{
    const auto info = RouteInfo(routeKind);
    if (!info.has_value())
        return foundation::Status{foundation::StatusCode::InvalidState};
    const auto route = *info;
    auto enqueued = m_pubSub.PublishSlab(route.topicId, caller, payload, now);
    if (!enqueued.has_value())
    {
        return enqueued.error();
    }
    Notify(route.targetCore, route.schemaTypeId, false);
    return enqueued;
}

foundation::Expected<RpcCallToken>
IpcDispatcher::DispatchRpcCall(RpcEndpointId endpointId, std::uint8_t serverCore,
                               const CallerIdentity& clientCaller, std::uint32_t transactionId,
                               std::uint16_t methodId, std::span<const std::uint8_t> requestPayload,
                               foundation::Deadline deadline) noexcept
{
    if (serverCore > 1U)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    auto token = m_rpc.BeginCall(endpointId, clientCaller, transactionId, methodId, requestPayload,
                                 deadline);
    if (!token.has_value())
    {
        return token.error();
    }
    Notify(serverCore, methodId, true);
    return token;
}

std::size_t IpcDispatcher::Tick(foundation::MonotonicTime now) noexcept
{
    const std::size_t expired = m_rpc.ExpireTimedOutCalls(now);
    foundation::ScopedInterruptLock guard(m_lock);
    m_stats.expiredRpcCalls += expired;
    return expired;
}

std::size_t IpcDispatcher::CleanupProcess(GbxProcessId exitingProcessId) noexcept
{
    const std::size_t removedPubSub = m_pubSub.CleanupProcess(exitingProcessId);
    const std::size_t removedRpc = m_rpc.CleanupProcess(exitingProcessId);
    foundation::ScopedInterruptLock guard(m_lock);
    ++m_stats.cleanedProcesses;
    return removedPubSub + removedRpc;
}

foundation::Expected<TopicRouteDescriptor>
IpcDispatcher::RouteInfo(KernelTopicRouteKind routeKind) const noexcept
{
    foundation::ScopedInterruptLock guard(m_lock);
    const auto idx = static_cast<std::size_t>(routeKind);
    if (idx >= kCoreRouteCount || !m_coreTopicsReady)
    {
        return foundation::Status{foundation::StatusCode::NotFound};
    }
    return m_routes[idx];
}

std::uint8_t IpcDispatcher::ConsumePendingCoreMask() noexcept
{
    foundation::ScopedInterruptLock guard(m_lock);
    const std::uint8_t mask = m_pendingCoreMask;
    m_pendingCoreMask = 0U;
    return mask;
}

void IpcDispatcher::ClearRoutesLocked() noexcept
{
    CallerIdentity owner{};
    owner.securityDomainId = GBX_SECURITY_DOMAIN_SYSTEM;
    for (auto& route : m_routes)
    {
        if (route.topicId != kInvalidTopicId)
            (void)m_pubSub.UnregisterTopic(route.topicId, owner);
        route = {};
    }
    m_coreTopicsReady = false;
}

void IpcDispatcher::Notify(std::uint8_t core, std::uint32_t tag, bool rpc) noexcept
{
    CoreNotifyFn fn;
    void* ctx;
    {
        foundation::ScopedInterruptLock guard(m_lock);
        if (rpc)
            ++m_stats.dispatchedRpc;
        else
            ++m_stats.dispatchedPubSub;
        m_pendingCoreMask |= static_cast<std::uint8_t>(1U << core);
        fn = m_notifyFn;
        ctx = m_notifyContext;
        if (fn)
            ++m_stats.coreNotifications;
    }
    if (fn)
        fn(core, tag, ctx);
}

void IpcDispatcher::Reset() noexcept
{
    foundation::ScopedInterruptLock guard(m_lock);
    ClearRoutesLocked();
    m_pendingCoreMask = 0U;
    m_coreTopicsReady = false;
    m_stats = IpcDispatcherStats{};
}

} // namespace gbx::kernel::messaging
