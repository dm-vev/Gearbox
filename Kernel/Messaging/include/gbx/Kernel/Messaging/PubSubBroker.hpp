/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Messaging)
 * Module: GbxKernelMessaging
 * File:   PubSubBroker.hpp
 *
 * Declares PubSubBroker, a static SRAM-backed typed pub/sub broker supporting
 * reference-counted slab copies and zero-copy descriptors. Guarded by SpinLock.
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
#include "gbx/MemoryManagement/SlabCache.hpp"

namespace gbx::kernel::messaging
{
using TopicId = std::uint32_t;
using SubscriptionId = std::uint32_t;
inline constexpr TopicId kInvalidTopicId = 0U;
inline constexpr SubscriptionId kInvalidSubscriptionId = 0U;

/// Backpressure behavior when a subscriber's fixed queue is full.
enum class BackpressurePolicy : std::uint8_t
{
    DropNewest = 0U, ///< Discard the incoming message.
    DropOldest = 1U, ///< Evict the oldest queued message and release its slab.
};

/// Payload transport representation stored in a subscriber queue entry.
enum class PayloadStorageKind : std::uint8_t
{
    Empty = 0U,              ///< Zero-length notification message.
    SlabCopy = 1U,           ///< Reference-counted block in m_payloadPool.
    ZeroCopyDescriptor = 2U, ///< External buffer descriptor with generation/CRC.
};

/// Descriptor referencing a caller-owned buffer for zero-copy publication.
struct ZeroCopyDescriptor
{
    std::uint64_t bufferId{0U};        ///< Caller-assigned buffer identifier.
    const std::uint8_t* data{nullptr}; ///< Pointer to readable payload bytes.
    std::size_t length{0U};            ///< Payload byte length.
    std::uint32_t generation{0U};      ///< Lifetime/reuse generation tag.
    std::uint32_t crc32{0U};           ///< Optional CRC-32 (computed if zero).
};

/// Access-control and delivery policy configured when registering a topic.
struct TopicConfig
{
    std::uint32_t schemaTypeId{0U};                               ///< Optional schema identifier.
    GbxSecurityDomainId ownerDomain{GBX_SECURITY_DOMAIN_SYSTEM};  ///< Owning security domain.
    GbxCapabilityMask publishCap{GBX_CAP_IPC_ENDPOINT_BIND};      ///< Required publish cap.
    GbxCapabilityMask subscribeCap{GBX_CAP_IPC_ENDPOINT_CONNECT}; ///< Required subscribe cap.
    bool isolateDomains{true};                                    ///< Enforce domain matching.
    BackpressurePolicy policy{BackpressurePolicy::DropNewest};    ///< Full-queue policy.
};

/// Per-topic delivery, backpressure, and authorization counters.
struct TopicStats
{
    std::uint64_t publishedCount{0U};
    std::uint64_t deliveredCount{0U};
    std::uint64_t droppedBackpressure{0U};
    std::uint64_t droppedNoSpaceSlab{0U};
    std::uint64_t capabilityDenials{0U};
    std::size_t subscriberCount{0U};
};

/// Static SRAM-backed typed pub/sub broker supporting slab-copied and zero-copy descriptors.
class PubSubBroker
{
public:
    [[nodiscard]] foundation::Status WaitForMessage(SubscriptionId id, GbxProcessId pid,
                                                    std::uint8_t core,
                                                    foundation::Deadline deadline) noexcept;
    void BindWait(IpcWait wait) noexcept { m_wait = wait; }
    static constexpr std::size_t kMaxTopics = 16U;
    static constexpr std::size_t kMaxSubscribersPerTopic = 8U;
    static constexpr std::size_t kMaxTopicNameBytes = 47U;
    static constexpr std::size_t kSubscriberQueueDepth = 8U;
    static constexpr std::size_t kSlabPayloadBytes = 128U;
    static constexpr std::size_t kSlabBlockCount = 64U;

    struct DeliveredMessage
    {
        TopicId topicId{kInvalidTopicId};
        std::uint32_t schemaTypeId{0U};
        std::uint64_t sequence{0U};
        GbxProcessId senderProcessId{0U};
        GbxSecurityDomainId senderDomain{GBX_SECURITY_DOMAIN_DEFAULT};
        std::uint64_t timestampNs{0U};
        PayloadStorageKind storageKind{PayloadStorageKind::Empty};
        std::uint32_t crc32{0U};
        std::uint64_t bufferId{0U};
        std::uint32_t bufferGeneration{0U};
        std::size_t payloadLength{0U};
        std::array<std::uint8_t, kSlabPayloadBytes> inlineCopy{};
        const std::uint8_t* zeroCopyPtr{nullptr};
    };

    PubSubBroker() noexcept = default;
    PubSubBroker(const PubSubBroker&) = delete;
    PubSubBroker& operator=(const PubSubBroker&) = delete;

    [[nodiscard]] foundation::Expected<TopicId>
    RegisterTopic(std::string_view name, const TopicConfig& config,
                  const CallerIdentity& caller) noexcept;
    [[nodiscard]] foundation::Status UnregisterTopic(TopicId topicId,
                                                     const CallerIdentity& caller) noexcept;
    [[nodiscard]] foundation::Expected<TopicId> FindTopic(std::string_view name) const noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        for (const TopicSlot& topic : m_topics)
        {
            if (topic.active && topic.name.view() == name)
            {
                return topic.topicId;
            }
        }
        return foundation::Status{foundation::StatusCode::EndpointNotFound};
    }
    [[nodiscard]] foundation::Expected<SubscriptionId>
    Subscribe(TopicId topicId, const CallerIdentity& caller) noexcept;
    [[nodiscard]] foundation::Status Unsubscribe(SubscriptionId subscriptionId,
                                                 GbxProcessId callerProcessId) noexcept;
    [[nodiscard]] foundation::Expected<DeliveredMessage>
    Poll(SubscriptionId subscriptionId, GbxProcessId callerProcessId) noexcept;
    std::size_t CleanupProcess(GbxProcessId exitingProcessId) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    PublishSlab(TopicId topicId, const CallerIdentity& caller,
                std::span<const std::uint8_t> payload, foundation::MonotonicTime now) noexcept
    {
        if (payload.size() > kSlabPayloadBytes)
        {
            return foundation::Status{foundation::StatusCode::MessageTooLarge};
        }
        const auto kind =
            payload.empty() ? PayloadStorageKind::Empty : PayloadStorageKind::SlabCopy;
        return PublishInternal(topicId, caller, kind, payload, ZeroCopyDescriptor{}, now);
    }

    [[nodiscard]] foundation::Expected<std::size_t>
    PublishZeroCopy(TopicId topicId, const CallerIdentity& caller,
                    const ZeroCopyDescriptor& descriptor, foundation::MonotonicTime now) noexcept
    {
        if (descriptor.length > 0U && descriptor.data == nullptr)
        {
            return foundation::Status{foundation::StatusCode::InvalidArgument};
        }
        return PublishInternal(topicId, caller, PayloadStorageKind::ZeroCopyDescriptor, {},
                               descriptor, now);
    }

    [[nodiscard]] foundation::Expected<TopicStats> GetTopicStats(TopicId topicId) const noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        const std::size_t idx = FindTopicIndexLocked(topicId);
        return (idx < kMaxTopics) ? foundation::Expected<TopicStats>{m_topics[idx].stats}
                                  : foundation::Expected<TopicStats>{foundation::Status{
                                        foundation::StatusCode::EndpointNotFound}};
    }

    [[nodiscard]] memory::SlabCacheTelemetry GetSlabTelemetry() const noexcept
    {
        return m_payloadPool.telemetry();
    }

    [[nodiscard]] std::uint64_t SlabReleaseErrors() const noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        return m_slabReleaseErrors;
    }

    [[nodiscard]] std::size_t ActiveTopicCount() const noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        std::size_t count = 0U;
        for (const TopicSlot& topic : m_topics)
        {
            count += topic.active ? 1U : 0U;
        }
        return count;
    }

private:
    struct SlabSlot
    {
        bool active{false};
        void* pointer{nullptr};
        std::size_t length{0U};
        std::uint32_t crc32{0U};
        std::uint16_t refCount{0U};
    };

    struct QueueEntry
    {
        TopicId topicId{kInvalidTopicId};
        std::uint32_t schemaTypeId{0U};
        std::uint64_t sequence{0U};
        GbxProcessId senderProcessId{0U};
        GbxSecurityDomainId senderDomain{GBX_SECURITY_DOMAIN_DEFAULT};
        std::uint64_t timestampNs{0U};
        PayloadStorageKind storageKind{PayloadStorageKind::Empty};
        std::uint32_t slabIndex{static_cast<std::uint32_t>(kSlabBlockCount)};
        ZeroCopyDescriptor zeroCopy{};
    };

    struct SubscriberSlot
    {
        bool active{false};
        SubscriptionId subscriptionId{kInvalidSubscriptionId};
        GbxProcessId ownerProcessId{0U};
        std::size_t head{0U};
        std::size_t count{0U};
        std::array<QueueEntry, kSubscriberQueueDepth> queue{};

        [[nodiscard]] QueueEntry PopFront() noexcept
        {
            const QueueEntry entry = queue[head];
            queue[head] = QueueEntry{};
            head = (head + 1U) % kSubscriberQueueDepth;
            --count;
            return entry;
        }
    };

    struct TopicSlot
    {
        bool active{false};
        TopicId topicId{kInvalidTopicId};
        GbxProcessId ownerProcessId{0U};
        foundation::StaticString<kMaxTopicNameBytes> name{};
        TopicConfig config{};
        TopicStats stats{};
        std::uint64_t nextSequence{1U};
        std::array<SubscriberSlot, kMaxSubscribersPerTopic> subscribers{};
    };

    [[nodiscard]] std::size_t FindTopicIndexLocked(TopicId topicId) const noexcept
    {
        for (std::size_t i = 0U; i < kMaxTopics && topicId != kInvalidTopicId; ++i)
        {
            if (m_topics[i].active && m_topics[i].topicId == topicId)
            {
                return i;
            }
        }
        return kMaxTopics;
    }

    void RetainSlabLocked(std::uint32_t idx) noexcept
    {
        if (idx < kSlabBlockCount && m_slabSlots[idx].active)
        {
            ++m_slabSlots[idx].refCount;
        }
    }

    void ReleaseSlabLocked(std::uint32_t idx) noexcept
    {
        if (idx >= kSlabBlockCount || !m_slabSlots[idx].active)
        {
            return;
        }
        SlabSlot& slot = m_slabSlots[idx];
        if (slot.refCount > 0U)
        {
            --slot.refCount;
            if (slot.refCount == 0U)
            {
                m_slabReleaseErrors += m_payloadPool.deallocate(slot.pointer).is_ok() ? 0U : 1U;
                slot = SlabSlot{};
            }
        }
    }

    void ClearSubscriberLocked(SubscriberSlot& sub) noexcept
    {
        while (sub.count > 0U)
        {
            const QueueEntry entry = sub.PopFront();
            if (entry.storageKind == PayloadStorageKind::SlabCopy)
            {
                ReleaseSlabLocked(entry.slabIndex);
            }
        }
        m_wait.Signal(IpcWait::kSubscriber | sub.subscriptionId);
        sub = SubscriberSlot{};
    }

    void ClearTopicLocked(TopicSlot& topic) noexcept
    {
        for (SubscriberSlot& sub : topic.subscribers)
        {
            if (sub.active)
            {
                ClearSubscriberLocked(sub);
            }
        }
        topic = TopicSlot{};
    }

    [[nodiscard]] SubscriberSlot* RequireSubscriberLocked(SubscriptionId subscriptionId,
                                                          GbxProcessId callerProcessId,
                                                          TopicSlot*& outTopic,
                                                          foundation::Status& outStatus) noexcept;
    [[nodiscard]] TopicSlot* AccessTopicLocked(TopicId topicId, const CallerIdentity& caller,
                                               bool isPublish,
                                               foundation::Status& outStatus) noexcept;
    [[nodiscard]] foundation::Expected<std::uint32_t>
    AllocateSlabLocked(std::span<const std::uint8_t> payload) noexcept;
    [[nodiscard]] std::size_t EnqueueToSubscribersLocked(TopicSlot& topic,
                                                         const QueueEntry& proto) noexcept;
    [[nodiscard]] foundation::Expected<std::size_t>
    PublishInternal(TopicId topicId, const CallerIdentity& caller, PayloadStorageKind kind,
                    std::span<const std::uint8_t> slabBytes, const ZeroCopyDescriptor& zeroCopy,
                    foundation::MonotonicTime now) noexcept;

    IpcWait m_wait{};
    mutable foundation::InterruptSafeSpinLock m_lock{};
    memory::SlabCache<kSlabPayloadBytes, kSlabBlockCount> m_payloadPool{};
    std::array<SlabSlot, kSlabBlockCount> m_slabSlots{};
    std::array<TopicSlot, kMaxTopics> m_topics{};
    std::uint32_t m_nextTopicId{1U};
    std::uint32_t m_nextSubscriptionId{1U};
    std::uint64_t m_slabReleaseErrors{0U};
};

} // namespace gbx::kernel::messaging
