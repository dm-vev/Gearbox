/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestNetworkStack.cpp
 * Unit tests for network daemon sockets, reconnect backoff, and TLS framing.
 */
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Api/Networking/DnsWireCodec.hpp"
#include "gbx/Api/Networking/HttpWireCodec.hpp"
#include "gbx/Api/Networking/RadioOsiShim.hpp"
#include "gbx/Api/Networking/TlsPinValidator.hpp"
#include "gbx/Api/Networking/TlsRecordSession.hpp"
#include "gbx/Environment/NetworkManager/WifiBurstFsm.hpp"

namespace
{

int g_failures = 0;

#define CHECK(expr)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if (!(expr))                                                                               \
        {                                                                                          \
            static_cast<void>(std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr));        \
            ++g_failures;                                                                          \
        }                                                                                          \
    } while (false)

struct TimerTestCtx
{
    std::uint32_t oneShotHits{0U}, periodicHits{0U};
    gbx::api::networking::RadioOsiShim* shim{nullptr};
    gbx::api::networking::OsiTimerHandle selfHandle{0U};
};
void OnOneShotTimer(void* arg) noexcept
{
    ++static_cast<TimerTestCtx*>(arg)->oneShotHits;
}
void OnPeriodicTimer(void* arg) noexcept
{
    auto* ctx = static_cast<TimerTestCtx*>(arg);
    if (++ctx->periodicHits == 3U && ctx->shim != nullptr)
    {
        CHECK(ctx->shim->DisarmTimer(ctx->selfHandle).is_ok());
    }
}
void DummyTask(void*) noexcept {}

void TestRadioOsiSync(gbx::api::networking::RadioOsiShim& shim,
                      gbx::api::networking::HostRadioOsiBackend& backend)
{
    const auto mtx = shim.CreateMutex();
    CHECK(mtx.has_value());
    CHECK(shim.LockMutex(mtx.value(), 0U).is_ok());
    CHECK(!shim.LockMutex(mtx.value(), 0U).is_ok());
    CHECK(shim.UnlockMutex(mtx.value()).is_ok());
    shim.DeleteMutex(mtx.value());

    const auto sem = shim.CreateSemaphore(2U, 1U);
    CHECK(sem.has_value());
    CHECK(shim.TakeSemaphore(sem.value(), 0U).is_ok());
    CHECK(!shim.TakeSemaphore(sem.value(), 0U).is_ok());
    CHECK(shim.GiveSemaphore(sem.value()).is_ok());
    CHECK(shim.GiveSemaphore(sem.value()).is_ok());
    CHECK(!shim.GiveSemaphore(sem.value()).is_ok());
    shim.DeleteSemaphore(sem.value());

    const auto q = shim.CreateQueue(2U, sizeof(std::uint32_t));
    CHECK(q.has_value());
    std::uint32_t tx = 42U;
    std::uint32_t rx = 0U;
    CHECK(shim.SendQueue(q.value(), &tx, 0U).is_ok());
    tx = 99U;
    CHECK(shim.SendQueue(q.value(), &tx, 0U).is_ok());
    CHECK(!shim.SendQueue(q.value(), &tx, 0U).is_ok());
    CHECK(shim.ReceiveQueue(q.value(), &rx, 0U).is_ok() && rx == 42U);
    CHECK(shim.ReceiveQueue(q.value(), &rx, 0U).is_ok() && rx == 99U);
    CHECK(!shim.ReceiveQueue(q.value(), &rx, 0U).is_ok());
    shim.DeleteQueue(q.value());

    CHECK(!shim.CreateRadioTask("bad", DummyTask, nullptr, 1U).has_value());
    const auto task = shim.CreateRadioTask("wifi0", DummyTask, nullptr, 0U);
    CHECK(task.has_value());
    shim.DeleteTask(task.value());

    TimerTestCtx tctx{};
    tctx.shim = &shim;
    const auto tOne = shim.CreateTimer(OnOneShotTimer, &tctx);
    const auto tPer = shim.CreateTimer(OnPeriodicTimer, &tctx);
    CHECK(tOne.has_value() && tPer.has_value());
    tctx.selfHandle = tPer.value();
    CHECK(shim.ArmTimer(tOne.value(), 100ULL, false).is_ok());
    CHECK(shim.ArmTimer(tPer.value(), 50ULL, true).is_ok());
    CHECK(backend.AdvanceClockUs(500ULL) == 4U);
    CHECK(tctx.oneShotHits == 1U && tctx.periodicHits == 3U);
    shim.DeleteTimer(tOne.value());
    shim.DeleteTimer(tPer.value());
    CHECK(!backend.HasLeaks());
}

void TestRadioOsiShim()
{
    using namespace gbx::api::networking;

    RadioOsiShim unbound;
    CHECK(!unbound.IsBound());
    RadioOsiFuncs badFuncs{};
    CHECK(!unbound.Bind(badFuncs).is_ok());

    HostRadioOsiBackend backend;
    RadioOsiShim shim;
    CHECK(shim.Bind(backend.BuildVtable()).is_ok());
    CHECK(shim.CoreId() == kRadioOsiCoreZero);

    void* p1 = shim.Allocate(100U);
    void* p2 = shim.Calloc(8U, 4U);
    if (p1 == nullptr || p2 == nullptr)
    {
        static_cast<void>(std::fprintf(stderr, "FAIL: allocation returned null\n"));
        std::exit(1);
    }
    CHECK((reinterpret_cast<std::uintptr_t>(p1) % 8U) == 0U);
    std::memset(p1, 0x5A, 100U);
    p1 = shim.Reallocate(p1, 256U);
    if (p1 == nullptr)
    {
        static_cast<void>(std::fprintf(stderr, "FAIL: reallocation returned null\n"));
        std::exit(1);
    }
    CHECK(static_cast<const std::uint8_t*>(p1)[99] == 0x5AU);
    CHECK(shim.Allocate(HostRadioOsiBackend::kPoolBytes + 16U) == nullptr);
    CHECK(backend.HasLeaks());
    shim.Free(p1);
    shim.Free(p2);
    CHECK(!backend.HasLeaks());

    TestRadioOsiSync(shim, backend);
}

void TestDnsWireCodec()
{
    using namespace gbx::api::networking;

    CHECK(DnsWireCodec::IsValidHostname("gearbox-bridge.local"));
    CHECK(DnsWireCodec::IsValidHostname("api.example.com."));
    CHECK(!DnsWireCodec::IsValidHostname(""));
    CHECK(!DnsWireCodec::IsValidHostname("bad..host"));
    CHECK(!DnsWireCodec::IsValidHostname(".leading.dot"));

    std::array<std::uint8_t, 256U> pkt{};
    const auto qlen =
        DnsWireCodec::EncodeQuery(0x1234U, "bridge.gearbox.local", DnsRecordType::A, pkt);
    CHECK(qlen.has_value());
    const auto qmsg =
        DnsWireCodec::DecodeMessage(std::span<const std::uint8_t>{pkt.data(), qlen.value()});
    CHECK(qmsg.has_value());
    CHECK(qmsg.value().header.id == 0x1234U);
    CHECK(qmsg.value().questionCount == 1U);
    CHECK(qmsg.value().questions[0].name.view() == "bridge.gearbox.local");

    DnsWireAnswer ans{};
    CHECK(ans.name.assign("bridge.gearbox.local"));
    ans.type = DnsRecordType::A;
    ans.rrClass = DnsClass::Internet;
    ans.ttlSeconds = 120U;
    ans.ipv4 = Ipv4Address{10U, 20U, 30U, 40U};
    std::array<DnsWireAnswer, 1U> ansList{ans};
    const auto rlen = DnsWireCodec::EncodeResponse(0x1234U, 0U, "bridge.gearbox.local",
                                                   DnsRecordType::A, ansList, pkt);
    CHECK(rlen.has_value());
    const auto rmsg =
        DnsWireCodec::DecodeMessage(std::span<const std::uint8_t>{pkt.data(), rlen.value()});
    CHECK(rmsg.has_value() && rmsg.value().header.IsResponse() && rmsg.value().answerCount == 1U);
    CHECK(rmsg.value().answers[0].ipv4 == Ipv4Address(10U, 20U, 30U, 40U));

    // Valid compression pointer pointing backward to question name at offset 12.
    std::array<std::uint8_t, 41U> compressed{
        0xAB, 0xCD, 0x81, 0x80, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x03, 'a',
        'b',  'c',  0x03, 'c',  'o',  'm',  0x00, 0x00, 0x01, 0x00, 0x01, 0xC0, 0x0C, 0x00,
        0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x3C, 0x00, 0x04, 192,  168,  1,    5};
    const auto cmsg = DnsWireCodec::DecodeMessage(compressed);
    CHECK(cmsg.has_value() && cmsg.value().answerCount == 1U);
    CHECK(cmsg.value().answers[0].name.view() == "abc.com");

    // Self-loop pointer at offset 12 -> 0xC0 0x0C.
    std::array<std::uint8_t, 18U> selfLoop{0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
                                           0x00, 0x00, 0x00, 0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01};
    CHECK(!DnsWireCodec::DecodeMessage(selfLoop).has_value());

    // Reserved label tag 0x80.
    std::array<std::uint8_t, 18U> badTag{0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
                                         0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x01, 0x00, 0x01};
    CHECK(!DnsWireCodec::DecodeMessage(badTag).has_value());
}

void TestHttpWireCodec()
{
    using namespace gbx::api::networking;

    std::array<HttpWireHeader, 2U> reqHdrs{{{"Host", "bridge.local"}, {"Content-Length", "5"}}};
    const std::string_view payload = "hello";
    const auto body = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(payload.data()), payload.size()};
    std::array<std::uint8_t, 512U> wire{};

    const auto encLen = HttpWireCodec::EncodeRequest("POST", "/v1/sync", reqHdrs, body, wire);
    CHECK(encLen.has_value());
    const auto decReq =
        HttpWireCodec::DecodeRequest(std::span<const std::uint8_t>{wire.data(), encLen.value()});
    CHECK(decReq.has_value());
    CHECK(decReq.value().method == "POST");
    CHECK(decReq.value().target == "/v1/sync");
    CHECK(decReq.value().FindHeader("host") == "bridge.local");
    CHECK(decReq.value().body.size() == 5U);

    // CRLF injection rejection.
    std::array<HttpWireHeader, 1U> evilHdr{{{"X-Test", "ok\r\nInjected: yes"}}};
    CHECK(!HttpWireCodec::EncodeRequest("GET", "/", evilHdr, {}, wire).has_value());
    CHECK(!HttpWireCodec::EncodeRequest("GET", "/ok\r\nX:1", {}, {}, wire).has_value());
    CHECK(!HttpWireCodec::EncodeResponse(200U, "OK\r\nEvil: 1", {}, {}, wire).has_value());

    const std::string_view respOk =
        "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 2\r\n\r\nhi";
    const auto decResp = HttpWireCodec::DecodeResponse(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(respOk.data()), respOk.size()});
    CHECK(decResp.has_value() && decResp.value().statusCode == 200U);
    CHECK(decResp.value().FindHeader("CONTENT-TYPE") == "text/plain");
    CHECK(decResp.value().body.size() == 2U);

    // Request smuggling guard: Transfer-Encoding + Content-Length.
    const std::string_view smuggled =
        "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\nContent-Length: 0\r\n\r\n";
    CHECK(!HttpWireCodec::DecodeRequest(
               std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(smuggled.data()),
                                             smuggled.size()})
               .has_value());

    // Bare LF inside headers.
    const std::string_view bareLf = "GET / HTTP/1.1\r\nHost: a\nEvil: b\r\n\r\n";
    CHECK(!HttpWireCodec::DecodeRequest(
               std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(bareLf.data()),
                                             bareLf.size()})
               .has_value());
}

void TestTlsPinValidator()
{
    using namespace gbx::api::networking;

    const auto primary = TlsPinValidator::ParsePinHex(
        "sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    const auto backup = TlsPinValidator::ParsePinHex(
        "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210");
    CHECK(primary.has_value() && backup.has_value());
    CHECK(!TlsPinValidator::ParsePinHex("not-hex").has_value());

    TlsPinValidator validator;
    SpkiSha256Digest zero{};
    CHECK(!validator.AddPin(zero, false).is_ok());
    CHECK(validator.AddPin(primary.value(), false, 100ULL, 1000ULL).is_ok());
    CHECK(validator.AddPin(backup.value(), true, 500ULL, 2000ULL).is_ok());
    CHECK(validator.HasRotationBackup());

    TlsPeerCheckInput in{};
    in.peerSpki = primary.value();
    in.certNotBeforeEpochSec = 100ULL;
    in.certNotAfterEpochSec = 900ULL;
    in.currentEpochSec = 600ULL;
    in.clockSynced = true;
    in.airplaneModeActive = false;

    CHECK(validator.Validate(in).verdict == TlsPinVerdict::AcceptedPrimary);
    CHECK(validator.Enforce(in).is_ok());

    in.peerSpki = backup.value();
    CHECK(validator.Validate(in).verdict == TlsPinVerdict::AcceptedBackup);

    in.airplaneModeActive = true;
    CHECK(validator.Validate(in).verdict == TlsPinVerdict::RejectedAirplaneMode);
    CHECK(validator.Enforce(in).code() == gbx::foundation::StatusCode::DeviceOffline);
    in.airplaneModeActive = false;

    in.clockSynced = false;
    CHECK(validator.Validate(in).verdict == TlsPinVerdict::RejectedClockUnsynced);
    in.clockSynced = true;

    in.currentEpochSec = 950ULL;
    CHECK(validator.Validate(in).verdict == TlsPinVerdict::RejectedCertExpired);
    in.currentEpochSec = 600ULL;

    in.peerSpki[0] ^= 0xFFU;
    CHECK(validator.Validate(in).verdict == TlsPinVerdict::RejectedPinMismatch);

    std::array<std::uint8_t, TlsPinValidator::kMaxCheckpointBytes> blob{};
    const auto sealed = validator.SealCheckpoint(blob);
    CHECK(sealed.has_value());

    TlsPinValidator restored;
    CHECK(restored.RestoreCheckpoint(std::span<const std::uint8_t>{blob.data(), sealed.value()})
              .is_ok());
    CHECK(restored.PinCount() == 2U && restored.HasRotationBackup());

    blob[sealed.value() - 1U] ^= 0x01U;
    CHECK(!restored.RestoreCheckpoint(std::span<const std::uint8_t>{blob.data(), sealed.value()})
               .is_ok());
}

void TestWifiBurstFsm()
{
    using namespace gbx::environment::network_manager;

    WifiBurstConfig cfg{};
    cfg.scanTimeoutMs = 1000ULL;
    cfg.connectTimeoutMs = 2000ULL;
    cfg.defaultLeaseTtlMs = 5000ULL;
    cfg.coalesceWindowMs = 500ULL;
    cfg.sleepIdleMs = 1000ULL;
    cfg.maxSoftApClients = 2U;

    WifiBurstFsm fsm{cfg};
    CHECK(fsm.State() == WifiBurstState::Off);

    // Background lease coalescing.
    const auto bg1 = fsm.RequestLease(10U, WifiLeasePriority::Background, 3000ULL, 100ULL);
    const auto bg2 = fsm.RequestLease(11U, WifiLeasePriority::Background, 3000ULL, 150ULL);
    CHECK(bg1.has_value() && bg2.has_value());
    CHECK(!bg1.value().coalesced && bg2.value().coalesced);
    CHECK(fsm.IsCoalescing() && fsm.State() == WifiBurstState::Off);

    // Coalesce window expires -> Scanning -> Connecting -> Connected -> BurstLease.
    CHECK(fsm.Tick(600ULL).is_ok());
    CHECK(fsm.State() == WifiBurstState::Scanning);
    CHECK(fsm.OnScanComplete(true, 700ULL).is_ok());
    CHECK(fsm.State() == WifiBurstState::Connecting);
    CHECK(fsm.OnConnected(800ULL).is_ok());
    CHECK(fsm.State() == WifiBurstState::Connected);
    CHECK(fsm.EnterBurstLease(850ULL).is_ok());
    CHECK(fsm.State() == WifiBurstState::BurstLease);

    // SoftAP cap.
    CHECK(fsm.AttachSoftApClient(1U, 900ULL).is_ok());
    CHECK(fsm.AttachSoftApClient(2U, 900ULL).is_ok());
    CHECK(fsm.AttachSoftApClient(3U, 900ULL).code() == gbx::foundation::StatusCode::QuotaExceeded);
    CHECK(fsm.DetachSoftApClient(1U).is_ok());
    CHECK(fsm.DetachSoftApClient(2U).is_ok());

    // Release & reap -> Sleeping -> Off.
    CHECK(fsm.ReleaseLease(bg1.value().leaseId, 1000ULL).is_ok());
    CHECK(fsm.State() == WifiBurstState::BurstLease);
    CHECK(fsm.Tick(4000ULL).is_ok());
    CHECK(fsm.ActiveLeaseCount() == 0U && fsm.State() == WifiBurstState::Sleeping);
    CHECK(fsm.Tick(5100ULL).is_ok());
    CHECK(fsm.State() == WifiBurstState::Off);

    // Interactive wake + AirplaneBlocked override.
    const auto fg = fsm.RequestLease(20U, WifiLeasePriority::Interactive, 5000ULL, 6000ULL);
    CHECK(fg.has_value() && fsm.State() == WifiBurstState::Scanning);
    CHECK(fsm.AttachSoftApClient(7U, 6000ULL).is_ok());
    fsm.SetAirplaneMode(true, 6100ULL);
    CHECK(fsm.State() == WifiBurstState::AirplaneBlocked);
    CHECK(fsm.ActiveLeaseCount() == 0U && fsm.SoftApClientCount() == 0U);
    CHECK(fsm.RequestLease(21U, WifiLeasePriority::Interactive, 1000ULL, 6200ULL).error().code() ==
          gbx::foundation::StatusCode::DeviceOffline);
    fsm.SetAirplaneMode(false, 6300ULL);
    CHECK(fsm.State() == WifiBurstState::Off);
}

void TestTlsRecordSession()
{
    using namespace gbx::api::networking;
    std::array<std::uint8_t, 32U> cliSec{}, srvSec{};
    for (std::size_t i = 0U; i < 32U; ++i)
    {
        cliSec[i] = static_cast<std::uint8_t>(0x10U + i);
        srvSec[i] = static_cast<std::uint8_t>(0x90U + i);
    }
    TlsRecordSession client{}, server{};
    CHECK(client.Initialize(cliSec, srvSec, true).is_ok());
    CHECK(server.Initialize(cliSec, srvSec, false).is_ok());

    const std::array<std::uint8_t, 5U> msg{'h', 'e', 'l', 'l', 'o'};
    std::array<std::uint8_t, 64U> rec{}, rec2{}, pt{};
    TlsContentType ct = TlsContentType::Invalid;
    const auto l1 = client.SealRecord(TlsContentType::ApplicationData, msg, rec);
    const auto l2 = client.SealRecord(TlsContentType::Handshake, msg, rec2);
    CHECK(l1.has_value() && l2.has_value() && client.SendSequence() == 2ULL);
    const std::span<const std::uint8_t> r1{rec.data(), l1.value()}, r2{rec2.data(), l2.value()};
    rec[4U] ^= 0x01U;
    pt.fill(0xAAU);
    CHECK(!server.OpenRecord(r1, ct, pt).has_value() && pt[0] == 0U && pt[10] == 0U);
    CHECK(server.RecvSequence() == 0ULL);
    rec[4U] ^= 0x01U;
    const auto o1 = server.OpenRecord(r1, ct, pt);
    CHECK(o1.has_value() && o1.value() == 5U && ct == TlsContentType::ApplicationData);
    CHECK(std::memcmp(pt.data(), msg.data(), 5U) == 0 && server.RecvSequence() == 1ULL);
    pt.fill(0x55U);
    CHECK(!server.OpenRecord(r1, ct, pt).has_value() && pt[0] == 0U);
    const auto o2 = server.OpenRecord(r2, ct, pt);
    CHECK(o2.has_value() && ct == TlsContentType::Handshake && server.RecvSequence() == 2ULL);
    CHECK(client.KeyUpdate(true, false).is_ok() && client.SendSequence() == 0ULL);
    const auto srvLen = server.SealRecord(TlsContentType::ApplicationData, msg, rec2);
    CHECK(srvLen.has_value() && server.SendSequence() == 1ULL);
    const auto srvOpen =
        client.OpenRecord(std::span<const std::uint8_t>{rec2.data(), srvLen.value()}, ct, pt);
    CHECK(srvOpen.has_value() && srvOpen.value() == 5U && client.RecvSequence() == 1ULL);
    const auto l3 = client.SealRecord(TlsContentType::ApplicationData, msg, rec);
    CHECK(l3.has_value());
    const std::span<const std::uint8_t> r3{rec.data(), l3.value()};
    CHECK(!server.OpenRecord(r3, ct, pt).has_value());
    CHECK(server.KeyUpdate(false, true).is_ok() && server.RecvSequence() == 0ULL);
    const auto o3 = server.OpenRecord(r3, ct, pt);
    CHECK(o3.has_value() && o3.value() == 5U && std::memcmp(pt.data(), msg.data(), 5U) == 0);
    client.Wipe();
    server.Wipe();
    CHECK(!client.IsInitialized() && !server.IsInitialized());
}

} // namespace

int main()
{
    TestRadioOsiShim();
    TestDnsWireCodec();
    TestHttpWireCodec();
    TestTlsPinValidator();
    TestWifiBurstFsm();
    TestTlsRecordSession();
    if (g_failures != 0)
    {
        static_cast<void>(std::fprintf(stderr, "TestNetworkStack: %d failure(s)\n", g_failures));
        return 1;
    }
    static_cast<void>(std::printf("TestNetworkStack: ALL PASSED\n"));
    return 0;
}
