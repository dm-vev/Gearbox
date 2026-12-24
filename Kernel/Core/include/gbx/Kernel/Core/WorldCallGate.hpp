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

enum class ExecutionWorld : std::uint8_t
{
    kWorld0Kernel = 0,
    kWorld1User = 1,
};

struct CallerContext
{
    GbxProcessId processId{0U};
    GbxThreadId threadId{0U};
    ExecutionWorld world{ExecutionWorld::kWorld1User};
    GbxCapabilityMask capabilities{GBX_CAP_NONE};
};

struct FaultRecord
{
    GbxProcessId processId{0U};
    GbxThreadId threadId{0U};
    GbxFaultReason reason{GBX_FAULT_UNKNOWN};
    std::uint32_t coreId{0U};
    GbxMonotonicNanoseconds timestampNs{0ULL};
    std::uint64_t instructionPointer{0ULL};
    std::uint64_t stackPointer{0ULL};
    std::uint64_t faultAddress{0ULL};
    std::uint32_t architectureTag{0U};
    std::span<const std::uint64_t> backtrace{};
    std::span<const std::uint8_t> archRegisters{};
};

struct CallGateStats
{
    std::uint64_t dispatchedCalls{0ULL};
    std::uint64_t deniedCalls{0ULL};
    std::uint32_t containedFaults{0U};
    GbxProcessId lastFaultProcessId{0U};
    GbxFaultReason lastFaultReason{GBX_FAULT_UNKNOWN};
};

using ArenaTeardownCallback = foundation::FunctionView<void(GbxProcessId processId)>;

// Enforces World0/World1 privilege boundaries and capability masks at the system-call
// gate, and contains World1 faults via CRC-32 sealed minidump serialization plus
// arena reclamation without rebooting World0.
class WorldCallGate
{
public:
    static constexpr std::uint32_t kMinidumpSchemaVersion = 1U;
    static constexpr std::size_t kMinidumpHeaderBytes = 12U;
    static constexpr std::size_t kMinidumpTrailerBytes = 4U;

    WorldCallGate() noexcept = default;

    [[nodiscard]] static bool RequiresWorld0Privilege(GbxSystemCallNumber syscallNumber) noexcept;
    [[nodiscard]] static GbxCapabilityMask
    RequiredCapability(GbxSystemCallNumber syscallNumber) noexcept;

    [[nodiscard]] foundation::Status AuthorizeCall(const CallerContext& caller,
                                                   const GbxSystemCallFrame& frame) noexcept;

    [[nodiscard]] foundation::Status DispatchCall(const CallerContext& caller,
                                                  const GbxSystemCallFrame& frame,
                                                  GbxCallGateInvokeFn handler, void* handlerContext,
                                                  std::uintptr_t* outValue0,
                                                  std::uintptr_t* outValue1) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    HandleWorld1Fault(const FaultRecord& fault, std::string_view processName,
                      std::span<std::uint8_t> minidumpBuffer,
                      ArenaTeardownCallback teardownCallback) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    SerializeMinidump(const GbxCrashMinidump& dump, std::span<std::uint8_t> outBuffer) noexcept;

    [[nodiscard]] static foundation::Expected<GbxCrashMinidump>
    DeserializeMinidump(std::span<const std::uint8_t> inBuffer) noexcept;

    [[nodiscard]] CallGateStats Stats() const noexcept;

private:
    [[nodiscard]] static foundation::Status PopulateMinidump(const FaultRecord& fault,
                                                             std::string_view processName,
                                                             GbxCrashMinidump& dump) noexcept;

    CallGateStats m_stats{};
};

} // namespace gbx::kernel::core
