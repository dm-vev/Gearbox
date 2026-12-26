/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   StorageMountService.hpp
 *
 * World1 storage mount daemon managing flash/SD volume mounts, USB mode
 * coordination, session directory layout, and mount-state events.
 *
 * Invariants:
 *   - Uses Layer 2 Api/ and Libraries/{Foundation,Coroutines} only.
 *   - Serializes mount/unmount transitions to protect open handles.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/HardwareIo/UsbModeClient.hpp"
#include "gbx/Api/HardwareIo/UsbOperatingMode.hpp"
#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/EventTopic.hpp"
#include "gbx/Api/Ipc/RpcServer.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Security/UserSessionKind.hpp"
#include "gbx/Api/Storage/Directory.hpp"
#include "gbx/Api/Storage/FileAttributes.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/Storage/SystemDirectories.hpp"
#include "gbx/Api/Storage/VolumeManager.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::environment::storage_mount_service {

struct UnmountBarrierTokenTag {};
using UnmountBarrierToken = foundation::StrongId<UnmountBarrierTokenTag, std::uint64_t>;

enum class SdMountPhase : std::uint8_t {
  CardAbsent = 0U,
  ProbingFileSystem = 1U,
  MountedReadWrite = 2U,
  MountedReadOnlyDegraded = 3U,
  DrainingForSafeUnmount = 4U,
  ExportedUsbMassStorage = 5U,
  SurpriseRemovedFenced = 6U,
};

struct MediaGenerationBroadcast {
  SdMountPhase phase{SdMountPhase::CardAbsent};
  api::storage::VolumeHealth health{api::storage::VolumeHealth::Unmounted};
  api::storage::MediaGeneration generation{};
  api::system::SecurityDomainId active_profile_domain{
      api::system::SecurityDomainId::default_user_domain()};
  bool usb_mass_storage_active{false};
  foundation::MonotonicTime timestamp{};
};

inline constexpr auto kMediaGenerationTopic =
    api::ipc::TypedEventTopic<MediaGenerationBroadcast, 1U, api::ipc::DeliveryQos::DropOldest,
                              api::ipc::RetainedStatePolicy::RetainLatestPerTopic>::
        from_name("gbx.storage.media_generation");

struct ActiveVolumePin {
  api::system::ProcessId holder_process_id{};
  api::storage::MediaGeneration pinned_generation{};
  foundation::StaticString<31U> reason_label{};
};

// World1 microSD hot-plug, `MediaGeneration` fencing, profile directory binding, and USB Mass
// Storage safe-unmount coordination daemon:
//   - Monitors `/sd` insertion, removal, and filesystem health transitions
//   - Increments `api::storage::MediaGeneration` monotonically on every mount or surprise removal
//     and broadcasts `MediaGenerationBroadcast` over `EventBusClient`
//   - Binds active `UserSessionKind` (`PrimaryOwnerSession`, `DecoyPlausibleDeniabilitySession`,
//     `GuestReadOnlySession`) to isolated `SessionProfileLayout` directory trees
//   - Coordinates drain barriers across open SD writers before handing `/sd` exclusively to
//     `UsbCMode::SdCardMassStorage` (vetoing export when `SessionIsolationPolicy` forbids it)
class StorageMountService {
 public:
  static constexpr std::size_t kMaxVolumePins = 16U;
  static constexpr std::string_view kServiceName = "gbx.env.storage_mount";

  StorageMountService() noexcept
      : event_loop_(frame_pool_),
        active_profile_layout_(api::storage::SessionProfileLayout::primary_user()) {}

  StorageMountService(const StorageMountService&) = delete;
  StorageMountService& operator=(const StorageMountService&) = delete;
  ~StorageMountService() noexcept = default;

  [[nodiscard]] api::system::EventLoop& event_loop() noexcept { return event_loop_; }
  [[nodiscard]] SdMountPhase mount_phase() const noexcept { return phase_; }
  [[nodiscard]] api::storage::VolumeHealth volume_health() const noexcept { return health_; }
  [[nodiscard]] api::storage::MediaGeneration current_generation() const noexcept {
    return generation_;
  }
  [[nodiscard]] const api::storage::SessionProfileLayout& active_profile_layout() const noexcept {
    return active_profile_layout_;
  }

  // Rebinds profile-scoped directories (`Notes`, `PersonalInfo`, `Media`, `Downloads`, `FlashConfig`)
  // whenever `SecurityVaultService` transitions between Primary, Decoy, Guest, or Locked sessions.
  [[nodiscard]] foundation::Status bind_user_session_profile(
      api::security::UserSessionKind session_kind) noexcept {
    session_kind_ = session_kind;
    const auto domain = api::security::SessionDomainMapper::to_security_domain(session_kind);
    switch (session_kind) {
      case api::security::UserSessionKind::Locked:
        active_profile_layout_ = api::storage::SessionProfileLayout::system_global();
        return foundation::Status::ok();
      case api::security::UserSessionKind::PrimaryOwnerSession:
        active_profile_layout_ = api::storage::SessionProfileLayout::primary_user();
        return foundation::Status::ok();
      case api::security::UserSessionKind::DecoyPlausibleDeniabilitySession: {
        const auto decoy_res =
            api::storage::SessionProfileLayout::isolated_profile(domain, "clean");
        if (!decoy_res.has_value()) {
          return decoy_res.error();
        }
        active_profile_layout_ = decoy_res.value();
        return foundation::Status::ok();
      }
      case api::security::UserSessionKind::GuestReadOnlySession: {
        const auto guest_res =
            api::storage::SessionProfileLayout::isolated_profile(domain, "guest");
        if (!guest_res.has_value()) {
          return guest_res.error();
        }
        active_profile_layout_ = guest_res.value();
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::InvalidArgument;
  }

  // Resolves a canonical `StandardDirectory` under the currently bound user session profile.
  [[nodiscard]] foundation::Expected<api::storage::Path> resolve_session_directory(
      api::storage::StandardDirectory directory) const noexcept {
    if (session_kind_ == api::security::UserSessionKind::Locked &&
        api::storage::SystemDirectories::is_profile_scoped(directory)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::AccessDenied});
    }
    return api::storage::SystemDirectories::resolve(directory, active_profile_layout_);
  }

  // Ensures the standard Gearbox6 `/sd/{apps,lib,sys,maps,notes,pim,books,media,games,downloads}`
  // directory skeleton exists on a newly mounted writable microSD card.
  [[nodiscard]] foundation::Status ensure_standard_sd_hierarchy() const noexcept {
    if (phase_ != SdMountPhase::MountedReadWrite) {
      return foundation::StatusCode::ReadOnlyFileSystem;
    }
    static constexpr std::array<api::storage::StandardDirectory, 10U> kSdDirs{{
        api::storage::StandardDirectory::Applications,
        api::storage::StandardDirectory::SharedLibraries,
        api::storage::StandardDirectory::SystemData,
        api::storage::StandardDirectory::OfflineMaps,
        api::storage::StandardDirectory::Notes,
        api::storage::StandardDirectory::PersonalInfo,
        api::storage::StandardDirectory::Books,
        api::storage::StandardDirectory::Media,
        api::storage::StandardDirectory::Games,
        api::storage::StandardDirectory::Downloads,
    }};
    for (const api::storage::StandardDirectory dir_enum : kSdDirs) {
      const auto resolved = resolve_session_directory(dir_enum);
      if (!resolved.has_value()) {
        return resolved.error();
      }
      const foundation::Status mkdir_st =
          api::storage::Directory::create_directories_recursive(resolved.value());
      if (!mkdir_st.is_ok()) {
        return mkdir_st;
      }
    }
    return foundation::Status::ok();
  }

  // Registers an active writer pin (e.g. active voice recording or GPX hike logger) that must drain
  // before safe unmount or USB Mass Storage handoff can proceed.
  [[nodiscard]] foundation::Status acquire_volume_pin(
      api::system::ProcessId holder_pid, std::string_view reason) noexcept {
    if (phase_ != SdMountPhase::MountedReadWrite &&
        phase_ != SdMountPhase::MountedReadOnlyDegraded) {
      return foundation::StatusCode::MediaRemoved;
    }
    for (auto& slot : active_pins_) {
      if (!slot.holder_process_id.is_valid()) {
        slot.holder_process_id = holder_pid;
        slot.pinned_generation = generation_;
        (void)slot.reason_label.assign(reason);
        ++pin_count_;
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::OutOfMemory;
  }

  void release_volume_pins_for_process(api::system::ProcessId holder_pid) noexcept {
    for (auto& slot : active_pins_) {
      if (slot.holder_process_id == holder_pid) {
        slot = ActiveVolumePin{};
        if (pin_count_ > 0U) {
          --pin_count_;
        }
      }
    }
  }

  [[nodiscard]] std::size_t active_pin_count() const noexcept { return pin_count_; }

  // Advances state on physical card insertion or remount completion, bumping `MediaGeneration`.
  [[nodiscard]] MediaGenerationBroadcast on_sd_mounted(
      api::storage::MediaGeneration kernel_generation,
      bool read_only_degraded,
      foundation::MonotonicTime now) noexcept {
    if (kernel_generation.is_valid() && kernel_generation.raw() > generation_.raw()) {
      generation_ = kernel_generation;
    } else {
      generation_ = api::storage::MediaGeneration{generation_.raw() + 1U};
    }
    phase_ = read_only_degraded ? SdMountPhase::MountedReadOnlyDegraded
                                : SdMountPhase::MountedReadWrite;
    health_ = read_only_degraded ? api::storage::VolumeHealth::ReadOnlyDegraded
                                 : api::storage::VolumeHealth::Healthy;
    return build_broadcast(now);
  }

  // Immediately fences all stale handles and invalidates pins when the card is pulled without eject.
  [[nodiscard]] MediaGenerationBroadcast on_sd_surprise_removed(
      foundation::MonotonicTime now) noexcept {
    generation_ = api::storage::MediaGeneration{generation_.raw() + 1U};
    phase_ = SdMountPhase::SurpriseRemovedFenced;
    health_ = api::storage::VolumeHealth::SurpriseRemoved;
    for (auto& slot : active_pins_) {
      slot = ActiveVolumePin{};
    }
    pin_count_ = 0U;
    return build_broadcast(now);
  }

  // Coordinates safe `/sd` unmount for physical card eject or USB Mass Storage PC export.
  [[nodiscard]] foundation::Expected<MediaGenerationBroadcast> begin_usb_mass_storage_handoff(
      foundation::MonotonicTime now,
      foundation::Deadline drain_deadline = foundation::Deadline::infinite()) noexcept {
    const auto policy = api::security::SessionDomainMapper::policy_for(session_kind_);
    if (!policy.allows_usb_mass_storage_export) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::AccessDenied});
    }
    if (phase_ == SdMountPhase::ExportedUsbMassStorage) {
      return build_broadcast(now);
    }
    if (pin_count_ > 0U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::Busy});
    }

    phase_ = SdMountPhase::DrainingForSafeUnmount;
    const foundation::Status eject_st =
        api::storage::VolumeManager::prepare_safe_sd_eject(drain_deadline);
    if (!eject_st.is_ok()) {
      phase_ = SdMountPhase::MountedReadWrite;
      return foundation::unexpected(eject_st);
    }

    generation_ = api::storage::MediaGeneration{generation_.raw() + 1U};
    phase_ = SdMountPhase::ExportedUsbMassStorage;
    health_ = api::storage::VolumeHealth::UsbMassStorageExported;
    return build_broadcast(now);
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<MediaGenerationBroadcast>>
  async_begin_usb_mass_storage_handoff(
      foundation::MonotonicTime now,
      foundation::Deadline drain_deadline = foundation::Deadline::infinite()) noexcept {
    co_await event_loop_.schedule();
    co_return begin_usb_mass_storage_handoff(now, drain_deadline);
  }

  // Reclaims `/sd` from USB Mass Storage, increments `MediaGeneration`, and triggers remount.
  [[nodiscard]] foundation::Expected<MediaGenerationBroadcast> complete_usb_mass_storage_return(
      foundation::MonotonicTime now) noexcept {
    const bool read_only =
        !api::security::SessionDomainMapper::policy_for(session_kind_).allows_sd_personal_data_write;
    const auto remount_res = api::storage::VolumeManager::remount_sd(read_only);
    if (!remount_res.has_value()) {
      phase_ = SdMountPhase::CardAbsent;
      health_ = api::storage::VolumeHealth::Unmounted;
      return foundation::unexpected(remount_res.error());
    }
    return on_sd_mounted(remount_res.value(), read_only, now);
  }

  [[nodiscard]] coroutines::Task<foundation::Status> run_service_loop(
      api::ipc::ServiceDirectory& directory,
      api::ipc::EventBusClient& event_bus) noexcept;

 private:
  [[nodiscard]] MediaGenerationBroadcast build_broadcast(
      foundation::MonotonicTime now) const noexcept {
    return MediaGenerationBroadcast{
        phase_,
        health_,
        generation_,
        active_profile_layout_.security_domain(),
        phase_ == SdMountPhase::ExportedUsbMassStorage,
        now,
    };
  }

  coroutines::CoroutineFramePool<128U, 32U, 256U, 16U, 512U, 8U> frame_pool_{};
  api::system::EventLoop event_loop_;

  SdMountPhase phase_{SdMountPhase::CardAbsent};
  api::storage::VolumeHealth health_{api::storage::VolumeHealth::Unmounted};
  api::storage::MediaGeneration generation_{1U};
  api::security::UserSessionKind session_kind_{
      api::security::UserSessionKind::PrimaryOwnerSession};
  api::storage::SessionProfileLayout active_profile_layout_{};

  std::array<ActiveVolumePin, kMaxVolumePins> active_pins_{};
  std::size_t pin_count_{0U};
};

}  // namespace gbx::environment::storage_mount_service
