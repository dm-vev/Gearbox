/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3WifiBlobOsiV9Mem.cpp
 *
 * Tiered DRAM-DMA / PSRAM-control allocators and task/RNG trampolines for
 * Espressif's ESP32-S3 `wifi_osi_funcs_t` v9 shim (zero FreeRTOS, zero heap).
 */

#include <cstring>

#include "Esp32S3WifiBlobOsiV9Internal.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9.hpp"

namespace gbx::hardware::realizations::blob_osi_detail
{

std::int32_t BlobTaskCreatePinned(void* fn, const char*, std::uint32_t stack, void* param,
                                  std::uint32_t priority, void* handle, std::uint32_t coreId)
{
    auto* osi = GetBoundWifiBlobOsi();
    if (osi == nullptr || fn == nullptr)
    {
        return 0;
    }
    const auto res = osi->CreateCore0Task(reinterpret_cast<WifiOsiTaskEntry>(fn), param, coreId,
                                          stack, priority);
    if (!res.has_value())
    {
        return 0;
    }
    if (handle != nullptr)
    {
        *static_cast<void**>(handle) = EncodeHandle(*res);
    }
    return 1;
}

std::int32_t BlobTaskCreate(void* fn, const char* name, std::uint32_t stack, void* param,
                            std::uint32_t prio, void* handle)
{
    return BlobTaskCreatePinned(fn, name, stack, param, prio, handle, 0U);
}

void BlobTaskDelete(void* handle)
{
    if (auto* osi = GetBoundWifiBlobOsi(); osi != nullptr)
    {
        const auto id = handle ? DecodeHandle(handle) : osi->ActiveTaskId();
        ReleaseThreadSemaphore(id);
        static_cast<void>(osi->DeleteCore0Task(id));
    }
}

void BlobTaskDelay(std::uint32_t tick)
{
    if (auto* osi = GetBoundWifiBlobOsi(); osi != nullptr)
    {
        if (osi->Hooks().delay)
            osi->Hooks().delay(osi->Hooks().context, tick);
    }
}

std::int32_t BlobTaskMsToTick(std::uint32_t ms)
{
    return static_cast<std::int32_t>(ms);
}

void* BlobTaskGetCurrent()
{
    auto* osi = GetBoundWifiBlobOsi();
    return (osi != nullptr) ? EncodeHandle(osi->ActiveTaskId()) : nullptr;
}

std::int32_t BlobTaskGetMaxPriority()
{
    return 24;
}

void* BlobMallocDma(std::size_t size)
{
    auto* osi = GetBoundWifiBlobOsi();
    if (osi == nullptr)
    {
        return nullptr;
    }
    const auto res = osi->AllocateTiered(size, true);
    return res.has_value() ? *res : nullptr;
}

void* BlobMallocCtrl(std::size_t size)
{
    auto* osi = GetBoundWifiBlobOsi();
    if (osi == nullptr)
    {
        return nullptr;
    }
    const auto res = osi->AllocateTiered(size, false);
    return res.has_value() ? *res : nullptr;
}

void* BlobZallocDma(std::size_t size)
{
    void* p = BlobMallocDma(size);
    if (p != nullptr && size > 0U)
    {
        std::memset(p, 0, size);
    }
    return p;
}

void* BlobZallocCtrl(std::size_t size)
{
    void* p = BlobMallocCtrl(size);
    if (p != nullptr && size > 0U)
    {
        std::memset(p, 0, size);
    }
    return p;
}

void* BlobCallocDma(std::size_t n, std::size_t size)
{
    return (size != 0U && n > (static_cast<std::size_t>(-1) / size)) ? nullptr
                                                                     : BlobZallocDma(n * size);
}

void* BlobCallocCtrl(std::size_t n, std::size_t size)
{
    return (size != 0U && n > (static_cast<std::size_t>(-1) / size)) ? nullptr
                                                                     : BlobZallocCtrl(n * size);
}

void* BlobReallocTiered(void* ptr, std::size_t size)
{
    auto* osi = GetBoundWifiBlobOsi();
    if (osi == nullptr)
    {
        return nullptr;
    }
    const auto res = osi->ReallocateTiered(ptr, size);
    return res.has_value() ? *res : nullptr;
}

void BlobFree(void* ptr)
{
    if (auto* osi = GetBoundWifiBlobOsi(); osi != nullptr && ptr != nullptr)
    {
        static_cast<void>(osi->FreeTiered(ptr));
    }
}

std::uint32_t BlobRand()
{
    auto* osi = GetBoundWifiBlobOsi();
    return (osi != nullptr) ? osi->NextRandomU32() : 0x5A5AA5A5U;
}

} // namespace gbx::hardware::realizations::blob_osi_detail
