/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan+UBSan Suite
 * Module: TestStage3Comms
 * File:   TestStage3Comms.cpp
 *
 * Host verification tests for SX1262 LoRa, MeshCore/Meshtastic, HW crypto, and Wi-Fi OSI.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Api/MeshRadio/MeshChannelCrypto.hpp"
#include "gbx/Api/MeshRadio/MeshtasticProtoCodec.hpp"
#include "gbx/Environment/MeshRadioService/MeshRelayEngine.hpp"
#include "gbx/Environment/MeshRadioService/MeshStorageAdapter.hpp"
#include "gbx/Hardware/Controllers/SpiArbiterQueue.hpp"
#include "gbx/Hardware/Realizations/Esp32S3CryptoAccel.hpp"
#include "gbx/Hardware/Realizations/Esp32S3CryptoAead.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Curve25519.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Ed25519.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Sx1262Transceiver.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiOsiExtended.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiOsiPool.hpp"

int RunStage3NetCompanionTests() noexcept;

namespace
{

int g_fail = 0;

void Check(bool ok, const char* expr, int line) noexcept
{
    if (!ok)
    {
        static_cast<void>(std::fprintf(stderr, "FAIL line %d: %s\n", line, expr));
        ++g_fail;
    }
}

#define CHECK(e) Check((e), #e, __LINE__)

class FakeSxBus final : public gbx::hardware::realizations::ISx1262Bus
{
public:
    gbx::foundation::Status Transfer(std::span<const std::uint8_t> tx,
                                     std::span<std::uint8_t> rx) noexcept override
    {
        if (!tx.empty() && tx[0] == m_failOpcode)
            return gbx::foundation::StatusCode::TimedOut;
        if (!tx.empty() && m_txLogCount < m_txLog.size())
        {
            auto& entry = m_txLog[m_txLogCount++];
            entry.len = (tx.size() < entry.data.size()) ? tx.size() : entry.data.size();
            std::memcpy(entry.data.data(), tx.data(), entry.len);
        }
        if (!rx.empty())
        {
            std::memset(rx.data(), 0, rx.size());
        }
        if (m_rxQueueCount > 0U)
        {
            const auto& item = m_rxQueue[m_rxQueueHead];
            const std::size_t n = (rx.size() < item.len) ? rx.size() : item.len;
            std::memcpy(rx.data(), item.data.data(), n);
            m_rxQueueHead = (m_rxQueueHead + 1U) % m_rxQueue.size();
            --m_rxQueueCount;
        }
        return gbx::foundation::StatusCode::Ok;
    }
    bool ReadBusy() const noexcept override { return false; }
    bool ReadDio1() const noexcept override { return m_dio1; }
    void SetReset(bool asserted) noexcept override
    {
        if (asserted)
        {
            ++m_resets;
        }
    }
    void DelayUs(std::uint32_t) noexcept override {}
    void PushRx(std::span<const std::uint8_t> resp) noexcept
    {
        auto& slot = m_rxQueue[(m_rxQueueHead + m_rxQueueCount) % m_rxQueue.size()];
        slot.len = resp.size();
        std::memcpy(slot.data.data(), resp.data(), resp.size());
        ++m_rxQueueCount;
    }
    struct Item
    {
        std::array<std::uint8_t, 32U> data{};
        std::size_t len{0U};
    };
    std::array<Item, 8U> m_rxQueue{};
    std::size_t m_rxQueueHead{0U};
    std::size_t m_rxQueueCount{0U};
    std::array<Item, 64U> m_txLog{};
    std::size_t m_txLogCount{0U};
    std::uint8_t m_failOpcode{0xFF};
    bool m_dio1{false};
    std::uint32_t m_resets{0U};
    [[nodiscard]] bool SawCommand(std::uint8_t op, std::uint8_t b1 = 0U, std::uint8_t b2 = 0U,
                                  std::size_t minMatch = 1U) const noexcept
    {
        for (std::size_t i = 0U; i < m_txLogCount; ++i)
        {
            const auto& e = m_txLog[i];
            if (e.len >= minMatch && e.data[0] == op && (minMatch < 2U || e.data[1] == b1) &&
                (minMatch < 3U || e.data[2] == b2))
            {
                return true;
            }
        }
        return false;
    }
};

class MeshMemStore final : public gbx::environment::mesh_radio_service::IMeshFileStore
{
public:
    gbx::foundation::Status WriteFileAtomic(std::string_view,
                                            std::span<const std::uint8_t> bytes) noexcept override
    {
        if (bytes.size() > m_buf.size())
        {
            return gbx::foundation::StatusCode::BufferTooSmall;
        }
        std::memcpy(m_buf.data(), bytes.data(), bytes.size());
        m_len = bytes.size();
        return gbx::foundation::StatusCode::Ok;
    }
    gbx::foundation::Expected<std::size_t> ReadFile(std::string_view,
                                                    std::span<std::uint8_t> dst) noexcept override
    {
        if (m_len == 0U)
        {
            return gbx::foundation::unexpected(
                gbx::foundation::Status{gbx::foundation::StatusCode::NotFound});
        }
        std::memcpy(dst.data(), m_buf.data(), m_len);
        return m_len;
    }
    std::array<std::uint8_t, 12288U> m_buf{};
    std::size_t m_len{0U};
};

void TestSx1262ArbitratedTransceiver() noexcept
{
    using namespace gbx::hardware::realizations;
    gbx::hardware::controllers::SpiArbiterQueue arbiter{};
    const auto slot = Sx1262ArbitratedBus::RegisterRadioClient(arbiter);
    CHECK(slot.has_value());
    FakeSxBus rawBus{};
    Sx1262ArbitratedBus arbBus{rawBus, arbiter, *slot};
    Esp32S3Sx1262Transceiver xcvr{arbBus, 4U};

    Sx1262RfProfile prof{};
    prof.useDio3Tcxo = true;
    CHECK(xcvr.Initialize(prof).is_ok());
    CHECK(rawBus.m_resets == 1U && arbBus.ArbitratedTransfers() >= 10U &&
          !arbiter.HasActiveClient());
    CHECK(rawBus.SawCommand(0x9DU, 0x01U, 0U, 2U) && rawBus.SawCommand(0x97U, 0x02U, 0U, 2U) &&
          rawBus.SawCommand(0x07U, 0x00U, 0x00U, 3U) && rawBus.SawCommand(0x89U, 0x7FU, 0U, 2U) &&
          rawBus.SawCommand(0x98U, 0xD7U, 0xDBU, 3U));
    CHECK(xcvr.StartCad().is_ok() && xcvr.StartRxDutyCycle(320U, 1600U).is_ok());
    const std::array<std::uint8_t, 4U> txFrame{0x11U, 0x22U, 0x33U, 0x44U};
    CHECK(xcvr.TransmitFrame(txFrame).is_ok() && xcvr.TxCount() == 1ULL);

    rawBus.m_dio1 = true;
    const std::array<std::uint8_t, 4U> irqRx{0U, 0U, 0x00U, 0x02U};
    const std::array<std::uint8_t, 3U> clrOk{};
    const std::array<std::uint8_t, 4U> bufSt{0U, 0U, 3U, 0x80U};
    const std::array<std::uint8_t, 6U> rdBuf{0U, 0U, 0U, 'A', 'B', 'C'};
    const std::array<std::uint8_t, 5U> pktSt{0U, 0U, 170U, 24U, 160U};
    rawBus.PushRx(irqRx);
    rawBus.m_failOpcode = 0x13;
    std::array<std::uint8_t, 16> retryBuf{};
    const auto previous = rawBus.m_txLogCount;
    CHECK(!xcvr.PollDio1Irq(retryBuf).has_value());
    CHECK(rawBus.m_txLogCount == previous + 1 && !arbiter.HasActiveClient());
    rawBus.m_failOpcode = 0xff;
    rawBus.PushRx(irqRx);
    rawBus.PushRx(bufSt);
    rawBus.PushRx(rdBuf);
    rawBus.PushRx(pktSt);
    rawBus.PushRx(clrOk);
    std::array<std::uint8_t, 16U> rxPayload{};
    const auto ev = xcvr.PollDio1Irq(rxPayload);
    CHECK(ev.has_value() && ev->rxDone && ev->rxBytes == 3U && rxPayload[0] == 'A');
    CHECK(ev->packetStatus.rssiPktDbm == -85 && ev->packetStatus.snrQuarterDb == 24);
    CHECK(rawBus.m_txLog[rawBus.m_txLogCount - 1].data[0] == 0x02);
    const auto beforeRx = rawBus.m_txLogCount;
    CHECK(xcvr.StartRxContinuous().is_ok());
    CHECK(rawBus.m_txLog[beforeRx + 1].data[0] == 0x8c &&
          rawBus.m_txLog[beforeRx + 1].data[4] == 255);
    CHECK(xcvr.StartCad().is_ok());
    const std::array<std::uint8_t, 4> busyCad{0, 0, 1, 0x80};
    rawBus.PushRx(busyCad);
    const auto cad = xcvr.PollDio1Irq(rxPayload);
    CHECK(cad && cad->cadDone && cad->cadDetected && xcvr.CadBusyCount() == 1);
    prof.syncWord = 0x1424U;
    prof.frequencyHz = 906'875'000U;
    CHECK(xcvr.ApplyRfProfile(prof).is_ok() && xcvr.ProfileSwitchCount() == 1U);
    CHECK(rawBus.SawCommand(0x98U, 0xE1U, 0xE9U, 3U));
    CHECK(xcvr.EnterSleep(true).is_ok() && xcvr.State() == Sx1262RadioState::Sleep);

    CHECK(xcvr.StartRxDutyCycle(1024, 30720).is_ok());
    CHECK(xcvr.State() == Sx1262RadioState::DutyCycle);
    CHECK(xcvr.EnterSleep(false).is_ok() && xcvr.StartRxContinuous().is_ok());
    CHECK(rawBus.m_resets == 2 && xcvr.State() == Sx1262RadioState::Rx);
    gbx::hardware::controllers::SpiClientDescriptor lcdDesc{};
    lcdDesc.name = "display";
    lcdDesc.chipSelectGpio = 12U;
    lcdDesc.clockHz = 40'000'000U;
    lcdDesc.basePriority = gbx::hardware::abstract::SpiBusClientPriority::NormalDisplay;
    const auto lcdSlot = arbiter.RegisterClient(lcdDesc);
    CHECK(lcdSlot.has_value());
    const auto lcdTkt = arbiter.Enqueue(*lcdSlot, false);
    const auto lcdGrant = arbiter.GrantNext();
    CHECK(lcdTkt.has_value() && lcdGrant.has_value() && arbiter.HasActiveClient());
    std::array<std::uint8_t, 2U> probe{0x00U, 0x00U};
    CHECK(arbBus.Transfer(probe, probe).code() == gbx::foundation::StatusCode::Busy);
    CHECK(arbBus.ArbiterContentions() >= 1U && arbiter.HasActiveClient());
    CHECK(arbiter.ReleaseActive(lcdGrant->ticketId).is_ok() && !arbiter.HasActiveClient());
}

void TestMeshCryptoRelayStorage() noexcept
{
    using namespace gbx::api::mesh_radio;
    using namespace gbx::environment::mesh_radio_service;
    MeshRelayEngine nodeA{0x11110001U}, relayB{0x22220002U}, nodeC{0x33330003U};
    const std::array<std::uint8_t, 1U> defaultPsk{0x01U};
    std::array<std::uint8_t, 32U> mcKey{};
    mcKey.fill(0x5AU);
    CHECK(nodeA.ConfigureChannel(0U, "LongFast", defaultPsk).is_ok());
    CHECK(relayB.ConfigureChannel(0U, "LongFast", defaultPsk).is_ok());
    CHECK(nodeC.ConfigureChannel(0U, "LongFast", defaultPsk).is_ok());
    CHECK(nodeA.ConfigureChannel(1U, "MCPriv", mcKey).is_ok());
    CHECK(relayB.ConfigureChannel(1U, "MCPriv", mcKey).is_ok());
    CHECK(nodeC.ConfigureChannel(1U, "MCPriv", mcKey).is_ok());

    std::array<std::uint8_t, 255U> wire{}, relayed{};
    const auto txLen =
        nodeA.EncodeMeshtasticText(0U, kBroadcastNodeNumber32, 9001U, 3U, false, "SOS camp", wire);
    CHECK(txLen.has_value());
    const auto r1 = relayB.ProcessIncomingWire({wire.data(), *txLen}, -78, 28, 1000ULL, relayed);
    CHECK(r1.has_value() && r1->acceptedForLocal && r1->decodedText.view() == "SOS camp");
    CHECK(r1->shouldRelay && r1->relayWireBytes > 0U && relayB.RelayedPacketCount() == 1ULL);
    const auto dup = relayB.ProcessIncomingWire({wire.data(), *txLen}, -78, 28, 1050ULL, relayed);
    CHECK(dup.has_value() && dup->duplicateDropped && !dup->shouldRelay);
    const auto r2 =
        nodeC.ProcessIncomingWire({relayed.data(), r1->relayWireBytes}, -92, 12, 1100ULL, {});
    CHECK(r2.has_value() && r2->acceptedForLocal && r2->decodedText.view() == "SOS camp");

    const MeshtasticPositionProto pos{557512440, 376184230, 145, 1735000000U, 9U};
    const auto posLen = nodeA.EncodeMeshtasticPosition(0U, 9002U, 2U, pos, wire);
    const auto pr = nodeC.ProcessIncomingWire({wire.data(), *posLen}, -84, 20, 2000ULL, {});
    MeshGpsCoordinateEvent gps{};
    CHECK(pr.has_value() && pr->positionPublished && nodeC.PopGpsEvent(gps) &&
          gps.latitudeE7 == 557512440);

    CHECK(nodeA.HotSwitchProtocol(MeshProtocolKind::MeshCore).is_ok() &&
          relayB.HotSwitchProtocol(MeshProtocolKind::MeshCore).is_ok() &&
          nodeC.HotSwitchProtocol(MeshProtocolKind::MeshCore).is_ok());
    const auto mcLen = nodeA.EncodeMeshCoreEncrypted(1U, 77U, "MeshCore hop!", true, wire);
    const auto mr1 = relayB.ProcessIncomingWire({wire.data(), *mcLen}, -70, 32, 3000ULL, relayed);
    const auto mr2 =
        nodeC.ProcessIncomingWire({relayed.data(), mr1->relayWireBytes}, -88, 16, 3100ULL, {});
    CHECK(mr1.has_value() && mr1->shouldRelay && mr2.has_value() &&
          mr2->decodedText.view() == "MeshCore hop!");

    MeshMemStore disk{};
    MeshStorageAdapter storage{disk};
    std::array<std::uint8_t, MeshNodeDirectory::kMaxCheckpointBytes> env{};
    std::array<std::uint8_t, MeshNodeDirectory::kMaxSerializedPayloadBytes> scr{};
    CHECK(storage.SaveNodeDirectory(nodeC.NodeDirectory(), env, scr).is_ok());
    MeshNodeDirectory restored{};
    CHECK(storage.LoadNodeDirectory(restored, env).is_ok() && restored.Count() == 1U);
}

void TestHardwareCryptoRfcVectors() noexcept
{
    using namespace gbx::hardware::realizations;
    Esp32S3CryptoAccel accel{};
    CHECK(accel.Initialize().is_ok());
    Esp32S3CryptoAead aead{accel};
    std::array<std::uint8_t, 32U> key{};
    std::array<std::uint8_t, 12U> nonce{};
    for (std::size_t i = 0U; i < 32U; ++i)
    {
        key[i] = static_cast<std::uint8_t>(i);
    }
    const std::array<std::uint8_t, 6U> pt{'G', 'e', 'a', 'r', 'b', 'x'};
    std::array<std::uint8_t, 6U> ct{}, dec{};
    std::array<std::uint8_t, 16U> tag{};
    CHECK(aead.Aes256GcmSeal(key, nonce, {}, pt, ct, tag).is_ok());
    CHECK(aead.Aes256GcmOpen(key, nonce, {}, ct, tag, dec).is_ok() && dec == pt);
    tag[0] ^= 1U;
    CHECK(!aead.Aes256GcmOpen(key, nonce, {}, ct, tag, dec).is_ok() && dec[0] == 0U);

    constexpr std::array<std::uint8_t, 32U> kAlicePriv{
        0x77, 0x07, 0x6D, 0x0A, 0x73, 0x18, 0xA5, 0x7D, 0x3C, 0x16, 0xC1,
        0x72, 0x51, 0xB2, 0x66, 0x45, 0xDF, 0x4C, 0x2F, 0x87, 0xEB, 0xC0,
        0x99, 0x2A, 0xB1, 0x77, 0xFB, 0xA5, 0x1D, 0xB9, 0x2C, 0x2A,
    };
    constexpr std::array<std::uint8_t, 32U> kAlicePubExp{
        0x85, 0x20, 0xF0, 0x09, 0x89, 0x30, 0xA7, 0x54, 0x74, 0x8B, 0x7D,
        0xDC, 0xB4, 0x3E, 0xF7, 0x5A, 0x0D, 0xBF, 0x3A, 0x0D, 0x26, 0x38,
        0x1A, 0xF4, 0xEB, 0xA4, 0xA9, 0x8E, 0xAA, 0x9B, 0x4E, 0x6A,
    };
    std::array<std::uint8_t, 32U> alicePub{}, bobPub{}, ssA{}, ssB{};
    CHECK(Esp32S3Curve25519::X25519DerivePublic(kAlicePriv, alicePub).is_ok() &&
          alicePub == kAlicePubExp);
    CHECK(Esp32S3Curve25519::X25519DerivePublic(key, bobPub).is_ok());
    CHECK(Esp32S3Curve25519::X25519SharedSecret(kAlicePriv, bobPub, ssA).is_ok());
    CHECK(Esp32S3Curve25519::X25519SharedSecret(key, alicePub, ssB).is_ok() && ssA == ssB);

    constexpr std::array<std::uint8_t, 32U> kEdSeed{
        0x9D, 0x61, 0xB1, 0x9D, 0xEF, 0xFD, 0x5A, 0x60, 0xBA, 0x84, 0x4A,
        0xF4, 0x92, 0xEC, 0x2C, 0xC4, 0x44, 0x49, 0xC5, 0x69, 0x7B, 0x32,
        0x69, 0x19, 0x70, 0x3B, 0xAC, 0x03, 0x1C, 0xAE, 0x7F, 0x60,
    };
    constexpr std::array<std::uint8_t, 32U> kEdPubExp{
        0xD7, 0x5A, 0x98, 0x01, 0x82, 0xB1, 0x0A, 0xB7, 0xD5, 0x4B, 0xFE,
        0xD3, 0xC9, 0x64, 0x07, 0x3A, 0x0E, 0xE1, 0x72, 0xF3, 0xDA, 0xA6,
        0x23, 0x25, 0xAF, 0x02, 0x1A, 0x68, 0xF7, 0x07, 0x51, 0x1A,
    };
    std::array<std::uint8_t, 32U> edPub{};
    std::array<std::uint8_t, 64U> edPriv{}, edSig{};
    CHECK(Esp32S3Ed25519::KeypairFromSeed(kEdSeed, edPub, edPriv).is_ok() && edPub == kEdPubExp);
    CHECK(Esp32S3Ed25519::Sign(edPriv, {}, edSig).is_ok() &&
          Esp32S3Ed25519::Verify(edPub, {}, edSig).is_ok());
    edSig[10] ^= 0x80U;
    CHECK(!Esp32S3Ed25519::Verify(edPub, {}, edSig).is_ok());
}

void TestWifiOsiExtendedFixes() noexcept
{
    using namespace gbx::hardware::realizations;
    struct SchedCtx
    {
        Esp32S3WifiOsiAdapter* osi{nullptr};
        std::uint32_t sem{0U};
        std::uint32_t taskId{7U};
    } sctx{};
    auto taskIdFn = [](void* c) noexcept -> std::uint32_t
    { return static_cast<SchedCtx*>(c)->taskId; };
    auto yieldFn = [](void* c, std::uint32_t) noexcept -> bool
    {
        auto* s = static_cast<SchedCtx*>(c);
        static_cast<void>(s->osi->GiveSemaphore(s->sem));
        return true;
    };
    Esp32S3CryptoAccel accel{};
    CHECK(accel.Initialize().is_ok());
    Esp32S3WifiOsiAdapter osi{};
    sctx.osi = &osi;
    std::array<std::uint8_t, 6400U> dramBuf{};
    std::array<std::uint8_t, 4096U> psramBuf{};
    Esp32S3WifiOsiPool pool{};
    CHECK(pool.AttachBacking(dramBuf, psramBuf).is_ok());
    Esp32S3WifiOsiExtended ext{osi, &accel, WifiOsiSchedulerHooks{taskIdFn, yieldFn, &sctx}, &pool};
    BindWifiOsiExtended(&ext);
    const auto* tbl = GetWifiOsiExtendedTable();
    void* dmaPkt = tbl->mallocDma(1514U);
    void* ctrlObj = tbl->mallocControl(512U);
    CHECK(dmaPkt != nullptr && ctrlObj != nullptr && pool.Stats().dramSlotsUsed == 1U);
    tbl->freeAny(dmaPkt);
    tbl->freeAny(ctrlObj);
    const auto semH = osi.CreateSemaphore(1U, 0U);
    sctx.sem = *semH;
    CHECK(ext.TakeSemaphoreWait(*semH, 3U).is_ok() && ext.WaitYieldCount() == 1U);
    void* rmx = tbl->recursiveMutexCreate();
    CHECK(tbl->recursiveMutexLock(rmx) == 1 && tbl->recursiveMutexLock(rmx) == 1);
    sctx.taskId = 8U;
    CHECK(tbl->recursiveMutexLock(rmx) == 0);
    sctx.taskId = 7U;
    CHECK(tbl->recursiveMutexUnlock(rmx) == 1 && tbl->recursiveMutexUnlock(rmx) == 1);
    tbl->recursiveMutexDelete(rmx);
    BindWifiOsiExtended(nullptr);
}

} // namespace

int main()
{
    TestSx1262ArbitratedTransceiver();
    TestMeshCryptoRelayStorage();
    TestHardwareCryptoRfcVectors();
    TestWifiOsiExtendedFixes();
    g_fail += RunStage3NetCompanionTests();
    if (g_fail != 0)
    {
        static_cast<void>(std::fprintf(stderr, "TestStage3Comms FAILED (%d)\n", g_fail));
        return 1;
    }
    static_cast<void>(std::printf("PASS TestStage3Comms\n"));
    return 0;
}
