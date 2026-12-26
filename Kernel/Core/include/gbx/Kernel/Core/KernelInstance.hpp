/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Core)
 * Module: GbxKernelCore
 * File:   KernelInstance.hpp
 *
 * Hardware-independent World0 microkernel coordinator. Binds a device variant
 * to memory management, scheduling, image loading, bootstrap IPC, and VFS,
 * using static member storage with zero dynamic kernel heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Devices/DeviceVariant.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/ImageLoader/DynamicLibraryRegistry.hpp"
#include "gbx/Kernel/ImageLoader/ImageLoader.hpp"
#include "gbx/Kernel/MemoryManagement/FlashXipCache.hpp"
#include "gbx/Kernel/MemoryManagement/MemoryManager.hpp"
#include "gbx/Kernel/Messaging/BootstrapEndpointTable.hpp"
#include "gbx/Kernel/ProcessManagement/CheckpointManager.hpp"
#include "gbx/Kernel/ProcessManagement/ExceptionDispatcher.hpp"
#include "gbx/Kernel/ProcessManagement/FutexTable.hpp"
#include "gbx/Kernel/ProcessManagement/Job.hpp"
#include "gbx/Kernel/ProcessManagement/Scheduler.hpp"
#include "gbx/Kernel/ProcessManagement/SystemCallDispatcher.hpp"
#include "gbx/Kernel/VirtualFileSystem/DirectoryEntryCache.hpp"
#include "gbx/Kernel/VirtualFileSystem/FileSystemDriver.hpp"
#include "gbx/Kernel/VirtualFileSystem/MountNamespace.hpp"
#include "gbx/Kernel/VirtualFileSystem/PathResolver.hpp"
#include "gbx/MemoryManagement/PhysicalFrameAllocator.hpp"

namespace gbx::kernel::core {

/// Static boot-time sizing parameters passed into KernelInstance construction.
struct KernelBootConfiguration {
  std::uint32_t flash_xip_partition_offset{0};
  std::size_t flash_xip_slot_count{140};
  std::size_t ram_frame_count{128};
  std::size_t active_cpu_cores{2};
};

/// Pure hardware-independent World0 Microkernel coordinator.
/// Binds an IDeviceVariant (IArchitectureRealization + HardwareInventory) to MemoryManagement,
/// ProcessManagement, ImageLoader, Messaging, and VirtualFileSystem, then spawns the initial
/// PID 1 bootstrap executable image (.gbx). Knows nothing about OS services or user applications.
class KernelInstance {
 public:
  explicit KernelInstance(devices::IDeviceVariant& device,
                          const KernelBootConfiguration& config = {}) noexcept
      : device_(device),
        config_(config),
        memory_manager_(psram_frames_, flash_xip_cache_,
                        device.architecture_realization().address_space_hardware()),
        scheduler_(device.architecture_realization().interrupt_controller(),
                   device.architecture_realization().thread_context(),
                   config.active_cpu_cores),
        futex_table_(scheduler_, device.architecture_realization().user_memory_access()),
        exception_dispatcher_(device.architecture_realization().thread_context(), &scheduler_),
        syscall_dispatcher_(scheduler_, memory_manager_, futex_table_,
                            device.architecture_realization().clock(),
                            device.architecture_realization().user_memory_access()),
        library_registry_(psram_frames_, flash_xip_cache_,
                          device.architecture_realization().binary_relocator()),
        image_loader_(psram_frames_, flash_xip_cache_,
                      device.architecture_realization().address_space_hardware(),
                      device.architecture_realization().binary_relocator(),
                      library_registry_),
        root_job_(1U, 1U, nullptr,
                  GbxJobPolicy{sizeof(GbxJobPolicy), ~static_cast<GbxCapabilityMask>(0ULL),
                               8U * 1024U * 1024U, 32U, 96U, 1024U, 1U, 0U}),
        root_mount_namespace_(2U, GBX_SECURITY_DOMAIN_SYSTEM, false),
        path_resolver_(directory_cache_) {}

  KernelInstance(const KernelInstance&) = delete;
  KernelInstance& operator=(const KernelInstance&) = delete;

  /// Initializes silicon, board hardware inventory, physical frame pools, Flash XIP cache,
  /// built-in VFS drivers, and World1 -> World0 Call Gate trampoline.
  [[nodiscard]] foundation::Status initialize() noexcept;

  /// Loads and launches the initial PID 1 bootstrap executable (.gbx) into World1, passing it the
  /// root bootstrap endpoint channel.
  [[nodiscard]] foundation::Expected<GbxProcessId> launch_bootstrap_image(
      std::span<const std::uint8_t> bootstrap_gbx_bytes) noexcept;

  [[nodiscard]] devices::IDeviceVariant& device() noexcept { return device_; }
  [[nodiscard]] const devices::IDeviceVariant& device() const noexcept { return device_; }
  [[nodiscard]] memory::MemoryManager& memory_manager() noexcept { return memory_manager_; }
  [[nodiscard]] memory::FlashXipCache& flash_xip_cache() noexcept { return flash_xip_cache_; }
  [[nodiscard]] process::Scheduler& scheduler() noexcept { return scheduler_; }
  [[nodiscard]] process::FutexTable& futex_table() noexcept { return futex_table_; }
  [[nodiscard]] process::ExceptionDispatcher& exception_dispatcher() noexcept {
    return exception_dispatcher_;
  }
  [[nodiscard]] process::SystemCallDispatcher& syscall_dispatcher() noexcept {
    return syscall_dispatcher_;
  }
  [[nodiscard]] loader::DynamicLibraryRegistry& library_registry() noexcept {
    return library_registry_;
  }
  [[nodiscard]] loader::ImageLoader& image_loader() noexcept { return image_loader_; }
  [[nodiscard]] messaging::BootstrapEndpointTable& bootstrap_endpoints() noexcept {
    return bootstrap_endpoints_;
  }
  [[nodiscard]] virtual_file_system::FileSystemDriverRegistry& vfs_drivers() noexcept {
    return vfs_drivers_;
  }
  [[nodiscard]] virtual_file_system::MountNamespace& root_mount_namespace() noexcept {
    return root_mount_namespace_;
  }
  [[nodiscard]] virtual_file_system::PathResolver<256>& path_resolver() noexcept {
    return path_resolver_;
  }
  [[nodiscard]] process::Job& root_job() noexcept { return root_job_; }

 private:
  devices::IDeviceVariant& device_;
  KernelBootConfiguration config_;
  gbx::memory::PhysicalFrameAllocator<128> psram_frames_{};
  memory::FlashXipCache flash_xip_cache_{};
  memory::MemoryManager memory_manager_;
  process::Scheduler scheduler_;
  process::FutexTable futex_table_;
  process::ExceptionDispatcher exception_dispatcher_;
  process::SystemCallDispatcher syscall_dispatcher_;
  loader::DynamicLibraryRegistry library_registry_;
  loader::ImageLoader image_loader_;
  messaging::BootstrapEndpointTable bootstrap_endpoints_{};
  virtual_file_system::FileSystemDriverRegistry vfs_drivers_{};
  process::Job root_job_;
  virtual_file_system::MountNamespace root_mount_namespace_;
  virtual_file_system::DirectoryEntryCache<256> directory_cache_{};
  virtual_file_system::PathResolver<256> path_resolver_;
};

}  // namespace gbx::kernel::core
