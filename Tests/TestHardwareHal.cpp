/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestHardwareHal.cpp
 *
 * Unit tests for Hardware abstract interfaces and portable controller logic.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include "TestAssert.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <span>

#include "gbx/Devices/LilygoTDeckPlus/TDeckPlusBoardProfile.hpp"
#include "gbx/Devices/LilygoTDeckStandard/TDeckStandardBoardProfile.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/Crc32.hpp"
#include "gbx/Hardware/Controllers/HallTrackballDecoder.hpp"
#include "gbx/Hardware/Controllers/QwertyLayoutMapper.hpp"
#include "gbx/Hardware/Controllers/SpiArbiterQueue.hpp"
#include "gbx/Hardware/Controllers/TouchPointNormalizer.hpp"
#include "gbx/Hardware/Controllers/WakeSourceCoordinator.hpp"

namespace
{

using gbx::devices::lilygo_tdeck_plus::TDeckPlusBoardProfile;
using gbx::devices::lilygo_tdeck_standard::TDeckStandardBoardProfile;
using gbx::foundation::BinaryReader;
using gbx::foundation::Crc32;
using gbx::foundation::StatusCode;
using gbx::hardware::abstract::BoardWakeSourceBit;
using gbx::hardware::abstract::BoardWakeSourceMask;
using gbx::hardware::abstract::KeyboardModifierBit;
using gbx::hardware::abstract::KeyboardModifierMask;
using gbx::hardware::abstract::RawTouchPoint;
using gbx::hardware::abstract::SpiBusClientPriority;
using gbx::hardware::abstract::TouchContactPhase;
using gbx::hardware::controllers::HallTrackballDecoder;
using gbx::hardware::controllers::QwertyLayout;
using gbx::hardware::controllers::QwertyLayoutMapper;
using gbx::hardware::controllers::QwertySpecialKey;
using gbx::hardware::controllers::SpiArbiterQueue;
using gbx::hardware::controllers::SpiClientDescriptor;
using gbx::hardware::controllers::TouchCalibrationConfig;
using gbx::hardware::controllers::TouchPointNormalizer;
using gbx::hardware::controllers::TrackballDecoderConfig;
using gbx::hardware::controllers::TrackballSampleInput;
using gbx::hardware::controllers::WakePinMapping;
using gbx::hardware::controllers::WakePolicyConfig;
using gbx::hardware::controllers::WakeSourceCoordinator;
using gbx::hardware::controllers::WakeTriggerId;

void TestSpiArbiterPriorityInheritance()
{
    SpiArbiterQueue queue{2U};
    const auto sdSlot = queue.RegisterClient(
        SpiClientDescriptor{"microSD", 39U, 20'000'000U, SpiBusClientPriority::BackgroundStorage});
    const auto dispSlot = queue.RegisterClient(
        SpiClientDescriptor{"ST7789", 12U, 40'000'000U, SpiBusClientPriority::NormalDisplay});
    const auto radioSlot = queue.RegisterClient(
        SpiClientDescriptor{"SX1262", 9U, 8'000'000U, SpiBusClientPriority::RealtimeRadioIrq});
    assert(sdSlot.has_value() && dispSlot.has_value() && radioSlot.has_value());

    const auto dupCs = queue.RegisterClient(
        SpiClientDescriptor{"Clone", 39U, 10'000'000U, SpiBusClientPriority::NormalDisplay});
    assert(!dupCs.has_value() && dupCs.error().code() == StatusCode::AlreadyExists);
    const auto dupName = queue.RegisterClient(
        SpiClientDescriptor{"sx1262", 21U, 10'000'000U, SpiBusClientPriority::NormalDisplay});
    assert(!dupName.has_value() && dupName.error().code() == StatusCode::AlreadyExists);

    const auto sdTicket = queue.Enqueue(*sdSlot);
    assert(sdTicket.has_value());
    const auto sdGrant = queue.GrantNext();
    assert(sdGrant.has_value() && queue.IsChipSelectAsserted(39U));
    assert(!queue.ShouldActiveYield());

    const auto radioTicket = queue.Enqueue(*radioSlot);
    assert(radioTicket.has_value());
    assert(queue.ShouldActiveYield());
    const auto boosted = queue.ActiveEffectivePriority(*sdSlot);
    assert(boosted.has_value() && *boosted == SpiBusClientPriority::RealtimeRadioIrq);
    assert(queue.Snapshot().priorityBoosts >= 1U);

    const auto badRel = queue.ReleaseActive(9999U);
    assert(badRel.code() == StatusCode::InvalidArgument);
    const auto sdRel = queue.ReleaseActive(sdGrant->ticketId);
    assert(sdRel.is_ok());
    assert(queue.AssertedChipSelectGpio() == SpiArbiterQueue::kInvalidSlot);

    const auto radioGrant = queue.GrantNext();
    assert(radioGrant.has_value() && radioGrant->clientSlot == *radioSlot);
    assert(queue.IsChipSelectAsserted(9U));
    const auto radioRel = queue.ReleaseActive(radioGrant->ticketId);
    assert(radioRel.is_ok());
}

void TestSpiArbiterStarvationGuard()
{
    SpiArbiterQueue queue{2U};
    const auto sdSlot = queue.RegisterClient(
        SpiClientDescriptor{"SD", 39U, 20'000'000U, SpiBusClientPriority::BackgroundStorage});
    const auto dispSlot = queue.RegisterClient(
        SpiClientDescriptor{"TFT", 12U, 40'000'000U, SpiBusClientPriority::NormalDisplay});
    assert(sdSlot.has_value() && dispSlot.has_value());

    const auto sdWaiter = queue.Enqueue(*sdSlot);
    assert(sdWaiter.has_value());

    for (int i = 0; i < 2; ++i)
    {
        const auto dReq = queue.Enqueue(*dispSlot);
        assert(dReq.has_value());
        const auto dGrant = queue.GrantNext();
        assert(dGrant.has_value() && dGrant->clientSlot == *dispSlot);
        const auto dRel = queue.ReleaseActive(dGrant->ticketId);
        assert(dRel.is_ok());
    }

    const auto dReq3 = queue.Enqueue(*dispSlot);
    assert(dReq3.has_value());
    const auto promoted = queue.GrantNext();
    assert(promoted.has_value() && promoted->clientSlot == *sdSlot);
    assert(queue.Snapshot().starvationPromotions == 1U);
    const auto promRel = queue.ReleaseActive(promoted->ticketId);
    assert(promRel.is_ok());
    const auto cancelRes = queue.CancelTicket(dReq3->ticketId);
    assert(cancelRes.is_ok());
    assert(queue.PendingCount() == 0U);
}

void TestQwertyLayoutCoverage()
{
    QwertyLayoutMapper mapper{QwertyLayout::English};
    assert(mapper.TranslateAscii('a', {}).codepoint == U'a');
    assert(mapper.TranslateAscii('a', KeyboardModifierBit::Shift).codepoint == U'A');
    assert(mapper.TranslateAscii('q', KeyboardModifierBit::Symbol).codepoint == U'1');
    assert(mapper.TranslateScanIndex(19U, {}).specialKey == QwertySpecialKey::Backspace);
    assert(mapper.TranslateScanIndex(32U, {}).specialKey == QwertySpecialKey::Enter);
    assert(mapper.TranslateScanIndex(28U, {}).codepoint == U'$');
    assert(mapper.TranslateScanIndex(28U, KeyboardModifierBit::Shift).codepoint == U'"');
    assert(mapper.TranslateScanIndex(28U, KeyboardModifierBit::Symbol).codepoint == U'\'');
    assert(mapper.TranslateScanIndex(99U, {}).valid == false);

    const QwertyLayout l1 = mapper.CycleLayout();
    assert(l1 == QwertyLayout::RussianJcuken);
    const auto jcQ = mapper.TranslateAscii('q', {});
    assert(jcQ.codepoint == U'\u0439' && jcQ.utf8Length == 2U);
    const auto jcShiftYo = mapper.TranslateAscii(
        'e', KeyboardModifierMask{KeyboardModifierBit::Shift} | KeyboardModifierBit::Alt);
    assert(jcShiftYo.codepoint == U'\u0401');

    const QwertyLayout l2 = mapper.CycleLayout();
    assert(l2 == QwertyLayout::RussianPhonetic);
    assert(mapper.TranslateAscii('q', {}).codepoint == U'\u044F');
    assert(mapper.TranslateAscii('w', KeyboardModifierBit::Alt).codepoint == U'\u0449');
    const QwertyLayout l3 = mapper.CycleLayout();
    assert(l3 == QwertyLayout::English);

    for (const QwertyLayout layout : {QwertyLayout::RussianJcuken, QwertyLayout::RussianPhonetic})
    {
        mapper.SetLayout(layout);
        std::array<bool, 33> seen{};
        for (std::uint8_t s = 0U; s < QwertyLayoutMapper::kPhysicalKeyCount; ++s)
        {
            for (const KeyboardModifierMask mod :
                 {KeyboardModifierMask{}, KeyboardModifierMask{KeyboardModifierBit::Alt}})
            {
                const auto res = mapper.TranslateScanIndex(s, mod);
                if (res.codepoint >= U'\u0430' && res.codepoint <= U'\u044F')
                {
                    seen[static_cast<std::size_t>(res.codepoint - U'\u0430')] = true;
                }
                else if (res.codepoint == U'\u0451')
                {
                    seen[32U] = true;
                }
            }
        }
        for (const bool present : seen)
        {
            assert(present);
        }
    }
}

void TestHallTrackballDecoder()
{
    TrackballDecoderConfig cfg{};
    cfg.axisCooldownUs = 1'500U;
    cfg.crossAxisLockoutUs = 4'000U;
    cfg.clickDebounceUs = 10'000U;
    cfg.syntheticReleaseTimeoutUs = 50'000U;
    cfg.pulsesPerDetent = 1U;
    HallTrackballDecoder decoder{cfg};

    decoder.Reset(TrackballSampleInput{true, true, true, true, true, 1'000U});
    assert(!decoder.IsMotionActive() && !decoder.IsButtonPressed());

    // First valid right edge (HIGH -> LOW).
    auto out = decoder.ProcessSample(TrackballSampleInput{true, true, true, false, true, 5'000U});
    assert(out.delta.delta_x == 1 && out.delta.delta_y == 0 && out.motionActive);

    // Bounce on same pin within cooldown rejected.
    out = decoder.ProcessSample(TrackballSampleInput{true, true, true, true, true, 5'500U});
    assert(out.delta.delta_x == 0 && decoder.RejectedCooldownEdges() == 1U);

    // Cross-axis crosstalk on UP within cross-axis lockout rejected.
    out = decoder.ProcessSample(TrackballSampleInput{false, true, true, true, true, 7'000U});
    assert(out.delta.delta_y == 0 && decoder.RejectedCrossAxisEdges() == 1U);

    // After cross-axis lockout expires, vertical step accepted.
    out = decoder.ProcessSample(TrackballSampleInput{true, true, true, true, true, 12'000U});
    assert(out.delta.delta_y == -1 && out.motionActive);

    // Synthetic release emitted after idle timeout.
    out = decoder.PollIdleTimeout(70'000U);
    assert(out.syntheticRelease && !out.motionActive);

    // Short click glitch rejected; sustained press and release debounced.
    out = decoder.ProcessSample(TrackballSampleInput{true, true, true, true, false, 71'000U});
    assert(!decoder.IsButtonPressed() && out.delta.click_press_edges == 0U);
    out = decoder.ProcessSample(TrackballSampleInput{true, true, true, true, true, 74'000U});
    assert(!decoder.IsButtonPressed());
    out = decoder.ProcessSample(TrackballSampleInput{true, true, true, true, false, 80'000U});
    assert(!decoder.IsButtonPressed());
    out = decoder.ProcessSample(TrackballSampleInput{true, true, true, true, false, 91'000U});
    assert(decoder.IsButtonPressed() && out.delta.click_press_edges == 1U);
    out = decoder.ProcessSample(TrackballSampleInput{true, true, true, true, true, 100'000U});
    out = decoder.PollIdleTimeout(112'000U);
    assert(!decoder.IsButtonPressed() && out.delta.click_release_edges == 1U);
}

void TestTouchPointNormalizer()
{
    TouchCalibrationConfig cfg{};
    cfg.rawMaxX = 240U;
    cfg.rawMaxY = 320U;
    cfg.displayWidth = 320U;
    cfg.displayHeight = 240U;
    cfg.swapAxes = true;
    cfg.flipX = true;
    cfg.flipY = false;
    cfg.scaleToDisplay = true;
    cfg.stationaryTolerancePx = 1U;

    TouchPointNormalizer norm{cfg};
    const auto p0 = norm.NormalizePoint(10U, 0U);
    assert(p0.has_value() && p0->x == 319U && p0->y == 10U);
    const auto clamped = norm.NormalizePoint(500U, 999U);
    assert(clamped.has_value() && clamped->x == 0U && clamped->y == 239U);

    std::array<RawTouchPoint, 2> raw{};
    std::array<RawTouchPoint, 4> out{};
    raw[0] = RawTouchPoint{120U, 100U, 0U, true, 12U, TouchContactPhase::Moved};
    raw[1] = RawTouchPoint{60U, 200U, 2U, true, 10U, TouchContactPhase::Moved};

    auto count = norm.ProcessFrame(raw, out);
    assert(count.has_value() && *count == 2U);
    assert(out[0].phase == TouchContactPhase::Began && out[1].phase == TouchContactPhase::Began);
    assert(norm.ActiveContactCount() == 2U);

    // Frame 2: pointer 0 stationary, pointer 2 moved.
    raw[0].y = 101U;
    raw[1].x = 80U;
    count = norm.ProcessFrame(raw, out);
    assert(count.has_value() && *count == 2U);
    assert(out[0].phase == TouchContactPhase::Stationary);
    assert(out[1].phase == TouchContactPhase::Moved);

    // Frame 3: pointer 2 lifted -> emits Ended.
    count = norm.ProcessFrame(std::span<const RawTouchPoint>{raw.data(), 1U}, out);
    assert(count.has_value() && *count == 2U);
    assert(out[1].pointer_id == 2U && out[1].phase == TouchContactPhase::Ended && !out[1].touching);
    assert(norm.ActiveContactCount() == 1U);

    // Too-small output buffer rejected.
    std::array<RawTouchPoint, 0> tiny{};
    const auto err = norm.ProcessFrame(std::span<const RawTouchPoint>{raw.data(), 1U}, tiny);
    assert(!err.has_value() && err.error().code() == StatusCode::BufferTooSmall);
}

void TestWakeCoordinatorProfiles()
{
    WakePinMapping pins = TDeckPlusBoardProfile::BuildWakePinMapping();
    pins.keyboardIrqGpio = 14U;
    WakePolicyConfig policy{};
    policy.enableRadioDio1 = true;
    policy.enableKeyboardIrq = true;
    policy.enableTrackballClick = true;
    policy.enableTouchIrq = true;
    policy.rtcTimerUs = 5'000'000ULL;
    policy.lowBatteryVetoMv = 3'300U;
    policy.criticalShutdownMv = 3'150U;

    WakeSourceCoordinator coord{pins, policy};
    const auto normal = coord.Evaluate(3'900U, true);
    assert(normal.sleepAllowed && !normal.lowBatteryVetoActive);
    assert(normal.ext0AssignedTrigger == WakeTriggerId::RadioDio1);
    assert(normal.maskConfig.ext0_gpio_pin == 45U && normal.maskConfig.ext0_active_high);
    assert((normal.maskConfig.ext1_gpio_bitmask & (1ULL << 0U)) != 0ULL);
    assert((normal.maskConfig.ext1_gpio_bitmask & (1ULL << 14U)) != 0ULL);
    assert(normal.maskConfig.enabled_sources.has(BoardWakeSourceBit::RtcScheduledTimer));

    assert(coord.DecodeWakeCause(normal.maskConfig,
                                 BoardWakeSourceMask{BoardWakeSourceBit::Ext0SingleGpio},
                                 0ULL) == WakeTriggerId::RadioDio1);
    assert(coord.DecodeWakeCause(normal.maskConfig,
                                 BoardWakeSourceMask{BoardWakeSourceBit::Ext1GpioBitmask},
                                 (1ULL << 14U)) == WakeTriggerId::KeyboardIrq);

    const auto lowBat = coord.Evaluate(3'250U, true);
    assert(lowBat.sleepAllowed && lowBat.lowBatteryVetoActive && !lowBat.criticalShutdownRequired);
    assert(lowBat.ext0AssignedTrigger == WakeTriggerId::TrackballClick);
    assert(lowBat.vetoedSourceCount == 4U);

    const auto critical = coord.Evaluate(3'100U, true);
    assert(!critical.sleepAllowed && critical.criticalShutdownRequired);

    const auto unavail = coord.Evaluate(0U, false);
    assert(unavail.sleepAllowed && !unavail.lowBatteryVetoActive);

    // Verify Plus vs Standard board profiles and CRC-32 sealed summaries.
    assert(TDeckPlusBoardProfile::Capabilities().hasGnssReceiver);
    assert(TDeckPlusBoardProfile::Pins().gnssUartRxGpio == 44U);
    assert(TDeckPlusBoardProfile::Capabilities().nominalBatteryMah == 2'000U);
    assert(!TDeckStandardBoardProfile::Capabilities().hasGnssReceiver);
    assert(TDeckStandardBoardProfile::Pins().gnssUartRxGpio ==
           TDeckStandardBoardProfile::kUnmappedGpio);
    assert(!TDeckStandardBoardProfile::Capabilities().hasIntegratedBattery);

    std::array<std::uint8_t, TDeckPlusBoardProfile::kEncodedSummaryBytes> plusBuf{};
    std::array<std::uint8_t, TDeckStandardBoardProfile::kEncodedSummaryBytes> stdBuf{};
    const auto plusLen = TDeckPlusBoardProfile::EncodeSummary(plusBuf);
    const auto stdLen = TDeckStandardBoardProfile::EncodeSummary(stdBuf);
    assert(plusLen.has_value() && stdLen.has_value());

    BinaryReader reader{std::span<const std::uint8_t>{plusBuf.data(), *plusLen}};
    const auto magicVal = reader.ReadU32();
    assert(magicVal.has_value() && magicVal.value() == 0x54444B50U);

    const auto plusCrc = TDeckPlusBoardProfile::ComputeSummaryCrc32();
    const auto stdCrc = TDeckStandardBoardProfile::ComputeSummaryCrc32();
    assert(plusCrc.has_value() && stdCrc.has_value() && *plusCrc != *stdCrc);
    assert(*plusCrc == Crc32::Compute(std::span<const std::uint8_t>{plusBuf.data(), *plusLen}));
}

} // namespace

int main()
{
    TestSpiArbiterPriorityInheritance();
    TestSpiArbiterStarvationGuard();
    TestQwertyLayoutCoverage();
    TestHallTrackballDecoder();
    TestTouchPointNormalizer();
    TestWakeCoordinatorProfiles();
    std::puts("TestHardwareHal: ALL TESTS PASSED");
    return 0;
}
