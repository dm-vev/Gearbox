/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Messaging (World0)
 * Module: GbxKernelMessaging
 * File:   IpcDispatcher.hpp
 *
 * Runtime IPC dispatcher uniting `PubSubBroker` and `RpcChannelBroker` with
 * deterministic core topic routing, RPC timeout expiry, and atomic process
 * cleanup across both brokers.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Zero OS/application domain concepts in Layer 1 kernel topic names.
 *
 * Concurrency:
 *   - Brokers synchronize their own internal tables; dispatcher tracks core
 *     notification bits for cross-core wake signaling.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/Messaging/PubSubBroker.hpp"
#include "gbx/Kernel/Messaging/RpcChannelBroker.hpp"

namespace gbx::kernel::messaging
{

using CoreNotifyFn = void (*)(std::uint8_t targetCore, std::uint32_t routeTag,
                              void* context) noexcept;

enum class KernelTopicRouteKind : std::uint8_t
{
    Power = 0U,
    Timer = 1U,
    Fault = 2U,
    Storage = 3U,
    Radio = 4U,
    Input = 5U,
    Display = 6U,
    Count = 7U,
};

struct TopicRouteDescriptor
{
    std::string_view topicName{};
    TopicId topicId{kInvalidTopicId};
    std::uint8_t targetCore{0U};
    std::uint32_t schemaTypeId{0U};
};

struct IpcDispatcherStats
{
    std::uint64_t dispatchedPubSub{0U};
    std::uint64_t dispatchedRpc{0U};
    std::uint64_t expiredRpcCalls{0U};
    std::uint64_t cleanedProcesses{0U};
    std::uint64_t coreNotifications{0U};
};

// Runtime dispatcher bridging PubSubBroker and RpcChannelBroker across dual CPU cores.
// Registers core kernel topics with deterministic core affinity and drives expiry/cleanup.
class IpcDispatcher
{
public:
    static constexpr std::size_t kCoreRouteCount =
        static_cast<std::size_t>(KernelTopicRouteKind::Count);

    IpcDispatcher(PubSubBroker& pubSub, RpcChannelBroker& rpc, CoreNotifyFn notifyFn = nullptr,
                  void* notifyContext = nullptr) noexcept;

    void SetCoreNotifier(CoreNotifyFn notifyFn, void* notifyContext) noexcept;

    [[nodiscard]] foundation::Status RegisterCoreTopics(const CallerIdentity& kernelOwner) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    PublishRouted(KernelTopicRouteKind routeKind, const CallerIdentity& caller,
                  std::span<const std::uint8_t> payload, foundation::MonotonicTime now) noexcept;

    [[nodiscard]] foundation::Expected<RpcCallToken>
    DispatchRpcCall(RpcEndpointId endpointId, std::uint8_t serverCore,
                    const CallerIdentity& clientCaller, std::uint32_t transactionId,
                    std::uint16_t methodId, std::span<const std::uint8_t> requestPayload,
                    foundation::Deadline deadline) noexcept;

    std::size_t Tick(foundation::MonotonicTime now) noexcept;
    std::size_t CleanupProcess(GbxProcessId exitingProcessId) noexcept;

    [[nodiscard]] foundation::Expected<TopicRouteDescriptor>
    RouteInfo(KernelTopicRouteKind routeKind) const noexcept;

    [[nodiscard]] std::uint8_t ConsumePendingCoreMask() noexcept;
    [[nodiscard]] IpcDispatcherStats Stats() const noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        return m_stats;
    }
    [[nodiscard]] bool CoreTopicsReady() const noexcept
    {
        foundation::ScopedInterruptLock guard(m_lock);
        return m_coreTopicsReady;
    }

    void Reset() noexcept;

private:
    mutable foundation::InterruptSafeSpinLock m_lock{};
    void Notify(std::uint8_t core, std::uint32_t tag, bool rpc) noexcept;
    void ClearRoutesLocked() noexcept;
    PubSubBroker& m_pubSub;
    RpcChannelBroker& m_rpc;
    CoreNotifyFn m_notifyFn{nullptr};
    void* m_notifyContext{nullptr};
    std::array<TopicRouteDescriptor, kCoreRouteCount> m_routes{};
    std::uint8_t m_pendingCoreMask{0U};
    bool m_coreTopicsReady{false};
    IpcDispatcherStats m_stats{};
};

} // namespace gbx::kernel::messaging
