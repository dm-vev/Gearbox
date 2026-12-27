/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3WifiBlobOsiV9Types.hpp
 *
 * ABI-verified ESP32-S3 `wifi_osi_funcs_t` v9 (120 4-byte slots, 480 B,
 * magic 0xDEADBEAF at +0x1DC), `wpa_crypto_funcs_t` (52 B), and
 * `wifi_init_config_t` (160 B, magic 0x1F2F3F4F at +0x9C) matching
 * Espressif's Apache-2.0 `esp32-wifi-lib@bae8036`.
 */

#pragma once

#include <cstdarg>
#include <cstddef>
#include <cstdint>

namespace gbx::hardware::realizations
{

inline constexpr std::int32_t kEspWifiOsAdapterVersion = 0x00000009;
inline constexpr std::int32_t kEspWifiOsAdapterMagic = static_cast<std::int32_t>(0xDEADBEAFU);
inline constexpr std::int32_t kEspWifiInitConfigMagic = 0x1F2F3F4F;
inline constexpr std::uint32_t kEspWifiOsiSlotCount = 120U;
inline constexpr std::uint32_t kEspWifiIfSta = 0U;
inline constexpr std::uint32_t kEspWifiIntrSourceMac = 0U;
inline constexpr std::uint32_t kEspWifiIntrSourceBb = 2U;

inline constexpr char kEspWifiOsiFuncsMd5Prefix[] = "25e898e";

// Exact ESP32-S3 `wifi_osi_funcs_t` v9 layout (esp32-wifi-lib@bae8036).
// Unfiltered upstream header declares 131 fields across ESP32/S2/C6/C5/C61/S31/HE;
// after ESP32-S3 `#if` selection, exactly 120 4-byte fields remain (magic at +0x1DC).
struct EspWifiOsiFuncsV9
{
    std::int32_t version;
    bool (*envIsChip)();
    void (*setIntr)(std::int32_t cpuNo, std::uint32_t intrSource, std::uint32_t intrNum,
                    std::int32_t intrPrio);
    void (*clearIntr)(std::uint32_t intrSource, std::uint32_t intrNum);
    void (*setIsr)(std::int32_t n, void* f, void* arg);
    void (*intsOn)(std::uint32_t mask);
    void (*intsOff)(std::uint32_t mask);
    bool (*isFromIsr)();
    void* (*spinLockCreate)();
    void (*spinLockDelete)(void* lock);
    std::uint32_t (*wifiIntDisable)(void* wifiIntMux);
    void (*wifiIntRestore)(void* wifiIntMux, std::uint32_t tmp);
    void (*taskYieldFromIsr)();
    void* (*semphrCreate)(std::uint32_t maxCount, std::uint32_t initCount);
    void (*semphrDelete)(void* semphr);
    std::int32_t (*semphrTake)(void* semphr, std::uint32_t blockTimeTick);
    std::int32_t (*semphrGive)(void* semphr);
    void* (*wifiThreadSemphrGet)();
    void* (*mutexCreate)();
    void* (*recursiveMutexCreate)();
    void (*mutexDelete)(void* mutex);
    std::int32_t (*mutexLock)(void* mutex);
    std::int32_t (*mutexUnlock)(void* mutex);
    void* (*queueCreate)(std::uint32_t queueLen, std::uint32_t itemSize);
    void (*queueDelete)(void* queue);
    std::int32_t (*queueSend)(void* queue, void* item, std::uint32_t blockTimeTick);
    std::int32_t (*queueSendFromIsr)(void* queue, void* item, void* hptw);
    std::int32_t (*queueSendToBack)(void* queue, void* item, std::uint32_t blockTimeTick);
    std::int32_t (*queueSendToFront)(void* queue, void* item, std::uint32_t blockTimeTick);
    std::int32_t (*queueRecv)(void* queue, void* item, std::uint32_t blockTimeTick);
    std::uint32_t (*queueMsgWaiting)(void* queue);
    void* (*eventGroupCreate)();
    void (*eventGroupDelete)(void* eventGroup);
    std::uint32_t (*eventGroupSetBits)(void* eventGroup, std::uint32_t bits);
    std::uint32_t (*eventGroupClearBits)(void* eventGroup, std::uint32_t bits);
    std::uint32_t (*eventGroupWaitBits)(void* eventGroup, std::uint32_t bitsToWaitFor,
                                        int clearOnExit, int waitForAllBits,
                                        std::uint32_t blockTimeTick);
    std::int32_t (*taskCreatePinnedToCore)(void* taskFunc, const char* name,
                                           std::uint32_t stackDepth, void* param,
                                           std::uint32_t prio, void* taskHandle,
                                           std::uint32_t coreId);
    std::int32_t (*taskCreate)(void* taskFunc, const char* name, std::uint32_t stackDepth,
                               void* param, std::uint32_t prio, void* taskHandle);
    void (*taskDelete)(void* taskHandle);
    void (*taskDelay)(std::uint32_t tick);
    std::int32_t (*taskMsToTick)(std::uint32_t ms);
    void* (*taskGetCurrentTask)();
    std::int32_t (*taskGetMaxPriority)();
    void* (*mallocFn)(std::size_t size);
    void (*freeFn)(void* ptr);
    std::int32_t (*eventPost)(const char* eventBase, std::int32_t eventId, void* eventData,
                              std::size_t eventDataSize, std::uint32_t ticksToWait);
    std::uint32_t (*getFreeHeapSize)();
    std::uint32_t (*randFn)();
    void (*dportAccessStallOtherCpuStartWrap)();
    void (*dportAccessStallOtherCpuEndWrap)();
    void (*wifiPmSleepLockAcquire)();
    void (*wifiPmSleepLockRelease)();
    void (*phyDisable)();
    void (*phyEnable)();
    int (*phyUpdateCountryInfo)(const char* country);
    int (*readMac)(std::uint8_t* mac, unsigned int type);
    void (*timerArm)(void* timer, std::uint32_t tmout, bool repeat);
    void (*timerDisarm)(void* timer);
    void (*timerDone)(void* ptimer);
    void (*timerSetfn)(void* ptimer, void* pfunction, void* parg);
    void (*timerArmUs)(void* ptimer, std::uint32_t us, bool repeat);
    void (*wifiResetMac)();
    void (*wifiClockEnable)();
    void (*wifiClockDisable)();
    void (*wifiRtcEnableIso)();
    void (*wifiRtcDisableIso)();
    std::int64_t (*espTimerGetTime)();
    int (*nvsSetI8)(std::uint32_t handle, const char* key, std::int8_t value);
    int (*nvsGetI8)(std::uint32_t handle, const char* key, std::int8_t* outValue);
    int (*nvsSetU8)(std::uint32_t handle, const char* key, std::uint8_t value);
    int (*nvsGetU8)(std::uint32_t handle, const char* key, std::uint8_t* outValue);
    int (*nvsSetU16)(std::uint32_t handle, const char* key, std::uint16_t value);
    int (*nvsGetU16)(std::uint32_t handle, const char* key, std::uint16_t* outValue);
    int (*nvsOpen)(const char* name, unsigned int openMode, std::uint32_t* outHandle);
    void (*nvsClose)(std::uint32_t handle);
    int (*nvsCommit)(std::uint32_t handle);
    int (*nvsSetBlob)(std::uint32_t handle, const char* key, const void* value, std::size_t length);
    int (*nvsGetBlob)(std::uint32_t handle, const char* key, void* outValue, std::size_t* length);
    int (*nvsEraseKey)(std::uint32_t handle, const char* key);
    int (*getRandom)(std::uint8_t* buf, std::size_t len);
    int (*getTime)(void* t);
    unsigned long (*randomFn)();
    std::uint32_t (*slowclkCalGet)();
    void (*logWrite)(unsigned int level, const char* tag, const char* format, ...);
    void (*logWritev)(unsigned int level, const char* tag, const char* format, va_list args);
    std::uint32_t (*logTimestamp)();
    void* (*mallocInternal)(std::size_t size);
    void* (*reallocInternal)(void* ptr, std::size_t size);
    void* (*callocInternal)(std::size_t n, std::size_t size);
    void* (*zallocInternal)(std::size_t size);
    void* (*wifiMalloc)(std::size_t size);
    void* (*wifiRealloc)(void* ptr, std::size_t size);
    void* (*wifiCalloc)(std::size_t n, std::size_t size);
    void* (*wifiZalloc)(std::size_t size);
    void* (*wifiCreateQueue)(int queueLen, int itemSize);
    void (*wifiDeleteQueue)(void* queue);
    int (*coexInit)();
    void (*coexDeinit)();
    int (*coexEnable)();
    void (*coexDisable)();
    std::uint32_t (*coexStatusGet)();
    void (*coexConditionSet)(std::uint32_t type, bool dissatisfy);
    int (*coexWifiRequest)(std::uint32_t event, std::uint32_t latency, std::uint32_t duration);
    int (*coexWifiRelease)(std::uint32_t event);
    int (*coexWifiChannelSet)(std::uint8_t primary, std::uint8_t secondary);
    int (*coexEventDurationGet)(std::uint32_t event, std::uint32_t* duration);
    int (*coexPtiGet)(std::uint32_t event, std::uint8_t* pti);
    void (*coexSchmStatusBitClear)(std::uint32_t type, std::uint32_t status);
    void (*coexSchmStatusBitSet)(std::uint32_t type, std::uint32_t status);
    int (*coexSchmIntervalSet)(std::uint32_t interval);
    std::uint32_t (*coexSchmIntervalGet)();
    std::uint8_t (*coexSchmCurrPeriodGet)();
    void* (*coexSchmCurrPhaseGet)();
    int (*coexSchmProcessRestart)();
    int (*coexSchmRegisterCb)(int type, int (*cb)(int));
    int (*coexRegisterStartCb)(int (*cb)());
    int (*coexSchmFlexiblePeriodSet)(std::uint8_t period);
    std::uint8_t (*coexSchmFlexiblePeriodGet)();
    void* (*coexSchmGetPhaseByIdx)(int idx);
    std::int32_t magic;
};

#if defined(__XTENSA__)
static_assert(sizeof(EspWifiOsiFuncsV9) == kEspWifiOsiSlotCount * 4U,
              "ESP32-S3 wifi_osi_funcs_t v9 must be exactly 480 bytes (120 slots)");
static_assert(offsetof(EspWifiOsiFuncsV9, version) == 0x000U);
static_assert(offsetof(EspWifiOsiFuncsV9, wifiZalloc) == 0x174U);
static_assert(offsetof(EspWifiOsiFuncsV9, magic) == 0x1DCU);
#endif

// Exact ESP32-S3 `wpa_crypto_funcs_t` layout (52 bytes on ILP32).
struct EspWpaCryptoFuncs
{
    std::uint32_t size;
    std::uint32_t version;
    void* hmacSha256Vector;
    void* pbkdf2Sha1;
    void* aes128Encrypt;
    void* aes128Decrypt;
    void* omac1Aes128;
    void* ccmpDecrypt;
    void* ccmpEncrypt;
    void* aesGmac;
    void* sha256Vector;
    void* aesWrap;
    void* aesUnwrap;
};

// Exact ESP32-S3 `wifi_init_config_t` layout (`esp32-wifi-lib@bae8036`: 160 B, magic at +156).
struct EspWifiInitConfig
{
    EspWifiOsiFuncsV9* osiFuncs;
    EspWpaCryptoFuncs wpaCryptoFuncs;
    int staticRxBufNum;
    int dynamicRxBufNum;
    int txBufType;
    int staticTxBufNum;
    int dynamicTxBufNum;
    int rxMgmtBufType;
    int rxMgmtBufNum;
    int cacheTxBufNum;
    int csiEnable;
    int ampduRxEnable;
    int ampduTxEnable;
    int amsduTxEnable;
    int nvsEnable;
    int nanoEnable;
    int rxBaWin;
    int wifiTaskCoreId;
    int beaconMaxLen;
    int mgmtSbufNum;
    std::uint64_t featureCaps;
    bool staDisconnectedPm;
    int espnowMaxEncryptNum;
    int txHetbQueueNum;
    bool dumpHesigbEnable;
    bool privacyEnhancements;
    std::uint8_t rmacAutoResetInt;
    int wifiTaskStackSize;
    int magic;
};

#if defined(__XTENSA__)
static_assert(sizeof(EspWpaCryptoFuncs) == 52U, "wpa_crypto_funcs_t must be 52 bytes on ILP32");
static_assert(sizeof(EspWifiInitConfig) == 160U, "wifi_init_config_t must be 160 bytes on ILP32");
static_assert(offsetof(EspWifiInitConfig, featureCaps) == 128U);
static_assert(offsetof(EspWifiInitConfig, magic) == 156U);
#endif

} // namespace gbx::hardware::realizations
