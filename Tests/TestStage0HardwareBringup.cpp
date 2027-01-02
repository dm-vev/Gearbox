/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests (Host ASan + UBSan)
 * File:   TestStage0HardwareBringup.cpp
 *
 * Unit tests covering Stage 0 & Stage 5 hardware bring-up pure logic:
 *   - BBPLL 480 MHz divider math, linear 8 MiB OPI PSRAM MMU mapping, DFS plan
 *   - Display DirtyRect clipping/union, SPI2 80->40 MHz clock divider & yield
 *   - GT911 product ID validation, coordinate rotation (240x320 -> 320x240)
 *   - Non-blocking trackball edge queue (zero dropped pulses) & I2C0 400->200 kHz
 *   - RTC Light Sleep wake/pad-hold config, eFuse BLOCK2 ADC1 calibration,
 *     nonlinear LiPo OCV curve, USB charging, 15%/5% warnings & pre-cutoff sync
 */

#include <array>
#include <cstdint>
#include <cstdio>

#include "gbx/Bootloader/Esp32S3/BatteryAdcEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/DisplaySt7789.hpp"
#include "gbx/Bootloader/Esp32S3/InputTDeck.hpp"
#include "gbx/Bootloader/Esp32S3/PowerControlEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersPower.hpp"
#include "gbx/Bootloader/Esp32S3/SocBringup.hpp"
#include "gbx/Bootloader/Esp32S3/TouchGt911.hpp"

namespace
{

using namespace gbx::bootloader;
using namespace gbx::bootloader::esp32s3;

int g_failures = 0;

void Expect(bool condition, const char* message) noexcept
{
    if (!condition)
    {
        (void)std::fprintf(stderr, "FAIL: %s\n", message);
        ++g_failures;
    }
}

void WriteBitField(u32 words[8], u32 bitOffset, u32 width, u32 value) noexcept
{
    for (u32 i = 0U; i < width; ++i)
    {
        const u32 pos = bitOffset + i;
        const u32 w = pos / 32U;
        const u32 b = pos % 32U;
        if (w < 8U)
        {
            if (((value >> i) & 1U) != 0U)
            {
                words[w] |= (1U << b);
            }
            else
            {
                words[w] &= ~(1U << b);
            }
        }
    }
}

void TestSocClockExtMemDfs() noexcept
{
    const BbpllConfig cfg40 = SocBringup::ComputeBbpll480Config(40U);
    Expect(cfg40.valid && cfg40.divRef == 0U && cfg40.div70 == 8U && cfg40.targetPllMhz == 480U,
           "40 MHz XTAL -> 480 MHz BBPLL config valid");
    Expect(!SocBringup::ComputeBbpll480Config(26U).valid, "unsupported XTAL rejected");

    SocBringup::ResetHostState();
    SocBringup::SetHostMockPsramBytes(8U * 1024U * 1024U);
    Expect(SocBringup::ConfigureCpuPll240Mhz(), "ConfigureCpuPll240Mhz ok");
    Expect(SocBringup::ConfigureExtMemCaches(), "ConfigureExtMemCaches ok");
    const ExtMemStatus ext = SocBringup::ActiveExtMemStatus();
    Expect(ext.flashQio80Mhz && ext.psramOpi80Mhz, "Flash QIO & PSRAM OPI 80 MHz set");
    Expect(ext.icacheEnabled && ext.dcacheEnabled, "ICache & DCache enabled");
    Expect(ext.psramLinearMapped && ext.psramLinearBase == 0x3C800000U,
           "Linear 8 MiB PSRAM window at 0x3C800000");
    Expect(ext.icacheSizeKb == 32U && ext.dcacheSizeKb == 32U && ext.cacheLineBytes == 32U,
           "Safe 32 KiB ICache / 32 KiB DCache geometry avoids ROM globals");
    Expect(SocBringup::ComputePsramMmuEntry(0U) == (1U << 15U),
           "MMU entry 0 = valid SPIRAM page 0 (bit 15 set, bit 14 clear)");
    Expect(SocBringup::ComputePsramMmuEntry(127U) == ((1U << 15U) | 127U),
           "MMU entry 127 = valid SPIRAM page 127");
    Expect(SocBringup::ComputePsramMmuEntry(128U) == (1U << 14U),
           "MMU entry >= 128 = EXTMEM_MMU_INVALID (bit 14)");

    const DfsClockPlan p240 =
        PowerControlEsp32S3::ComputeDfsClockPlan(CpuFreqProfileMhz::Pll240, true, true);
    const DfsClockPlan p160 =
        PowerControlEsp32S3::ComputeDfsClockPlan(CpuFreqProfileMhz::Pll160, true, true);
    const DfsClockPlan p80 =
        PowerControlEsp32S3::ComputeDfsClockPlan(CpuFreqProfileMhz::Pll80, true, true);
    const DfsClockPlan p40Clamp =
        PowerControlEsp32S3::ComputeDfsClockPlan(CpuFreqProfileMhz::Xtal40, true, true);
    const DfsClockPlan p40NoExt =
        PowerControlEsp32S3::ComputeDfsClockPlan(CpuFreqProfileMhz::Xtal40, true, false);
    const DfsClockPlan pNoPll =
        PowerControlEsp32S3::ComputeDfsClockPlan(CpuFreqProfileMhz::Pll240, false, true);
    Expect(p240.valid && p240.cpuFreqMhz == 240U && p240.apbFreqMhz == 80U, "DFS 240/80");
    Expect(p160.valid && p160.cpuFreqMhz == 160U && p160.apbFreqMhz == 80U, "DFS 160/80");
    Expect(p80.valid && p80.cpuFreqMhz == 80U && p80.apbFreqMhz == 80U, "DFS 80/80");
    Expect(p40Clamp.valid && p40Clamp.cpuFreqMhz == 80U && p40Clamp.apbFreqMhz == 80U,
           "DFS clamps Xtal40 to Pll80 with active ExtMem");
    Expect(p40NoExt.valid && p40NoExt.cpuFreqMhz == 40U && !p40NoExt.usePll,
           "DFS allows Xtal40 without ExtMem");
    Expect(!pNoPll.valid, "DFS rejects PLL profile when unlocked");
}

void TestDisplayDirtyRectFallbackYield() noexcept
{
    const u32 div80 = DisplaySt7789::ComputePixelClockDivReg(80U, 80U);
    const u32 div40 = DisplaySt7789::ComputePixelClockDivReg(80U, 40U);
    Expect((div80 & regs::kSpiClockEquSysclk) != 0U, "80 MHz uses EQU_SYSCLK");
    Expect((div40 & regs::kSpiClockEquSysclk) == 0U, "40 MHz uses divider");

    const DirtyRect clipped = DirtyRect::Clip(-10, 20, 50, 300, 320U, 240U);
    Expect(clipped.valid && clipped.x0 == 0U && clipped.y0 == 20U && clipped.x1 == 39U &&
               clipped.y1 == 239U,
           "DirtyRect::Clip clamps bounds");
    Expect(clipped.Width() == 40U && clipped.Height() == 220U, "DirtyRect dimensions match");
    Expect(!DirtyRect::Clip(320, 0, 10, 10, 320U, 240U).valid, "Out-of-bounds rect invalid");
    Expect(!DirtyRect::Clip(10, 10, 0, 10, 320U, 240U).valid, "Zero-width rect invalid");

    const DirtyRect u =
        DirtyRect::Union(DirtyRect{10U, 20U, 30U, 40U, true}, DirtyRect{25U, 5U, 100U, 50U, true});
    Expect(u.valid && u.x0 == 10U && u.y0 == 5U && u.x1 == 100U && u.y1 == 50U,
           "DirtyRect::Union bounding box");

    DisplaySt7789 disp;
    disp.Init();
    Expect(disp.ActiveSpiClockMhz() == 40U && disp.IsClockFallbackActive(),
           "Display defaults to reliable 40 MHz for GPIO-matrix SPI2");
    disp.SetClockFallback40Mhz(false);
    Expect(disp.ActiveSpiClockMhz() == 80U && !disp.IsClockFallbackActive(),
           "Explicit 80 MHz opt-in works");
    disp.ReportTransferError();
    Expect(disp.ActiveSpiClockMhz() == 40U && disp.IsClockFallbackActive(),
           "Error triggers 40 MHz fallback");
    Expect(disp.TransferErrorCount() == 1U, "Error count == 1");

    static std::array<u16, kRecoveryDisplayWidth * kRecoveryDisplayHeight> fb{};
    fb.fill(0x001FU);
    u32 yieldChecks = 0U;
    disp.SetBusYieldCallback(
        [](void* ctx) noexcept -> bool
        {
            ++(*static_cast<u32*>(ctx));
            return true;
        },
        &yieldChecks);
    Expect(disp.BlitRectClipped(fb.data(), DirtyRect{16U, 24U, 47U, 55U, true}),
           "BlitRectClipped succeeds");
    Expect(disp.LastBlitRect().valid && disp.LastBlitRect().Width() == 32U &&
               disp.LastBlitRect().Height() == 32U,
           "BlitRectClipped records clipped rect");
    Expect(yieldChecks == 1U && disp.YieldCount() == 1U,
           "32-row blit yields once on 16-scanline boundary");

    // Partial-width blit inside tile 0 (0..79) must NOT mark tile 0 clean for BlitRgb565.
    disp.BlitRgb565(fb.data()); // Seed all tiles clean at 0x001F.
    for (u16 y = 24U; y <= 55U; ++y)
    {
        for (u16 x = 16U; x <= 47U; ++x)
        {
            fb[(static_cast<usize>(y) * kRecoveryDisplayWidth) + x] = 0xF800U;
        }
        fb[(static_cast<usize>(y) * kRecoveryDisplayWidth) + 5U] = 0x07E0U; // Outside clipped rect
    }
    Expect(disp.BlitRectClipped(fb.data(), DirtyRect{16U, 24U, 47U, 55U, true}),
           "Partial tile blit ok");
    disp.BlitRgb565(fb.data());
    Expect(disp.LastBlitDirtyRows() >= 32U,
           "Untouched dirty pixels in partial tile remain dirty for next BlitRgb565");

    // Yielding mid-frame must preserve scanline progress without resetting HasPrevFrame().
    DisplaySt7789 yieldDisp;
    yieldDisp.Init();
    bool allowYield = true;
    yieldDisp.SetBusYieldCallback([](void* ctx) noexcept -> bool
                                  { return *static_cast<bool*>(ctx); }, &allowYield);
    yieldDisp.BlitRgb565(fb.data());
    Expect(yieldDisp.HasPrevFrame(), "Yield preserves HasPrevFrame() instead of forcing re-hash");
    Expect(yieldDisp.PendingResumeRect().valid && yieldDisp.PendingResumeRect().y0 == 16U &&
               yieldDisp.PendingResumeRect().y1 == 239U,
           "Yield preserves scanline resume rect starting at row 16");
    allowYield = false;
    yieldDisp.BlitRgb565(fb.data());
    Expect(!yieldDisp.PendingResumeRect().valid, "Resume clears pending rect after completion");
}

#include "TDeckSensorChecks.hpp"

void TestGt911TrackballI2cFallback() noexcept
{
    const u8 validId[4] = {'9', '1', '1', '\0'};
    const u8 badId[4] = {'5', '4', '3', '2'};
    Expect(TouchGt911::IsValidProductId(validId), "GT911 ID '911' valid");
    Expect(!TouchGt911::IsValidProductId(badId), "Invalid GT911 ID rejected");
    Expect(TouchGt911::AddressForIntStrap(false) == 0x5DU, "INT low -> 0x5D");
    Expect(TouchGt911::AddressForIntStrap(true) == 0x14U, "INT high -> 0x14");

    // Raw portrait (rawX=40, rawY=120) -> landscape (x=120, y=239-40=199)
    const u8 ptRx[4] = {40U, 0U, 120U, 0U};
    TouchRawSample sample{};
    Expect(!TouchGt911::ParsePointSample(0x01U, ptRx, 500U, sample),
           "Status without bit 7 ignored (not phantom release)");
    Expect(TouchGt911::ParsePointSample(0x81U, ptRx, 500U, sample), "Valid touch parsed");
    Expect(sample.touched && sample.x == 120 && sample.y == 199,
           "GT911 portrait->landscape mapping verified");
    Expect(TouchGt911::ParsePointSample(0x80U, nullptr, 560U, sample) && !sample.touched,
           "Explicit status=0x80 count=0 emits true release");
    Expect(TouchGt911::ShouldPollAt(0U, 0U, false, false, false), "First GT911 poll always due");
    Expect(!TouchGt911::ShouldPollAt(10U, 0U, true, true, true),
           "GT911 throttled < 16 ms (~60 Hz)");
    Expect(TouchGt911::ShouldPollAt(16U, 0U, true, true, false),
           "GT911 polls at >= 16 ms when IRQ active");
    Expect(!TouchGt911::ShouldPollAt(20U, 0U, true, false, false),
           "GT911 skips idle I2C0 poll when IRQ high and < 64 ms");
    Expect(TouchGt911::ShouldPollAt(64U, 0U, true, false, false),
           "GT911 idle keepalive polls at >= 64 ms");

    const I2c0TimingConfig t400 = InputTDeck::ComputeI2c0Timing(400U);
    const I2c0TimingConfig t200 = InputTDeck::ComputeI2c0Timing(200U);
    Expect(t400.busKhz == 400U &&
               (t400.sclLowPeriod + t400.sclHighPeriod + t400.sclWaitHighPeriod) == 100U,
           "I2C0 400 kHz = 100 XTAL cycles");
    Expect(t200.busKhz == 200U &&
               (t200.sclLowPeriod + t200.sclHighPeriod + t200.sclWaitHighPeriod) == 200U,
           "I2C0 200 kHz = 200 XTAL cycles");

    InputTDeck inp;
    inp.Init(true);
    Expect(inp.I2cClockKhz() == 400U, "I2C0 defaults to 400 kHz");
    inp.NoteKeyboardNack();
    Expect(inp.I2cClockKhz() == 200U, "Keyboard NACK drops I2C0 to 200 kHz");

    for (u32 i = 0U; i < 12U; ++i)
    {
        const BootInputKey dir = ((i % 2U) == 0U) ? BootInputKey::Down : BootInputKey::Right;
        Expect(inp.InjectTrackballEdge(dir, true, 100U + i), "Trackball burst enqueued");
    }
    Expect(inp.DroppedTrackballPulses() == 0U, "Zero dropped trackball pulses");
    u32 pressCount = 0U;
    for (u32 d = 0U; d < 32U; ++d)
    {
        const BootInputEvent ev = inp.PollTrackball();
        if (ev.key == BootInputKey::None)
        {
            break;
        }
        if (ev.pressed)
        {
            ++pressCount;
        }
    }
    Expect(pressCount == 12U, "All 12 rapid trackball pulses delivered");
}

struct SyncCounter
{
    u32 calls{0U};
};

void OnPreCutoffSync(void* ctx) noexcept
{
    if (ctx != nullptr)
    {
        ++static_cast<SyncCounter*>(ctx)->calls;
    }
}

void TestLightSleepWakeConfig() noexcept
{
    const u64 lowWake = (1ULL << regs::kPinTrackballClick) | (1ULL << regs::kPinTouchIrq);
    const u64 highWake = 1ULL << regs::kPinLoraDio1;
    const LightSleepWakeConfig wcfg =
        PowerControlEsp32S3::BuildLightSleepWakeConfig(15000U, lowWake, highWake, true);
    Expect((wcfg.wakeupEnableMask & regs::kRtcWakeGpio) != 0U, "GPIO wake enabled");
    Expect((wcfg.wakeupEnableMask & regs::kRtcWakeTimer) != 0U, "RTC timer wake enabled");
    Expect(wcfg.rtcSleepTicks == 15000ULL * 150ULL, "RTC sleep ticks accurate");
    Expect((wcfg.rtcPadHoldMask & (1U << regs::kPinPowerOn)) != 0U, "POWERON held");
    Expect((wcfg.digPadHoldMask & (1U << (regs::kPinMicroSdCs - 22U))) != 0U, "SD CS held");
}

void TestEfuseBatteryCutoff() noexcept
{
    u32 zeroWords[8]{};
    const AdcCalibrationParams unburned = BatteryAdcEsp32S3::DecodeEfuseAdc1Calibration(zeroWords);
    Expect(!unburned.efuseValid && unburned.fullScaleMv == 3100U, "Unburned eFuse fallback");

    u32 burnedWords[8]{};
    burnedWords[4] |= (1U << 1U);
    WriteBitField(burnedWords, 182U, 10U, 10U);
    WriteBitField(burnedWords, 222U, 10U, 0x200U | 5U);
    const AdcCalibrationParams cal = BatteryAdcEsp32S3::DecodeEfuseAdc1Calibration(burnedWords);
    Expect(cal.efuseValid && cal.initCodeAtten3 == 1640U && cal.calVolAtten3Mv == 1980U,
           "BLOCK2 eFuse sign-magnitude decoded");
    const u16 mvLow = BatteryAdcEsp32S3::RawToCalibratedBatteryMv(1500U, cal);
    const u16 mvHigh = BatteryAdcEsp32S3::RawToCalibratedBatteryMv(2750U, cal);
    Expect(mvHigh > mvLow && mvHigh >= 3800U && mvHigh <= 4100U, "Calibrated ADC1 monotonic");

    u8 prevPct = 0U;
    for (u16 mv = 3200U; mv <= 4300U; mv = static_cast<u16>(mv + 25U))
    {
        const u8 pct = BatteryAdcEsp32S3::VoltageMvToPercent(mv);
        Expect(pct >= prevPct && pct <= 100U, "LiPo OCV curve monotonic");
        prevPct = pct;
    }

    auto& bat = BatteryAdcEsp32S3::Instance();
    bat.ResetHostState();
    SyncCounter sync{};
    bat.SetPreCutoffSyncCallback(OnPreCutoffSync, &sync);
    bat.Init();

    bat.SetHostUsbPresent(true);
    bat.InjectHostSampleMv(3750U);
    const BatteryReading rUsb = bat.Sample();
    Expect(rUsb.usbPresent && rUsb.charging, "USB VBUS marks charging");

    bat.SetHostUsbPresent(false);
    bat.InjectHostSampleMv(3600U);
    for (int i = 0; i < 8; ++i)
    {
        (void)bat.Sample();
    }
    Expect(bat.LastReading().lowWarning && !bat.LastReading().criticalWarning &&
               bat.LastReading().warningLevel == BatteryWarningLevel::Low15Pct,
           "15% warning active");

    bat.InjectHostSampleMv(3450U);
    for (int i = 0; i < 8; ++i)
    {
        (void)bat.Sample();
    }
    Expect(bat.LastReading().criticalWarning &&
               bat.LastReading().warningLevel == BatteryWarningLevel::Critical5Pct,
           "5% critical warning active");

    bat.InjectHostSampleMv(3280U);
    (void)bat.Sample();
    (void)bat.Sample();
    Expect(sync.calls == 0U, "Sync deferred until 3rd critical sample");
    const BatteryReading rCut = bat.Sample();
    Expect(rCut.criticalShutdown && rCut.warningLevel == BatteryWarningLevel::AutoCutoff,
           "AutoCutoff tripped on 3rd <=3.30V sample");
    Expect(sync.calls == 1U && bat.PreCutoffSyncInvoked(), "Pre-cutoff sync fired once");
    (void)bat.Sample();
    Expect(sync.calls == 1U, "Pre-cutoff sync latched");
}

} // namespace

int main()
{
    TestSocClockExtMemDfs();
    TestDisplayDirtyRectFallbackYield();
    TestSensorPolish();
    TestTouchFrames();
    TestGt911TrackballI2cFallback();
    TestLightSleepWakeConfig();
    TestEfuseBatteryCutoff();
    if (g_failures != 0)
    {
        (void)std::fprintf(stderr, "TestStage0HardwareBringup FAILED (%d)\n", g_failures);
        return 1;
    }
    std::printf("TestStage0HardwareBringup OK (all 5 suites passed)\n");
    return 0;
}
