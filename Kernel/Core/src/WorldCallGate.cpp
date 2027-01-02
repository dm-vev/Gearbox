/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Core)
 * Module: GbxKernelCore
 * File:   WorldCallGate.cpp
 *
 * Implements WorldCallGate privilege/capability enforcement, World1 fault
 * containment, and the frozen C2x GbxSystemCallTableV1 dispatch bridge.
 */
#include "gbx/Kernel/Core/WorldCallGate.hpp"
#include "gbx/Kernel/Core/MinidumpCodec.hpp"
#include <algorithm>
#include <cstring>

namespace gbx::kernel::core
{

namespace
{

using foundation::Status;
using foundation::StatusCode;

struct SyscallCapRule
{
    GbxSystemCallNumber syscall;
    GbxCapabilityMask capability;
    bool world0Only;
};

constexpr SyscallCapRule kSyscallRules[] = {
    {GBX_SYSCALL_SYSTEM_REBOOT, GBX_CAP_SYSTEM_CONTROL, true},
    {GBX_SYSCALL_SYSTEM_BOOT_SLOT_CONFIRM, GBX_CAP_SYSTEM_CONTROL, true},
    {GBX_SYSCALL_SYSTEM_ENTER_SLEEP, GBX_CAP_SYSTEM_CONTROL, true},
    {GBX_SYSCALL_CLOCK_SET_WALL_TIME, GBX_CAP_CLOCK_SET, true},
    {GBX_SYSCALL_CLOCK_SET_TIMEZONE, GBX_CAP_CLOCK_SET, true},
    {GBX_SYSCALL_SECURITY_AUDIT_READ, GBX_CAP_SYSTEM_CONTROL, true},
    {GBX_SYSCALL_INTERRUPT_CREATE, GBX_CAP_HARDWARE_INTERRUPT_BIND, false},
    {GBX_SYSCALL_INTERRUPT_DESTROY, GBX_CAP_HARDWARE_INTERRUPT_BIND, false},
    {GBX_SYSCALL_INTERRUPT_ACKNOWLEDGE, GBX_CAP_HARDWARE_INTERRUPT_BIND, false},
    {GBX_SYSCALL_INTERRUPT_TRIGGER_VIRTUAL, GBX_CAP_HARDWARE_INTERRUPT_BIND, false},
    {GBX_SYSCALL_MEMORY_OBJECT_PIN_DMA, GBX_CAP_MEMORY_PIN_DMA, false},
    {GBX_SYSCALL_MEMORY_OBJECT_UNPIN_DMA, GBX_CAP_MEMORY_PIN_DMA, false},
    {GBX_SYSCALL_PROCESS_SPAWN, GBX_CAP_PROCESS_SPAWN, false},
    {GBX_SYSCALL_PROCESS_KILL, GBX_CAP_PROCESS_SPAWN, false},
    {GBX_SYSCALL_PROCESS_LIFECYCLE_CMD, GBX_CAP_PROCESS_SPAWN, false},
    {GBX_SYSCALL_PROCESS_READ_MEMORY, GBX_CAP_PROCESS_DEBUG, false},
    {GBX_SYSCALL_PROCESS_WRITE_MEMORY, GBX_CAP_PROCESS_DEBUG, false},
    {GBX_SYSCALL_JOB_CREATE, GBX_CAP_JOB_MANAGE, false},
    {GBX_SYSCALL_JOB_SET_POLICY, GBX_CAP_JOB_MANAGE, false},
    {GBX_SYSCALL_JOB_KILL, GBX_CAP_JOB_MANAGE, false},
    {GBX_SYSCALL_BOOTSTRAP_ENDPOINT_BIND, GBX_CAP_IPC_ENDPOINT_BIND, false},
    {GBX_SYSCALL_BOOTSTRAP_ENDPOINT_UNBIND, GBX_CAP_IPC_ENDPOINT_BIND, false},
    {GBX_SYSCALL_ENDPOINT_CONNECT, GBX_CAP_IPC_ENDPOINT_CONNECT, false},
    {GBX_SYSCALL_ENDPOINT_CREATE, GBX_CAP_IPC_ENDPOINT_BIND, false},
    {GBX_SYSCALL_BOOTSTRAP_ENDPOINT_LOOKUP, GBX_CAP_IPC_ENDPOINT_CONNECT, false},
    {GBX_SYSCALL_VFS_READV, GBX_CAP_VFS_READ, false},
    {GBX_SYSCALL_VFS_READ_DIRECTORY, GBX_CAP_VFS_READ, false},
    {GBX_SYSCALL_VFS_STAT, GBX_CAP_VFS_READ, false},
    {GBX_SYSCALL_VFS_STAT_FILESYSTEM, GBX_CAP_VFS_READ, false},
    {GBX_SYSCALL_VFS_WATCH_CREATE, GBX_CAP_VFS_READ, false},
    {GBX_SYSCALL_VFS_IOCTL, GBX_CAP_HARDWARE_DEVICE_CONTROL, false},
    {GBX_SYSCALL_PROCESS_ENUMERATE, GBX_CAP_PROCESS_INSPECT_ALL, false},
    {GBX_SYSCALL_LIBRARY_LOAD, GBX_CAP_MEMORY_MAP_EXECUTABLE, false},
    {GBX_SYSCALL_VFS_OPEN, GBX_CAP_VFS_READ, false},
    {GBX_SYSCALL_VFS_WRITEV, GBX_CAP_VFS_WRITE, false},
    {GBX_SYSCALL_VFS_CREATE_DIRECTORY, GBX_CAP_VFS_WRITE, false},
    {GBX_SYSCALL_VFS_UNLINK, GBX_CAP_VFS_WRITE, false},
    {GBX_SYSCALL_VFS_RENAME, GBX_CAP_VFS_WRITE, false},
    {GBX_SYSCALL_VFS_BIND_MOUNT, GBX_CAP_VFS_RESOURCE_MANAGER, false},
    {GBX_SYSCALL_VFS_ATTACH_RESOURCE_MANAGER, GBX_CAP_VFS_RESOURCE_MANAGER, false},
    {GBX_SYSCALL_VFS_UNMOUNT, GBX_CAP_VFS_RESOURCE_MANAGER, false},
};

[[nodiscard]] const SyscallCapRule* FindRule(GbxSystemCallNumber syscall) noexcept
{
    for (const SyscallCapRule& rule : kSyscallRules)
    {
        if (rule.syscall == syscall)
        {
            return &rule;
        }
    }
    return nullptr;
}

} // namespace

bool WorldCallGate::RequiresWorld0Privilege(GbxSystemCallNumber syscallNumber) noexcept
{
    const SyscallCapRule* rule = FindRule(syscallNumber);
    return rule != nullptr && rule->world0Only;
}

GbxCapabilityMask WorldCallGate::RequiredCapability(GbxSystemCallNumber syscallNumber) noexcept
{
    const SyscallCapRule* rule = FindRule(syscallNumber);
    return rule != nullptr ? rule->capability : GBX_CAP_NONE;
}

Status WorldCallGate::AuthorizeCall(const CallerContext& caller,
                                    const GbxSystemCallFrame& frame) noexcept
{
    const GbxSystemCallDomain domain = gbx_syscall_extract_domain(frame.syscall_number);
    if (frame.syscall_number > 0xffffU ||
        static_cast<std::uint16_t>(domain) >= static_cast<std::uint16_t>(GBX_SYSCALL_DOMAIN_COUNT))
    {
        ++m_stats.deniedCalls;
        return StatusCode::NotSupported;
    }
    const auto syscall = static_cast<GbxSystemCallNumber>(frame.syscall_number);
    if (caller.world == ExecutionWorld::kWorld1User && RequiresWorld0Privilege(syscall))
    {
        ++m_stats.deniedCalls;
        return StatusCode::AccessDenied;
    }
    GbxCapabilityMask required = RequiredCapability(syscall);
    if ((syscall == GBX_SYSCALL_VFS_STAT && frame.flags == 3U) ||
        (syscall == GBX_SYSCALL_VFS_OPEN && frame.flags == 1U))
        required |= GBX_CAP_VFS_WRITE;
    if (syscall == GBX_SYSCALL_VFS_IOCTL && frame.flags == 1U)
        required = GBX_CAP_VFS_WRITE;
    if (required != GBX_CAP_NONE && (caller.capabilities & required) != required)
    {
        ++m_stats.deniedCalls;
        return StatusCode::CapabilityMissing;
    }
    return Status::ok();
}

Status WorldCallGate::DispatchCall(const CallerContext& caller, const GbxSystemCallFrame& frame,
                                   GbxCallGateInvokeFn handler, void* handlerContext,
                                   std::uintptr_t* outValue0, std::uintptr_t* outValue1) noexcept
{
    if (handler == nullptr)
    {
        return StatusCode::InvalidArgument;
    }
    if (const Status auth = AuthorizeCall(caller, frame); !auth.is_ok())
    {
        return auth;
    }
    const Status result{handler(handlerContext, &frame, outValue0, outValue1)};
    if (result.is_ok())
    {
        ++m_stats.dispatchedCalls;
    }
    return result;
}

Status WorldCallGate::PopulateMinidump(const FaultRecord& fault, std::string_view processName,
                                       GbxCrashMinidump& dump) noexcept
{
    if (fault.processId == 0U || fault.backtrace.size() > GBX_CRASH_MAX_BACKTRACE ||
        fault.archRegisters.size() > GBX_CRASH_MAX_ARCH_REGISTER_BYTES)
    {
        return StatusCode::InvalidArgument;
    }
    dump = GbxCrashMinidump{};
    dump.struct_size = static_cast<std::uint32_t>(sizeof(GbxCrashMinidump));
    dump.magic = GBX_CRASH_MINIDUMP_MAGIC;
    dump.process_id = fault.processId;
    dump.thread_id = fault.threadId;
    dump.reason = fault.reason;
    dump.core_id = fault.coreId;
    dump.timestamp_ns = fault.timestampNs;
    dump.instruction_pointer = fault.instructionPointer;
    dump.stack_pointer = fault.stackPointer;
    dump.fault_address = fault.faultAddress;
    const std::size_t copyLen = std::min(processName.size(), sizeof(dump.process_name) - 1U);
    if (copyLen > 0U)
    {
        std::memcpy(dump.process_name, processName.data(), copyLen);
    }
    dump.process_name[copyLen] = '\0';
    dump.backtrace_depth = static_cast<std::uint32_t>(fault.backtrace.size());
    for (std::size_t i = 0U; i < fault.backtrace.size(); ++i)
    {
        dump.backtrace_addresses[i] = fault.backtrace[i];
    }
    dump.architecture_tag = fault.architectureTag;
    dump.arch_register_size = static_cast<std::uint32_t>(fault.archRegisters.size());
    if (!fault.archRegisters.empty())
    {
        std::memcpy(dump.arch_register_bytes, fault.archRegisters.data(),
                    fault.archRegisters.size());
    }
    return Status::ok();
}

foundation::Expected<std::size_t>
WorldCallGate::SerializeMinidump(const GbxCrashMinidump& dump,
                                 std::span<std::uint8_t> outBuffer) noexcept
{
    return MinidumpCodec::Serialize(dump, outBuffer);
}

foundation::Expected<GbxCrashMinidump>
WorldCallGate::DeserializeMinidump(std::span<const std::uint8_t> inBuffer) noexcept
{
    return MinidumpCodec::Deserialize(inBuffer);
}

foundation::Expected<std::size_t>
WorldCallGate::HandleWorld1Fault(const FaultRecord& fault, std::string_view processName,
                                 std::span<std::uint8_t> minidumpBuffer,
                                 ArenaTeardownCallback teardownCallback) noexcept
{
    GbxCrashMinidump dump{};
    if (const Status st = PopulateMinidump(fault, processName, dump); !st.is_ok())
    {
        if (fault.processId && teardownCallback)
            teardownCallback(fault.processId);
        return st;
    }
    foundation::Expected<std::size_t> written = SerializeMinidump(dump, minidumpBuffer);
    if (teardownCallback)
    {
        teardownCallback(fault.processId);
    }
    ++m_stats.containedFaults;
    m_stats.lastFaultProcessId = fault.processId;
    m_stats.lastFaultReason = fault.reason;
    if (!written.has_value())
    {
        return written.error();
    }
    return written;
}
CallGateStats WorldCallGate::Stats() const noexcept
{
    return m_stats;
}
} // namespace gbx::kernel::core

// Frozen C2x GbxSystemCallTableV1 dispatch (SystemCallGate.h unchanged).
