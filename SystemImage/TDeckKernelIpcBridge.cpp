/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckKernelIpcBridge.cpp
 *
 * Concrete task creation on `DualCoreScheduler`, topic/subscription lifecycle
 * on `PubSubBroker`, and live RPC request handling on `RpcChannelBroker`.
 */

#include "TDeckKernelIpcBridge.hpp"

#include <cstring>

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"

namespace gbx::system_image
{
namespace
{

namespace fnd = gbx::foundation;
namespace msg = gbx::kernel::messaging;

constexpr std::array<std::string_view, TDeckKernelIpcBridge::kTopicCount> kTopicNames{{
    "os.notify",
    "os.power",
    "os.net.link",
    "os.comms.rx",
}};

constexpr std::array<std::string_view, TDeckKernelIpcBridge::kEndpointCount> kEndpointNames{{
    "sys.clock",
    "sys.settings",
    "sys.notify",
    "sys.pkg",
    "sys.vault",
}};

} // namespace

TDeckKernelIpcBridge::TDeckKernelIpcBridge(
    TDeckKernelRuntime& kernel, TDeckStorageClock& storageClock, TDeckLiveServices& services,
    environment::notification_center_service::LiveNotificationHub& notifyHub,
    environment::security_vault_service::KeymasterStore& keymaster) noexcept
    : m_kernel(kernel)
    , m_storageClock(storageClock)
    , m_services(services)
    , m_notifyHub(notifyHub)
    , m_keymaster(keymaster)
{
}

msg::CallerIdentity TDeckKernelIpcBridge::KernelServerIdentity() noexcept
{
    GbxCapabilityProfile caps{};
    caps.struct_size = sizeof(GbxCapabilityProfile);
    caps.mask = GBX_CAP_IPC_ENDPOINT_BIND | GBX_CAP_IPC_ENDPOINT_CONNECT;
    constexpr std::uint8_t kAccess = GBX_CAP_SCOPE_ACCESS_BIND | GBX_CAP_SCOPE_ACCESS_CONNECT;
    caps.rules[0] = {GBX_SCOPE_IPC_ENDPOINT_NAME, kAccess, 2U, "os"};
    caps.rules[1] = {GBX_SCOPE_IPC_ENDPOINT_NAME, kAccess, 3U, "sys"};
    caps.rule_count = 2U;
    return msg::CallerIdentity{1U, GBX_SECURITY_DOMAIN_SYSTEM, caps};
}

fnd::Status TDeckKernelIpcBridge::Initialize(std::uint64_t nowMs) noexcept
{
    RegisterSchedulerTasks(nowMs);
    RegisterPubSubTopics();
    RegisterRpcEndpoints();
    PublishPowerEvent("boot:ready", nowMs);
    return (m_stats.tasksCreated == kTotalTasks && m_stats.topicsRegistered == kTopicCount &&
            m_stats.endpointsRegistered == kEndpointCount)
               ? fnd::Status::ok()
               : fnd::Status{fnd::StatusCode::InternalError};
}

void TDeckKernelIpcBridge::RegisterSchedulerTasks(std::uint64_t nowMs) noexcept
{
    struct TaskSpec
    {
        std::uint8_t priority;
        GbxCoreAffinity affinity;
        std::uint32_t quantumMs;
    };
    constexpr std::array<TaskSpec, kTotalTasks> kSpecs{{
        {10U, GBX_CORE_0_REALTIME, 10U}, // ui_compositor
        {20U, GBX_CORE_0_REALTIME, 10U}, // storage_vfs
        {30U, GBX_CORE_0_REALTIME, 10U}, // ipc_broker
        {30U, GBX_CORE_0_REALTIME, 10U}, // daemon_supervisor
        {15U, GBX_CORE_1_GENERAL, 15U},  // radio_mesh
        {25U, GBX_CORE_1_GENERAL, 15U},  // wifi_sync
    }};
    const fnd::MonotonicTime now{nowMs * 1000000ULL};
    auto& sched = m_kernel.Scheduler();
    for (std::size_t i = 0U; i < kSpecs.size(); ++i)
    {
        const auto id = sched.CreateTask(kSpecs[i].priority, kSpecs[i].affinity,
                                         fnd::Duration::from_milliseconds(kSpecs[i].quantumMs));
        if (id.has_value())
        {
            m_taskIds[i] = id.value();
            if (sched.EnqueueTask(id.value(), now).is_ok())
            {
                ++m_stats.tasksCreated;
            }
        }
    }
}

void TDeckKernelIpcBridge::RegisterPubSubTopics() noexcept
{
    const auto caller = KernelServerIdentity();
    msg::TopicConfig cfg{};
    cfg.ownerDomain = GBX_SECURITY_DOMAIN_SYSTEM;
    cfg.publishCap = GBX_CAP_IPC_ENDPOINT_BIND;
    cfg.subscribeCap = GBX_CAP_IPC_ENDPOINT_CONNECT;
    cfg.isolateDomains = false;
    cfg.policy = msg::BackpressurePolicy::DropOldest;
    auto& broker = m_kernel.PubSub();
    for (std::size_t i = 0U; i < kTopicCount; ++i)
    {
        const auto tid = broker.RegisterTopic(kTopicNames[i], cfg, caller);
        if (tid.has_value())
        {
            m_topicIds[i] = tid.value();
            ++m_stats.topicsRegistered;
        }
    }
    if (m_topicIds[0U] != msg::kInvalidTopicId)
    {
        if (const auto s = broker.Subscribe(m_topicIds[0U], caller); s.has_value())
        {
            m_subIds[0U] = s.value();
        }
    }
    if (m_topicIds[2U] != msg::kInvalidTopicId)
    {
        if (const auto s = broker.Subscribe(m_topicIds[2U], caller); s.has_value())
        {
            m_subIds[1U] = s.value();
        }
    }
}

void TDeckKernelIpcBridge::RegisterRpcEndpoints() noexcept
{
    const auto caller = KernelServerIdentity();
    msg::RpcEndpointConfig cfg{};
    cfg.ownerDomain = GBX_SECURITY_DOMAIN_SYSTEM;
    cfg.bindCap = GBX_CAP_IPC_ENDPOINT_BIND;
    cfg.connectCap = GBX_CAP_IPC_ENDPOINT_CONNECT;
    cfg.isolateDomains = false;
    auto& rpc = m_kernel.Rpc();
    for (std::size_t i = 0U; i < kEndpointCount; ++i)
    {
        const auto eid = rpc.RegisterEndpoint(kEndpointNames[i], cfg, caller);
        if (eid.has_value())
        {
            m_endpointIds[i] = eid.value();
            ++m_stats.endpointsRegistered;
        }
    }
}

void TDeckKernelIpcBridge::PublishEvent(std::size_t topicIndex, std::string_view payload,
                                        std::uint64_t nowMs) noexcept
{
    if (topicIndex >= kTopicCount || m_topicIds[topicIndex] == msg::kInvalidTopicId)
    {
        return;
    }
    const std::size_t len = (payload.size() <= msg::PubSubBroker::kSlabPayloadBytes)
                                ? payload.size()
                                : msg::PubSubBroker::kSlabPayloadBytes;
    const auto bytes =
        std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(payload.data()), len};
    const auto sent = m_kernel.PubSub().PublishSlab(m_topicIds[topicIndex], KernelServerIdentity(),
                                                    bytes, fnd::MonotonicTime{nowMs * 1000000ULL});
    if (sent.has_value())
    {
        ++m_stats.pubSubPublished;
    }
}

void TDeckKernelIpcBridge::DrainSubscriptions() noexcept
{
    const auto pid = KernelServerIdentity().processId;
    for (const auto sid : m_subIds)
    {
        if (sid == msg::kInvalidSubscriptionId)
        {
            continue;
        }
        for (int i = 0; i < 4; ++i)
        {
            const auto msgRes = m_kernel.PubSub().Poll(sid, pid);
            if (!msgRes.has_value())
            {
                break;
            }
            ++m_stats.pubSubDelivered;
        }
    }
}

void TDeckKernelIpcBridge::Tick(std::uint64_t nowMs) noexcept
{
    const fnd::MonotonicTime now{nowMs * 1000000ULL};
    auto& sched = m_kernel.Scheduler();
    (void)sched.AdvanceTo(now);
    if (sched.DispatchCore(kernel::process::DualCoreScheduler::kCoreRealtime, now).has_value())
    {
        ++m_stats.schedulerDispatches;
        (void)sched.YieldCurrent(kernel::process::DualCoreScheduler::kCoreRealtime, now);
    }
    DrainSubscriptions();
    ServicePendingRpc(nowMs);
}

void TDeckKernelIpcBridge::ServicePendingRpc(std::uint64_t nowMs) noexcept
{
    const fnd::MonotonicTime now{nowMs * 1000000ULL};
    (void)m_kernel.Rpc().ExpireTimedOutCalls(now);
    for (std::size_t i = 0U; i < kEndpointCount; ++i)
    {
        ServeEndpoint(i, now, nowMs);
    }
}

void TDeckKernelIpcBridge::ServeEndpoint(std::size_t idx, fnd::MonotonicTime now,
                                         std::uint64_t nowMs) noexcept
{
    if (m_endpointIds[idx] == msg::kInvalidRpcEndpointId)
    {
        return;
    }
    const auto serverPid = KernelServerIdentity().processId;
    for (int iter = 0; iter < 4; ++iter)
    {
        const auto req = m_kernel.Rpc().ReceiveRequest(m_endpointIds[idx], serverPid, now);
        if (!req.has_value())
        {
            break;
        }
        std::array<std::uint8_t, msg::RpcChannelBroker::kMaxRpcPayloadBytes> reply{};
        std::size_t replyLen = 0U;
        const fnd::Status st = HandleRpcMethod(idx, req.value(), reply, replyLen, nowMs);
        (void)m_kernel.Rpc().SendReply(req->callToken, serverPid, st,
                                       std::span<const std::uint8_t>{reply.data(), replyLen});
        ++m_stats.rpcServed;
    }
}

fnd::Status TDeckKernelIpcBridge::HandleRpcMethod(std::size_t idx,
                                                  const msg::RpcChannelBroker::RequestEnvelope& req,
                                                  std::span<std::uint8_t> replyBuf,
                                                  std::size_t& outLen, std::uint64_t nowMs) noexcept
{
    fnd::BinaryWriter w{replyBuf};
    outLen = 0U;
    if (idx == 0U) // sys.clock
    {
        const auto utc = m_storageClock.NowUtc();
        const std::uint64_t sec =
            static_cast<std::uint64_t>(utc.unix_seconds > 0LL ? utc.unix_seconds : 0LL);
        const auto st = w.WriteU64(sec);
        outLen = w.BytesWritten();
        return st;
    }
    if (idx == 1U) // sys.settings
    {
        const std::string_view key{reinterpret_cast<const char*>(req.payload.data()),
                                   req.payloadLength};
        const auto val = m_storageClock.Settings().Store().Get(
            environment::settings_broker_service::SettingsScope::System, key);
        if (!val.has_value())
        {
            return fnd::StatusCode::NotFound;
        }
        const auto st = w.WriteBytes(std::span<const std::uint8_t>{
            reinterpret_cast<const std::uint8_t*>(val.value().data()), val.value().size()});
        outLen = w.BytesWritten();
        return st;
    }
    if (idx == 2U) // sys.notify
    {
        environment::notification_center_service::NotificationItem item{};
        (void)item.appId.assign("ipc");
        (void)item.body.assign(
            std::string_view{reinterpret_cast<const char*>(req.payload.data()), req.payloadLength});
        item.priority = environment::notification_center_service::AlertPriority::Normal;
        item.createdAtMs = nowMs;
        const auto res = m_notifyHub.Publish(item);
        return res.has_value() ? fnd::Status::ok() : res.error();
    }
    if (idx == 3U) // sys.pkg
    {
        const auto st =
            w.WriteU32(static_cast<std::uint32_t>(m_services.PackageRegistry().Count()));
        outLen = w.BytesWritten();
        return st;
    }
    if (idx == 4U) // sys.vault
    {
        const auto st = w.WriteU8(static_cast<std::uint8_t>(m_keymaster.Mode()));
        outLen = w.BytesWritten();
        return st;
    }
    return fnd::StatusCode::NotSupported;
}

} // namespace gbx::system_image
