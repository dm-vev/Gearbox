/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (ISA Backend — Xtensa LX7)
 * Module: GbxKernelArchitecture
 * File:   XtensaIsaBackend.cpp
 *
 * Concrete Xtensa LX7 ISA backend implementing frame initialization, stack
 * integrity checking, lazy CP0/CP3 coprocessor tracking, OCD debug slots,
 * and ELF32 relocation application. Zero heap allocation.
 */

#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaIsaBackend.hpp"

#include <cstring>

namespace gbx::kernel::architecture::isa::xtensa
{
namespace
{

constexpr std::uint32_t kStackCanary = 0x5A3C96E1U;
constexpr std::uint32_t kRelocNone = 0U;
constexpr std::uint32_t kReloc32 = 1U;
constexpr std::uint32_t kRelocRelative = 5U;
constexpr std::uint32_t kRelocGlobDat = 6U;
constexpr std::uint32_t kRelocJmpSlot = 7U;

std::uint8_t CurrentCoreIndex() noexcept
{
#if defined(__XTENSA__)
    std::uint32_t prid = 0U;
    __asm__ volatile("rsr.prid %0" : "=r"(prid));
    return static_cast<std::uint8_t>((prid & 0x2000U) != 0U ? 1U : 0U);
#else
    return 0U;
#endif
}

} // namespace

foundation::Status
XtensaThreadContextBackend::initialize_context(ThreadContextHandle& context,
                                               const ThreadEntryConfiguration& config) noexcept
{
    if (!context.is_valid() || config.stack_base == 0U || config.stack_size_bytes < 64U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    auto* frame = static_cast<XtensaCpuFrame*>(context.opaque_context);
    *frame = XtensaCpuFrame{};
    const std::uintptr_t top =
        (config.stack_base + config.stack_size_bytes) & ~std::uintptr_t{0xFU};
    frame->registers.pc = static_cast<std::uint32_t>(config.entry_address);
    frame->registers.a[1] = static_cast<std::uint32_t>(top);
    frame->registers.a[2] = static_cast<std::uint32_t>(config.argument0);
    frame->registers.a[3] = static_cast<std::uint32_t>(config.argument1);
    frame->registers.a[4] = static_cast<std::uint32_t>(config.argument2);
    frame->threadptr_tls = static_cast<std::uint32_t>(config.initial_tls_base);
    frame->privilege_level = config.privilege_level;
    frame->stack_canary_value = kStackCanary;
    context.stack_base = config.stack_base;
    context.stack_size_bytes = config.stack_size_bytes;
    return foundation::Status::ok();
}

void XtensaThreadContextBackend::switch_context(ThreadContextHandle& outgoing,
                                                const ThreadContextHandle& incoming) noexcept
{
    (void)outgoing;
    (void)incoming;
}

bool XtensaThreadContextBackend::verify_stack_integrity(
    const ThreadContextHandle& context) const noexcept
{
    if (!context.is_valid())
    {
        return false;
    }
    const auto* frame = static_cast<const XtensaCpuFrame*>(context.opaque_context);
    return frame->stack_canary_value == kStackCanary &&
           (context.stack_base == 0U ||
            (frame->registers.a[1] >= context.stack_base &&
             frame->registers.a[1] <= (context.stack_base + context.stack_size_bytes)));
}

std::size_t XtensaThreadContextBackend::stack_high_water_mark_bytes(
    const ThreadContextHandle& context) const noexcept
{
    if (!context.is_valid() || context.stack_base == 0U)
    {
        return 0U;
    }
    const auto* frame = static_cast<const XtensaCpuFrame*>(context.opaque_context);
    const std::uintptr_t top = context.stack_base + context.stack_size_bytes;
    return (frame->registers.a[1] <= top) ? (top - frame->registers.a[1]) : 0U;
}

std::size_t
XtensaThreadContextBackend::capture_register_dump(const ThreadContextHandle& context,
                                                  std::span<std::uint8_t> out_buffer) const noexcept
{
    if (!context.is_valid() || out_buffer.size() < sizeof(GbxXtensaIsaRegisters))
    {
        return 0U;
    }
    const auto* frame = static_cast<const XtensaCpuFrame*>(context.opaque_context);
    std::memcpy(out_buffer.data(), &frame->registers, sizeof(GbxXtensaIsaRegisters));
    return sizeof(GbxXtensaIsaRegisters);
}

std::size_t XtensaThreadContextBackend::unwind_backtrace(
    const ThreadContextHandle& context,
    std::span<std::uint64_t> out_instruction_pointers) const noexcept
{
    if (!context.is_valid() || out_instruction_pointers.empty())
    {
        return 0U;
    }
    const auto* frame = static_cast<const XtensaCpuFrame*>(context.opaque_context);
    out_instruction_pointers[0U] = frame->registers.pc;
    return 1U;
}

std::uintptr_t
XtensaThreadContextBackend::instruction_pointer(const ThreadContextHandle& context) const noexcept
{
    return context.is_valid()
               ? static_cast<const XtensaCpuFrame*>(context.opaque_context)->registers.pc
               : 0U;
}

std::uintptr_t
XtensaThreadContextBackend::stack_pointer(const ThreadContextHandle& context) const noexcept
{
    return context.is_valid()
               ? static_cast<const XtensaCpuFrame*>(context.opaque_context)->registers.a[1]
               : 0U;
}

void XtensaThreadContextBackend::set_thread_local_pointer(ThreadContextHandle& context,
                                                          std::uintptr_t tls_base) noexcept
{
    if (context.is_valid())
    {
        static_cast<XtensaCpuFrame*>(context.opaque_context)->threadptr_tls =
            static_cast<std::uint32_t>(tls_base);
    }
}

void XtensaCoprocessorContext::disable_for_lazy_switch() noexcept
{
    live_mask_per_core_[CurrentCoreIndex()] = 0U;
}

void XtensaCoprocessorContext::enable_coprocessors(CoprocessorMask mask) noexcept
{
    live_mask_per_core_[CurrentCoreIndex()] |= (mask & supported_coprocessors());
}

CoprocessorMask XtensaCoprocessorContext::enabled_coprocessors() const noexcept
{
    return live_mask_per_core_[CurrentCoreIndex()];
}

void XtensaCoprocessorContext::initialize_clean_state(CoprocessorMask mask,
                                                      std::span<std::uint8_t> save_area) noexcept
{
    const std::size_t need = state_size_bytes(mask);
    if (save_area.size() >= need && need > 0U)
    {
        std::memset(save_area.data(), 0, need);
    }
}

void XtensaCoprocessorContext::save_state(CoprocessorMask mask,
                                          std::span<std::uint8_t> save_area) noexcept
{
    (void)mask;
    (void)save_area;
}

void XtensaCoprocessorContext::restore_state(CoprocessorMask mask,
                                             std::span<const std::uint8_t> save_area) noexcept
{
    (void)mask;
    (void)save_area;
}

foundation::Status XtensaCoprocessorContext::handle_lazy_coprocessor_trap(
    std::uint8_t core_id, CoprocessorMask trapped_coprocessor,
    std::span<std::uint8_t> previous_owner_save_area,
    std::span<const std::uint8_t> new_owner_save_area) noexcept
{
    if (core_id >= kMaxSupportedCores)
    {
        return foundation::StatusCode::OutOfRange;
    }
    save_state(trapped_coprocessor, previous_owner_save_area);
    restore_state(trapped_coprocessor, new_owner_save_area);
    live_mask_per_core_[core_id] |= (trapped_coprocessor & supported_coprocessors());
    return foundation::Status::ok();
}

std::uint64_t XtensaHardwareDebugUnit::read_cycle_counter() const noexcept
{
#if defined(__XTENSA__)
    std::uint32_t ccount = 0U;
    __asm__ volatile("rsr.ccount %0" : "=r"(ccount));
    return ccount;
#else
    return 0ULL;
#endif
}

foundation::Status
XtensaHardwareDebugUnit::set_instruction_breakpoint(std::size_t slot,
                                                    std::uintptr_t instruction_address) noexcept
{
    if (slot >= GBX_XTENSA_MAX_IBREAK_SLOTS)
    {
        return foundation::StatusCode::OutOfRange;
    }
    shadow_debug_state_.ibreaka[slot] = static_cast<std::uint32_t>(instruction_address);
    shadow_debug_state_.ibreakenable |= (1U << slot);
    return foundation::Status::ok();
}

foundation::Status XtensaHardwareDebugUnit::clear_instruction_breakpoint(std::size_t slot) noexcept
{
    if (slot >= GBX_XTENSA_MAX_IBREAK_SLOTS)
    {
        return foundation::StatusCode::OutOfRange;
    }
    shadow_debug_state_.ibreaka[slot] = 0U;
    shadow_debug_state_.ibreakenable &= ~(1U << slot);
    return foundation::Status::ok();
}

foundation::Status XtensaHardwareDebugUnit::set_watchpoint(std::size_t slot, std::uintptr_t address,
                                                           std::size_t size_bytes,
                                                           WatchpointAccess access) noexcept
{
    if (slot >= GBX_XTENSA_MAX_DBREAK_SLOTS || size_bytes == 0U)
    {
        return foundation::StatusCode::OutOfRange;
    }
    shadow_debug_state_.dbreaka[slot] = static_cast<std::uint32_t>(address);
    shadow_debug_state_.dbreakc[slot] = static_cast<std::uint32_t>(access) | 0x3FU;
    return foundation::Status::ok();
}

foundation::Status XtensaHardwareDebugUnit::clear_watchpoint(std::size_t slot) noexcept
{
    if (slot >= GBX_XTENSA_MAX_DBREAK_SLOTS)
    {
        return foundation::StatusCode::OutOfRange;
    }
    shadow_debug_state_.dbreaka[slot] = 0U;
    shadow_debug_state_.dbreakc[slot] = 0U;
    return foundation::Status::ok();
}

void XtensaHardwareDebugUnit::clear_all_breakpoints_and_watchpoints() noexcept
{
    shadow_debug_state_ = GbxXtensaDebugState{};
}

foundation::Status XtensaHardwareDebugUnit::set_single_step_mode(bool enabled) noexcept
{
    shadow_debug_state_.icountlevel = enabled ? 1U : 0U;
    return foundation::Status::ok();
}

bool XtensaHardwareDebugUnit::query_and_clear_debug_trap(
    std::uint8_t core_id, HardwareDebugTrapReport& out_report) noexcept
{
    if (core_id >= kMaxSupportedCores || !trap_pending_[core_id])
    {
        return false;
    }
    out_report = latched_traps_[core_id];
    trap_pending_[core_id] = false;
    return true;
}

foundation::Status XtensaBinaryRelocator::apply_relocation(
    std::uint8_t* segment_writable_base, std::size_t segment_size_bytes, std::uintptr_t load_bias,
    std::uintptr_t resolved_symbol_address, const RelocationEntry& entry) const noexcept
{
    if (segment_writable_base == nullptr || entry.target_offset > segment_size_bytes ||
        sizeof(std::uint32_t) > (segment_size_bytes - entry.target_offset))
    {
        return foundation::StatusCode::OutOfRange;
    }
    std::uint32_t value = 0U;
    if (entry.relocation_type == kRelocNone)
    {
        return foundation::Status::ok();
    }
    if (entry.relocation_type == kRelocRelative)
    {
        value = static_cast<std::uint32_t>(load_bias + static_cast<std::uintptr_t>(entry.addend));
    }
    else if (entry.relocation_type == kReloc32 || entry.relocation_type == kRelocGlobDat ||
             entry.relocation_type == kRelocJmpSlot)
    {
        value = static_cast<std::uint32_t>(resolved_symbol_address +
                                           static_cast<std::uintptr_t>(entry.addend));
    }
    else
    {
        return foundation::StatusCode::UnsupportedRelocation;
    }
    std::memcpy(segment_writable_base + entry.target_offset, &value, sizeof(value));
    return foundation::Status::ok();
}

foundation::Status XtensaBinaryRelocator::apply_relocation_batch(
    std::uint8_t* segment_writable_base, std::size_t segment_size_bytes, std::uintptr_t load_bias,
    std::span<const RelocationEntry> entries, SymbolAddressResolver resolver) const noexcept
{
    for (const auto& entry : entries)
    {
        std::uintptr_t symAddr = 0U;
        if (entry.symbol_index != 0U && resolver)
        {
            const auto res = resolver(entry.symbol_index);
            if (!res.has_value())
            {
                return res.error();
            }
            symAddr = res.value();
        }
        const auto st =
            apply_relocation(segment_writable_base, segment_size_bytes, load_bias, symAddr, entry);
        if (!st.is_ok())
        {
            return st;
        }
    }
    return foundation::Status::ok();
}

} // namespace gbx::kernel::architecture::isa::xtensa
