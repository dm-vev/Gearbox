// Layer 1 — common process domain routing, independent of the board adapter.
#include "gbx/Kernel/ProcessManagement/SystemCallDispatcher.hpp"
#include "gbx/Kernel/Core/WorldCallGate.hpp"
#include <algorithm>
#include <cstring>

namespace gbx::kernel::process
{
GbxStatus SystemCallDispatcher::dispatch(Process& process, Thread& thread,
                                         const GbxSystemCallFrame& frame, std::uintptr_t& out0,
                                         std::uintptr_t& out1) noexcept
{
    out0 = out1 = 0;
    if (thread.owner_process() != &process)
        return foundation::Status{foundation::StatusCode::AccessDenied}.raw();
    core::WorldCallGate gate;
    const auto mask = process.capabilities().effective_mask();
    const core::CallerContext caller{process.process_id(), thread.thread_id(),
                                     core::ExecutionWorld::kWorld1User, mask};
    const auto st = gate.AuthorizeCall(caller, frame);
    if (!st)
    {
        const auto op = static_cast<GbxSystemCallNumber>(frame.syscall_number);
        record_capability_denial(process, static_cast<std::uint16_t>(op),
                                 gate.RequiredCapability(op) & ~mask, {});
        return st.raw();
    }
    ISubsystemCallHandler* handler = nullptr;
    {
        foundation::ScopedLock guard(handler_table_lock_);
        handler = domain_handlers_[gbx_syscall_extract_domain(frame.syscall_number)];
    }
    if (!handler)
        return foundation::Status{foundation::StatusCode::NotSupported}.raw();
    return handler->handle_syscall(process, thread, frame, out0, out1);
}
void SystemCallDispatcher::record_capability_denial(const Process& caller, std::uint16_t number,
                                                    GbxCapabilityMask missing,
                                                    std::string_view target) noexcept
{
    const auto& security = caller.security_context();
    GbxSecurityAuditRecord record{};
    record.timestamp_ns = clock_.monotonic_now().nanoseconds();
    record.process_id = caller.process_id();
    record.principal_id = security.principal_id;
    record.security_domain_id = security.security_domain_id;
    record.syscall_number = number;
    record.missing_capability = missing;
    if (!target.empty())
        std::memcpy(record.target_resource, target.data(),
                    std::min(target.size(), sizeof(record.target_resource) - 1U));
    (void)audit_ring_.try_push(record);
}
} // namespace gbx::kernel::process
