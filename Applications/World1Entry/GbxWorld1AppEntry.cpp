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
 * `gbx_app_main`, `gbx_world1_entry`, weak `gbx_app_run`, and real V1
 * syscall-table bindings via `api::system::SystemRuntimeHooks`.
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
#include "gbx/Api/System/SystemRuntimeHooks.hpp"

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

using gbx::api::system::SystemCallFrame;
static_assert(sizeof(SystemCallFrame) == sizeof(World1SyscallFrame),
              "SystemCallFrame size must match World1SyscallFrame");
static_assert(offsetof(SystemCallFrame, arg0) == offsetof(World1SyscallFrame, arg0),
              "SystemCallFrame arg0 offset mismatch");
static_assert(offsetof(SystemCallFrame, arg5) == offsetof(World1SyscallFrame, arg5),
              "SystemCallFrame arg5 offset mismatch");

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

std::int32_t ForwardToWorld1Gate(void* /*context*/, const SystemCallFrame* frame,
                                 std::uintptr_t* outValue0, std::uintptr_t* outValue1)
{
    if (frame == nullptr || g_activeSyscallTable == nullptr ||
        g_activeSyscallTable->invoke == nullptr ||
        g_activeSyscallTable->structSize < sizeof(World1SyscallTableV1))
    {
        return static_cast<std::int32_t>(gbx::foundation::StatusCode::NotSupported);
    }
    const World1SyscallFrame abiFrame{frame->syscallNumber, frame->flags, frame->arg0, frame->arg1,
                                      frame->arg2,          frame->arg3,  frame->arg4, frame->arg5};
    return g_activeSyscallTable->invoke(g_activeSyscallTable->gateContext, &abiFrame, outValue0,
                                        outValue1);
}

constexpr gbx::api::system::SystemRuntimeHooks kWorld1SyscallHooks{nullptr, &ForwardToWorld1Gate};

} // namespace

extern "C"
{

    struct GbxWorld1AppContext
    {
        const World1SyscallTableV1* syscallTable;
        std::uint32_t processId;
        std::uint32_t bootstrapChannel;
        const World1AppDescriptor* descriptor;
    };

    // Optional per-app entrypoint hook; apps override to execute real World1 logic.
    GBX_WORLD1_EXPORT std::int32_t gbx_app_run(const GbxWorld1AppContext* context) noexcept
        __attribute__((weak));
    GBX_WORLD1_EXPORT std::int32_t gbx_app_run(const GbxWorld1AppContext* /*context*/) noexcept
    {
        return static_cast<std::int32_t>(gbx::foundation::StatusCode::NotSupported);
    }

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
                                                    std::uint32_t bootstrapChannel) noexcept
    {
        if (!syscallTable || syscallTable->structSize != sizeof(World1SyscallTableV1) ||
            !syscallTable->invoke || !processId)
        {
            return -1;
        }
        if (syscallTable->abiVersion.major != 1U || syscallTable->abiVersion.minor != 0U)
        {
            return -2;
        }
        const auto* previous = g_activeSyscallTable;
        g_activeSyscallTable = syscallTable;
        gbx::api::system::ScopedSystemRuntimeHooks hooks{&kWorld1SyscallHooks};
        std::uintptr_t lo{}, hi{};
        namespace op = gbx::api::system::syscall_op;
        auto result = InvokeSyscall(syscallTable, op::kClockRead, 0, &lo, &hi);
        if (!result)
            result = InvokeSyscall(syscallTable, op::kSystemInfo, 0, &lo, &hi);
        if (!result)
        {
            const GbxWorld1AppContext appContext{syscallTable, processId, bootstrapChannel,
                                                 &gbx_world1_app_descriptor};
            result = gbx_app_run(&appContext);
        }
        const auto exitStatus = InvokeSyscall(
            syscallTable, op::kProcessExit, static_cast<std::uintptr_t>(result), nullptr, nullptr);
        g_activeSyscallTable = previous;
        return exitStatus ? exitStatus : result;
    }

} // extern "C"

namespace gbx::api::system
{

foundation::MonotonicTime SystemClock::now_monotonic() noexcept
{
    std::uintptr_t lo = 0U;
    std::uintptr_t hi = 0U;
    if (InvokeSyscall(g_activeSyscallTable, syscall_op::kClockRead, 0U, &lo, &hi) != 0)
    {
        return foundation::MonotonicTime{0ULL};
    }
    return foundation::MonotonicTime{JoinU64(lo, hi)};
}

foundation::Expected<UtcTimestamp> SystemClock::now_utc() noexcept
{
    if (g_activeSyscallTable == nullptr)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
    }
    std::uintptr_t lo = 0U;
    std::uintptr_t hi = 0U;
    const auto rc = InvokeSyscall(g_activeSyscallTable, syscall_op::kClockRead,
                                  static_cast<std::uintptr_t>(ClockKind::WallUtc), &lo, &hi);
    if (rc)
        return foundation::unexpected(foundation::Status{rc});
    return UtcTimestamp::from_unix_seconds(static_cast<std::int64_t>(JoinU64(lo, hi)));
}

foundation::Status DescriptorHandle::close_raw_handle(RawHandleValue raw) noexcept
{
    if (g_activeSyscallTable == nullptr)
    {
        return foundation::Status{foundation::StatusCode::NotSupported};
    }
    const std::int32_t rc =
        InvokeSyscall(g_activeSyscallTable, syscall_op::kHandleClose, raw, nullptr, nullptr);
    return foundation::Status{rc};
}

} // namespace gbx::api::system
