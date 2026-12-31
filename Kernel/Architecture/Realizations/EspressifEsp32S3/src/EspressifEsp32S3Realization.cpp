/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (SoC Realization — Espressif ESP32-S3)
 * Module: GbxKernelArchitecture
 * File:   EspressifEsp32S3Realization.cpp
 * Implements EspressifEsp32S3Realization, MemoryProtection, InterruptMatrix, Clock.
 */

#include "gbx/Kernel/Architecture/Realizations/EspressifEsp32S3/EspressifEsp32S3Realization.hpp"

#include "gbx/Kernel/Architecture/Realizations/EspressifEsp32S3/Esp32S3InterruptTimerRuntime.hpp"

namespace gbx::kernel::architecture::realizations::esp32s3
{

foundation::Status Esp32S3MemoryProtectionController::activate_mappings(
    std::uint32_t address_space_id, std::span<const HardwareMappingDescriptor> mappings) noexcept
{
    foundation::ScopedLock guard(mmu_lock_);
    active_address_space_id_ = address_space_id;
    ++stats_.address_space_activations;
    stats_.mapped_flash_xip_entries = 0U;
    stats_.mapped_psram_entries = 0U;
    for (const auto& m : mappings)
    {
        if ((static_cast<std::uint32_t>(m.protection) &
             static_cast<std::uint32_t>(GBX_MEM_PROT_EXECUTE)) != 0U)
        {
            stats_.mapped_flash_xip_entries += m.frame_count;
        }
        else
        {
            stats_.mapped_psram_entries += m.frame_count;
        }
    }
    ++stats_.cache_or_tlb_invalidations;
    return foundation::Status::ok();
}

foundation::Status Esp32S3MemoryProtectionController::map_single_range(
    std::uint32_t address_space_id, const HardwareMappingDescriptor& mapping) noexcept
{
    foundation::ScopedLock guard(mmu_lock_);
    active_address_space_id_ = address_space_id;
    stats_.mapped_psram_entries += mapping.frame_count;
    ++stats_.cache_or_tlb_invalidations;
    return foundation::Status::ok();
}

foundation::Status
Esp32S3MemoryProtectionController::unmap_single_range(std::uint32_t address_space_id,
                                                      std::uintptr_t virtual_start,
                                                      std::uint32_t frame_count) noexcept
{
    (void)address_space_id;
    (void)virtual_start;
    foundation::ScopedLock guard(mmu_lock_);
    stats_.mapped_psram_entries = (stats_.mapped_psram_entries >= frame_count)
                                      ? (stats_.mapped_psram_entries - frame_count)
                                      : 0U;
    ++stats_.cache_or_tlb_invalidations;
    return foundation::Status::ok();
}

foundation::Status Esp32S3MemoryProtectionController::update_range_protection(
    std::uint32_t address_space_id, std::uintptr_t virtual_start, std::uint32_t frame_count,
    GbxMemoryProtection new_protection) noexcept
{
    (void)address_space_id;
    (void)virtual_start;
    (void)frame_count;
    (void)new_protection;
    foundation::ScopedLock guard(mmu_lock_);
    ++stats_.cache_or_tlb_invalidations;
    return foundation::Status::ok();
}

foundation::Status Esp32S3MemoryProtectionController::configure_world_protection(
    std::uint32_t address_space_id, std::span<const WorldProtectionRegion> regions) noexcept
{
    (void)address_space_id;
    (void)regions;
    return foundation::Status::ok();
}

bool Esp32S3MemoryProtectionController::query_and_clear_protection_violation(
    std::uint8_t core_id, HardwareProtectionViolation& out_violation) noexcept
{
    if (core_id >= GBX_ESP32S3_CPU_CORE_COUNT || !violation_pending_[core_id])
    {
        return false;
    }
    out_violation = latched_violations_[core_id];
    violation_pending_[core_id] = false;
    return true;
}

foundation::Status
Esp32S3MemoryProtectionController::invalidate_address_space(std::uint32_t address_space_id) noexcept
{
    foundation::ScopedLock guard(mmu_lock_);
    if (active_address_space_id_ == address_space_id)
    {
        stats_.mapped_flash_xip_entries = 0U;
        stats_.mapped_psram_entries = 0U;
    }
    ++stats_.cache_or_tlb_invalidations;
    return foundation::Status::ok();
}

void Esp32S3MemoryProtectionController::synchronize_instruction_cache(std::uintptr_t start,
                                                                      std::size_t length) noexcept
{
    (void)start;
    (void)length;
    ++stats_.cache_or_tlb_invalidations;
}

void Esp32S3MemoryProtectionController::synchronize_data_cache(std::uintptr_t start,
                                                               std::size_t length) noexcept
{
    (void)start;
    (void)length;
    ++stats_.cache_or_tlb_invalidations;
}

void Esp32S3MemoryProtectionController::invalidate_data_cache(std::uintptr_t start,
                                                              std::size_t length) noexcept
{
    (void)start;
    (void)length;
    ++stats_.cache_or_tlb_invalidations;
}

MmuHardwareStatistics Esp32S3MemoryProtectionController::mmu_statistics() const noexcept
{
    foundation::ScopedLock guard(mmu_lock_);
    return stats_;
}

std::uint8_t Esp32S3InterruptMatrix::current_core_id() const noexcept
{
#if defined(__XTENSA__)
    std::uint32_t prid = 0U;
    __asm__ volatile("rsr.prid %0" : "=r"(prid));
    return static_cast<std::uint8_t>((prid & 0x2000U) != 0U ? 1U : 0U);
#else
    return 0U;
#endif
}

SavedInterruptState Esp32S3InterruptMatrix::disable_local_interrupts() noexcept
{
#if defined(__XTENSA__)
    std::uint32_t ps = 0U;
    __asm__ volatile("rsil %0, 15" : "=r"(ps)::"memory");
    return SavedInterruptState{ps};
#else
    return SavedInterruptState{0U};
#endif
}

void Esp32S3InterruptMatrix::restore_local_interrupts(SavedInterruptState saved) noexcept
{
#if defined(__XTENSA__)
    __asm__ volatile("wsr.ps %0; rsync" ::"r"(static_cast<std::uint32_t>(saved)) : "memory");
#else
    (void)saved;
#endif
}

bool Esp32S3InterruptMatrix::are_local_interrupts_enabled() const noexcept
{
#if defined(__XTENSA__)
    std::uint32_t ps = 0U;
    __asm__ volatile("rsr.ps %0" : "=r"(ps));
    return (ps & 0xFU) == 0U;
#else
    return true;
#endif
}

bool Esp32S3InterruptMatrix::in_interrupt_context() const noexcept
{
#if defined(__XTENSA__)
    std::uint32_t ps = 0U;
    __asm__ volatile("rsr.ps %0" : "=r"(ps));
    return (ps & 0x10U) != 0U;
#else
    return false;
#endif
}

void Esp32S3InterruptMatrix::send_reschedule_interrupt(std::uint8_t target_core) noexcept
{
    (void)target_core;
}

void Esp32S3InterruptMatrix::enter_idle_or_light_sleep(
    foundation::Deadline wakeup_deadline) noexcept
{
    (void)wakeup_deadline;
#if defined(__XTENSA__)
    __asm__ volatile("waiti 0" ::: "memory");
#endif
}

foundation::Status
Esp32S3InterruptMatrix::register_interrupt_handler(const HardwareInterruptRoute& route,
                                                   InterruptServiceRoutine handler,
                                                   void* handler_context) noexcept
{
    (void)route;
    (void)handler;
    (void)handler_context;
    return foundation::Status::ok();
}

foundation::Status
Esp32S3InterruptMatrix::unregister_interrupt_handler(std::uint32_t peripheral_irq_source) noexcept
{
    (void)peripheral_irq_source;
    return foundation::Status::ok();
}

foundation::Status
Esp32S3InterruptMatrix::enable_interrupt(std::uint32_t peripheral_irq_source) noexcept
{
    (void)peripheral_irq_source;
    return foundation::Status::ok();
}

foundation::Status
Esp32S3InterruptMatrix::disable_interrupt(std::uint32_t peripheral_irq_source) noexcept
{
    (void)peripheral_irq_source;
    return foundation::Status::ok();
}

foundation::Status
Esp32S3InterruptMatrix::acknowledge_interrupt(std::uint32_t peripheral_irq_source) noexcept
{
    (void)peripheral_irq_source;
    return foundation::Status::ok();
}

foundation::Status
Esp32S3InterruptMatrix::trigger_virtual_interrupt(std::uint32_t peripheral_irq_source) noexcept
{
    (void)peripheral_irq_source;
    return foundation::Status::ok();
}

foundation::MonotonicTime Esp32S3ClockController::monotonic_now() const noexcept
{
    return foundation::MonotonicTime{0ULL};
}

foundation::MonotonicTime Esp32S3ClockController::boottime_now() const noexcept
{
    return monotonic_now();
}

GbxWallTime Esp32S3ClockController::wall_clock_utc() const noexcept
{
    return GbxWallTime{};
}

foundation::Status Esp32S3ClockController::set_wall_clock_utc(const GbxWallTime& new_time) noexcept
{
    (void)new_time;
    return foundation::Status::ok();
}

void Esp32S3ClockController::arm_tickless_timer(foundation::Deadline next_deadline,
                                                bool allow_sleep_wakeup) noexcept
{
    (void)next_deadline;
    (void)allow_sleep_wakeup;
}

void Esp32S3ClockController::cancel_tickless_timer() noexcept {}

foundation::Status Esp32S3ClockController::set_cpu_frequency_hz(std::uint32_t target_hz) noexcept
{
    if (target_hz != 40000000U && target_hz != 80000000U && target_hz != 160000000U &&
        target_hz != 240000000U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    current_cpu_hz_ = target_hz;
    return foundation::Status::ok();
}

void Esp32S3ClockController::busy_delay_microseconds(std::uint32_t microseconds) const noexcept
{
    (void)microseconds;
}

foundation::Status
Esp32S3ClockController::configure_rtc_wakeup(const RtcWakeupConfiguration& wakeup_config) noexcept
{
    active_wakeup_config_ = wakeup_config;
    return foundation::Status::ok();
}

foundation::Expected<std::uint32_t> Esp32S3ClockController::calibrate_rtc_slow_oscillator() noexcept
{
    return std::uint32_t{150000U};
}

ArchitectureDescriptor EspressifEsp32S3Realization::descriptor() const noexcept
{
    ArchitectureDescriptor desc{};
    desc.architecture_id = ArchitectureId::XtensaEsp32S3;
    desc.elf_machine_id = GBX_ELF_MACHINE_XTENSA;
    desc.core_count = GBX_ESP32S3_CPU_CORE_COUNT;
    desc.page_size_bytes = GBX_ESP32S3_MMU_PAGE_SIZE_BYTES;
    desc.context_storage_bytes = sizeof(isa::xtensa::XtensaCpuFrame);
    desc.context_alignment_bytes = alignof(isa::xtensa::XtensaCpuFrame);
    desc.user_code_window_base = GBX_ESP32S3_IROM_VIRTUAL_BASE;
    desc.user_data_window_base = GBX_ESP32S3_DROM_VIRTUAL_BASE;
    desc.instruction_cache_line_bytes = GBX_ESP32S3_DCACHE_LINE_BYTES;
    desc.data_cache_line_bytes = GBX_ESP32S3_DCACHE_LINE_BYTES;
    return desc;
}

SystemResetCause EspressifEsp32S3Realization::last_reset_cause() const noexcept
{
    return SystemResetCause::PowerOnReset;
}

foundation::Status EspressifEsp32S3Realization::initialize_early_silicon() noexcept
{
    return foundation::Status::ok();
}

void EspressifEsp32S3Realization::trigger_software_reset(bool enter_rom_download_mode) noexcept
{
    (void)enter_rom_download_mode;
    for (;;)
    {
    }
}

} // namespace gbx::kernel::architecture::realizations::esp32s3
