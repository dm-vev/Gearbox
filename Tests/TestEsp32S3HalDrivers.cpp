/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestEsp32S3HalDrivers.cpp
 * Host-side contract tests for MCU HAL driver registers and error handling.
 */
#include "TestAssert.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>

#include "gbx/Hardware/Realizations/Esp32S3CryptoAccel.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Sx1262Driver.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiOsiAdapter.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiOsiTable.hpp"

namespace
{

using gbx::foundation::StatusCode;
using namespace gbx::hardware::realizations;

struct RecordedSpiFrame
{
    std::array<std::uint8_t, 260> bytes{};
    std::size_t length{0U};
};

class MockSx1262Bus final : public ISx1262Bus
{
public:
    gbx::foundation::Status Transfer(std::span<const std::uint8_t> txData,
                                     std::span<std::uint8_t> rxData) noexcept override
    {
        if (m_forceTransferFail)
        {
            return StatusCode::InputOutputError;
        }
        if (m_frameCount < m_frames.size() && txData.size() <= m_frames[m_frameCount].bytes.size())
        {
            std::memcpy(m_frames[m_frameCount].bytes.data(), txData.data(), txData.size());
            m_frames[m_frameCount].length = txData.size();
            ++m_frameCount;
        }
        if (!rxData.empty())
        {
            std::memset(rxData.data(), 0, rxData.size());
        }
        const std::size_t copyLen = (rxData.size() < m_nextRxLen) ? rxData.size() : m_nextRxLen;
        if (copyLen > 0U)
        {
            std::memcpy(rxData.data(), m_nextRx.data(), copyLen);
        }
        m_nextRxLen = 0U;
        return StatusCode::Ok;
    }

    bool ReadBusy() const noexcept override { return m_busy; }
    bool ReadDio1() const noexcept override { return m_dio1; }
    void SetReset(bool asserted) noexcept override
    {
        if (asserted)
        {
            ++m_resetPulseCount;
        }
    }
    void DelayUs(std::uint32_t microseconds) noexcept override { m_totalDelayUs += microseconds; }

    void QueueRxResponse(std::span<const std::uint8_t> response) noexcept
    {
        std::memcpy(m_nextRx.data(), response.data(), response.size());
        m_nextRxLen = response.size();
    }

    const RecordedSpiFrame& LastFrame() const noexcept { return m_frames[m_frameCount - 1U]; }
    std::size_t FrameCount() const noexcept { return m_frameCount; }

    bool m_busy{false};
    bool m_dio1{false};
    bool m_forceTransferFail{false};
    std::uint32_t m_resetPulseCount{0U};
    std::uint64_t m_totalDelayUs{0ULL};

private:
    std::array<RecordedSpiFrame, 24> m_frames{};
    std::size_t m_frameCount{0U};
    std::array<std::uint8_t, 260> m_nextRx{};
    std::size_t m_nextRxLen{0U};
};

struct MockOsiEnv
{
    std::uint64_t timeUs{1'000ULL};
    std::uint32_t coreId{0U}, irqCalls{0U}, timerHits{0U};
};
std::uint64_t MockTimeUs(void* c) noexcept
{
    return static_cast<MockOsiEnv*>(c)->timeUs;
}
std::uint32_t MockCoreId(void* c) noexcept
{
    return static_cast<MockOsiEnv*>(c)->coreId;
}
std::uint32_t MockIrqSave(void* c) noexcept
{
    return ++static_cast<MockOsiEnv*>(c)->irqCalls;
}
void MockIrqRestore(void* c, std::uint32_t s) noexcept
{
    assert(s > 0U);
    ++static_cast<MockOsiEnv*>(c)->irqCalls;
}
void MockTimerCb(void* c) noexcept
{
    ++static_cast<MockOsiEnv*>(c)->timerHits;
}

void TestCryptoTrngEntropy()
{
    Esp32S3CryptoAccel accel{};
    assert(!accel.IsHardwareBacked());
    assert(!accel.ReadTrngWord().has_value());
    assert(accel.Initialize().is_ok());

    accel.SetHostEntropySeed(0x12345678U);
    const auto first = accel.ReadTrngWord();
    const auto second = accel.ReadTrngWord();
    assert(first.has_value() && second.has_value());
    assert(first.value() != second.value());

    std::array<std::uint8_t, 19> randomBytes{};
    assert(accel.FillRandomBytes(randomBytes).is_ok());
    bool anyNonZero = false;
    for (const auto byte : randomBytes)
    {
        if (byte != 0U)
        {
            anyNonZero = true;
        }
    }
    assert(anyNonZero);
    assert(accel.FillRandomBytes(std::span<std::uint8_t>{}).is_ok());

    Esp32S3CryptoAccel replay{};
    assert(replay.Initialize().is_ok());
    replay.SetHostEntropySeed(0x12345678U);
    assert(replay.ReadTrngWord().value() == first.value());
}

void TestCryptoSha256FipsVectors()
{
    Esp32S3CryptoAccel accel{};
    assert(accel.Initialize().is_ok());

    std::array<std::uint8_t, 32> digest{};
    constexpr std::array<std::uint8_t, 32> kEmptyExpected{
        0xE3, 0xB0, 0xC4, 0x42, 0x98, 0xFC, 0x1C, 0x14, 0x9A, 0xFB, 0xF4,
        0xC8, 0x99, 0x6F, 0xB9, 0x24, 0x27, 0xAE, 0x41, 0xE4, 0x64, 0x9B,
        0x93, 0x4C, 0xA4, 0x95, 0x99, 0x1B, 0x78, 0x52, 0xB8, 0x55,
    };
    assert(accel.Sha256Digest(std::span<const std::uint8_t>{}, digest).is_ok());
    assert(digest == kEmptyExpected);

    constexpr std::array<std::uint8_t, 3> kAbc{'a', 'b', 'c'};
    constexpr std::array<std::uint8_t, 32> kAbcExpected{
        0xBA, 0x78, 0x16, 0xBF, 0x8F, 0x01, 0xCF, 0xEA, 0x41, 0x41, 0x40,
        0xDE, 0x5D, 0xAE, 0x22, 0x23, 0xB0, 0x03, 0x61, 0xA3, 0x96, 0x17,
        0x7A, 0x9C, 0xB4, 0x10, 0xFF, 0x61, 0xF2, 0x00, 0x15, 0xAD,
    };
    assert(accel.Sha256Digest(kAbc, digest).is_ok());
    assert(digest == kAbcExpected);

    constexpr std::uint8_t kMulti[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    constexpr std::array<std::uint8_t, 32> kMultiExpected{
        0x24, 0x8D, 0x6A, 0x61, 0xD2, 0x06, 0x38, 0xB8, 0xE5, 0xC0, 0x26,
        0x93, 0x0C, 0x3E, 0x60, 0x39, 0xA3, 0x3C, 0xE4, 0x59, 0x64, 0xFF,
        0x21, 0x67, 0xF6, 0xEC, 0xED, 0xD4, 0x19, 0xDB, 0x06, 0xC1,
    };
    assert(accel.Sha256Digest(std::span<const std::uint8_t>{kMulti, 56U}, digest).is_ok());
    assert(digest == kMultiExpected);
}

void TestCryptoAes256FipsVector()
{
    Esp32S3CryptoAccel accel{};
    assert(accel.Initialize().is_ok());

    constexpr std::array<std::uint8_t, 32> kKey{
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A,
        0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15,
        0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F,
    };
    constexpr std::array<std::uint8_t, 16> kPlaintext{
        0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
        0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
    };
    constexpr std::array<std::uint8_t, 16> kExpected{
        0x8E, 0xA2, 0xB7, 0xCA, 0x51, 0x67, 0x45, 0xBF,
        0xEA, 0xFC, 0x49, 0x90, 0x4B, 0x49, 0x60, 0x89,
    };

    std::array<std::uint8_t, 16> ciphertext{};
    assert(accel.Aes256EncryptBlock(kKey, kPlaintext, ciphertext).is_ok());
    assert(ciphertext == kExpected);
}

void TestSx1262ConfigFrequency()
{
    MockSx1262Bus bus{};
    Esp32S3Sx1262Driver radio{bus, 4U};

    static_assert(Esp32S3Sx1262Driver::ComputeRfFrequencyRegister(868'000'000U) == 0x36400000U);
    static_assert(Esp32S3Sx1262Driver::ComputeRfFrequencyRegister(915'000'000U) == 0x39300000U);

    assert(radio.HardwareReset().is_ok());
    assert(bus.m_resetPulseCount == 1U);
    assert(radio.State() == Sx1262RadioState::StandbyRc);

    assert(radio.SetStandby(Sx1262StandbyMode::Xosc).is_ok());
    assert(bus.LastFrame().bytes[0] == static_cast<std::uint8_t>(Sx1262Opcode::SetStandby));
    assert(bus.LastFrame().bytes[1] == 0x01U);
    assert(radio.State() == Sx1262RadioState::StandbyXosc);

    assert(radio.SetPacketType(Sx1262PacketType::LoRa).is_ok());
    assert(bus.LastFrame().bytes[0] == static_cast<std::uint8_t>(Sx1262Opcode::SetPacketType));
    assert(bus.LastFrame().bytes[1] == 0x01U);

    assert(radio.SetRfFrequency(868'000'000U).is_ok());
    assert(bus.LastFrame().bytes[0] == static_cast<std::uint8_t>(Sx1262Opcode::SetRfFrequency));
    assert(bus.LastFrame().bytes[1] == 0x36U && bus.LastFrame().bytes[2] == 0x40U);
    assert(bus.LastFrame().bytes[3] == 0x00U && bus.LastFrame().bytes[4] == 0x00U);

    assert(radio.SetRfFrequency(100'000'000U).code() == StatusCode::OutOfRange);
    assert(radio.SetPaConfig(Sx1262PaConfig{0x04U, 0x07U, 0x00U, 0x01U}).is_ok());
    assert(bus.LastFrame().bytes[0] == static_cast<std::uint8_t>(Sx1262Opcode::SetPaConfig));
    assert(radio.SetTxParams(22, Sx1262RampTime::Ramp200us).is_ok());
    assert(radio.SetTxParams(30, Sx1262RampTime::Ramp200us).code() == StatusCode::OutOfRange);
    assert(radio.SetBufferBaseAddress(0x00U, 0x80U).is_ok());

    const Sx1262ModulationConfig mod{11U, Sx1262Bandwidth::Bw250k, Sx1262CodingRate::Cr4_5, true};
    assert(radio.SetModulationParams(mod).is_ok());
    assert(bus.LastFrame().bytes[0] ==
           static_cast<std::uint8_t>(Sx1262Opcode::SetModulationParams));
    assert(bus.LastFrame().bytes[4] == 0x01U);
    assert(radio.SetModulationParams(Sx1262ModulationConfig{4U}).code() ==
           StatusCode::InvalidArgument);

    const Sx1262PacketConfig pkt{16U, false, 12U, true, false};
    assert(radio.SetPacketParams(pkt).is_ok());
    assert(bus.LastFrame().bytes[0] == static_cast<std::uint8_t>(Sx1262Opcode::SetPacketParams));
    assert(radio.SetDioIrqParams(0x0203U, 0x0203U, 0x0000U, 0x0000U).is_ok());
    assert(bus.LastFrame().bytes[0] == static_cast<std::uint8_t>(Sx1262Opcode::SetDioIrqParams));
    assert(radio.SetSleep(0x04U).is_ok());
    assert(radio.State() == Sx1262RadioState::Sleep);
}

void TestSx1262TxRxErrors()
{
    MockSx1262Bus bus{};
    Esp32S3Sx1262Driver radio{bus, 4U};

    constexpr std::array<std::uint8_t, 5> kPayload{'L', 'o', 'R', 'a', '!'};
    assert(radio.WriteBuffer(0x00U, kPayload).is_ok());
    assert(bus.LastFrame().bytes[0] == static_cast<std::uint8_t>(Sx1262Opcode::WriteBuffer));
    assert(bus.LastFrame().bytes[2] == 'L' && bus.LastFrame().bytes[6] == '!');
    assert(radio.SetTx(0x001234U).is_ok());
    assert(bus.LastFrame().bytes[0] == static_cast<std::uint8_t>(Sx1262Opcode::SetTx));
    assert(radio.State() == Sx1262RadioState::Tx);
    assert(radio.SetTx(0x01000000U).code() == StatusCode::OutOfRange);

    const std::array<std::uint8_t, 4> irqResp{0x00U, 0x00U, 0x00U, 0x03U};
    bus.QueueRxResponse(irqResp);
    const auto irq = radio.GetIrqStatus();
    assert(irq.has_value() && irq.value() == 0x0003U);
    assert(radio.ClearIrqStatus(0x0003U).is_ok());

    assert(radio.SetRx(0xFFFFFFU).is_ok());
    assert(radio.State() == Sx1262RadioState::Rx);
    const std::array<std::uint8_t, 4> bufStatusResp{0x00U, 0x00U, 5U, 0x80U};
    bus.QueueRxResponse(bufStatusResp);
    const auto bufStatus = radio.GetRxBufferStatus();
    assert(bufStatus.has_value() && bufStatus.value().payloadLength == 5U);
    assert(bufStatus.value().startPointer == 0x80U);

    const std::array<std::uint8_t, 8> readResp{0x00U, 0x00U, 0x00U, 'L', 'o', 'R', 'a', '!'};
    bus.QueueRxResponse(readResp);
    std::array<std::uint8_t, 5> rxBuf{};
    assert(radio.ReadBuffer(0x80U, rxBuf).is_ok());
    assert(rxBuf == kPayload);

    const std::array<std::uint8_t, 5> pktStatusResp{0x00U, 0x00U, 200U, 0xF8U, 190U};
    bus.QueueRxResponse(pktStatusResp);
    const auto pktStatus = radio.GetPacketStatus();
    assert(pktStatus.has_value());
    assert(pktStatus.value().rssiPktDbm == -100);
    assert(pktStatus.value().snrQuarterDb == -8);
    assert(pktStatus.value().signalRssiDbm == -95);

    bus.m_busy = true;
    assert(radio.SetStandby(Sx1262StandbyMode::Rc).code() == StatusCode::TimedOut);
    assert(radio.State() == Sx1262RadioState::Fault);
}

void TestWifiOsiPoolCore0()
{
    MockOsiEnv env{};
    const WifiOsiHooks hooks{MockTimeUs, MockCoreId, MockIrqSave, MockIrqRestore, &env};
    Esp32S3WifiOsiAdapter osi{hooks};

    assert(osi.VerifyCore0Pinned().is_ok());
    env.coreId = 1U;
    assert(osi.VerifyCore0Pinned().code() == StatusCode::AccessDenied);
    assert(osi.Stats().coreMismatchCount == 1U);
    env.coreId = 0U;

    assert(osi.Allocate(0U).error().code() == StatusCode::InvalidArgument);
    assert(osi.Allocate(Esp32S3WifiOsiAdapter::kPoolSlotBytes + 1U).error().code() ==
           StatusCode::OutOfMemory);

    const auto p1 = osi.Allocate(32U);
    assert(p1.has_value() && p1.value() != nullptr);
    assert(osi.LeakCount() == 1U);

    const auto p1Realloc = osi.Reallocate(p1.value(), 96U);
    assert(p1Realloc.has_value() && p1Realloc.value() == p1.value());
    assert(osi.Stats().activeAllocatedBytes == 96U);

    assert(osi.Free(p1.value()).is_ok());
    assert(osi.Free(p1.value()).code() == StatusCode::DoubleFree);
    assert(osi.LeakCount() == 0U);
    assert(env.irqCalls >= 4U);
}

void TestWifiOsiPrimitives()
{
    MockOsiEnv env{};
    const WifiOsiHooks hooks{MockTimeUs, MockCoreId, MockIrqSave, MockIrqRestore, &env};
    Esp32S3WifiOsiAdapter osi{hooks};

    const auto sem = osi.CreateSemaphore(2U, 1U);
    assert(sem.has_value());
    assert(osi.TakeSemaphore(sem.value()).is_ok());
    assert(osi.TakeSemaphore(sem.value()).code() == StatusCode::WouldBlock);
    assert(osi.GiveSemaphore(sem.value()).is_ok());
    assert(osi.GiveSemaphore(sem.value()).is_ok());
    assert(osi.GiveSemaphore(sem.value()).code() == StatusCode::OutOfRange);
    assert(osi.DestroySemaphore(sem.value()).is_ok());

    const auto mtx = osi.CreateMutex();
    assert(mtx.has_value());
    assert(osi.LockMutex(mtx.value(), 10U).is_ok());
    assert(osi.LockMutex(mtx.value(), 11U).code() == StatusCode::Busy);
    assert(osi.UnlockMutex(mtx.value(), 11U).code() == StatusCode::AccessDenied);
    assert(osi.UnlockMutex(mtx.value(), 10U).is_ok());
    assert(osi.DestroyMutex(mtx.value()).is_ok());

    const auto q = osi.CreateQueue(4U, 2U);
    assert(q.has_value());
    const std::array<std::uint8_t, 4> m1{1U, 2U, 3U, 4U};
    const std::array<std::uint8_t, 4> m2{5U, 6U, 7U, 8U};
    std::array<std::uint8_t, 4> out{};
    assert(osi.SendQueue(q.value(), m1).is_ok());
    assert(osi.SendQueue(q.value(), m2).is_ok());
    assert(osi.SendQueue(q.value(), m1).code() == StatusCode::QueueFull);
    assert(osi.QueueDepth(q.value()).value() == 2U);
    assert(osi.ReceiveQueue(q.value(), out).is_ok() && out == m1);
    assert(osi.ReceiveQueue(q.value(), out).is_ok() && out == m2);
    assert(osi.ReceiveQueue(q.value(), out).code() == StatusCode::QueueEmpty);
    assert(osi.DestroyQueue(q.value()).is_ok());

    const auto tmr = osi.CreateTimer(MockTimerCb, &env);
    assert(tmr.has_value());
    assert(osi.ArmTimer(tmr.value(), 500ULL, true).is_ok());
    assert(osi.PollTimers(1'499ULL) == 0U);
    assert(osi.PollTimers(1'500ULL) == 1U && env.timerHits == 1U);
    assert(osi.PollTimers(2'000ULL) == 1U && env.timerHits == 2U);
    assert(osi.DisarmTimer(tmr.value()).is_ok());
    assert(osi.PollTimers(5'000ULL) == 0U);
    assert(osi.DestroyTimer(tmr.value()).is_ok());

    const auto eg = osi.CreateEventGroup();
    assert(eg.has_value());
    assert(osi.SetEventBits(eg.value(), 0x05U).is_ok());
    assert(osi.ReadEventBits(eg.value()).value() == 0x05U);
    assert(osi.ClearEventBits(eg.value(), 0x01U).is_ok());
    assert(osi.ReadEventBits(eg.value()).value() == 0x04U);
    assert(osi.DestroyEventGroup(eg.value()).is_ok());
}
void TestWifiOsiTable()
{
    const GbxWifiOsiFuncsTable* tbl = GetWifiOsiFuncsTable();
    assert(tbl != nullptr);
    BindWifiOsiAdapter(nullptr);
    assert(tbl->malloc(16U) == nullptr && tbl->semphrCreate(2U, 1U) == nullptr);
    assert(tbl->mutexCreate() == nullptr && tbl->queueCreate(2U, 4U) == nullptr);
    assert(tbl->timerCreate(MockTimerCb, nullptr) == nullptr);
    assert(tbl->semphrTake(nullptr, 0U) == 0 && tbl->mutexLock(nullptr) == 0);
    assert(tbl->queueSend(nullptr, nullptr, 0U) == 0 && tbl->timerArm(nullptr, 10U, false) == 0);
    assert(tbl->getTimeUs() == 0ULL);
    MockOsiEnv env{};
    const WifiOsiHooks hooks{MockTimeUs, MockCoreId, MockIrqSave, MockIrqRestore, &env};
    Esp32S3WifiOsiAdapter osi{hooks};
    BindWifiOsiAdapter(&osi);
    assert(tbl->getTimeUs() == 1'000ULL);
    tbl->exitCritical(tbl->enterCritical());
    void* mem = tbl->malloc(24U);
    assert(mem != nullptr);
    mem = tbl->realloc(mem, 64U);
    assert(mem != nullptr);
    tbl->free(mem);
    void* sem = tbl->semphrCreate(2U, 1U);
    assert(sem != nullptr && tbl->semphrTake(sem, 0U) == 1 && tbl->semphrTake(sem, 0U) == 0);
    assert(tbl->semphrGive(sem) == 1);
    void* mtx = tbl->mutexCreate();
    assert(mtx != nullptr && tbl->mutexLock(mtx) == 1 && tbl->mutexLock(mtx) == 0);
    assert(tbl->mutexUnlock(mtx) == 1);
    tbl->mutexDelete(mtx);
    void* q = tbl->queueCreate(2U, sizeof(std::uint32_t));
    std::uint32_t tx = 0xCAFEBABEU, rx = 0U;
    assert(q != nullptr && tbl->queueSend(q, &tx, 0U) == 1 && tbl->queueRecv(q, &rx, 0U) == 1);
    assert(rx == 0xCAFEBABEU && tbl->queueRecv(q, &rx, 0U) == 0);
    void* tmr = tbl->timerCreate(MockTimerCb, &env);
    assert(tmr != nullptr && tbl->timerArm(tmr, 200ULL, false) == 1);
    assert(osi.PollTimers(1'200ULL) == 1U && env.timerHits == 1U && osi.LeakCount() == 0U);
    BindWifiOsiAdapter(nullptr);
}

} // namespace

int main()
{
    TestCryptoTrngEntropy();
    TestCryptoSha256FipsVectors();
    TestCryptoAes256FipsVector();
    TestSx1262ConfigFrequency();
    TestSx1262TxRxErrors();
    TestWifiOsiPoolCore0();
    TestWifiOsiPrimitives();
    TestWifiOsiTable();
    static_cast<void>(std::fprintf(stdout, "PASS TestEsp32S3HalDrivers\n"));
    return 0;
}
