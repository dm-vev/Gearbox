/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckKernelIpcBridge.hpp
 *
 * Activates the microkernel's `DualCoreScheduler` tasks, `PubSubBroker` topics,
 * and `RpcChannelBroker` endpoints with live runtime handlers so IPC,
 * scheduling, and World1 service lookups execute end-to-end. Zero heap.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "TDeckKernelRuntime.hpp"
#include "TDeckLiveServices.hpp"
#include "TDeckStorageClock.hpp"
#include "gbx/Environment/NotificationCenterService/LiveNotificationHub.hpp"
#include "gbx/Environment/SecurityVaultService/KeymasterStore.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::system_image
{

struct KernelIpcStats
{
    std::size_t tasksCreated{0U};
    std::size_t topicsRegistered{0U};
    std::size_t endpointsRegistered{0U};
    std::uint32_t pubSubPublished{0U};
    std::uint32_t pubSubDelivered{0U};
    std::uint32_t rpcServed{0U};
    std::uint32_t schedulerDispatches{0U};
};

/// @brief Bridges live OS services to `DualCoreScheduler`, `PubSubBroker`, and `RpcChannelBroker`.
class TDeckKernelIpcBridge
{
public:
    static constexpr std::size_t kCore0TaskCount = 4U;
    static constexpr std::size_t kCore1TaskCount = 2U;
    static constexpr std::size_t kTotalTasks = kCore0TaskCount + kCore1TaskCount;
    static constexpr std::size_t kTopicCount = 4U;
    static constexpr std::size_t kEndpointCount = 5U;

    TDeckKernelIpcBridge(TDeckKernelRuntime& kernel, TDeckStorageClock& storageClock,
                         TDeckLiveServices& services,
                         environment::notification_center_service::LiveNotificationHub& notifyHub,
                         environment::security_vault_service::KeymasterStore& keymaster) noexcept;

    [[nodiscard]] foundation::Status Initialize(std::uint64_t nowMs) noexcept;
    void Tick(std::uint64_t nowMs) noexcept;
    void ServicePendingRpc(std::uint64_t nowMs) noexcept;

    void PublishEvent(std::size_t topicIndex, std::string_view payload,
                      std::uint64_t nowMs) noexcept;
    void PublishNotifyEvent(std::string_view text, std::uint64_t nowMs) noexcept
    {
        PublishEvent(0U, text, nowMs);
    }
    void PublishPowerEvent(std::string_view text, std::uint64_t nowMs) noexcept
    {
        PublishEvent(1U, text, nowMs);
    }
    void PublishNetLinkEvent(std::string_view text, std::uint64_t nowMs) noexcept
    {
        PublishEvent(2U, text, nowMs);
    }
    void PublishCommsRxEvent(std::string_view text, std::uint64_t nowMs) noexcept
    {
        PublishEvent(3U, text, nowMs);
    }

    [[nodiscard]] kernel::messaging::TopicId TopicAt(std::size_t idx) const noexcept
    {
        return (idx < kTopicCount) ? m_topicIds[idx] : kernel::messaging::kInvalidTopicId;
    }
    [[nodiscard]] kernel::messaging::RpcEndpointId EndpointAt(std::size_t idx) const noexcept
    {
        return (idx < kEndpointCount) ? m_endpointIds[idx]
                                      : kernel::messaging::kInvalidRpcEndpointId;
    }
    [[nodiscard]] KernelIpcStats Stats() const noexcept { return m_stats; }
    [[nodiscard]] static kernel::messaging::CallerIdentity KernelServerIdentity() noexcept;

private:
    void RegisterSchedulerTasks(std::uint64_t nowMs) noexcept;
    void RegisterPubSubTopics() noexcept;
    void RegisterRpcEndpoints() noexcept;
    void DrainSubscriptions() noexcept;
    void ServeEndpoint(std::size_t idx, foundation::MonotonicTime now,
                       std::uint64_t nowMs) noexcept;
    [[nodiscard]] foundation::Status HandleRpcMethod(
        std::size_t idx, const kernel::messaging::RpcChannelBroker::RequestEnvelope& req,
        std::span<std::uint8_t> replyBuf, std::size_t& outLen, std::uint64_t nowMs) noexcept;

    TDeckKernelRuntime& m_kernel;
    TDeckStorageClock& m_storageClock;
    TDeckLiveServices& m_services;
    environment::notification_center_service::LiveNotificationHub& m_notifyHub;
    environment::security_vault_service::KeymasterStore& m_keymaster;

    std::array<std::uint16_t, kTotalTasks> m_taskIds{};
    std::array<kernel::messaging::TopicId, kTopicCount> m_topicIds{};
    std::array<kernel::messaging::SubscriptionId, 2U> m_subIds{};
    std::array<kernel::messaging::RpcEndpointId, kEndpointCount> m_endpointIds{};
    KernelIpcStats m_stats{};
};

} // namespace gbx::system_image
