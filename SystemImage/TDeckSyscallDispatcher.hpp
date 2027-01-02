/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckSyscallDispatcher.hpp
 *
 * Real World1 syscall backend wired into `TDeckDaemonExecutor` through
 * `WorldCallGate::DispatchCall`, serving clock, system info, memory stats,
 * TRNG entropy, VFS file operations, RPC lookup/call, and heartbeat syscalls.
 */

#pragma once

#include <cstdint>

#include "TDeckDaemonExecutor.hpp"
#include "TDeckKernelIpcBridge.hpp"
#include "TDeckKernelRuntime.hpp"
#include "TDeckStorageClock.hpp"
#include "gbx/Kernel/Abi/Core/SystemCallGate.h"

namespace gbx::system_image
{

/// @brief Concrete World0 syscall handler invoked strictly after `WorldCallGate` authorization.
class TDeckSyscallDispatcher
{
public:
    TDeckSyscallDispatcher(TDeckKernelRuntime& kernel, TDeckStorageClock& storageClock,
                           TDeckKernelIpcBridge& ipcBridge,
                           TDeckDaemonExecutor& daemonExec) noexcept;

    [[nodiscard]] World1SyscallBackend MakeBackend() noexcept;
    [[nodiscard]] static kernel::loader::AppLaunchFn MakeAppTrampoline() noexcept;

    [[nodiscard]] std::uint32_t SyscallsHandled() const noexcept { return m_syscallsHandled; }
    [[nodiscard]] std::int32_t LastAppExitCode() const noexcept { return m_lastExitCode; }

private:
    static GbxStatus HookInvoke(void* ctx, const GbxSystemCallFrame* frame,
                                std::uintptr_t* outValue0, std::uintptr_t* outValue1) noexcept;
    static std::int32_t HostOrXtensaTrampoline(std::uintptr_t entryAddr,
                                               const GbxSystemCallTableV1* table, GbxProcessId pid,
                                               GbxHandle bootstrapChannel) noexcept;

    [[nodiscard]] GbxStatus HandleCall(const GbxSystemCallFrame& frame, std::uintptr_t* outValue0,
                                       std::uintptr_t* outValue1) noexcept;
    [[nodiscard]] GbxStatus HandleVfsCall(const GbxSystemCallFrame& frame,
                                          std::uintptr_t* outValue0,
                                          std::uintptr_t* outValue1) noexcept;
    [[nodiscard]] GbxStatus HandleIpcCall(const GbxSystemCallFrame& frame,
                                          std::uintptr_t* outValue0,
                                          std::uintptr_t* outValue1) noexcept;

    TDeckKernelRuntime& m_kernel;
    TDeckStorageClock& m_storageClock;
    TDeckKernelIpcBridge& m_ipcBridge;
    TDeckDaemonExecutor& m_daemonExec;
    std::uint32_t m_syscallsHandled{0U};
    std::int32_t m_lastExitCode{0};
};

} // namespace gbx::system_image
