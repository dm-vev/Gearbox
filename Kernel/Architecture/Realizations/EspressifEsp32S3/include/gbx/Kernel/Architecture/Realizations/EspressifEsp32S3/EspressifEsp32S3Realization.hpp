/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (SoC Realization — Espressif ESP32-S3)
 * Module: GbxKernelArchitecture
 * File:   EspressifEsp32S3Realization.hpp
 *
 * Concrete ESP32-S3 SoC realization composing Isa::Xtensa with External Memory
 * MMU/PMS isolation, Interrupt Matrix, SysTimer/RTC wakeup, GDMA, dual-core
 * SMP shootdowns, guarded user-memory fixups, and the World0 call gate.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/FixedVector.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Kernel/Abi/Architecture/EspressifEsp32S3/Esp32S3SoC.h"
#include "gbx/Kernel/Architecture/ArchitectureRealization.hpp"
#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaIsaBackend.hpp"

namespace gbx::kernel::architecture::realizations::esp32s3
{

/// ESP32-S3 SoC-specific External Memory MMU (512 * 64 KB pages) + World0/World1 PMS Controller.
class Esp32S3MemoryProtectionController final : public IAddressSpaceHardware
{
public:
    [[nodiscard]] GbxMemoryGeometry memory_geometry() const noexcept override
    {
        return GbxMemoryGeometry{
            sizeof(GbxMemoryGeometry),
            GBX_ESP32S3_MMU_PAGE_SIZE_BYTES,
            GBX_ESP32S3_IROM_VIRTUAL_BASE,
            GBX_ESP32S3_DROM_VIRTUAL_BASE,
            128U,
            140U,
        };
    }

    [[nodiscard]] foundation::Status
    activate_mappings(std::uint32_t address_space_id,
                      std::span<const HardwareMappingDescriptor> mappings) noexcept override;
    [[nodiscard]] foundation::Status
    map_single_range(std::uint32_t address_space_id,
                     const HardwareMappingDescriptor& mapping) noexcept override;
    [[nodiscard]] foundation::Status
    unmap_single_range(std::uint32_t address_space_id, std::uintptr_t virtual_start,
                       std::uint32_t frame_count) noexcept override;
    [[nodiscard]] foundation::Status
    update_range_protection(std::uint32_t address_space_id, std::uintptr_t virtual_start,
                            std::uint32_t frame_count,
                            GbxMemoryProtection new_protection) noexcept override;
    [[nodiscard]] foundation::Status
    configure_world_protection(std::uint32_t address_space_id,
                               std::span<const WorldProtectionRegion> regions) noexcept override;
    [[nodiscard]] bool query_and_clear_protection_violation(
        std::uint8_t core_id, HardwareProtectionViolation& out_violation) noexcept override;
    [[nodiscard]] foundation::Status
    invalidate_address_space(std::uint32_t address_space_id) noexcept override;

    void synchronize_instruction_cache(std::uintptr_t start, std::size_t length) noexcept override;
    void synchronize_data_cache(std::uintptr_t start, std::size_t length) noexcept override;
    void invalidate_data_cache(std::uintptr_t start, std::size_t length) noexcept override;
    [[nodiscard]] MmuHardwareStatistics mmu_statistics() const noexcept override;

private:
    mutable foundation::SpinLock mmu_lock_{};
    std::uint32_t active_address_space_id_{0};
    MmuHardwareStatistics stats_{GBX_ESP32S3_MMU_TABLE_ENTRY_COUNT, 0U, 0U, 0U, 0ULL, 0ULL};
    std::array<HardwareProtectionViolation, GBX_ESP32S3_CPU_CORE_COUNT> latched_violations_{};
    std::array<bool, GBX_ESP32S3_CPU_CORE_COUNT> violation_pending_{};
};

/// ESP32-S3 Interrupt Matrix routing 99 peripheral sources across PRO_CPU (Core 0) & APP_CPU (Core
/// 1).
class Esp32S3InterruptMatrix final : public IInterruptController
{
public:
    [[nodiscard]] std::uint8_t current_core_id() const noexcept override;
    [[nodiscard]] SavedInterruptState disable_local_interrupts() noexcept override;
    void restore_local_interrupts(SavedInterruptState saved) noexcept override;
    [[nodiscard]] bool are_local_interrupts_enabled() const noexcept override;
    [[nodiscard]] bool in_interrupt_context() const noexcept override;

    void send_reschedule_interrupt(std::uint8_t target_core) noexcept override;
    void enter_idle_or_light_sleep(foundation::Deadline wakeup_deadline) noexcept override;

    [[nodiscard]] foundation::Status
    register_interrupt_handler(const HardwareInterruptRoute& route, InterruptServiceRoutine handler,
                               void* handler_context) noexcept override;
    [[nodiscard]] foundation::Status
    unregister_interrupt_handler(std::uint32_t peripheral_irq_source) noexcept override;
    [[nodiscard]] foundation::Status
    enable_interrupt(std::uint32_t peripheral_irq_source) noexcept override;
    [[nodiscard]] foundation::Status
    disable_interrupt(std::uint32_t peripheral_irq_source) noexcept override;
    [[nodiscard]] foundation::Status
    acknowledge_interrupt(std::uint32_t peripheral_irq_source) noexcept override;
    [[nodiscard]] foundation::Status
    trigger_virtual_interrupt(std::uint32_t peripheral_irq_source) noexcept override;
};

/// ESP32-S3 52-bit 16 MHz SysTimer + RTC Timer / EXT0 / EXT1 Light & Deep Sleep wakeup controller.
class Esp32S3ClockController final : public IArchitectureClock
{
public:
    [[nodiscard]] foundation::MonotonicTime monotonic_now() const noexcept override;
    [[nodiscard]] foundation::MonotonicTime boottime_now() const noexcept override;
    [[nodiscard]] GbxWallTime wall_clock_utc() const noexcept override;
    [[nodiscard]] foundation::Status
    set_wall_clock_utc(const GbxWallTime& new_time) noexcept override;
    void arm_tickless_timer(foundation::Deadline next_deadline,
                            bool allow_sleep_wakeup) noexcept override;
    void cancel_tickless_timer() noexcept override;

    [[nodiscard]] std::uint32_t cpu_frequency_hz() const noexcept override
    {
        return current_cpu_hz_;
    }
    [[nodiscard]] foundation::Status
    set_cpu_frequency_hz(std::uint32_t target_hz) noexcept override;
    void busy_delay_microseconds(std::uint32_t microseconds) const noexcept override;

    [[nodiscard]] foundation::Status
    configure_rtc_wakeup(const RtcWakeupConfiguration& wakeup_config) noexcept override;
    [[nodiscard]] RtcWakeupReport last_wakeup_report() const noexcept override
    {
        return last_wakeup_;
    }
    [[nodiscard]] foundation::Expected<std::uint32_t>
    calibrate_rtc_slow_oscillator() noexcept override;

private:
    std::uint32_t current_cpu_hz_{GBX_ESP32S3_DEFAULT_CPU_HZ};
    RtcWakeupConfiguration active_wakeup_config_{};
    RtcWakeupReport last_wakeup_{};
};

/// ESP32-S3 5-channel GDMA + External PSRAM EDMA alignment & DCACHE writeback/invalidate manager.
class Esp32S3GdmaController final : public IDmaHardware
{
public:
    [[nodiscard]] DmaConstraints constraints() const noexcept override
    {
        return DmaConstraints{
            GBX_ESP32S3_GDMA_PSRAM_ALIGNMENT_BYTES,
            GBX_ESP32S3_GDMA_MAX_DESCRIPTOR_BYTES,
            GBX_ESP32S3_GDMA_CHANNEL_COUNT,
            /*requires_internal_sram_descriptors=*/true,
            /*supports_external_ram_payload=*/true,
        };
    }
    [[nodiscard]] std::size_t data_cache_line_bytes() const noexcept override
    {
        return GBX_ESP32S3_DCACHE_LINE_BYTES;
    }

    [[nodiscard]] foundation::Expected<HardwareDmaChannelId>
    allocate_channel(DmaPeripheralSelect peripheral, DmaDirection direction) noexcept override;
    [[nodiscard]] foundation::Status
    release_channel(HardwareDmaChannelId channel_id) noexcept override;
    [[nodiscard]] foundation::Expected<std::size_t> build_physical_scatter_list(
        std::uintptr_t virtual_address, std::size_t length_bytes,
        std::span<PhysicalScatterSegment> out_segments) const noexcept override;
    void prepare_for_dma(std::uintptr_t virtual_address, std::size_t length_bytes,
                         DmaDirection direction) noexcept override;
    void complete_after_dma(std::uintptr_t virtual_address, std::size_t length_bytes,
                            DmaDirection direction) noexcept override;

private:
    std::uint8_t allocated_channel_bitmap_{0};
};

/// ESP32-S3 Dual-Core SMP coordinator using SYSTEM_CPU_INTR_FROM_CPU_n cross-core interrupts,
/// MMU/ICACHE shootdown barriers, and IRAM Core 1 parking during internal SPI Flash operations.
class Esp32S3SmpCoordinator final : public ISmpCoordinator
{
public:
    [[nodiscard]] std::uint32_t online_core_count() const noexcept override
    {
        return online_cores_.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool is_core_online(std::uint8_t core_id) const noexcept override
    {
        return core_id < GBX_ESP32S3_CPU_CORE_COUNT &&
               ((online_core_mask_.load(std::memory_order_acquire) & (1U << core_id)) != 0U);
    }
    [[nodiscard]] foundation::Status boot_secondary_core(std::uint8_t core_id,
                                                         SecondaryCoreEntryFn entry_fn,
                                                         std::uintptr_t stack_top,
                                                         std::uintptr_t argument) noexcept override;
    [[nodiscard]] foundation::Status
    call_sync_on_core(std::uint8_t target_core,
                      foundation::FunctionView<void()> fn) noexcept override;
    [[nodiscard]] foundation::Status
    broadcast_sync_other_cores(foundation::FunctionView<void()> fn) noexcept override;
    [[nodiscard]] foundation::Status
    execute_shootdown(CoreAffinityBitMask target_cores,
                      const SmpShootdownRequest& request) noexcept override;
    [[nodiscard]] foundation::Status park_other_cores_for_flash_write() noexcept override;
    void resume_parked_cores() noexcept override;
    [[nodiscard]] SmpCoordinatorStatistics statistics() const noexcept override { return stats_; }

private:
    std::atomic<std::uint32_t> online_cores_{1U};
    std::atomic<std::uint32_t> online_core_mask_{1U};
    std::atomic<bool> flash_park_active_{false};
    SmpCoordinatorStatistics stats_{};
};

/// ESP32-S3 World1 -> World0 guarded user-pointer access & exception fixup table.
class Esp32S3UserMemoryAccess final : public IUserMemoryAccess
{
public:
    static constexpr std::size_t kMaxFixupEntries = 16;

    [[nodiscard]] foundation::Status
    validate_user_range(std::uintptr_t user_address, std::size_t length,
                        bool require_writable) const noexcept override;
    [[nodiscard]] foundation::Status copy_from_user(void* kernel_dst, std::uintptr_t user_src,
                                                    std::size_t length) const noexcept override;
    [[nodiscard]] foundation::Status copy_to_user(std::uintptr_t user_dst, const void* kernel_src,
                                                  std::size_t length) const noexcept override;
    [[nodiscard]] foundation::Status
    copy_utf8_string_from_user(char* kernel_dst, std::size_t kernel_dst_capacity,
                               std::uintptr_t user_src,
                               std::size_t& out_copied_bytes) const noexcept override;
    [[nodiscard]] foundation::Status zero_user_memory(std::uintptr_t user_dst,
                                                      std::size_t length) const noexcept override;
    [[nodiscard]] foundation::Status
    atomic_load_user_u32(std::uintptr_t user_addr,
                         std::uint32_t& out_value) const noexcept override;
    [[nodiscard]] foundation::Status
    atomic_store_user_u32(std::uintptr_t user_addr, std::uint32_t value) const noexcept override;
    [[nodiscard]] foundation::Status
    atomic_compare_exchange_user_u32(std::uintptr_t user_addr, std::uint32_t& inout_expected,
                                     std::uint32_t desired) const noexcept override;
    [[nodiscard]] foundation::Status
    register_fault_fixup_entries(std::span<const UserAccessFixupEntry> entries) noexcept override;
    [[nodiscard]] bool resolve_fault_fixup(std::uintptr_t faulting_kernel_pc,
                                           std::uintptr_t& out_recovery_pc,
                                           std::int32_t& out_status_raw) const noexcept override;

private:
    foundation::FixedVector<UserAccessFixupEntry, kMaxFixupEntries> fixup_table_{};
};

/// ESP32-S3 World Controller IRAM Call Gate (ENTRY 1..14) bridging World1 -> World0.
class Esp32S3WorldCallGateTrampoline final : public ISystemCallTrampoline
{
public:
    [[nodiscard]] foundation::Status install_call_gate(KernelDispatchFn dispatch_fn,
                                                       void* dispatcher_ctx) noexcept override;
    [[nodiscard]] GbxSystemCallTableV1 export_user_table() const noexcept override;
    [[nodiscard]] std::uintptr_t call_gate_iram_entry() const noexcept override;
    [[nodiscard]] PrivilegeLevel active_world_on_core(std::uint8_t core_id) const noexcept override;
    void prepare_return_to_user_world(std::uintptr_t target_user_pc) noexcept override;

private:
    static GbxStatus InvokeCallGate(void* gate_context, const GbxSystemCallFrame* frame,
                                    std::uintptr_t* out_value0,
                                    std::uintptr_t* out_value1) noexcept;

    KernelDispatchFn dispatch_fn_{nullptr};
    void* dispatcher_ctx_{nullptr};
    std::array<PrivilegeLevel, GBX_ESP32S3_CPU_CORE_COUNT> core_world_{PrivilegeLevel::Kernel,
                                                                       PrivilegeLevel::Kernel};
};

/// Concrete Architecture Realization for Espressif ESP32-S3 SoC.
/// Composes Isa::Xtensa with MMU/PMS, Interrupt Matrix, SysTimer/RTC, GDMA, SMP shootdowns,
/// user-memory fixups, and the World Controller call gate. Board-agnostic by contract.
class EspressifEsp32S3Realization final : public IArchitectureRealization
{
public:
    [[nodiscard]] std::string_view soc_name() const noexcept override
    {
        return "Espressif ESP32-S3";
    }
    [[nodiscard]] ArchitectureDescriptor descriptor() const noexcept override;
    [[nodiscard]] SystemResetCause last_reset_cause() const noexcept override;
    [[nodiscard]] foundation::Status initialize_early_silicon() noexcept override;

    [[nodiscard]] IThreadContextBackend& thread_context() noexcept override
    {
        return xtensa_context_;
    }
    [[nodiscard]] IAddressSpaceHardware& address_space_hardware() noexcept override
    {
        return memory_protection_;
    }
    [[nodiscard]] IInterruptController& interrupt_controller() noexcept override
    {
        return interrupt_matrix_;
    }
    [[nodiscard]] IArchitectureClock& clock() noexcept override { return clock_; }
    [[nodiscard]] IDmaHardware& dma_hardware() noexcept override { return gdma_; }
    [[nodiscard]] ICoprocessorContext& coprocessor_context() noexcept override
    {
        return xtensa_coprocessor_;
    }
    [[nodiscard]] IHardwareDebug& hardware_debug() noexcept override { return xtensa_debug_; }
    [[nodiscard]] ISmpCoordinator& smp_coordinator() noexcept override { return smp_coordinator_; }
    [[nodiscard]] IUserMemoryAccess& user_memory_access() noexcept override
    {
        return user_memory_access_;
    }
    [[nodiscard]] ISystemCallTrampoline& syscall_trampoline() noexcept override
    {
        return world_call_gate_;
    }
    [[nodiscard]] const IBinaryRelocator& binary_relocator() const noexcept override
    {
        return xtensa_relocator_;
    }

    [[noreturn]] void
    trigger_software_reset(bool enter_rom_download_mode = false) noexcept override;

private:
    isa::xtensa::XtensaThreadContextBackend xtensa_context_{};
    isa::xtensa::XtensaCoprocessorContext xtensa_coprocessor_{};
    isa::xtensa::XtensaHardwareDebugUnit xtensa_debug_{};
    isa::xtensa::XtensaBinaryRelocator xtensa_relocator_{};
    Esp32S3MemoryProtectionController memory_protection_{};
    Esp32S3InterruptMatrix interrupt_matrix_{};
    Esp32S3ClockController clock_{};
    Esp32S3GdmaController gdma_{};
    Esp32S3SmpCoordinator smp_coordinator_{};
    Esp32S3UserMemoryAccess user_memory_access_{};
    Esp32S3WorldCallGateTrampoline world_call_gate_{};
};

} // namespace gbx::kernel::architecture::realizations::esp32s3
