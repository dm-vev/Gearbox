/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Messaging)
 * Module: GbxKernelMessaging
 * File:   PubSubBroker.cpp
 *
 * Implements PubSubBroker topic lifecycle, capability/domain enforcement,
 * reference-counted slab fan-out, backpressure eviction, and process cleanup.
 */
#include "gbx/Kernel/Messaging/PubSubBroker.hpp"

#include <cstring>

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::kernel::messaging
{
constexpr std::uint32_t kNoSlabIndex = static_cast<std::uint32_t>(PubSubBroker::kSlabBlockCount);

PubSubBroker::SubscriberSlot*
PubSubBroker::RequireSubscriberLocked(SubscriptionId subscriptionId, GbxProcessId callerProcessId,
                                      TopicSlot*& outTopic, foundation::Status& outStatus) noexcept
{
    outTopic = nullptr;
    outStatus = (subscriptionId == kInvalidSubscriptionId) ? foundation::StatusCode::InvalidArgument
                                                           : foundation::StatusCode::NotFound;
    for (TopicSlot& topic : m_topics)
    {
        for (SubscriberSlot& sub : topic.subscribers)
        {
            if (subscriptionId != kInvalidSubscriptionId && topic.active && sub.active &&
                sub.subscriptionId == subscriptionId)
            {
                const bool owned = (sub.ownerProcessId == callerProcessId);
                outTopic = owned ? &topic : nullptr;
                outStatus = owned ? foundation::Status::ok() : foundation::StatusCode::AccessDenied;
                return owned ? &sub : nullptr;
            }
        }
    }
    return nullptr;
}

PubSubBroker::TopicSlot* PubSubBroker::AccessTopicLocked(TopicId topicId,
                                                         const CallerIdentity& caller,
                                                         bool isPublish,
                                                         foundation::Status& outStatus) noexcept
{
    const std::size_t idx = FindTopicIndexLocked(topicId);
    if (idx >= kMaxTopics)
    {
        outStatus = foundation::StatusCode::EndpointNotFound;
        return nullptr;
    }
    TopicSlot& topic = m_topics[idx];
    const GbxCapabilityMask cap = isPublish ? topic.config.publishCap : topic.config.subscribeCap;
    const auto flag = static_cast<std::uint8_t>(isPublish ? GBX_CAP_SCOPE_ACCESS_BIND
                                                          : GBX_CAP_SCOPE_ACCESS_CONNECT);
    outStatus = CapabilityScopeMatcher::CheckScopedDomainAccess(
        caller, topic.config.ownerDomain, topic.config.isolateDomains, cap,
        GBX_SCOPE_IPC_ENDPOINT_NAME, topic.name.view(), flag);
    topic.stats.capabilityDenials += outStatus.is_ok() ? 0U : 1U;
    return outStatus.is_ok() ? &topic : nullptr;
}

foundation::Expected<std::uint32_t>
PubSubBroker::AllocateSlabLocked(std::span<const std::uint8_t> payload) noexcept
{
    for (std::uint32_t i = 0U; i < kSlabBlockCount; ++i)
    {
        if (m_slabSlots[i].active)
        {
            continue;
        }
        void* block = m_payloadPool.allocate();
        if (block == nullptr)
        {
            return foundation::Status{foundation::StatusCode::OutOfMemory};
        }
        std::memcpy(block, payload.data(), payload.size());
        m_slabSlots[i] =
            SlabSlot{true, block, payload.size(), foundation::Crc32::Compute(payload), 0U};
        return i;
    }
    return foundation::Status{foundation::StatusCode::OutOfMemory};
}

std::size_t PubSubBroker::EnqueueToSubscribersLocked(TopicSlot& topic,
                                                     const QueueEntry& proto) noexcept
{
    std::size_t enqueued = 0U;
    for (SubscriberSlot& sub : topic.subscribers)
    {
        if (!sub.active)
        {
            continue;
        }
        if (sub.count >= kSubscriberQueueDepth)
        {
            ++topic.stats.droppedBackpressure;
            if (topic.config.policy == BackpressurePolicy::DropNewest)
            {
                continue;
            }
            const QueueEntry evicted = sub.PopFront();
            if (evicted.storageKind == PayloadStorageKind::SlabCopy)
            {
                ReleaseSlabLocked(evicted.slabIndex);
            }
        }
        sub.queue[(sub.head + sub.count++) % kSubscriberQueueDepth] = proto;
        if (proto.storageKind == PayloadStorageKind::SlabCopy)
        {
            RetainSlabLocked(proto.slabIndex);
        }
        m_wait.Signal(IpcWait::kSubscriber | sub.subscriptionId);
        ++enqueued;
    }
    return enqueued;
}

foundation::Expected<TopicId> PubSubBroker::RegisterTopic(std::string_view name,
                                                          const TopicConfig& config,
                                                          const CallerIdentity& caller) noexcept
{
    if (name.empty() || name.size() > kMaxTopicNameBytes ||
        name.find('\0') != std::string_view::npos ||
        foundation::AsciiText::TrimWhitespace(name).size() != name.size())
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    const foundation::Status access = CapabilityScopeMatcher::CheckScopedDomainAccess(
        caller, config.ownerDomain, config.isolateDomains, config.publishCap,
        GBX_SCOPE_IPC_ENDPOINT_NAME, name, GBX_CAP_SCOPE_ACCESS_BIND);
    if (!access.is_ok())
    {
        return access;
    }
    foundation::ScopedInterruptLock guard(m_lock);
    TopicSlot* freeSlot = nullptr;
    for (TopicSlot& slot : m_topics)
    {
        if (slot.active && slot.name.view() == name)
        {
            return foundation::Status{foundation::StatusCode::EndpointAlreadyBound};
        }
        freeSlot = (!slot.active && freeSlot == nullptr) ? &slot : freeSlot;
    }
    if (freeSlot == nullptr)
    {
        return foundation::Status{foundation::StatusCode::QuotaExceeded};
    }
    *freeSlot = TopicSlot{};
    freeSlot->active = true;
    freeSlot->topicId = m_nextTopicId++;
    freeSlot->ownerProcessId = caller.processId;
    freeSlot->config = config;
    if (!freeSlot->name.assign(name))
    {
        *freeSlot = TopicSlot{};
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    return freeSlot->topicId;
}

foundation::Status PubSubBroker::UnregisterTopic(TopicId topicId,
                                                 const CallerIdentity& caller) noexcept
{
    foundation::ScopedInterruptLock guard(m_lock);
    const std::size_t idx = FindTopicIndexLocked(topicId);
    if (idx >= kMaxTopics)
    {
        return foundation::StatusCode::EndpointNotFound;
    }
    if (caller.securityDomainId != GBX_SECURITY_DOMAIN_SYSTEM &&
        m_topics[idx].ownerProcessId != caller.processId)
    {
        return foundation::StatusCode::AccessDenied;
    }
    ClearTopicLocked(m_topics[idx]);
    return foundation::Status::ok();
}

foundation::Expected<SubscriptionId> PubSubBroker::Subscribe(TopicId topicId,
                                                             const CallerIdentity& caller) noexcept
{
    foundation::ScopedInterruptLock guard(m_lock);
    foundation::Status access = foundation::Status::ok();
    TopicSlot* topic = AccessTopicLocked(topicId, caller, false, access);
    if (topic == nullptr)
    {
        return access;
    }
    for (SubscriberSlot& sub : topic->subscribers)
    {
        if (!sub.active)
        {
            sub = SubscriberSlot{};
            sub.active = true;
            sub.subscriptionId = m_nextSubscriptionId++;
            sub.ownerProcessId = caller.processId;
            ++topic->stats.subscriberCount;
            return sub.subscriptionId;
        }
    }
    return foundation::Status{foundation::StatusCode::QuotaExceeded};
}

foundation::Status PubSubBroker::Unsubscribe(SubscriptionId subscriptionId,
                                             GbxProcessId callerProcessId) noexcept
{
    foundation::ScopedInterruptLock guard(m_lock);
    TopicSlot* topic = nullptr;
    foundation::Status status = foundation::Status::ok();
    SubscriberSlot* sub = RequireSubscriberLocked(subscriptionId, callerProcessId, topic, status);
    if (sub == nullptr)
    {
        return status;
    }
    ClearSubscriberLocked(*sub);
    topic->stats.subscriberCount -= (topic->stats.subscriberCount > 0U) ? 1U : 0U;
    return foundation::Status::ok();
}

foundation::Expected<std::size_t>
PubSubBroker::PublishInternal(TopicId topicId, const CallerIdentity& caller,
                              PayloadStorageKind kind, std::span<const std::uint8_t> slabBytes,
                              const ZeroCopyDescriptor& zeroCopy,
                              foundation::MonotonicTime now) noexcept
{
    foundation::ScopedInterruptLock guard(m_lock);
    foundation::Status access = foundation::Status::ok();
    TopicSlot* topic = AccessTopicLocked(topicId, caller, true, access);
    if (topic == nullptr)
    {
        return access;
    }
    std::uint32_t slabIndex = kNoSlabIndex;
    if (kind == PayloadStorageKind::SlabCopy)
    {
        const auto alloc = AllocateSlabLocked(slabBytes);
        if (!alloc.has_value())
        {
            ++topic->stats.droppedNoSpaceSlab;
            return alloc.error();
        }
        slabIndex = alloc.value();
    }
    ZeroCopyDescriptor zc = zeroCopy;
    if (kind == PayloadStorageKind::ZeroCopyDescriptor && zc.crc32 == 0U && zc.length > 0U)
    {
        zc.crc32 = foundation::Crc32::Compute(std::span<const std::uint8_t>{zc.data, zc.length});
    }
    const QueueEntry proto{topic->topicId,
                           topic->config.schemaTypeId,
                           topic->nextSequence++,
                           caller.processId,
                           caller.securityDomainId,
                           now.nanoseconds(),
                           kind,
                           slabIndex,
                           zc};
    const std::size_t enqueued = EnqueueToSubscribersLocked(*topic, proto);
    if (slabIndex < kSlabBlockCount && m_slabSlots[slabIndex].refCount == 0U)
    {
        // No active subscriber retained the slab; drop immediately to prevent leaks.
        m_slabSlots[slabIndex].refCount = 1U;
        ReleaseSlabLocked(slabIndex);
    }
    ++topic->stats.publishedCount;
    return enqueued;
}

foundation::Expected<PubSubBroker::DeliveredMessage>
PubSubBroker::Poll(SubscriptionId subscriptionId, GbxProcessId callerProcessId) noexcept
{
    foundation::ScopedInterruptLock guard(m_lock);
    TopicSlot* topic = nullptr;
    foundation::Status status = foundation::Status::ok();
    SubscriberSlot* sub = RequireSubscriberLocked(subscriptionId, callerProcessId, topic, status);
    if (sub == nullptr || sub->count == 0U)
    {
        return foundation::Status{sub == nullptr ? status.code()
                                                 : foundation::StatusCode::QueueEmpty};
    }
    const QueueEntry e = sub->PopFront();
    DeliveredMessage out{
        e.topicId,           e.schemaTypeId,        e.sequence,        e.senderProcessId,
        e.senderDomain,      e.timestampNs,         e.storageKind,     e.zeroCopy.crc32,
        e.zeroCopy.bufferId, e.zeroCopy.generation, e.zeroCopy.length, {},
        e.zeroCopy.data};
    if (e.storageKind == PayloadStorageKind::SlabCopy && e.slabIndex < kSlabBlockCount)
    {
        const SlabSlot& slab = m_slabSlots[e.slabIndex];
        out.payloadLength = slab.length;
        out.crc32 = slab.crc32;
        std::memcpy(out.inlineCopy.data(), slab.pointer, slab.length);
        ReleaseSlabLocked(e.slabIndex);
    }
    ++topic->stats.deliveredCount;
    return out;
}

foundation::Status PubSubBroker::WaitForMessage(SubscriptionId id, GbxProcessId pid,
                                                std::uint8_t core,
                                                foundation::Deadline deadline) noexcept
{
    foundation::ScopedInterruptLock guard(m_lock);
    TopicSlot* topic = nullptr;
    foundation::Status st = foundation::Status::ok();
    auto* sub = RequireSubscriberLocked(id, pid, topic, st);
    if (!sub || sub->count)
        return st;
    return m_wait.Park(core, IpcWait::kSubscriber | id, GBX_THREAD_BLOCKED_IPC_RECEIVE, deadline);
}

std::size_t PubSubBroker::CleanupProcess(GbxProcessId exitingProcessId) noexcept
{
    std::size_t removed = 0U;
    foundation::ScopedInterruptLock guard(m_lock);
    for (TopicSlot& topic : m_topics)
    {
        if (topic.active && topic.ownerProcessId == exitingProcessId)
        {
            ClearTopicLocked(topic);
            ++removed;
            continue;
        }
        for (SubscriberSlot& sub : topic.subscribers)
        {
            if (topic.active && sub.active && sub.ownerProcessId == exitingProcessId)
            {
                ClearSubscriberLocked(sub);
                topic.stats.subscriberCount -= (topic.stats.subscriberCount > 0U) ? 1U : 0U;
                ++removed;
            }
        }
    }
    return removed;
}
} // namespace gbx::kernel::messaging
