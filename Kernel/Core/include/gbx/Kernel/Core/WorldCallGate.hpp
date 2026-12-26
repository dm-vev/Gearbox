/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Core)
 * Module: GbxKernelCore
 * File:   WorldCallGate.hpp
 *
 * Declares WorldCallGate, enforcing World0/World1 privilege boundaries and
 * capability masks at the system-call gate, and containing World1 faults via
 * CRC-32 sealed minidumps and arena teardown. Zero heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Abi/Core/Capabilities.h"
#include "gbx/Kernel/Abi/Core/CrashReport.h"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/SystemCallGate.h"

namespace gbx::kernel::core
{

/// Execution privilege level of a system-call caller.
enum class ExecutionWorld : std::uint8_t
{
    kWorld0Kernel = 0, ///< Privileged kernel execution domain.
    kWorld1User = 1,   ///< Sandboxed user-space daemon/app domain.
};

/// Identity and capability credentials attached to a system-call invocation.
struct CallerContext
{
    GbxProcessId processId{0U};                        ///< Calling process identifier.
    GbxThreadId threadId{0U};                          ///< Calling thread identifier.
    ExecutionWorld world{ExecutionWorld::kWorld1User}; ///< Caller privilege domain.
    GbxCapabilityMask capabilities{GBX_CAP_NONE};      ///< Granted capability bitmask.
};

/// Fault telemetry captured when a World1 task traps or aborts.
struct FaultRecord
{
    GbxProcessId processId{0U};                    ///< Faulting process identifier.
    GbxThreadId threadId{0U};                      ///< Faulting thread identifier.
    GbxFaultReason reason{GBX_FAULT_UNKNOWN};      ///< Architecture-normalized fault cause.
    std::uint32_t coreId{0U};                      ///< CPU core index observing the fault.
    GbxMonotonicNanoseconds timestampNs{0ULL};     ///< Monotonic fault timestamp (ns).
    std::uint64_t instructionPointer{0ULL};        ///< PC/IP at the faulting instruction.
    std::uint64_t stackPointer{0ULL};              ///< SP at fault entry.
    std::uint64_t faultAddress{0ULL};              ///< Faulting virtual address if applicable.
    std::uint32_t architectureTag{0U};             ///< Architecture tag for archRegisters.
    std::span<const std::uint64_t> backtrace{};    ///< Unwound return addresses.
    std::span<const std::uint8_t> archRegisters{}; ///< Raw architecture register snapshot.
};

/// Cumulative authorization and fault-containment counters for WorldCallGate.
struct CallGateStats
{
    std::uint64_t dispatchedCalls{0ULL};               ///< Authorized calls returning OK.
    std::uint64_t deniedCalls{0ULL};                   ///< Calls rejected by policy or domain.
    std::uint32_t containedFaults{0U};                 ///< World1 faults contained without reboot.
    GbxProcessId lastFaultProcessId{0U};               ///< Most recent faulting process ID.
    GbxFaultReason lastFaultReason{GBX_FAULT_UNKNOWN}; ///< Most recent fault reason.
};

/// Callback invoked after minidump serialization to reclaim a faulting process's arena.
using ArenaTeardownCallback = foundation::FunctionView<void(GbxProcessId processId)>;

/// Enforces World0/World1 privilege boundaries and capability masks at the system-call
/// gate, and contains World1 faults via CRC-32 sealed minidump serialization plus
/// arena reclamation without rebooting World0.
class WorldCallGate
{
public:
    static constexpr std::uint32_t kMinidumpSchemaVersion = 1U;
    static constexpr std::size_t kMinidumpHeaderBytes = 12U;
    static constexpr std::size_t kMinidumpTrailerBytes = 4U;

    WorldCallGate() noexcept = default;

    /// Returns true if syscallNumber is restricted to World0 callers.
    [[nodiscard]] static bool RequiresWorld0Privilege(GbxSystemCallNumber syscallNumber) noexcept;
    /// Returns the capability bitmask required to invoke syscallNumber (or GBX_CAP_NONE).
    [[nodiscard]] static GbxCapabilityMask
    RequiredCapability(GbxSystemCallNumber syscallNumber) noexcept;

    /// Validates domain, World0 privilege, and capability requirements for frame.
    [[nodiscard]] foundation::Status AuthorizeCall(const CallerContext& caller,
                                                   const GbxSystemCallFrame& frame) noexcept;

    /// Authorizes frame and invokes handler, incrementing stats on success.
    [[nodiscard]] foundation::Status DispatchCall(const CallerContext& caller,
                                                  const GbxSystemCallFrame& frame,
                                                  GbxCallGateInvokeFn handler, void* handlerContext,
                                                  std::uintptr_t* outValue0,
                                                  std::uintptr_t* outValue1) noexcept;

    /// Serializes a World1 fault minidump and invokes teardownCallback for reclamation.
    [[nodiscard]] foundation::Expected<std::size_t>
    HandleWorld1Fault(const FaultRecord& fault, std::string_view processName,
                      std::span<std::uint8_t> minidumpBuffer,
                      ArenaTeardownCallback teardownCallback) noexcept;

    /// Delegates CRC-32 sealed minidump encoding to MinidumpCodec.
    [[nodiscard]] static foundation::Expected<std::size_t>
    SerializeMinidump(const GbxCrashMinidump& dump, std::span<std::uint8_t> outBuffer) noexcept;

    /// Delegates CRC-32 verified minidump decoding to MinidumpCodec.
    [[nodiscard]] static foundation::Expected<GbxCrashMinidump>
    DeserializeMinidump(std::span<const std::uint8_t> inBuffer) noexcept;

    /// Returns a snapshot of dispatch, denial, and fault-containment statistics.
    [[nodiscard]] CallGateStats Stats() const noexcept;

private:
    [[nodiscard]] static foundation::Status PopulateMinidump(const FaultRecord& fault,
                                                             std::string_view processName,
                                                             GbxCrashMinidump& dump) noexcept;

    CallGateStats m_stats{};
};

} // namespace gbx::kernel::core
