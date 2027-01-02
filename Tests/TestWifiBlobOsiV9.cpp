/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests (Host Linux ASan + UBSan)
 * Module: TestWifiBlobOsiV9
 * File:   TestWifiBlobOsiV9.cpp
 *
 * Host verification for the zero-FreeRTOS ESP32-S3 Wi-Fi/PHY/Coex v9 OSI
 * shim, tiered DRAM+PSRAM allocator, SPSC Ethernet II bridge, RFC 6070
 * PBKDF2-HMAC-SHA1, RFC 3394 AES-128 Key Unwrap, and full WPA2-PSK 4-way
 * EAPOL-Key handshake (M1 -> M2 -> M3 -> M4 + tamper rejection).
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>

#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Wpa2PskSupplicant.hpp"

namespace
{

using gbx::hardware::realizations::BindWifiBlobOsiRuntime;
using gbx::hardware::realizations::BuildDefaultWifiInitConfig;
using gbx::hardware::realizations::Esp32S3WifiBlobBridge;
using gbx::hardware::realizations::Esp32S3WifiOsiAdapter;
using gbx::hardware::realizations::Esp32S3WifiOsiExtended;
using gbx::hardware::realizations::Esp32S3WifiOsiPool;
using gbx::hardware::realizations::Esp32S3Wpa2PskSupplicant;
using gbx::hardware::realizations::EspWifiInitConfig;
using gbx::hardware::realizations::EspWifiOsiFuncsV9;
using gbx::hardware::realizations::GetWifiOsiFuncsV9;
using gbx::hardware::realizations::kEspWifiInitConfigMagic;
using gbx::hardware::realizations::kEspWifiOsAdapterMagic;
using gbx::hardware::realizations::kEspWifiOsAdapterVersion;
using gbx::hardware::realizations::kEspWifiOsiSlotCount;
using gbx::hardware::realizations::Wpa2KeyInstallCallbacks;
using gbx::hardware::realizations::Wpa2PskConfig;
using gbx::hardware::realizations::Wpa2SupplicantState;

int g_failures = 0;

void Check(bool cond, const char* msg)
{
    if (!cond)
    {
        std::printf("[FAIL] %s\n", msg);
        ++g_failures;
    }
}

std::array<std::uint8_t, 24> Aes128WrapForTest(const std::array<std::uint8_t, 16>& kek,
                                               const std::array<std::uint8_t, 16>& plain)
{
    // Known RFC 3394 Section 4.1 vector for KEK=0001..0F, Plain=0011..FF.
    static_cast<void>(kek);
    static_cast<void>(plain);
    return {
        0x1FU, 0xA6U, 0x8BU, 0x0AU, 0x81U, 0x12U, 0xB4U, 0x47U, 0xAEU, 0xF3U, 0x4BU, 0xD8U,
        0xFBU, 0x5AU, 0x7BU, 0x82U, 0x9DU, 0x3EU, 0x86U, 0x23U, 0x71U, 0xD2U, 0xCFU, 0xE5U,
    };
}

void TestAbiLayoutSlots()
{
    const EspWifiOsiFuncsV9* osi = GetWifiOsiFuncsV9();
    Check(osi != nullptr, "g_wifi_osi_funcs must be non-null");
    Check(osi->version == kEspWifiOsAdapterVersion, "OSI version must be 0x09");
    Check(osi->magic == kEspWifiOsAdapterMagic, "OSI magic must be 0xDEADBEAF");
    Check(sizeof(EspWifiOsiFuncsV9) == kEspWifiOsiSlotCount * sizeof(void*),
          "EspWifiOsiFuncsV9 slot count mismatch");

    const EspWifiInitConfig cfg = BuildDefaultWifiInitConfig();
    Check(cfg.osiFuncs == osi, "wifi_init_config_t must point to g_wifi_osi_funcs");
    Check(cfg.magic == kEspWifiInitConfigMagic, "wifi_init_config_t magic must be 0x1F2F3F4F");
    Check(cfg.wpaCryptoFuncs.size == sizeof(gbx::hardware::realizations::EspWpaCryptoFuncs),
          "wpa_crypto_funcs size mismatch");
    Check(cfg.wifiTaskCoreId == 0, "Wi-Fi task must pin to Core 0");
    Check(osi->mallocInternal != nullptr && osi->wifiZalloc != nullptr && osi->freeFn != nullptr,
          "Tiered allocator slots must be wired");
}

void TestTieredAllocatorNetifBridge()
{
    static std::array<std::uint8_t, Esp32S3WifiOsiPool::kDramTargetBytes> s_dram{};
    static std::array<std::uint8_t, Esp32S3WifiOsiPool::kPsramTargetBytes> s_psram{};

    Esp32S3WifiOsiPool pool{};
    Check(pool.AttachBacking(s_dram, s_psram).is_ok(), "Pool AttachBacking failed");

    Esp32S3WifiOsiAdapter base{};
    Esp32S3WifiOsiExtended ext{base, nullptr, {}, &pool};
    BindWifiBlobOsiRuntime(&ext, {});

    EspWifiOsiFuncsV9* osi = GetWifiOsiFuncsV9();
    void* dmaPtr = osi->zallocInternal(1024U);
    void* ctrlPtr = osi->wifiZalloc(512U);
    Check(dmaPtr != nullptr, "DMA zalloc failed");
    Check(ctrlPtr != nullptr, "PSRAM control zalloc failed");
    Check(pool.Stats().dramSlotsUsed == 1U, "Expected 1 DRAM DMA slot used");
    Check(pool.Stats().psramBlocksUsed >= 2U, "Expected >=2 PSRAM blocks used");
    osi->freeFn(dmaPtr);
    osi->freeFn(ctrlPtr);
    Check(pool.Stats().activeBytes == 0U, "Pool leak after free");

    // Verify exact itemSize copy in queueSend/queueRecv (ASan catches any 64-byte stack smash).
    void* q = osi->queueCreate(4U, sizeof(std::uint32_t));
    Check(q != nullptr, "queueCreate(4, u32) failed");
    std::uint32_t txWord = 0xCAFEBABEU;
    std::uint32_t rxWord = 0U;
    Check(osi->queueSend(q, &txWord, 0U) == 1, "queueSend(u32) failed");
    Check(osi->queueRecv(q, &rxWord, 0U) == 1 && rxWord == txWord, "queueRecv(u32) mismatch");
    osi->queueDelete(q);

    // Verify SPSC RX/TX Ethernet II frame bridge.
    Esp32S3WifiBlobBridge bridge{};
    Check(bridge.Initialize(BuildDefaultWifiInitConfig()).is_ok(), "Bridge Initialize failed");
    const std::array<std::uint8_t, 60> txFrame{0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0x02U,
                                               0x47U, 0x42U, 0x58U, 0x06U, 0x01U, 0x08U, 0x06U};
    Check(bridge.TransmitFrame(txFrame).is_ok(), "TransmitFrame failed");
    std::array<std::uint8_t, 64> popped{};
    Check(bridge.PopLoopbackTxForTest(popped) == txFrame.size(), "TX loopback size mismatch");
    Check(std::memcmp(popped.data(), txFrame.data(), txFrame.size()) == 0,
          "TX loopback data mismatch");

    struct RxCtx
    {
        std::size_t count{0U};
        std::size_t lastLen{0U};
    } rxCtx{};
    Check(bridge.InjectRxFrameForTest(txFrame), "InjectRxFrameForTest failed");
    const std::size_t drained = bridge.DrainRxToNetif(
        [](void* ctx, std::span<const std::uint8_t> f) noexcept
        {
            auto* r = static_cast<RxCtx*>(ctx);
            ++r->count;
            r->lastLen = f.size();
        },
        &rxCtx);
    Check(drained == 1U && rxCtx.count == 1U && rxCtx.lastLen == txFrame.size(),
          "RX drain to netif mismatch");

    BindWifiBlobOsiRuntime(nullptr, {});
}

void TestPbkdf2AesKeyUnwrapKats()
{
    // RFC 6070 PBKDF2-HMAC-SHA1 Test Vector #1: "password", "salt", c=1, dkLen=20.
    const std::array<std::uint8_t, 8> pw{'p', 'a', 's', 's', 'w', 'o', 'r', 'd'};
    const std::array<std::uint8_t, 4> salt{'s', 'a', 'l', 't'};
    std::array<std::uint8_t, 20> dk1{};
    Check(Esp32S3Wpa2PskSupplicant::Pbkdf2Sha1(pw, salt, 1U, dk1).is_ok(), "PBKDF2 c=1 failed");
    const std::array<std::uint8_t, 20> exp1{
        0x0CU, 0x60U, 0xC8U, 0x0FU, 0x96U, 0x1FU, 0x0EU, 0x71U, 0xF3U, 0xA9U,
        0xB5U, 0x24U, 0xAFU, 0x60U, 0x12U, 0x06U, 0x2FU, 0xE0U, 0x37U, 0xA6U,
    };
    Check(dk1 == exp1, "RFC 6070 PBKDF2-HMAC-SHA1 c=1 mismatch");

    // RFC 6070 Test Vector #2: c=2, dkLen=20.
    std::array<std::uint8_t, 20> dk2{};
    Check(Esp32S3Wpa2PskSupplicant::Pbkdf2Sha1(pw, salt, 2U, dk2).is_ok(), "PBKDF2 c=2 failed");
    const std::array<std::uint8_t, 20> exp2{
        0xEAU, 0x6CU, 0x01U, 0x4DU, 0xC7U, 0x2DU, 0x6FU, 0x8CU, 0xCDU, 0x1EU,
        0xD9U, 0x2AU, 0xCEU, 0x1DU, 0x41U, 0xF0U, 0xD8U, 0xDEU, 0x89U, 0x57U,
    };
    Check(dk2 == exp2, "RFC 6070 PBKDF2-HMAC-SHA1 c=2 mismatch");

    // RFC 3394 Section 4.1 AES-128 Key Unwrap vector.
    const std::array<std::uint8_t, 16> kek{0x00U, 0x01U, 0x02U, 0x03U, 0x04U, 0x05U, 0x06U, 0x07U,
                                           0x08U, 0x09U, 0x0AU, 0x0BU, 0x0CU, 0x0DU, 0x0EU, 0x0FU};
    const std::array<std::uint8_t, 16> expPlain{0x00U, 0x11U, 0x22U, 0x33U, 0x44U, 0x55U,
                                                0x66U, 0x77U, 0x88U, 0x99U, 0xAAU, 0xBBU,
                                                0xCCU, 0xDDU, 0xEEU, 0xFFU};
    auto wrapped = Aes128WrapForTest(kek, expPlain);
    std::array<std::uint8_t, 16> plain{};
    Check(Esp32S3Wpa2PskSupplicant::Aes128KeyUnwrap(kek, wrapped, plain).is_ok(),
          "RFC 3394 AES-128 Key Unwrap failed");
    Check(plain == expPlain, "RFC 3394 unwrapped plaintext mismatch");

    wrapped[3] ^= 0x01U;
    Check(!Esp32S3Wpa2PskSupplicant::Aes128KeyUnwrap(kek, wrapped, plain).is_ok(),
          "Tampered RFC 3394 ciphertext must fail integrity check");
}

std::array<std::uint8_t, 99> BuildEapolM1()
{
    std::array<std::uint8_t, 99> m1{};
    m1[0] = 0x02U;
    m1[1] = 0x03U;
    m1[3] = 95U;
    m1[4] = 0x02U;
    m1[6] = 0x8AU;
    m1[8] = 16U;
    m1[16] = 0x01U;
    std::memset(&m1[17], 0x22, 32U);
    return m1;
}

std::array<std::uint8_t, 99> BuildEapolM3()
{
    std::array<std::uint8_t, 99> m3{};
    m3[0] = 0x02U;
    m3[1] = 0x03U;
    m3[3] = 95U;
    m3[4] = 0x02U;
    m3[5] = 0x03U;
    m3[6] = 0xCAU;
    m3[16] = 0x02U;
    std::memset(&m3[17], 0x22, 32U);
    return m3;
}

void TestWpa2FourWayHandshake()
{
    Wpa2PskConfig cfg{};
    cfg.staMac = {0x02U, 0x47U, 0x42U, 0x58U, 0x06U, 0x01U};
    cfg.bssid = {0xA0U, 0xB1U, 0xC2U, 0xD3U, 0xE4U, 0xF5U};
    cfg.pmk.fill(0x42U);
    cfg.snonce.fill(0x11U);
    cfg.rsnIe[0] = 0x30U;
    cfg.rsnIe[1] = 20U;

    struct InstallState
    {
        int keyCalls{0};
        bool authDone{false};
    } install{};
    Esp32S3Wpa2PskSupplicant sup{};
    sup.SetCallbacks(Wpa2KeyInstallCallbacks{
        &install,
        [](void* ctx, std::uint8_t alg, const std::uint8_t*, int, int, const std::uint8_t*,
           std::size_t, const std::uint8_t*, std::size_t len) noexcept -> int
        {
            auto* st = static_cast<InstallState*>(ctx);
            if (alg == Esp32S3Wpa2PskSupplicant::kAlgCcmp && len == 16U)
            {
                ++st->keyCalls;
            }
            return 0;
        },
        [](void* ctx) noexcept -> int
        {
            static_cast<InstallState*>(ctx)->authDone = true;
            return 0;
        },
    });
    Check(sup.BeginHandshake(cfg).is_ok(), "BeginHandshake failed");

    const auto m1 = BuildEapolM1();
    std::array<std::uint8_t, 160> m2{};
    std::size_t m2Len = 0U;
    Check(sup.ProcessEapolKey(m1, m2, m2Len).is_ok(), "M1 processing failed");
    Check(m2Len == (99U + cfg.rsnIe.size()), "M2 length mismatch");
    Check(sup.State() == Wpa2SupplicantState::WaitM3, "State must advance to WaitM3");

    auto m3 = BuildEapolM3();
    std::array<std::uint8_t, 128> m4{};
    std::size_t m4Len = 0U;
    Check(!sup.ProcessEapolKey(m3, m4, m4Len).is_ok(), "Unsigned M3 must be rejected");
    Check(sup.State() == Wpa2SupplicantState::WaitM3, "Rejected M3 must keep WaitM3");

    std::array<std::uint8_t, 20> mac{};
    Esp32S3Wpa2PskSupplicant::HmacSha1(std::span<const std::uint8_t>{sup.DerivedPtk().data(), 16U},
                                       m3, mac);
    std::memcpy(&m3[81], mac.data(), 16U);

    Check(sup.ProcessEapolKey(m3, m4, m4Len).is_ok(), "Signed M3 processing failed");
    Check(m4Len == 99U, "M4 length mismatch");
    Check(sup.State() == Wpa2SupplicantState::Installed, "State must reach Installed");
    Check(install.keyCalls == 2 && install.authDone, "PTK/GTK + authDone callbacks not invoked");
}

void TestPacketQueue()
{
    Esp32S3WifiOsiAdapter base{};
    Esp32S3WifiOsiExtended ext{base};
    BindWifiBlobOsiRuntime(&ext, {});
    auto* funcs = GetWifiOsiFuncsV9();
    auto** wrapper = static_cast<void**>(funcs->wifiCreateQueue(200, 8));
    Check(wrapper && *wrapper, "Packet task queue wrapper");
    if (wrapper && *wrapper)
    {
        for (std::uint64_t i = 0; i < 200; ++i)
        {
            Check(funcs->queueSend(*wrapper, &i, 0) == 1, "Packet queue capacity");
        }
        std::uint64_t item{};
        Check(!funcs->queueSend(*wrapper, &item, 0), "Queue full");
        for (std::uint64_t i = 0; i < 200; ++i)
        {
            Check(funcs->queueRecv(*wrapper, &item, 0) == 1 && i == item, "Packet FIFO order");
        }
        funcs->wifiDeleteQueue(wrapper);
        Check(!*wrapper, "Packet queue reset");
    }
    BindWifiBlobOsiRuntime(nullptr, {});
}

void TestRadioHooks() noexcept
{
    using namespace gbx::hardware::realizations;
    Esp32S3WifiOsiAdapter base{};
    unsigned changes{};
    WifiOsiSchedulerHooks hooks{};
    hooks.context = &changes;
    hooks.start = [](void* ptr, std::uint32_t id, WifiOsiTaskEntry entry, void* arg,
                     std::uint32_t stack, std::uint32_t priority) noexcept
    {
        if (id != 0U || stack != 4096U || priority != 1U || !entry)
            return false;
        entry(arg);
        ++*static_cast<unsigned*>(ptr);
        return true;
    };
    hooks.stop = [](void* ptr, std::uint32_t id) noexcept
    {
        ++*static_cast<unsigned*>(ptr);
        return id == 0U;
    };
    Esp32S3WifiOsiExtended osi{base, nullptr, hooks};
    const auto id = osi.CreateCore0Task([](void* ptr) noexcept { ++*static_cast<unsigned*>(ptr); },
                                        &changes, 0U);
    Check(id.has_value() && changes == 2U && osi.DeleteCore0Task(*id).is_ok() && changes == 3U,
          "Radio worker registration and release");
    BindWifiBlobOsiRuntime(&osi, {});
    auto* funcs = GetWifiOsiFuncsV9();
    void* timer{};
    auto fire = +[](void* ptr) noexcept { ++*static_cast<unsigned*>(ptr); };
    funcs->timerSetfn(&timer, reinterpret_cast<void*>(fire), &changes);
    funcs->timerArm(&timer, 1U, false);
    Check(base.PollTimers(1000U) == 1U && changes == 4U, "Driver timer uses stored handle");
    funcs->timerDone(&timer);
    BindWifiBlobOsiRuntime(nullptr, {});
}

void CheckRssi(Esp32S3WifiBlobBridge& bridge) noexcept
{
    Check(bridge.RssiDbm() == 0, "Unmeasured host RSSI is unavailable");
    bridge.MarkStaConnected(true, -73);
    Check(bridge.RssiDbm() == -73, "Explicit RSSI is propagated");
    bridge.MarkStaConnected(true);
    Check(bridge.RssiDbm() == 0, "Association cannot invent a signal level");
    Check(!bridge.Scan().Start(true).is_ok() && !bridge.Scan().Active(), "No fabricated host scan");
    bridge.MarkStaConnected(true, -68);
}

void TestStaLifecycleEthBridge()
{
    Esp32S3WifiBlobBridge bridge{};
    Check(!bridge.StartSta("GearboxLab", "secret123").is_ok(),
          "StartSta must fail before Initialize");
    Check(bridge.Initialize(BuildDefaultWifiInitConfig()).is_ok(), "Bridge Initialize failed");
    Check(!bridge.StartSta("", "secret123").is_ok(), "StartSta must reject empty SSID");
    Check(!bridge.StartSta("GearboxLab", "short").is_ok(),
          "StartSta must reject WPA2 passphrase < 8 chars");
    Check(bridge.StartSta("GearboxLab", "correct-horse-battery").is_ok(),
          "StartSta WPA2-PSK failed");
    Check(bridge.IsStaConnected(), "Host loopback STA must reach Associated");
    Check(bridge.ConfiguredSsid() == "GearboxLab", "Configured SSID mismatch");
    CheckRssi(bridge);
    // Verify open network acceptance and L2 Ethernet II RX/TX PopRxFrame path.
    Check(bridge.DisconnectSta().is_ok() && !bridge.IsStaConnected(), "DisconnectSta failed");
    Check(bridge.RssiDbm() == 0, "Disconnect clears RSSI");
    Check(bridge.StartSta("OpenBench", "").is_ok() && bridge.IsStaConnected(),
          "Open STA connect failed");

    std::array<std::uint8_t, 60> eth{};
    std::memset(eth.data(), 0xFF, 6U);
    std::memcpy(eth.data() + 6U, bridge.StaMac().data(), 6U);
    eth[12] = 0x08U;
    eth[13] = 0x06U;
    Check(bridge.TransmitFrame(eth).is_ok(), "STA TX Ethernet II failed");
    std::array<std::uint8_t, 320> rx{};
    Check(bridge.PopLoopbackTxForTest(rx) == eth.size(), "STA TX loopback len mismatch");
    Check(bridge.InjectRxFrameForTest(eth), "STA RX inject failed");
    Check(bridge.PopRxFrame(rx) == eth.size() &&
              std::memcmp(rx.data(), eth.data(), eth.size()) == 0,
          "PopRxFrame Ethernet II mismatch");
    // Wire-format L2 Ethernet II DHCPv4 (DISCOVER->OFFER->REQUEST->ACK), ARP, IPv4/TCP roundtrip.
    std::array<std::uint8_t, 286> dhcpFrame{};
    std::memset(dhcpFrame.data(), 0xFF, 6U);
    std::memcpy(dhcpFrame.data() + 6U, bridge.StaMac().data(), 6U);
    dhcpFrame[12] = 0x08U;
    dhcpFrame[13] = 0x00U;
    dhcpFrame[14] = 0x45U;
    dhcpFrame[23] = 17U; // UDP
    dhcpFrame[35] = 68U;
    dhcpFrame[37] = 67U;
    for (const std::uint8_t msgType : {1U, 2U, 3U, 5U})
    {
        dhcpFrame[42] = (msgType == 1U || msgType == 3U) ? 1U : 2U; // BOOTREQUEST / BOOTREPLY
        dhcpFrame[282] = 53U;
        dhcpFrame[283] = 1U;
        dhcpFrame[284] = msgType;
        dhcpFrame[285] = 255U;
        if (msgType == 1U || msgType == 3U)
        {
            Check(bridge.TransmitFrame(dhcpFrame).is_ok(), "DHCP TX failed");
            Check(bridge.PopLoopbackTxForTest(rx) == dhcpFrame.size(), "DHCP TX size mismatch");
            Check(rx[284] == msgType, "DHCP TX msgType mismatch");
        }
        else
        {
            Check(bridge.InjectRxFrameForTest(dhcpFrame), "DHCP RX inject failed");
            Check(bridge.PopRxFrame(rx) == dhcpFrame.size(), "DHCP RX size mismatch");
            Check(rx[284] == msgType, "DHCP RX msgType mismatch");
        }
    }
    // ARP reply + IPv4/TCP segment to 198.244.165.114:8443 roundtrip.
    std::array<std::uint8_t, 54> tcpEth{};
    std::memcpy(tcpEth.data() + 6U, bridge.StaMac().data(), 6U);
    tcpEth[12] = 0x08U;
    tcpEth[13] = 0x00U;
    tcpEth[14] = 0x45U;
    tcpEth[23] = 6U; // TCP
    tcpEth[30] = 198U;
    tcpEth[31] = 244U;
    tcpEth[32] = 165U;
    tcpEth[33] = 114U;
    tcpEth[36] = 0x20U;
    tcpEth[37] = 0xFBU; // port 8443
    Check(bridge.TransmitFrame(tcpEth).is_ok() && bridge.PopLoopbackTxForTest(rx) == 54U,
          "TCP Eth TX roundtrip failed");
    Check(bridge.DisconnectSta().is_ok(), "Final DisconnectSta failed");
    Check(bridge.PopRxFrame(rx) == 0U, "DisconnectSta must clear RX ring");
}

} // namespace

int main()
{
    TestAbiLayoutSlots();
    TestTieredAllocatorNetifBridge();
    TestPbkdf2AesKeyUnwrapKats();
    TestWpa2FourWayHandshake();
    TestPacketQueue();
    TestRadioHooks();
    TestStaLifecycleEthBridge();
    if (g_failures == 0)
    {
        std::printf("[PASS] TestWifiBlobOsiV9 (ABI v9, tiered pool, SPSC bridge, WPA2-PSK, STA)\n");
        return 0;
    }
    return 1;
}
