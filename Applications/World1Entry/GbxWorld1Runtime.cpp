/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   GbxWorld1Runtime.cpp
 *
 * Freestanding C runtime primitives (memcpy, memmove, memset, memcmp, strlen,
 * strcmp, memchr) and minimal C++ ABI stubs for standalone World1 `.gbx` ELF32
 * binaries linked with `-nostdlib -nostartfiles`.
 *
 * Invariants:
 *   - Zero dynamic allocation and zero OS/Kernel/Bootloader dependencies.
 *   - Byte-wise volatile loops prevent compiler loop-distribution from
 *     generating recursive calls back into these primitives.
 *   - Compiled solely into standalone `.gbx` binaries (0 B impact on kernel).
 */

#include <cstddef>
#include <cstdint>

extern "C"
{

    void* memcpy(void* dst, const void* src, std::size_t count)
    {
        auto* out = static_cast<volatile std::uint8_t*>(dst);
        const auto* in = static_cast<const volatile std::uint8_t*>(src);

        for (std::size_t i = 0U; i < count; ++i)
        {
            out[i] = in[i];
        }

        return dst;
    }

    void* memmove(void* dst, const void* src, std::size_t count)
    {
        auto* out = static_cast<volatile std::uint8_t*>(dst);
        const auto* in = static_cast<const volatile std::uint8_t*>(src);

        if (out < in || out >= in + count)
        {
            for (std::size_t i = 0U; i < count; ++i)
            {
                out[i] = in[i];
            }
        }
        else
        {
            for (std::size_t i = count; i > 0U; --i)
            {
                out[i - 1U] = in[i - 1U];
            }
        }

        return dst;
    }

    void* memset(void* dst, int value, std::size_t count)
    {
        auto* out = static_cast<volatile std::uint8_t*>(dst);
        const auto byte = static_cast<std::uint8_t>(value);

        for (std::size_t i = 0U; i < count; ++i)
        {
            out[i] = byte;
        }

        return dst;
    }

    int memcmp(const void* lhs, const void* rhs, std::size_t count)
    {
        const auto* a = static_cast<const volatile std::uint8_t*>(lhs);
        const auto* b = static_cast<const volatile std::uint8_t*>(rhs);

        for (std::size_t i = 0U; i < count; ++i)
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
        std::size_t len = 0U;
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

    void* memchr(const void* src, int value, std::size_t count)
    {
        const auto* in = static_cast<const volatile std::uint8_t*>(src);
        const auto target = static_cast<std::uint8_t>(value);

        for (std::size_t i = 0U; i < count; ++i)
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

void operator delete(void* /*ptr*/, std::size_t /*size*/) noexcept {}

void operator delete(void* /*ptr*/) noexcept {}
