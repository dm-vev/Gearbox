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

#include <array>
#include <cstring>

#include "Esp32S3WifiBlobOsiV9Internal.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9.hpp"

namespace gbx::hardware::realizations::blob_osi_detail
{
namespace
{

struct WifiStaticQueueSlot
{
    void* handle{nullptr};
    void* storage{nullptr};
};

std::array<WifiStaticQueueSlot, Esp32S3WifiOsiAdapter::kMaxQueues> g_wifiStaticQueues{};

#if defined(GEARBOX_TARGET_ESP32S3)
char* g_strtokCursor = nullptr;

int HexNibble(char ch) noexcept
{
    if (ch >= '0' && ch <= '9')
    {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f')
    {
        return (ch - 'a') + 10;
    }
    if (ch >= 'A' && ch <= 'F')
    {
        return (ch - 'A') + 10;
    }
    return -1;
}

bool CharInSet(char ch, const char* set) noexcept
{
    for (const char* p = set; *p != '\0'; ++p)
    {
        if (*p == ch)
        {
            return true;
        }
    }
    return false;
}
#endif

} // namespace

void* BlobWifiCreateQueue(int len, int size)
{
    if (len <= 0 || size <= 0)
    {
        return nullptr;
    }
    if (auto* osi = GetBoundWifiBlobOsi(); osi && len == 200 && size == 8)
    {
        if (auto* queue = osi->PacketQueue().Create(len, size))
            return queue;
    }
    WifiStaticQueueSlot* freeSlot = nullptr;
    for (WifiStaticQueueSlot& slot : g_wifiStaticQueues)
    {
        if (slot.handle == nullptr)
        {
            freeSlot = &slot;
            break;
        }
    }
    if (freeSlot == nullptr)
    {
        return nullptr;
    }
    const auto cap = (static_cast<std::size_t>(len) > Esp32S3WifiOsiAdapter::kQueueMaxItems)
                         ? static_cast<std::uint32_t>(Esp32S3WifiOsiAdapter::kQueueMaxItems)
                         : static_cast<std::uint32_t>(len);
    void* qHandle = BlobQueueCreate(cap, static_cast<std::uint32_t>(size));
    if (qHandle == nullptr)
    {
        return nullptr;
    }
    freeSlot->handle = qHandle;
    freeSlot->storage = nullptr;
    return freeSlot;
}

void BlobWifiDeleteQueue(void* queue)
{
    if (queue == nullptr)
    {
        return;
    }
    for (WifiStaticQueueSlot& slot : g_wifiStaticQueues)
    {
        if (&slot == queue)
        {
            if (slot.handle != nullptr)
            {
                BlobQueueDelete(slot.handle);
            }
            slot = WifiStaticQueueSlot{};
            return;
        }
    }
    BlobQueueDelete(queue);
}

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

#if defined(GEARBOX_TARGET_ESP32S3)
extern "C"
{
    char* strtok(char* str, const char* delim)
    {
        using gbx::hardware::realizations::blob_osi_detail::CharInSet;
        using gbx::hardware::realizations::blob_osi_detail::g_strtokCursor;
        if (str != nullptr)
        {
            g_strtokCursor = str;
        }
        if (g_strtokCursor == nullptr || delim == nullptr)
        {
            return nullptr;
        }
        while (*g_strtokCursor != '\0' && CharInSet(*g_strtokCursor, delim))
        {
            ++g_strtokCursor;
        }
        if (*g_strtokCursor == '\0')
        {
            g_strtokCursor = nullptr;
            return nullptr;
        }
        char* start = g_strtokCursor;
        while (*g_strtokCursor != '\0' && !CharInSet(*g_strtokCursor, delim))
        {
            ++g_strtokCursor;
        }
        if (*g_strtokCursor != '\0')
        {
            *g_strtokCursor = '\0';
            ++g_strtokCursor;
        }
        else
        {
            g_strtokCursor = nullptr;
        }
        return start;
    }

    int hexstr2bin(const char* hex, std::uint8_t* buf, std::size_t len)
    {
        using gbx::hardware::realizations::blob_osi_detail::HexNibble;
        if (hex == nullptr || buf == nullptr)
        {
            return -1;
        }
        for (std::size_t i = 0U; i < len; ++i)
        {
            const int hi = HexNibble(hex[i * 2U]);
            const int lo = HexNibble(hex[(i * 2U) + 1U]);
            if (hi < 0 || lo < 0)
            {
                return -1;
            }
            buf[i] = static_cast<std::uint8_t>((hi << 4) | lo);
        }
        return 0;
    }
}
#endif
