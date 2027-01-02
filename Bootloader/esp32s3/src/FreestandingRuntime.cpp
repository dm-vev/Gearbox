/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   FreestandingRuntime.cpp
 *
 * Minimal IRAM-resident freestanding C runtime primitives (memcpy, memmove,
 * memset, memcmp, strlen) so flash-cache-suspended routines never call into
 * XIP flash or libstdc++. Uses 32-bit word-aligned volatile loops for APB/MMIO
 * safety (e.g., ESP32-S3 Wi-Fi hardware crypto key RAM) and to prevent
 * recursive libcalls.
 */

#include <cstddef>
#include <cstdint>

#if defined(__XTENSA__)
#define GBX_IRAM_RT __attribute__((section(".iram1")))
#else
#define GBX_IRAM_RT
#endif

extern "C"
{

    GBX_IRAM_RT void* memcpy(void* dst, const void* src, std::size_t count)
    {
        std::size_t i = 0U;
        if (((reinterpret_cast<std::uintptr_t>(dst) | reinterpret_cast<std::uintptr_t>(src)) &
             3U) == 0U)
        {
            auto* out32 = static_cast<volatile std::uint32_t*>(dst);
            const auto* in32 = static_cast<const volatile std::uint32_t*>(src);
            const std::size_t words = count >> 2U;
            for (std::size_t w = 0U; w < words; ++w)
            {
                out32[w] = in32[w];
            }
            i = words << 2U;
        }
        auto* out = static_cast<volatile std::uint8_t*>(dst);
        const auto* in = static_cast<const volatile std::uint8_t*>(src);
        for (; i < count; ++i)
        {
            out[i] = in[i];
        }

        return dst;
    }

    GBX_IRAM_RT void* memmove(void* dst, const void* src, std::size_t count)
    {
        auto* out = static_cast<volatile std::uint8_t*>(dst);
        const auto* in = static_cast<const volatile std::uint8_t*>(src);

        if (out < in || out >= in + count)
        {
            for (std::size_t i = 0; i < count; ++i)
            {
                out[i] = in[i];
            }
        }
        else
        {
            for (std::size_t i = count; i > 0; --i)
            {
                out[i - 1] = in[i - 1];
            }
        }

        return dst;
    }

    GBX_IRAM_RT void* memset(void* dst, int value, std::size_t count)
    {
        const auto byte = static_cast<std::uint8_t>(value);
        std::size_t i = 0U;
        if ((reinterpret_cast<std::uintptr_t>(dst) & 3U) == 0U)
        {
            auto* out32 = static_cast<volatile std::uint32_t*>(dst);
            const std::uint32_t word = static_cast<std::uint32_t>(byte) * 0x01010101U;
            const std::size_t words = count >> 2U;
            for (std::size_t w = 0U; w < words; ++w)
            {
                out32[w] = word;
            }
            i = words << 2U;
        }
        auto* out = static_cast<volatile std::uint8_t*>(dst);
        for (; i < count; ++i)
        {
            out[i] = byte;
        }

        return dst;
    }

    GBX_IRAM_RT int memcmp(const void* lhs, const void* rhs, std::size_t count)
    {
        const auto* a = static_cast<const volatile std::uint8_t*>(lhs);
        const auto* b = static_cast<const volatile std::uint8_t*>(rhs);

        for (std::size_t i = 0; i < count; ++i)
        {
            const std::uint8_t va = a[i];
            const std::uint8_t vb = b[i];
            if (va != vb)
            {
                return static_cast<int>(va) - static_cast<int>(vb);
            }
        }

        return 0;
    }

    std::size_t strlen(const char* text)
    {
        std::size_t len = 0;
        while (text[len] != '\0')
        {
            ++len;
        }

        return len;
    }

    int strcmp(const char* lhs, const char* rhs)
    {
        while (*lhs != '\0' && *lhs == *rhs)
        {
            ++lhs;
            ++rhs;
        }

        return static_cast<int>(static_cast<unsigned char>(*lhs)) -
               static_cast<int>(static_cast<unsigned char>(*rhs));
    }

    GBX_IRAM_RT void* memchr(const void* src, int value, std::size_t count)
    {
        const auto* in = static_cast<const volatile std::uint8_t*>(src);
        const auto target = static_cast<std::uint8_t>(value);

        for (std::size_t i = 0; i < count; ++i)
        {
            if (in[i] == target)
            {
                return const_cast<std::uint8_t*>(in + i);
            }
        }

        return nullptr;
    }

    void __cxa_pure_virtual()
    {
        for (;;)
        {
        }
    }

} // extern "C"

namespace std
{
[[noreturn]] void __throw_out_of_range_fmt(const char* /*fmt*/, ...)
{
    for (;;)
    {
    }
}
} // namespace std

void operator delete(void*, std::size_t) noexcept {}

void operator delete(void*) noexcept {}
