#pragma once

#include <cstdint>

#include "gbx/Bootloader/BootTypes.hpp"

extern "C"
{
    extern gbx::bootloader::u32 _bss_start;
    extern gbx::bootloader::u32 _bss_end;
    extern void (*_init_array_start[])();
    extern void (*_init_array_end[])();
}

namespace gbx::bootloader::esp32s3::startup
{

// Shared UB-free bare-metal startup helpers for ESP32-S3 entrypoints.
// Linker symbols are converted to uintptr_t before range comparison to avoid
// undefined pointer relational comparisons across distinct extern objects.
// ZeroBss() disables loop-to-memset distribution so GCC never emits a library
// call before the runtime environment is ready.
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((noinline, optimize("no-tree-loop-distribute-patterns")))
#endif
inline void
ZeroBss() noexcept
{
    const uintptr_t startAddr = reinterpret_cast<uintptr_t>(&_bss_start);
    const uintptr_t endAddr = reinterpret_cast<uintptr_t>(&_bss_end);
    for (uintptr_t addr = startAddr; addr < endAddr; addr += sizeof(u32))
    {
        *reinterpret_cast<volatile u32*>(addr) = 0;
    }
}

inline void RunConstructors() noexcept
{
    const uintptr_t startAddr = reinterpret_cast<uintptr_t>(&_init_array_start);
    const uintptr_t endAddr = reinterpret_cast<uintptr_t>(&_init_array_end);
    using InitFn = void (*)();
    for (uintptr_t addr = startAddr; addr < endAddr; addr += sizeof(InitFn))
    {
        const auto fn = *reinterpret_cast<const InitFn*>(addr);
        if (fn != nullptr)
        {
            fn();
        }
    }
}

} // namespace gbx::bootloader::esp32s3::startup
