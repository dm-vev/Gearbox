/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   GbxWorld1AppEntry.cpp
 *
 * Parameterized standalone World1 `.gbx` ELF32 entrypoint exporting the
 * manifest-derived application descriptor (`gbx_world1_app_descriptor`),
 * `gbx_app_main`, `gbx_world1_entry`, and V1 syscall-table bindings for
 * `api::system::SystemClock::now_utc` and `DescriptorHandle::close_raw_handle`.
 *
 * Invariants:
 *   - Strictly decoupled from Kernel/, Hardware/, Devices/, and Bootloader/.
 *   - Zero dynamic allocation; descriptor resides in read-only DROM (`.rodata`).
 *   - Compiled solely into standalone `.gbx` binaries (0 B impact on kernel).
 */

#include <cstddef>
#include <cstdint>

#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"

#ifndef GBX_WORLD1_APP_ID
#define GBX_WORLD1_APP_ID "gbx.sample"
#endif

#ifndef GBX_WORLD1_APP_VERSION
#define GBX_WORLD1_APP_VERSION "1.0.0"
#endif

#ifndef GBX_WORLD1_PSRAM_QUOTA
#define GBX_WORLD1_PSRAM_QUOTA 262144U
#endif

#ifndef GBX_WORLD1_STACK_BYTES
#define GBX_WORLD1_STACK_BYTES 16384U
#endif

#ifndef GBX_WORLD1_CHECKPOINT_MAGIC
#define GBX_WORLD1_CHECKPOINT_MAGIC 0x47425841U
#endif

#define GBX_WORLD1_EXPORT __attribute__((visibility("default")))

namespace
{

constexpr std::uint32_t kDescriptorMagic = 0x47425841U;
constexpr std::uint32_t kSyscallClockRead = 0x0004U;
constexpr std::uint32_t kSyscallSystemInfo = 0x0008U;
constexpr std::uint32_t kSyscallHandleClose = 0x0101U;
constexpr std::uint32_t kSyscallProcessExit = 0x0304U;

struct World1AbiVersion
{
    std::uint16_t major;
    std::uint16_t minor;
    std::uint16_t patch;
    std::uint16_t reserved;
};

struct World1SyscallFrame
{
    std::uint32_t syscallNumber;
    std::uint32_t flags;
    std::uintptr_t arg0;
    std::uintptr_t arg1;
    std::uintptr_t arg2;
    std::uintptr_t arg3;
    std::uintptr_t arg4;
    std::uintptr_t arg5;
};

using World1InvokeFn = std::int32_t (*)(void* gateContext, const World1SyscallFrame* frame,
                                        std::uintptr_t* outValue0, std::uintptr_t* outValue1);

struct World1SyscallTableV1
{
    std::uint32_t structSize;
    World1AbiVersion abiVersion;
    void* gateContext;
    World1InvokeFn invoke;
};

struct World1AppDescriptor
{
    std::uint32_t magic;
    std::uint32_t structSize;
    std::uint32_t psramQuotaBytes;
    std::uint32_t mainThreadStackBytes;
    std::uint32_t checkpointMagic;
    char appId[48];
    char version[16];
};

static_assert(sizeof(GBX_WORLD1_APP_ID) <= sizeof(World1AppDescriptor::appId),
              "GBX_WORLD1_APP_ID exceeds descriptor capacity");
static_assert(sizeof(GBX_WORLD1_APP_VERSION) <= sizeof(World1AppDescriptor::version),
              "GBX_WORLD1_APP_VERSION exceeds descriptor capacity");

const World1SyscallTableV1* g_activeSyscallTable = nullptr;

[[nodiscard]] std::int32_t InvokeSyscall(const World1SyscallTableV1* table, std::uint32_t number,
                                         std::uintptr_t arg0, std::uintptr_t* out0,
                                         std::uintptr_t* out1) noexcept
{
    if (table == nullptr || table->invoke == nullptr ||
        table->structSize < sizeof(World1SyscallTableV1))
    {
        return -1;
    }
    World1SyscallFrame frame{};
    frame.syscallNumber = number;
    frame.arg0 = arg0;
    return table->invoke(table->gateContext, &frame, out0, out1);
}

} // namespace

extern "C"
{

    extern const World1AppDescriptor gbx_world1_app_descriptor GBX_WORLD1_EXPORT;
    const World1AppDescriptor gbx_world1_app_descriptor{
        kDescriptorMagic,
        static_cast<std::uint32_t>(sizeof(World1AppDescriptor)),
        static_cast<std::uint32_t>(GBX_WORLD1_PSRAM_QUOTA),
        static_cast<std::uint32_t>(GBX_WORLD1_STACK_BYTES),
        static_cast<std::uint32_t>(GBX_WORLD1_CHECKPOINT_MAGIC),
        GBX_WORLD1_APP_ID,
        GBX_WORLD1_APP_VERSION,
    };

    GBX_WORLD1_EXPORT std::int32_t gbx_app_main(std::uint32_t abiVersion) noexcept
    {
        if (abiVersion < 1U || gbx_world1_app_descriptor.magic != kDescriptorMagic ||
            gbx_world1_app_descriptor.psramQuotaBytes == 0U ||
            gbx_world1_app_descriptor.appId[0] == '\0')
        {
            return -1;
        }
        return 0;
    }

    GBX_WORLD1_EXPORT std::int32_t gbx_world1_entry(const World1SyscallTableV1* syscallTable,
                                                    std::uint32_t processId,
                                                    std::uint32_t /*bootstrapChannel*/) noexcept
    {
        if (syscallTable == nullptr || syscallTable->invoke == nullptr || processId == 0U)
        {
            return -1;
        }
        if (syscallTable->abiVersion.major != 1U)
        {
            return -2;
        }
        g_activeSyscallTable = syscallTable;
        std::uintptr_t nowLo = 0U;
        std::uintptr_t nowHi = 0U;
        if (InvokeSyscall(syscallTable, kSyscallClockRead, 0U, &nowLo, &nowHi) != 0)
        {
            return -3;
        }
        std::uintptr_t info0 = 0U;
        std::uintptr_t info1 = 0U;
        (void)InvokeSyscall(syscallTable, kSyscallSystemInfo, 0U, &info0, &info1);
        (void)InvokeSyscall(syscallTable, kSyscallProcessExit, 0U, nullptr, nullptr);
        return 0;
    }

} // extern "C"

namespace gbx::api::system
{

foundation::Expected<UtcTimestamp> SystemClock::now_utc() noexcept
{
    if (g_activeSyscallTable == nullptr)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
    }
    std::uintptr_t lo = 0U;
    std::uintptr_t hi = 0U;
    if (InvokeSyscall(g_activeSyscallTable, kSyscallClockRead, 1U, &lo, &hi) != 0)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
    }
    const std::uint64_t ticks =
        (static_cast<std::uint64_t>(hi) << 32U) | static_cast<std::uint64_t>(lo);
    return UtcTimestamp::from_unix_seconds(static_cast<std::int64_t>(ticks));
}

foundation::Status DescriptorHandle::close_raw_handle(RawHandleValue raw) noexcept
{
    if (g_activeSyscallTable == nullptr)
    {
        return foundation::Status{foundation::StatusCode::NotSupported};
    }
    const std::int32_t rc =
        InvokeSyscall(g_activeSyscallTable, kSyscallHandleClose, raw, nullptr, nullptr);
    return (rc == 0) ? foundation::Status::ok()
                     : foundation::Status{foundation::StatusCode::InvalidHandle};
}

} // namespace gbx::api::system
