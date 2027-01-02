/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3WifiBlobOsiV9Table.cpp
 *
 * Exported 120-slot `g_wifi_osi_funcs` v9 dispatch table and default
 * `wifi_init_config_t` builder matching `esp32-wifi-lib@bae8036`.
 */

#include "Esp32S3WifiBlobOsiV9Internal.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9.hpp"

namespace gbx::hardware::realizations
{

namespace blob_osi_detail
{
#if defined(__XTENSA__)
namespace
{
constexpr std::uint32_t kApbCtrlWifiClkEnReg = 0x60026014U;
constexpr std::uint32_t kApbCtrlWifiRstEnReg = 0x60026018U;
constexpr std::uint32_t kWifiClkEnMask = 0x00FB9FCFU;
constexpr std::uint32_t kWifiClkRngEnBit = 1U << 15U;
constexpr std::uint32_t kWifiMacRstBit = 1U << 2U;

constexpr std::uint32_t kRtcCntlDigPwcReg = 0x60008090U;
constexpr std::uint32_t kRtcCntlDigIsoReg = 0x60008094U;
constexpr std::uint32_t kRtcWifiForcePdBit = 1U << 17U;
constexpr std::uint32_t kRtcWifiForcePuBit = 1U << 18U;
constexpr std::uint32_t kRtcWifiPdEnBit = 1U << 30U;
constexpr std::uint32_t kRtcWifiForceIsoBit = 1U << 28U;
constexpr std::uint32_t kRtcWifiForceNoIsoBit = 1U << 29U;

[[nodiscard]] inline std::uint32_t MmioRead(std::uint32_t addr) noexcept
{
    return *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr));
}
inline void MmioWrite(std::uint32_t addr, std::uint32_t val) noexcept
{
    *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr)) = val;
}
} // namespace
#endif

void BlobWifiRtcEnableIso()
{
#if defined(__XTENSA__)
    const std::uint32_t iso = MmioRead(kRtcCntlDigIsoReg);
    MmioWrite(kRtcCntlDigIsoReg, (iso & ~kRtcWifiForceNoIsoBit) | kRtcWifiForceIsoBit);
#endif
}

void BlobWifiRtcDisableIso()
{
#if defined(__XTENSA__)
    const std::uint32_t iso = MmioRead(kRtcCntlDigIsoReg);
    MmioWrite(kRtcCntlDigIsoReg, (iso & ~kRtcWifiForceIsoBit) | kRtcWifiForceNoIsoBit);
#endif
}

void BlobPhyDisable()
{
#if defined(__XTENSA__)
    BlobWifiRtcEnableIso();
    const std::uint32_t pwc = MmioRead(kRtcCntlDigPwcReg);
    MmioWrite(kRtcCntlDigPwcReg, (pwc & ~kRtcWifiForcePuBit) | kRtcWifiForcePdBit);
#endif
}

void BlobPhyEnable()
{
#if defined(__XTENSA__)
    const std::uint32_t pwc = MmioRead(kRtcCntlDigPwcReg);
    MmioWrite(kRtcCntlDigPwcReg,
              (pwc & ~(kRtcWifiForcePdBit | kRtcWifiPdEnBit)) | kRtcWifiForcePuBit);
    BlobWifiRtcDisableIso();
#endif
}

void BlobWifiResetMac()
{
#if defined(__XTENSA__)
    const std::uint32_t rst = MmioRead(kApbCtrlWifiRstEnReg);
    MmioWrite(kApbCtrlWifiRstEnReg, rst | kWifiMacRstBit);
    static_cast<void>(MmioRead(kApbCtrlWifiRstEnReg));
    MmioWrite(kApbCtrlWifiRstEnReg, rst & ~kWifiMacRstBit);
#endif
}

void BlobWifiClockEnable()
{
#if defined(__XTENSA__)
    MmioWrite(kApbCtrlWifiClkEnReg, MmioRead(kApbCtrlWifiClkEnReg) | kWifiClkEnMask);
#endif
}

void BlobWifiClockDisable()
{
#if defined(__XTENSA__)
    MmioWrite(kApbCtrlWifiClkEnReg,
              MmioRead(kApbCtrlWifiClkEnReg) & ~(kWifiClkEnMask & ~kWifiClkRngEnBit));
#endif
}
} // namespace blob_osi_detail

using namespace blob_osi_detail;

extern "C"
{
    EspWifiOsiFuncsV9 g_wifi_osi_funcs = {
        kEspWifiOsAdapterVersion,
        &BlobEnvIsChip,
        &BlobSetIntr,
        &BlobClearIntr,
        &BlobSetIsr,
        &BlobIntsOn,
        &BlobIntsOff,
        &BlobIsFromIsr,
        &BlobSpinLockCreate,
        &BlobSpinLockDelete,
        &BlobWifiIntDisable,
        &BlobWifiIntRestore,
        &BlobTaskYieldFromIsr,
        &BlobSemphrCreate,
        &BlobSemphrDelete,
        &BlobSemphrTake,
        &BlobSemphrGive,
        &BlobWifiThreadSemphrGet,
        &BlobMutexCreate,
        &BlobMutexCreate,
        &BlobMutexDelete,
        &BlobMutexLock,
        &BlobMutexUnlock,
        &BlobQueueCreate,
        &BlobQueueDelete,
        &BlobQueueSend,
        &BlobQueueSendFromIsr,
        &BlobQueueSend,
        &BlobQueueFront,
        &BlobQueueRecv,
        &BlobQueueMsgWaiting,
        &BlobEventGroupCreate,
        &BlobEventGroupDelete,
        &BlobEventGroupSetBits,
        &BlobEventGroupClearBits,
        &BlobEventGroupWaitBits,
        &BlobTaskCreatePinned,
        &BlobTaskCreate,
        &BlobTaskDelete,
        &BlobTaskDelay,
        &BlobTaskMsToTick,
        &BlobTaskGetCurrent,
        &BlobTaskGetMaxPriority,
        &BlobMallocCtrl,
        &BlobFree,
        &BlobEventPost,
        &BlobGetFreeHeapSize,
        &BlobRand,
        &BlobNoop,
        &BlobNoop,
        &BlobSleepLockAcquire,
        &BlobSleepLockRelease,
        &BlobPhyDisable,
        &BlobPhyEnable,
        &BlobUpdateCountry,
        &BlobReadMac,
        &BlobTimerArm,
        &BlobTimerDisarm,
        &BlobTimerDone,
        &BlobTimerSetfn,
        &BlobTimerArmUs,
        &BlobWifiResetMac,
        &BlobWifiClockEnable,
        &BlobWifiClockDisable,
        &BlobWifiRtcEnableIso,
        &BlobWifiRtcDisableIso,
        &BlobEspTimerGetTime,
        &BlobNvsSetI8,
        &BlobNvsGetI8,
        &BlobNvsSetU8,
        &BlobNvsGetU8,
        &BlobNvsSetU16,
        &BlobNvsGetU16,
        &BlobNvsOpen,
        &BlobNvsClose,
        &BlobNvsCommit,
        &BlobNvsSetBlob,
        &BlobNvsGetBlob,
        &BlobNvsEraseKey,
        &BlobGetRandom,
        &BlobGetTime,
        &BlobRandomUlong,
        &BlobSlowclkCalGet,
        &BlobLogWrite,
        &BlobLogWritev,
        &BlobLogTimestamp,
        &BlobMallocDma,
        &BlobReallocTiered,
        &BlobCallocDma,
        &BlobZallocDma,
        &BlobMallocCtrl,
        &BlobReallocTiered,
        &BlobCallocCtrl,
        &BlobZallocCtrl,
        &BlobWifiCreateQueue,
        &BlobQueueDelete,
        &BlobReturnZeroInt,
        &BlobNoop,
        &BlobReturnZeroInt,
        &BlobNoop,
        &BlobCoexSchmIntervalGet,
        &BlobCoexConditionSet,
        &BlobCoexWifiRequest,
        &BlobCoexWifiRelease,
        &BlobCoexWifiChannelSet,
        &BlobCoexEventDurationGet,
        &BlobCoexPtiGet,
        &BlobCoexSchmStatusBitOp,
        &BlobCoexSchmStatusBitOp,
        &BlobCoexSchmIntervalSet,
        &BlobCoexSchmIntervalGet,
        &BlobCoexSchmCurrPeriodGet,
        &BlobCoexSchmCurrPhaseGet,
        &BlobReturnZeroInt,
        &BlobCoexSchmRegisterCb,
        &BlobCoexRegisterStartCb,
        &BlobCoexSchmFlexSet,
        &BlobCoexSchmFlexGet,
        &BlobCoexSchmGetPhaseByIdx,
        kEspWifiOsAdapterMagic,
    };
} // extern "C"

EspWifiOsiFuncsV9* GetWifiOsiFuncsV9() noexcept
{
    return &g_wifi_osi_funcs;
}

EspWifiInitConfig BuildDefaultWifiInitConfig() noexcept
{
    EspWifiInitConfig cfg{};
    cfg.osiFuncs = &g_wifi_osi_funcs;
    cfg.wpaCryptoFuncs.size = sizeof(EspWpaCryptoFuncs);
    cfg.wpaCryptoFuncs.version = 1U;
    cfg.staticRxBufNum = 4;
    cfg.dynamicRxBufNum = 8;
    cfg.txBufType = 1;
    cfg.dynamicTxBufNum = 8;
    cfg.rxMgmtBufNum = 4;
    cfg.nanoEnable = 1;
    cfg.beaconMaxLen = 752;
    cfg.mgmtSbufNum = 8;
    cfg.wifiTaskStackSize = 4096;
    cfg.magic = kEspWifiInitConfigMagic;
    return cfg;
}

} // namespace gbx::hardware::realizations
