/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: World1Entry
 * File:   GbxWorld1Entry.cpp
 *
 * Standalone World1 .gbx entrypoint invoking frozen V1 syscall ABI without Kernel includes.
 */
#include <cstddef>
#include <cstdint>

// Standalone World1 .gbx application entrypoint ABI (strictly decoupled from Kernel/ headers
// to honor the Layer 4 boundary). Layout matches frozen Kernel/Abi/Core/SystemCallGate.h V1.
namespace
{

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

constexpr std::uint32_t kSyscallClockRead = 0x0004U;
constexpr std::uint32_t kSyscallSystemInfo = 0x0008U;
constexpr std::uint32_t kSyscallProcessExit = 0x0304U;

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

extern "C" std::int32_t gbx_world1_entry(const World1SyscallTableV1* syscallTable,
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
