/*
 * Gearbox6 OS — Bare-metal ESP32-S3
 * File:   IpcWait.hpp
 */

#pragma once
#include "gbx/Kernel/ProcessManagement/DualCoreRuntime.hpp"

namespace gbx::kernel::messaging
{
struct IpcWait
{
    process::DualCoreRuntime* runtime{};
    std::uint64_t (*nowNs)(void*) noexcept {};
    void* context{};
    static constexpr std::uint32_t kRequest = 0x10000000U;
    static constexpr std::uint32_t kReply = 0x20000000U;
    static constexpr std::uint32_t kSubscriber = 0x30000000U;

    void Signal(std::uint32_t key) const noexcept
    {
        if (runtime)
            (void)runtime->Signal(key);
    }

    // The caller retries its operation after the local dispatch interrupt.
    [[nodiscard]] foundation::Status Park(std::uint8_t core, std::uint32_t key,
                                          GbxThreadState reason,
                                          foundation::Deadline deadline) const noexcept
    {
        if (!runtime)
            return foundation::StatusCode::NotSupported;
        auto status = runtime->Wait(core, key, reason, deadline);
        if (!status.is_ok())
            return status;
        (void)runtime->SendRescheduleIpi(core);
        return foundation::StatusCode::WouldBlock;
    }
};
} // namespace gbx::kernel::messaging
