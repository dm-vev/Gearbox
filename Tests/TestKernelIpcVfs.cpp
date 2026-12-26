/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestKernelIpcVfs.cpp
 *
 * Unit tests for kernel IPC endpoints, ring queues, and VFS mount routing.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Foundation/Crc32.hpp"
#include "gbx/Kernel/Messaging/CapabilityScopeMatcher.hpp"
#include "gbx/Kernel/Messaging/PubSubBroker.hpp"
#include "gbx/Kernel/Messaging/RpcChannelBroker.hpp"
#include "gbx/Kernel/VirtualFileSystem/MountTable.hpp"
#include "gbx/Kernel/VirtualFileSystem/PathNormalizer.hpp"
#include "gbx/Kernel/VirtualFileSystem/VfsRouter.hpp"

namespace
{

using namespace gbx::foundation;
using namespace gbx::kernel::messaging;
using namespace gbx::kernel::virtual_file_system;

int Fail(const char* message) noexcept
{
    (void)std::fputs(message, stderr);
    (void)std::fputc('\n', stderr);
    return 1;
}

void AddRule(GbxCapabilityProfile& profile, GbxCapabilityScopeKind kind, std::uint8_t access,
             std::string_view pattern) noexcept
{
    if (profile.rule_count >= GBX_MAX_CAPABILITY_RULES || pattern.size() >= 60U)
    {
        return;
    }
    GbxCapabilityRule& rule = profile.rules[profile.rule_count++];
    rule.kind = kind;
    rule.access_flags = access;
    rule.pattern_length = static_cast<std::uint16_t>(pattern.size());
    std::memcpy(rule.pattern, pattern.data(), pattern.size());
    rule.pattern[pattern.size()] = '\0';
}

CallerIdentity MakeCaller(GbxProcessId pid, GbxSecurityDomainId domain,
                          GbxCapabilityMask mask) noexcept
{
    CallerIdentity id{};
    id.processId = pid;
    id.securityDomainId = domain;
    id.capabilities.struct_size = sizeof(GbxCapabilityProfile);
    id.capabilities.mask = mask;
    return id;
}

class MemoryVfsBackend final : public IVfsMountBackend
{
public:
    explicit MemoryVfsBackend(std::string_view label) noexcept
        : m_label(label)
    {
    }

    [[nodiscard]] Expected<std::uint64_t> Open(std::string_view relativePath,
                                               GbxOpenFlags /*openFlags*/) noexcept override
    {
        if (!m_lastPath.assign(relativePath))
        {
            return Status{StatusCode::PathTooLong};
        }
        ++m_openCount;
        return m_nextHandle++;
    }

    [[nodiscard]] Status Close(std::uint64_t /*backendHandle*/) noexcept override
    {
        ++m_closeCount;
        return Status::ok();
    }

    [[nodiscard]] Expected<std::size_t> Read(std::uint64_t /*backendHandle*/, std::uint64_t offset,
                                             std::span<std::uint8_t> outBuffer) noexcept override
    {
        if (offset >= m_length)
        {
            return static_cast<std::size_t>(0U);
        }
        const std::size_t avail = m_length - static_cast<std::size_t>(offset);
        const std::size_t count = (avail < outBuffer.size()) ? avail : outBuffer.size();
        std::memcpy(outBuffer.data(), m_data.data() + offset, count);
        return count;
    }

    [[nodiscard]] Expected<std::size_t> Write(std::uint64_t /*backendHandle*/, std::uint64_t offset,
                                              std::span<const std::uint8_t> data) noexcept override
    {
        if (offset + data.size() > m_data.size())
        {
            return Status{StatusCode::NoSpaceLeft};
        }
        std::memcpy(m_data.data() + offset, data.data(), data.size());
        const std::size_t end = static_cast<std::size_t>(offset) + data.size();
        m_length = (end > m_length) ? end : m_length;
        return data.size();
    }

    [[nodiscard]] Expected<VfsStatInfo> Stat(std::string_view relativePath) noexcept override
    {
        if (!m_lastPath.assign(relativePath))
        {
            return Status{StatusCode::PathTooLong};
        }
        return VfsStatInfo{GBX_NODE_REGULAR_FILE, m_length, GBX_PERM_DEFAULT_FILE, 0U};
    }

    [[nodiscard]] Status Unlink(std::string_view relativePath) noexcept override
    {
        if (!m_lastPath.assign(relativePath))
        {
            return StatusCode::PathTooLong;
        }
        m_length = 0U;
        return Status::ok();
    }

    [[nodiscard]] std::string_view LastPath() const noexcept { return m_lastPath.view(); }
    [[nodiscard]] std::size_t OpenCount() const noexcept { return m_openCount; }
    [[nodiscard]] std::size_t CloseCount() const noexcept { return m_closeCount; }

private:
    std::string_view m_label{};
    StaticString<255> m_lastPath{};
    std::array<std::uint8_t, 128U> m_data{};
    std::size_t m_length{0U};
    std::uint64_t m_nextHandle{1U};
    std::size_t m_openCount{0U};
    std::size_t m_closeCount{0U};
};

bool TestCapabilityMatcher() noexcept
{
    if (!CapabilityScopeMatcher::MatchesBoundaryPrefix("/sd/data", "/sd/data", '/') ||
        !CapabilityScopeMatcher::MatchesBoundaryPrefix("/sd/data", "/sd/data/a.bin", '/') ||
        CapabilityScopeMatcher::MatchesBoundaryPrefix("/sd/data", "/sd/database", '/') ||
        !CapabilityScopeMatcher::MatchesBoundaryPrefix("sensor", "sensor.temp", '.') ||
        CapabilityScopeMatcher::MatchesBoundaryPrefix("sensor", "sensors", '.'))
    {
        return false;
    }
    CallerIdentity dom2 = MakeCaller(10U, 2U, GBX_CAP_IPC_ENDPOINT_BIND);
    AddRule(dom2.capabilities, GBX_SCOPE_IPC_ENDPOINT_NAME, GBX_CAP_SCOPE_ACCESS_BIND, "bus");
    if (!CapabilityScopeMatcher::CheckScopedDomainAccess(dom2, 2U, true, GBX_CAP_IPC_ENDPOINT_BIND,
                                                         GBX_SCOPE_IPC_ENDPOINT_NAME, "bus.rx",
                                                         GBX_CAP_SCOPE_ACCESS_BIND)
             .is_ok())
    {
        return false;
    }
    return CapabilityScopeMatcher::CheckScopedDomainAccess(
               dom2, 3U, true, GBX_CAP_IPC_ENDPOINT_BIND, GBX_SCOPE_IPC_ENDPOINT_NAME, "bus.rx",
               GBX_CAP_SCOPE_ACCESS_BIND)
               .code() == StatusCode::AccessDenied;
}

bool TestPubSubBroker() noexcept
{
    static PubSubBroker broker{};
    CallerIdentity pub = MakeCaller(1U, 2U, GBX_CAP_IPC_ENDPOINT_BIND);
    AddRule(pub.capabilities, GBX_SCOPE_IPC_ENDPOINT_NAME, GBX_CAP_SCOPE_ACCESS_BIND, "sensor");
    CallerIdentity subA = MakeCaller(2U, 2U, GBX_CAP_IPC_ENDPOINT_CONNECT);
    AddRule(subA.capabilities, GBX_SCOPE_IPC_ENDPOINT_NAME, GBX_CAP_SCOPE_ACCESS_CONNECT, "sensor");
    CallerIdentity intruder = MakeCaller(3U, 9U, GBX_CAP_IPC_ENDPOINT_CONNECT);
    AddRule(intruder.capabilities, GBX_SCOPE_IPC_ENDPOINT_NAME, GBX_CAP_SCOPE_ACCESS_CONNECT,
            "sensor");
    const TopicConfig cfg{42U,
                          2U,
                          GBX_CAP_IPC_ENDPOINT_BIND,
                          GBX_CAP_IPC_ENDPOINT_CONNECT,
                          true,
                          BackpressurePolicy::DropNewest};
    const auto topicRes = broker.RegisterTopic("sensor.temp", cfg, pub);
    if (!topicRes.has_value() ||
        broker.Subscribe(*topicRes, intruder).error().code() != StatusCode::AccessDenied)
    {
        return false;
    }
    const auto s1 = broker.Subscribe(*topicRes, subA);
    const auto s2 = broker.Subscribe(*topicRes, subA);
    const std::array<std::uint8_t, 4U> payload{0x10U, 0x20U, 0x30U, 0x40U};
    if (!s1.has_value() || !s2.has_value())
    {
        return false;
    }
    for (std::size_t i = 0U; i < PubSubBroker::kSubscriberQueueDepth + 2U; ++i)
    {
        if (!broker.PublishSlab(*topicRes, pub, payload, MonotonicTime{i * 100U}).has_value())
        {
            return false;
        }
    }
    const auto stats = broker.GetTopicStats(*topicRes);
    const auto m1 = broker.Poll(*s1, subA.processId);
    if (!stats.has_value() || stats->droppedBackpressure != 4U || !m1.has_value() ||
        m1->crc32 != Crc32::Compute(payload) || m1->storageKind != PayloadStorageKind::SlabCopy)
    {
        return false;
    }
    const std::array<std::uint8_t, 3U> ext{9U, 8U, 7U};
    const ZeroCopyDescriptor zc{55ULL, ext.data(), ext.size(), 3U, 0U};
    const auto zcPub = broker.PublishZeroCopy(*topicRes, pub, zc, MonotonicTime{999U});
    if (!zcPub.has_value() || *zcPub != 1U)
    {
        return false;
    }
    for (std::size_t i = 0U; i < PubSubBroker::kSubscriberQueueDepth - 1U; ++i)
    {
        if (!broker.Poll(*s1, subA.processId).has_value())
        {
            return false;
        }
    }
    const auto zcMsg = broker.Poll(*s1, subA.processId);
    const bool zcOk = zcMsg.has_value() &&
                      zcMsg->storageKind == PayloadStorageKind::ZeroCopyDescriptor &&
                      zcMsg->zeroCopyPtr == ext.data() && zcMsg->crc32 == Crc32::Compute(ext);
    return zcOk && broker.Unsubscribe(*s1, subA.processId).is_ok() &&
           broker.Unsubscribe(*s2, subA.processId).is_ok() &&
           broker.UnregisterTopic(*topicRes, pub).is_ok() &&
           broker.GetSlabTelemetry().active_blocks == 0U && broker.SlabReleaseErrors() == 0U;
}

bool TestRpcBroker() noexcept
{
    static RpcChannelBroker rpc{};
    CallerIdentity srv = MakeCaller(20U, 2U, GBX_CAP_IPC_ENDPOINT_BIND);
    AddRule(srv.capabilities, GBX_SCOPE_IPC_ENDPOINT_NAME, GBX_CAP_SCOPE_ACCESS_BIND, "svc");
    CallerIdentity cli = MakeCaller(21U, 2U, GBX_CAP_IPC_ENDPOINT_CONNECT);
    AddRule(cli.capabilities, GBX_SCOPE_IPC_ENDPOINT_NAME, GBX_CAP_SCOPE_ACCESS_CONNECT, "svc");
    CallerIdentity other = MakeCaller(22U, 4U, GBX_CAP_IPC_ENDPOINT_CONNECT);
    AddRule(other.capabilities, GBX_SCOPE_IPC_ENDPOINT_NAME, GBX_CAP_SCOPE_ACCESS_CONNECT, "svc");
    const RpcEndpointConfig cfg{2U, GBX_CAP_IPC_ENDPOINT_BIND, GBX_CAP_IPC_ENDPOINT_CONNECT, true};
    const auto ep = rpc.RegisterEndpoint("svc.echo", cfg, srv);
    const std::array<std::uint8_t, 3U> reqData{'a', 'b', 'c'};
    const std::array<std::uint8_t, 2U> repData{'o', 'k'};
    if (!ep.has_value() ||
        rpc.BeginCall(*ep, other, 1U, 1U, reqData, Deadline{5000U}).error().code() !=
            StatusCode::AccessDenied)
    {
        return false;
    }
    const auto tok = rpc.BeginCall(*ep, cli, 77U, 3U, reqData, Deadline{5000U});
    const auto req = tok.has_value() ? rpc.ReceiveRequest(*ep, srv.processId, MonotonicTime{100U})
                                     : Expected<RpcChannelBroker::RequestEnvelope>{tok.error()};
    if (!req.has_value() || req->transactionId != 77U ||
        req->payloadCrc32 != Crc32::Compute(reqData) ||
        !rpc.SendReply(req->callToken, srv.processId, Status::ok(), repData).is_ok())
    {
        return false;
    }
    const auto rep = rpc.PollReply(*tok, cli.processId, MonotonicTime{200U});
    if (!rep.has_value() || rep->transactionId != 77U || rep->payloadLength != 2U ||
        rpc.PollReply(*tok, cli.processId, MonotonicTime{300U}).error().code() !=
            StatusCode::StaleHandle)
    {
        return false;
    }
    const auto tokExp = rpc.BeginCall(*ep, cli, 88U, 1U, reqData, Deadline{1000U});
    const auto tokPeer = rpc.BeginCall(*ep, cli, 99U, 1U, reqData, Deadline{9000U});
    return tokExp.has_value() && tokPeer.has_value() &&
           rpc.ExpireTimedOutCalls(MonotonicTime{1500U}) == 1U &&
           rpc.PollReply(*tokExp, cli.processId, MonotonicTime{1500U}).error().code() ==
               StatusCode::TimedOut &&
           rpc.CleanupProcess(srv.processId) == 1U &&
           rpc.PollReply(*tokPeer, cli.processId, MonotonicTime{2000U}).error().code() ==
               StatusCode::PeerClosed;
}

bool TestVfsRouting() noexcept
{
    PathNormalizer::CanonicalPath norm{};
    std::array<char, 270U> big{};
    big.fill('x');
    big[0] = '/';
    if (!PathNormalizer::Normalize("//sd//./logs/../notes/./a.txt/", norm).is_ok() ||
        norm.view() != "/sd/notes/a.txt" ||
        PathNormalizer::Normalize("/sd/../../escape", norm).code() != StatusCode::AccessDenied ||
        PathNormalizer::Normalize(std::string_view{big.data(), big.size()}, norm).code() !=
            StatusCode::PathTooLong)
    {
        return false;
    }
    MountTable table{};
    MemoryVfsBackend sd("sd"), sdSub("sdSub"), flash("flash"), dev("dev"), sys("sys"), srv("srv");
    if (!table.Mount("/sd", &sd, MountOptions{GBX_MOUNT_FLAG_NONE}).has_value() ||
        !table.Mount("/sd/sub", &sdSub, MountOptions{GBX_MOUNT_FLAG_NONE}).has_value() ||
        !table.Mount("/flash", &flash, MountOptions{GBX_MOUNT_FLAG_READ_ONLY}).has_value() ||
        !table.Mount("/dev", &dev, MountOptions{GBX_MOUNT_FLAG_NONE}).has_value() ||
        !table.Mount("/sys", &sys, MountOptions{GBX_MOUNT_FLAG_READ_ONLY}).has_value() ||
        !table.Mount("/srv", &srv, MountOptions{GBX_MOUNT_FLAG_NONE}).has_value())
    {
        return false;
    }
    VfsRouter router{table};
    CallerIdentity app = MakeCaller(30U, 1U, GBX_CAP_VFS_READ | GBX_CAP_VFS_WRITE);
    AddRule(app.capabilities, GBX_SCOPE_VFS_PATH_PREFIX,
            GBX_CAP_SCOPE_ACCESS_READ | GBX_CAP_SCOPE_ACCESS_WRITE, "/sd");
    AddRule(app.capabilities, GBX_SCOPE_VFS_PATH_PREFIX, GBX_CAP_SCOPE_ACCESS_READ, "/flash");
    if (router.Open("/flash/cfg", GBX_OPEN_WRITE, app).error().code() !=
            StatusCode::ReadOnlyFileSystem ||
        router.Stat("/sys/info", app).error().code() != StatusCode::CapabilityScopeViolation)
    {
        return false;
    }
    const auto subFd = router.Open("/sd/sub/log.txt", GBX_OPEN_READ, app);
    if (!subFd.has_value() || sdSub.LastPath() != "/log.txt" ||
        !router.Close(*subFd, app.processId).is_ok())
    {
        return false;
    }
    const auto fd = router.Open("/sd/a/../b.bin", GBX_OPEN_READ_WRITE, app);
    const std::array<std::uint8_t, 3U> text{'g', 'b', 'x'};
    std::array<std::uint8_t, 3U> rx{};
    if (!fd.has_value() || sd.LastPath() != "/b.bin" ||
        !router.Write(*fd, app.processId, 0U, text).has_value() ||
        router.Read(*fd, 999U, 0U, rx).error().code() != StatusCode::AccessDenied ||
        !router.Read(*fd, app.processId, 0U, rx).has_value() ||
        std::memcmp(text.data(), rx.data(), 3U) != 0)
    {
        return false;
    }
    const auto st = router.Stat("/sd/b.bin", app);
    return st.has_value() && st->sizeBytes == 3U && router.Unlink("/sd/b.bin", app).is_ok() &&
           router.Close(*fd, app.processId).is_ok() && router.OpenDescriptorCount() == 0U &&
           sd.OpenCount() == sd.CloseCount();
}

} // namespace

int main()
{
    if (!TestCapabilityMatcher())
    {
        return Fail("TestKernelIpcVfs: CapabilityScopeMatcher failed");
    }
    if (!TestPubSubBroker())
    {
        return Fail("TestKernelIpcVfs: PubSubBroker failed");
    }
    if (!TestRpcBroker())
    {
        return Fail("TestKernelIpcVfs: RpcChannelBroker failed");
    }
    if (!TestVfsRouting())
    {
        return Fail("TestKernelIpcVfs: PathNormalizer/MountTable/VfsRouter failed");
    }
    (void)std::puts("TestKernelIpcVfs: PASS");
    return 0;
}
