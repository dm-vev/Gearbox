/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (SoC Realization — Espressif ESP32-S3)
 * Module: GbxKernelArchitecture
 * File:   EspressifEsp32S3Controllers.cpp
 *
 * Implements `Esp32S3GdmaController`, `Esp32S3SmpCoordinator`,
 * `Esp32S3UserMemoryAccess`, and `Esp32S3WorldCallGateTrampoline`. Zero heap.
 */

#include "gbx/Kernel/Architecture/Realizations/EspressifEsp32S3/EspressifEsp32S3Realization.hpp"

#include <cstring>

namespace gbx::kernel::architecture::realizations::esp32s3
{

foundation::Expected<HardwareDmaChannelId>
Esp32S3GdmaController::allocate_channel(DmaPeripheralSelect peripheral,
                                        DmaDirection direction) noexcept
{
    (void)peripheral;
    (void)direction;
    for (std::uint8_t ch = 0U; ch < GBX_ESP32S3_GDMA_CHANNEL_COUNT; ++ch)
    {
        if ((allocated_channel_bitmap_ & (1U << ch)) == 0U)
        {
            allocated_channel_bitmap_ |= static_cast<std::uint8_t>(1U << ch);
            return HardwareDmaChannelId{ch};
        }
    }
    return foundation::Status{foundation::StatusCode::DeviceBusy};
}

foundation::Status Esp32S3GdmaController::release_channel(HardwareDmaChannelId channel_id) noexcept
{
    if (channel_id >= GBX_ESP32S3_GDMA_CHANNEL_COUNT)
    {
        return foundation::StatusCode::OutOfRange;
    }
    allocated_channel_bitmap_ &= static_cast<std::uint8_t>(~(1U << channel_id));
    return foundation::Status::ok();
}

foundation::Expected<std::size_t> Esp32S3GdmaController::build_physical_scatter_list(
    std::uintptr_t virtual_address, std::size_t length_bytes,
    std::span<PhysicalScatterSegment> out_segments) const noexcept
{
    if (virtual_address == 0U || length_bytes == 0U || out_segments.empty())
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    out_segments[0U] = PhysicalScatterSegment{virtual_address, length_bytes};
    return std::size_t{1U};
}

void Esp32S3GdmaController::prepare_for_dma(std::uintptr_t virtual_address,
                                            std::size_t length_bytes,
                                            DmaDirection direction) noexcept
{
    (void)virtual_address;
    (void)length_bytes;
    (void)direction;
}

void Esp32S3GdmaController::complete_after_dma(std::uintptr_t virtual_address,
                                               std::size_t length_bytes,
                                               DmaDirection direction) noexcept
{
    (void)virtual_address;
    (void)length_bytes;
    (void)direction;
}

foundation::Status Esp32S3SmpCoordinator::boot_secondary_core(std::uint8_t core_id,
                                                              SecondaryCoreEntryFn entry_fn,
                                                              std::uintptr_t stack_top,
                                                              std::uintptr_t argument) noexcept
{
    if (core_id >= GBX_ESP32S3_CPU_CORE_COUNT || entry_fn == nullptr || stack_top == 0U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    (void)argument;
    const std::uint32_t bit = 1U << core_id;
    const std::uint32_t prev = online_core_mask_.fetch_or(bit, std::memory_order_acq_rel);
    if ((prev & bit) == 0U)
    {
        online_cores_.fetch_add(1U, std::memory_order_release);
    }
    return foundation::Status::ok();
}

foundation::Status
Esp32S3SmpCoordinator::call_sync_on_core(std::uint8_t target_core,
                                         foundation::FunctionView<void()> fn) noexcept
{
    if (target_core >= GBX_ESP32S3_CPU_CORE_COUNT || !fn)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    fn();
    ++stats_.cross_core_sync_calls;
    return foundation::Status::ok();
}

foundation::Status
Esp32S3SmpCoordinator::broadcast_sync_other_cores(foundation::FunctionView<void()> fn) noexcept
{
    if (fn)
    {
        fn();
    }
    ++stats_.cross_core_sync_calls;
    return foundation::Status::ok();
}

foundation::Status
Esp32S3SmpCoordinator::execute_shootdown(CoreAffinityBitMask target_cores,
                                         const SmpShootdownRequest& request) noexcept
{
    (void)target_cores;
    (void)request;
    ++stats_.mmu_and_cache_shootdowns;
    return foundation::Status::ok();
}

foundation::Status Esp32S3SmpCoordinator::park_other_cores_for_flash_write() noexcept
{
    flash_park_active_.store(true, std::memory_order_release);
    ++stats_.flash_xip_park_operations;
    return foundation::Status::ok();
}

void Esp32S3SmpCoordinator::resume_parked_cores() noexcept
{
    flash_park_active_.store(false, std::memory_order_release);
}

foundation::Status
Esp32S3UserMemoryAccess::validate_user_range(std::uintptr_t user_address, std::size_t length,
                                             bool require_writable) const noexcept
{
    (void)require_writable;
    if (user_address == 0U || length == 0U || (user_address + length) < user_address)
    {
        return foundation::StatusCode::InvalidVirtualAddress;
    }
    return foundation::Status::ok();
}

foundation::Status Esp32S3UserMemoryAccess::copy_from_user(void* kernel_dst,
                                                           std::uintptr_t user_src,
                                                           std::size_t length) const noexcept
{
    const auto st = validate_user_range(user_src, length, false);
    if (!st.is_ok() || kernel_dst == nullptr)
    {
        return st.is_ok() ? foundation::Status{foundation::StatusCode::InvalidArgument} : st;
    }
    std::memcpy(kernel_dst, reinterpret_cast<const void*>(user_src), length);
    return foundation::Status::ok();
}

foundation::Status Esp32S3UserMemoryAccess::copy_to_user(std::uintptr_t user_dst,
                                                         const void* kernel_src,
                                                         std::size_t length) const noexcept
{
    const auto st = validate_user_range(user_dst, length, true);
    if (!st.is_ok() || kernel_src == nullptr)
    {
        return st.is_ok() ? foundation::Status{foundation::StatusCode::InvalidArgument} : st;
    }
    std::memcpy(reinterpret_cast<void*>(user_dst), kernel_src, length);
    return foundation::Status::ok();
}

foundation::Status Esp32S3UserMemoryAccess::copy_utf8_string_from_user(
    char* kernel_dst, std::size_t kernel_dst_capacity, std::uintptr_t user_src,
    std::size_t& out_copied_bytes) const noexcept
{
    out_copied_bytes = 0U;
    if (kernel_dst == nullptr || kernel_dst_capacity == 0U || user_src == 0U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const auto* src = reinterpret_cast<const char*>(user_src);
    std::size_t n = 0U;
    while (n + 1U < kernel_dst_capacity && src[n] != '\0')
    {
        kernel_dst[n] = src[n];
        ++n;
    }
    kernel_dst[n] = '\0';
    out_copied_bytes = n;
    return foundation::Status::ok();
}

foundation::Status Esp32S3UserMemoryAccess::zero_user_memory(std::uintptr_t user_dst,
                                                             std::size_t length) const noexcept
{
    const auto st = validate_user_range(user_dst, length, true);
    if (!st.is_ok())
    {
        return st;
    }
    std::memset(reinterpret_cast<void*>(user_dst), 0, length);
    return foundation::Status::ok();
}

foundation::Status
Esp32S3UserMemoryAccess::atomic_load_user_u32(std::uintptr_t user_addr,
                                              std::uint32_t& out_value) const noexcept
{
    const auto st = validate_user_range(user_addr, sizeof(std::uint32_t), false);
    if (!st.is_ok())
    {
        return st;
    }
    out_value =
        __atomic_load_n(reinterpret_cast<const std::uint32_t*>(user_addr), __ATOMIC_ACQUIRE);
    return foundation::Status::ok();
}

foundation::Status
Esp32S3UserMemoryAccess::atomic_store_user_u32(std::uintptr_t user_addr,
                                               std::uint32_t value) const noexcept
{
    const auto st = validate_user_range(user_addr, sizeof(std::uint32_t), true);
    if (!st.is_ok())
    {
        return st;
    }
    __atomic_store_n(reinterpret_cast<std::uint32_t*>(user_addr), value, __ATOMIC_RELEASE);
    return foundation::Status::ok();
}

foundation::Status Esp32S3UserMemoryAccess::atomic_compare_exchange_user_u32(
    std::uintptr_t user_addr, std::uint32_t& inout_expected, std::uint32_t desired) const noexcept
{
    const auto st = validate_user_range(user_addr, sizeof(std::uint32_t), true);
    if (!st.is_ok())
    {
        return st;
    }
    (void)__atomic_compare_exchange_n(reinterpret_cast<std::uint32_t*>(user_addr), &inout_expected,
                                      desired, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    return foundation::Status::ok();
}

foundation::Status Esp32S3UserMemoryAccess::register_fault_fixup_entries(
    std::span<const UserAccessFixupEntry> entries) noexcept
{
    for (const auto& entry : entries)
    {
        if (!fixup_table_.push_back(entry))
        {
            return foundation::StatusCode::QuotaExceeded;
        }
    }
    return foundation::Status::ok();
}

bool Esp32S3UserMemoryAccess::resolve_fault_fixup(std::uintptr_t faulting_kernel_pc,
                                                  std::uintptr_t& out_recovery_pc,
                                                  std::int32_t& out_status_raw) const noexcept
{
    for (const auto& e : fixup_table_)
    {
        if (faulting_kernel_pc >= e.guarded_pc_begin && faulting_kernel_pc < e.guarded_pc_end)
        {
            out_recovery_pc = e.recovery_landing_pc;
            out_status_raw = e.aborted_status_raw;
            return true;
        }
    }
    return false;
}

foundation::Status Esp32S3WorldCallGateTrampoline::install_call_gate(KernelDispatchFn dispatch_fn,
                                                                     void* dispatcher_ctx) noexcept
{
    if (dispatch_fn == nullptr)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    dispatch_fn_ = dispatch_fn;
    dispatcher_ctx_ = dispatcher_ctx;
    return foundation::Status::ok();
}

GbxStatus Esp32S3WorldCallGateTrampoline::InvokeCallGate(void* gate_context,
                                                         const GbxSystemCallFrame* frame,
                                                         std::uintptr_t* out_value0,
                                                         std::uintptr_t* out_value1) noexcept
{
    const auto* self = static_cast<const Esp32S3WorldCallGateTrampoline*>(gate_context);
    if (self == nullptr || self->dispatch_fn_ == nullptr || frame == nullptr)
    {
        return static_cast<GbxStatus>(foundation::StatusCode::InvalidArgument);
    }
    std::uintptr_t value0 = 0U;
    std::uintptr_t value1 = 0U;
    const GbxStatus status = self->dispatch_fn_(self->dispatcher_ctx_, *frame, value0, value1);
    if (out_value0 != nullptr)
    {
        *out_value0 = value0;
    }
    if (out_value1 != nullptr)
    {
        *out_value1 = value1;
    }
    return status;
}

GbxSystemCallTableV1 Esp32S3WorldCallGateTrampoline::export_user_table() const noexcept
{
    return GbxSystemCallTableV1{
        static_cast<std::uint32_t>(sizeof(GbxSystemCallTableV1)),
        GbxAbiVersion{GBX_ABI_VERSION_MAJOR, GBX_ABI_VERSION_MINOR, GBX_ABI_VERSION_PATCH, 0U},
        const_cast<Esp32S3WorldCallGateTrampoline*>(this), &InvokeCallGate};
}

std::uintptr_t Esp32S3WorldCallGateTrampoline::call_gate_iram_entry() const noexcept
{
    return reinterpret_cast<std::uintptr_t>(dispatch_fn_);
}

PrivilegeLevel
Esp32S3WorldCallGateTrampoline::active_world_on_core(std::uint8_t core_id) const noexcept
{
    return (core_id < GBX_ESP32S3_CPU_CORE_COUNT) ? core_world_[core_id] : PrivilegeLevel::Kernel;
}

void Esp32S3WorldCallGateTrampoline::prepare_return_to_user_world(
    std::uintptr_t target_user_pc) noexcept
{
    (void)target_user_pc;
}

} // namespace gbx::kernel::architecture::realizations::esp32s3
