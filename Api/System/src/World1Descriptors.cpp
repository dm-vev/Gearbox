// Layer 2 — standalone World1 descriptor bindings. Host uses its native runtime.
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Api/System/SystemRuntimeHooks.hpp"

namespace gbx::api::system
{
foundation::Expected<HandleDescriptorInfo> BorrowedHandle::inspect() const noexcept
{
    struct Info
    {
        std::uint32_t size, handle, object;
        std::uint16_t kind, reserved;
        std::uint32_t rights;
    };
    static_assert(sizeof(Info) == 20U);
    Info out{};
    const auto st =
        InvokeSyscallOnHandle(is_valid(), syscall_op::kHandleInfo, 0, raw_value(), HookPtr(&out));
    if (!st)
        return foundation::unexpected(st);
    if (out.size != sizeof(out) || out.handle != raw_value() || !out.object)
        return foundation::Status{foundation::StatusCode::MalformedPayload};
    return HandleDescriptorInfo{out.handle, KernelObjectId{out.object},
                                static_cast<ObjectKind>(out.kind), HandleRights{out.rights}};
}
foundation::Expected<DescriptorHandle> BorrowedHandle::duplicate(HandleRights rights) const noexcept
{
    const auto h = InvokeSyscallHandle(syscall_op::kHandleDuplicate, 0, raw_value(), rights.bits());
    if (!h)
        return h.error();
    return DescriptorHandle::adopt_raw(static_cast<RawHandleValue>(*h));
}
foundation::Status DescriptorHandle::attenuate_in_place(HandleRights rights) noexcept
{
    const auto h = InvokeSyscallHandle(syscall_op::kHandleReplace, 0, raw_value(), rights.bits());
    if (!h)
        return h.error();
    raw_ = static_cast<RawHandleValue>(*h);
    return {};
}
foundation::Expected<DescriptorHandle>
DescriptorHandle::replace_rights(HandleRights rights) && noexcept
{
    if (auto st = attenuate_in_place(rights); !st)
        return st;
    return std::move(*this);
}
ProcessId CurrentProcess::id() noexcept
{
    std::uintptr_t pid{};
    const auto st = InvokeSyscallFrame(0x0306U, 0, 0, 0, 0, 0, 0, 0, &pid);
    return ProcessId{st ? static_cast<std::uint32_t>(pid) : 0U};
}
} // namespace gbx::api::system
