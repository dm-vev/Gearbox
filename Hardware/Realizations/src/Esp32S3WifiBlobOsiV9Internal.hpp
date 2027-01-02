/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3WifiBlobOsiV9Internal.hpp
 *
 * Private callback declarations shared between `Esp32S3WifiBlobOsiV9.cpp`
 * and `Esp32S3WifiBlobOsiV9Table.cpp`.
 */

#pragma once

#include <cstdarg>
#include <cstddef>
#include <cstdint>

namespace gbx::hardware::realizations::blob_osi_detail
{

inline void* EncodeHandle(std::uint32_t handle) noexcept
{
    return (handle == 0xFFFFFFFFU)
               ? nullptr
               : reinterpret_cast<void*>(static_cast<std::uintptr_t>(handle) + 1U);
}

inline std::uint32_t DecodeHandle(const void* ptr) noexcept
{
    return (ptr == nullptr)
               ? 0xFFFFFFFFU
               : static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(ptr) - 1U);
}

bool BlobEnvIsChip();
void BlobSetIntr(std::int32_t cpuNo, std::uint32_t src, std::uint32_t num, std::int32_t prio);
void BlobClearIntr(std::uint32_t src, std::uint32_t num);
void BlobSetIsr(std::int32_t n, void* f, void* arg);
void BlobIntsOn(std::uint32_t mask);
void BlobIntsOff(std::uint32_t mask);
bool BlobIsFromIsr();
void* BlobSpinLockCreate();
void BlobSpinLockDelete(void* lock);
std::uint32_t BlobWifiIntDisable(void* mux);
void BlobWifiIntRestore(void* mux, std::uint32_t tmp);
void BlobTaskYieldFromIsr();
void* BlobSemphrCreate(std::uint32_t maxCount, std::uint32_t initCount);
void BlobSemphrDelete(void* semphr);
std::int32_t BlobSemphrTake(void* semphr, std::uint32_t ticks);
std::int32_t BlobSemphrGive(void* semphr);
void* BlobWifiThreadSemphrGet();
void* BlobMutexCreate();
void BlobMutexDelete(void* mutex);
std::int32_t BlobMutexLock(void* mutex);
std::int32_t BlobMutexUnlock(void* mutex);
void* BlobQueueCreate(std::uint32_t len, std::uint32_t itemSize);
void BlobQueueDelete(void* queue);
std::int32_t BlobQueueSend(void* queue, void* item, std::uint32_t ticks);
std::int32_t BlobQueueSendFromIsr(void* queue, void* item, void* hptw);
std::int32_t BlobQueueRecv(void* queue, void* item, std::uint32_t ticks);
std::uint32_t BlobQueueMsgWaiting(void* queue);
void* BlobEventGroupCreate();
void BlobEventGroupDelete(void* eg);
std::uint32_t BlobEventGroupSetBits(void* eg, std::uint32_t bits);
std::uint32_t BlobEventGroupClearBits(void* eg, std::uint32_t bits);
std::uint32_t BlobEventGroupWaitBits(void* eg, std::uint32_t bits, int clearOnExit, int waitAll,
                                     std::uint32_t ticks);
std::int32_t BlobTaskCreatePinned(void* fn, const char* name, std::uint32_t stack, void* param,
                                  std::uint32_t prio, void* handle, std::uint32_t coreId);
std::int32_t BlobTaskCreate(void* fn, const char* name, std::uint32_t stack, void* param,
                            std::uint32_t prio, void* handle);
void BlobTaskDelete(void* handle);
void BlobTaskDelay(std::uint32_t tick);
std::int32_t BlobTaskMsToTick(std::uint32_t ms);
void* BlobTaskGetCurrent();
std::int32_t BlobTaskGetMaxPriority();
void* BlobMallocDma(std::size_t size);
void* BlobMallocCtrl(std::size_t size);
void* BlobZallocDma(std::size_t size);
void* BlobZallocCtrl(std::size_t size);
void* BlobCallocDma(std::size_t n, std::size_t size);
void* BlobCallocCtrl(std::size_t n, std::size_t size);
void* BlobReallocTiered(void* ptr, std::size_t size);
void BlobFree(void* ptr);
std::uint32_t BlobRand();
void BlobNoop();
void ReleaseThreadSemaphore(std::uint32_t task);
std::size_t QueueItemSize(std::uint32_t handle);
std::int32_t BlobQueueFront(void* queue, void* item, std::uint32_t ticks);
bool SleepLocked();
int BlobReturnZeroInt();
void BlobResetThreadSemHandle() noexcept;
std::int32_t BlobEventPost(const char*, std::int32_t, void*, std::size_t, std::uint32_t);
std::uint32_t BlobGetFreeHeapSize();
void BlobSleepLockAcquire();
void BlobSleepLockRelease();
void BlobPhyDisable();
void BlobPhyEnable();
int BlobUpdateCountry(const char*);
int BlobReadMac(std::uint8_t* mac, unsigned int type);
void BlobTimerArm(void* timer, std::uint32_t tmoutMs, bool repeat);
void BlobTimerArmUs(void* timer, std::uint32_t us, bool repeat);
void BlobTimerDisarm(void* timer);
void BlobTimerDone(void* timer);
void BlobTimerSetfn(void* timer, void* pfunction, void* parg);
void BlobWifiResetMac();
void BlobWifiClockEnable();
void BlobWifiClockDisable();
void BlobWifiPowerDomainOn();
void BlobWifiRtcEnableIso();
void BlobWifiRtcDisableIso();
bool IsRadioPhyCalibrated() noexcept;
void SetRadioPhyCalibrated(bool calibrated) noexcept;
bool IsRadioPhyEnabled() noexcept;
void SetRadioPhyEnabled(bool enabled) noexcept;
std::int64_t BlobEspTimerGetTime();
int BlobNvsSetI8(std::uint32_t, const char*, std::int8_t);
int BlobNvsGetI8(std::uint32_t, const char*, std::int8_t*);
int BlobNvsSetU8(std::uint32_t, const char*, std::uint8_t);
int BlobNvsGetU8(std::uint32_t, const char*, std::uint8_t*);
int BlobNvsSetU16(std::uint32_t, const char*, std::uint16_t);
int BlobNvsGetU16(std::uint32_t, const char*, std::uint16_t*);
int BlobNvsOpen(const char*, unsigned int, std::uint32_t* h);
void BlobNvsClose(std::uint32_t);
int BlobNvsCommit(std::uint32_t);
int BlobNvsSetBlob(std::uint32_t, const char*, const void*, std::size_t);
int BlobNvsGetBlob(std::uint32_t, const char*, void*, std::size_t*);
int BlobNvsEraseKey(std::uint32_t, const char*);
int BlobGetRandom(std::uint8_t* buf, std::size_t len);
int BlobGetTime(void* t);
unsigned long BlobRandomUlong();
std::uint32_t BlobSlowclkCalGet();
void BlobLogWrite(unsigned int, const char*, const char*, ...);
void BlobLogWritev(unsigned int, const char*, const char*, va_list);
std::uint32_t BlobLogTimestamp();
void* BlobWifiCreateQueue(int len, int size);
void BlobWifiDeleteQueue(void* queue);
void BlobCoexConditionSet(std::uint32_t, bool);
int BlobCoexWifiRequest(std::uint32_t, std::uint32_t, std::uint32_t);
int BlobCoexWifiRelease(std::uint32_t);
int BlobCoexWifiChannelSet(std::uint8_t, std::uint8_t);
int BlobCoexEventDurationGet(std::uint32_t, std::uint32_t* d);
int BlobCoexPtiGet(std::uint32_t, std::uint8_t* p);
void BlobCoexSchmStatusBitOp(std::uint32_t, std::uint32_t);
int BlobCoexSchmIntervalSet(std::uint32_t);
std::uint32_t BlobCoexSchmIntervalGet();
std::uint8_t BlobCoexSchmCurrPeriodGet();
void* BlobCoexSchmCurrPhaseGet();
int BlobCoexSchmRegisterCb(int, int (*)(int));
int BlobCoexRegisterStartCb(int (*)());
int BlobCoexSchmFlexSet(std::uint8_t);
std::uint8_t BlobCoexSchmFlexGet();
void* BlobCoexSchmGetPhaseByIdx(int);

} // namespace gbx::hardware::realizations::blob_osi_detail
