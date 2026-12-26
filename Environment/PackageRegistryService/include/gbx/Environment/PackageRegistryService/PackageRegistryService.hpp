/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   PackageRegistryService.hpp
 *
 * World1 package registry daemon managing installed package manifests,
 * capability grants, intent filters, and application launch records.
 *
 * Invariants:
 *   - Uses Layer 2 Api/ and Libraries/{Foundation,Coroutines} only.
 *   - Bounded package catalog with atomic metadata persistence.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Application/PackageManifest.hpp"
#include "gbx/Api/Application/PackageRegistryClient.hpp"
#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/RpcServer.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Security/DigitalSignature.hpp"
#include "gbx/Api/Security/HashDigest.hpp"
#include "gbx/Api/Storage/Directory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::environment::package_registry_service {

// Compact `<= 448`-byte catalog slot storing `PackageCatalogSummary`, short binary path,
// SHA-256 digest, and crash-quarantine telemetry so 64 installed packages occupy ~28 KB instead of
// ~344 KB (keeping `sizeof(PackageRegistryService)` comfortably within a 192 KB daemon quota).
struct CatalogPackageSlot {
  static constexpr std::size_t kMaxBinaryPathBytes = 95U;
  static constexpr std::size_t kMaxMinidumpPathBytes = 79U;

  bool occupied{false};
  std::uint64_t lru_touch_generation{0ULL};
  api::application::PackageCatalogSummary summary{};
  foundation::StaticString<kMaxBinaryPathBytes> binary_path{};
  std::array<std::uint8_t, 32U> sha256_digest{};
  std::uint32_t main_thread_stack_bytes{16U * 1024U};
  std::uint32_t last_exception_cause{0U};
  foundation::MonotonicTime last_fault_timestamp{};
  foundation::StaticString<kMaxMinidumpPathBytes> latest_minidump_path{};

  [[nodiscard]] api::application::PackageQuarantineState quarantine_state() const noexcept {
    api::application::PackageQuarantineState q{};
    q.is_quarantined = summary.is_quarantined;
    q.consecutive_crash_count = summary.consecutive_crash_count;
    q.last_exception_cause = last_exception_cause;
    q.last_fault_timestamp = last_fault_timestamp;
    if (!latest_minidump_path.empty()) {
      if (const auto p = api::storage::Path::parse_normalized(latest_minidump_path.view());
          p.has_value()) {
        q.latest_minidump_path = p.value();
      }
    }
    return q;
  }

  void populate_installed_info(api::application::InstalledPackageInfo& out) const noexcept {
    out = api::application::InstalledPackageInfo{};
    out.manifest.app_id = summary.app_id;
    out.manifest.display_title_en = summary.display_title_en;
    out.manifest.display_title_ru = summary.display_title_ru;
    out.manifest.version = summary.version;
    out.manifest.kind = summary.kind;
    out.manifest.category = summary.category;
    out.manifest.launcher_shortcut_key = summary.launcher_shortcut_key;
    out.manifest.psram_quota_bytes = summary.psram_quota_bytes;
    out.manifest.main_thread_stack_bytes = main_thread_stack_bytes;
    out.manifest.supports_checkpoint = summary.supports_checkpoint;
    out.manifest.prefer_flash_xip = summary.prefer_flash_xip;
    out.manifest.sensitive_display_surface = summary.sensitive_display_surface;
    out.manifest.requested_capabilities = summary.requested_capabilities;
    if (const auto bp = api::storage::Path::parse_normalized(binary_path.view()); bp.has_value()) {
      out.binary_path = bp.value();
    }
    out.image_size_bytes = summary.image_size_bytes;
    out.sha256_digest = sha256_digest;
    out.signature_status = summary.signature_status;
    out.xip_residency = summary.xip_residency;
    out.quarantine = quarantine_state();
  }
};

struct CatalogSharedLibrarySlot {
  bool occupied{false};
  std::uint64_t lru_touch_generation{0ULL};
  api::application::InstalledSharedLibraryInfo info{};
};

// World1 `.gbx` Application & `.gbdl` Dynamic Library Catalog, Ed25519 Signature Verifier,
// Internal Flash XIP Cache Manager, and 3-Strike Crash-Loop Quarantine daemon
// (`gbx.app.package_registry`):
//   - Indexes `/sd/apps/<app_id>/app.gbx` packages and `/sd/lib/*.gbdl` shared platform libraries
//   - Verifies SHA-256 digests, Ed25519 package signatures against the system root key and
//     user-trusted developer keyring, and `PackageManifest` capability scope invariants
//   - Arbitrates the ~8.8 MB Internal Flash XIP module cache partition (`0x720000 - 0xFFFFFF`),
//     supporting explicit pinning (`PinnedInFlashXip`) and deterministic LRU eviction of unpinned
//     `CachedLruInFlash` modules to keep 8 MB External PSRAM free for maps, buffers, and emulators
//   - Enforces automatic 3-strike crash-loop quarantine when a World1 application repeatedly faults
class PackageRegistryService {
 public:
  static constexpr std::size_t kMaxInstalledPackages = 64U;
  static constexpr std::size_t kMaxSharedLibraries = 32U;
  static constexpr std::size_t kMaxUserTrustedSigners = 8U;
  static constexpr std::uint32_t kDefaultFlashXipPartitionBytes = 8'847'360U;  // ~8.44 MB
  static constexpr std::uint32_t kMaxSingleFlashXipModuleBytes = 2'097'152U;   // 2 MB single-slot cap
  static constexpr std::string_view kServiceName = api::application::kPackageRegistryServiceName;

  explicit PackageRegistryService(
      std::uint32_t flash_xip_partition_bytes = kDefaultFlashXipPartitionBytes) noexcept
      : event_loop_(frame_pool_), xip_partition_capacity_bytes_(flash_xip_partition_bytes) {}

  PackageRegistryService(const PackageRegistryService&) = delete;
  PackageRegistryService& operator=(const PackageRegistryService&) = delete;
  ~PackageRegistryService() noexcept = default;

  [[nodiscard]] api::system::EventLoop& event_loop() noexcept { return event_loop_; }
  [[nodiscard]] std::size_t installed_package_count() const noexcept { return package_count_; }
  [[nodiscard]] std::size_t shared_library_count() const noexcept { return library_count_; }
  [[nodiscard]] bool allows_unsigned_development_packages() const noexcept {
    return allow_unsigned_dev_;
  }
  [[nodiscard]] std::uint64_t catalog_generation() const noexcept { return catalog_generation_; }

  // Configures the immutable system Ed25519 verification public key (fail-closed by default:
  // unsigned development packages remain rejected unless explicitly opted in).
  void configure_trust_policy(const api::security::Ed25519PublicKey& system_root_public_key,
                              bool allow_unsigned_development_packages = false) noexcept {
    system_root_key_ = system_root_public_key;
    allow_unsigned_dev_ = allow_unsigned_development_packages;
  }

  // Explicit privileged opt-in requiring `ServiceCapability::PackageAdmin` to allow unsigned
  // development `.gbx` packages.
  [[nodiscard]] foundation::Status set_allow_unsigned_development_packages(
      bool enable_unsigned_dev,
      api::application::ServiceCapabilityMask caller_capabilities) noexcept {
    if (!caller_capabilities.has(api::application::ServiceCapability::PackageAdmin)) {
      return foundation::StatusCode::AccessDenied;
    }
    allow_unsigned_dev_ = enable_unsigned_dev;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status add_user_trusted_signer(
      const api::security::Ed25519PublicKey& developer_public_key) noexcept {
    if (developer_public_key.is_zero()) {
      return foundation::StatusCode::InvalidArgument;
    }
    for (std::size_t i = 0U; i < trusted_signer_count_; ++i) {
      if (user_trusted_signers_[i] == developer_public_key) {
        return foundation::Status::ok();
      }
    }
    if (trusted_signer_count_ >= kMaxUserTrustedSigners) {
      return foundation::StatusCode::QuotaExceeded;
    }
    user_trusted_signers_[trusted_signer_count_++] = developer_public_key;
    return foundation::Status::ok();
  }

  // Cryptographically verifies an image digest/payload against `signer_key` + `signature` and
  // classifies its `PackageSignatureStatus`.
  [[nodiscard]] api::application::PackageSignatureStatus evaluate_package_signature(
      std::span<const std::uint8_t> signed_payload,
      const foundation::Optional<api::security::Ed25519PublicKey>& signer_key,
      const foundation::Optional<api::security::Ed25519Signature>& signature) const noexcept {
    if (!signer_key.has_value() || !signature.has_value()) {
      return allow_unsigned_dev_
                 ? api::application::PackageSignatureStatus::UnsignedDevelopment
                 : api::application::PackageSignatureStatus::UntrustedSignerKey;
    }
    const foundation::Status verify_st =
        api::security::Ed25519::verify(signer_key.value(), signed_payload, signature.value());
    if (!verify_st.is_ok()) {
      return api::application::PackageSignatureStatus::SignatureMismatchCorrupt;
    }
    if (!system_root_key_.is_zero() && signer_key.value() == system_root_key_) {
      return api::application::PackageSignatureStatus::VerifiedSystemKey;
    }
    for (std::size_t i = 0U; i < trusted_signer_count_; ++i) {
      if (user_trusted_signers_[i] == signer_key.value()) {
        return api::application::PackageSignatureStatus::VerifiedUserTrustedKey;
      }
    }
    return api::application::PackageSignatureStatus::UntrustedSignerKey;
  }

  // Registers or refreshes an indexed `/sd/apps/<app_id>/app.gbx` package in the catalog,
  // validating manifest invariants and preserving existing crash-quarantine or Flash XIP residency.
  [[nodiscard]] foundation::Status register_or_update_package(
      const api::application::PackageManifest& manifest,
      const api::storage::Path& binary_path,
      std::uint32_t image_size_bytes,
      const api::security::Sha256DigestValue& sha256_digest,
      api::application::PackageSignatureStatus signature_status) noexcept {
    const foundation::Status manifest_st = manifest.validate();
    if (!manifest_st.is_ok()) {
      return manifest_st;
    }
    if (binary_path.empty() || binary_path.view().size() > CatalogPackageSlot::kMaxBinaryPathBytes ||
        image_size_bytes == 0U) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (!allow_unsigned_dev_ &&
        signature_status == api::application::PackageSignatureStatus::UnsignedDevelopment) {
      return foundation::StatusCode::AccessDenied;
    }

    auto fill_slot_summary = [&](CatalogPackageSlot& slot) noexcept {
      slot.summary.app_id = manifest.app_id;
      slot.summary.display_title_en = manifest.display_title_en;
      slot.summary.display_title_ru = manifest.display_title_ru;
      slot.summary.requested_capabilities = manifest.requested_capabilities;
      slot.summary.image_size_bytes = image_size_bytes;
      slot.summary.psram_quota_bytes = manifest.psram_quota_bytes;
      slot.summary.version = manifest.version;
      slot.summary.kind = manifest.kind;
      slot.summary.category = manifest.category;
      slot.summary.launcher_shortcut_key = manifest.launcher_shortcut_key;
      slot.summary.signature_status = signature_status;
      slot.summary.supports_checkpoint = manifest.supports_checkpoint;
      slot.summary.prefer_flash_xip = manifest.prefer_flash_xip;
      slot.summary.sensitive_display_surface = manifest.sensitive_display_surface;
      slot.main_thread_stack_bytes = manifest.main_thread_stack_bytes;
      (void)slot.binary_path.assign(binary_path.view());
      slot.sha256_digest = sha256_digest.bytes;
    };

    CatalogPackageSlot* existing = find_package_slot_mut(manifest.app_id.view());
    if (existing != nullptr) {
      const bool binary_changed = (existing->sha256_digest != sha256_digest.bytes);
      if (binary_changed &&
          (existing->summary.xip_residency == api::application::FlashXipResidency::CachedLruInFlash ||
           existing->summary.xip_residency ==
               api::application::FlashXipResidency::PinnedInFlashXip)) {
        evict_package_from_xip_accounting(*existing);
      }
      fill_slot_summary(*existing);
      if (image_size_bytes > kMaxSingleFlashXipModuleBytes) {
        existing->summary.xip_residency = api::application::FlashXipResidency::IneligibleOversized;
      }
      if (binary_changed) {
        existing->summary.is_quarantined = false;
        existing->summary.consecutive_crash_count = 0U;
        existing->last_exception_cause = 0U;
        existing->last_fault_timestamp = foundation::MonotonicTime{};
        existing->latest_minidump_path.clear();
      }
      existing->lru_touch_generation = ++lru_clock_;
      ++catalog_generation_;
      return foundation::Status::ok();
    }

    for (auto& slot : packages_) {
      if (!slot.occupied) {
        slot = CatalogPackageSlot{};
        slot.occupied = true;
        slot.lru_touch_generation = ++lru_clock_;
        fill_slot_summary(slot);
        slot.summary.xip_residency =
            (image_size_bytes > kMaxSingleFlashXipModuleBytes)
                ? api::application::FlashXipResidency::IneligibleOversized
                : api::application::FlashXipResidency::PsramXipDefault;
        ++package_count_;
        ++catalog_generation_;

        if (manifest.prefer_flash_xip && is_slot_launchable(slot) &&
            slot.summary.xip_residency == api::application::FlashXipResidency::PsramXipDefault) {
          (void)cache_opportunistic_in_flash_xip(manifest.app_id.view());
        }
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::QuotaExceeded;
  }

  [[nodiscard]] foundation::Status register_or_update_shared_library(
      const api::application::InstalledSharedLibraryInfo& lib_info) noexcept {
    if (lib_info.library_name.empty() || lib_info.library_path.empty() ||
        lib_info.code_size_bytes == 0U) {
      return foundation::StatusCode::InvalidArgument;
    }
    for (auto& slot : libraries_) {
      if (slot.occupied && slot.info.library_name.view() == lib_info.library_name.view()) {
        slot.info = lib_info;
        slot.lru_touch_generation = ++lru_clock_;
        return foundation::Status::ok();
      }
    }
    for (auto& slot : libraries_) {
      if (!slot.occupied) {
        slot.occupied = true;
        slot.lru_touch_generation = ++lru_clock_;
        slot.info = lib_info;
        ++library_count_;
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::QuotaExceeded;
  }

  [[nodiscard]] foundation::Expected<api::application::PackageCatalogSummary>
  inspect_package_summary(std::string_view app_id) const noexcept {
    const CatalogPackageSlot* slot = find_package_slot(app_id);
    if (slot == nullptr) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
    }
    return slot->summary;
  }

  // Stack-safe out-parameter inspector avoiding returning a 5.3 KB `InstalledPackageInfo` by value.
  [[nodiscard]] foundation::Status inspect_package_into(
      std::string_view app_id, api::application::InstalledPackageInfo& out_info) const noexcept {
    const CatalogPackageSlot* slot = find_package_slot(app_id);
    if (slot == nullptr) {
      return foundation::StatusCode::NotFound;
    }
    slot->populate_installed_info(out_info);
    return foundation::Status::ok();
  }

  // Compact paginated summary enumerator matching `PackageCatalogCursor`.
  std::size_t enumerate_package_summaries(
      std::span<api::application::PackageCatalogSummary> out_summaries,
      api::application::PackageCatalogCursor& in_out_cursor) const noexcept {
    const std::size_t skip = in_out_cursor.next_offset;
    std::size_t seen = 0U;
    std::size_t written = 0U;
    for (const auto& slot : packages_) {
      if (!slot.occupied) {
        continue;
      }
      if (seen >= skip && written < out_summaries.size()) {
        out_summaries[written++] = slot.summary;
      }
      ++seen;
    }
    in_out_cursor.total_matching = static_cast<std::uint16_t>(seen);
    in_out_cursor.next_offset = static_cast<std::uint16_t>(skip + written);
    in_out_cursor.catalog_generation = catalog_generation_;
    in_out_cursor.reached_end = (in_out_cursor.next_offset >= in_out_cursor.total_matching);
    return written;
  }

  std::size_t enumerate_packages(
      std::span<api::application::InstalledPackageInfo> out_packages) const noexcept {
    std::size_t written = 0U;
    for (const auto& slot : packages_) {
      if (slot.occupied) {
        if (written >= out_packages.size()) {
          break;
        }
        slot.populate_installed_info(out_packages[written++]);
      }
    }
    return written;
  }

  std::size_t enumerate_shared_libraries(
      std::span<api::application::InstalledSharedLibraryInfo> out_libraries) const noexcept {
    std::size_t written = 0U;
    for (const auto& slot : libraries_) {
      if (slot.occupied) {
        if (written >= out_libraries.size()) {
          break;
        }
        out_libraries[written++] = slot.info;
      }
    }
    return written;
  }

  // --- Internal Flash XIP Partition Residency & LRU Cache Management ---

  [[nodiscard]] foundation::Status pin_in_flash_xip(std::string_view app_id) noexcept {
    CatalogPackageSlot* slot = find_package_slot_mut(app_id);
    if (slot == nullptr) {
      return foundation::StatusCode::NotFound;
    }
    if (!is_slot_launchable(*slot)) {
      return foundation::StatusCode::AccessDenied;
    }
    if (slot->summary.image_size_bytes > kMaxSingleFlashXipModuleBytes) {
      slot->summary.xip_residency = api::application::FlashXipResidency::IneligibleOversized;
      return foundation::StatusCode::MessageTooLarge;
    }
    if (slot->summary.xip_residency == api::application::FlashXipResidency::PinnedInFlashXip) {
      slot->lru_touch_generation = ++lru_clock_;
      return foundation::Status::ok();
    }
    if (slot->summary.xip_residency == api::application::FlashXipResidency::CachedLruInFlash) {
      slot->summary.xip_residency = api::application::FlashXipResidency::PinnedInFlashXip;
      xip_pinned_bytes_ += align_flash_page_64k(slot->summary.image_size_bytes);
      ++xip_pinned_count_;
      slot->lru_touch_generation = ++lru_clock_;
      return foundation::Status::ok();
    }

    const std::uint32_t aligned_bytes = align_flash_page_64k(slot->summary.image_size_bytes);
    if (!ensure_flash_xip_space(aligned_bytes)) {
      return foundation::StatusCode::QuotaExceeded;
    }
    slot->summary.xip_residency = api::application::FlashXipResidency::PinnedInFlashXip;
    xip_occupied_bytes_ += aligned_bytes;
    xip_pinned_bytes_ += aligned_bytes;
    ++xip_cached_count_;
    ++xip_pinned_count_;
    slot->lru_touch_generation = ++lru_clock_;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status unpin_from_flash_xip(std::string_view app_id) noexcept {
    CatalogPackageSlot* slot = find_package_slot_mut(app_id);
    if (slot == nullptr) {
      return foundation::StatusCode::NotFound;
    }
    if (slot->summary.xip_residency == api::application::FlashXipResidency::PinnedInFlashXip) {
      const std::uint32_t aligned_bytes = align_flash_page_64k(slot->summary.image_size_bytes);
      xip_pinned_bytes_ =
          (xip_pinned_bytes_ >= aligned_bytes) ? (xip_pinned_bytes_ - aligned_bytes) : 0U;
      if (xip_pinned_count_ > 0U) {
        --xip_pinned_count_;
      }
      // Demote to evictable LRU cache residency rather than needlessly erasing Flash immediately.
      slot->summary.xip_residency = api::application::FlashXipResidency::CachedLruInFlash;
      slot->lru_touch_generation = ++lru_clock_;
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status cache_opportunistic_in_flash_xip(
      std::string_view app_id) noexcept {
    CatalogPackageSlot* slot = find_package_slot_mut(app_id);
    if (slot == nullptr) {
      return foundation::StatusCode::NotFound;
    }
    if (slot->summary.xip_residency == api::application::FlashXipResidency::PinnedInFlashXip ||
        slot->summary.xip_residency == api::application::FlashXipResidency::CachedLruInFlash) {
      slot->lru_touch_generation = ++lru_clock_;
      return foundation::Status::ok();
    }
    if (!is_slot_launchable(*slot) ||
        slot->summary.image_size_bytes > kMaxSingleFlashXipModuleBytes) {
      return foundation::StatusCode::NotSupported;
    }
    const std::uint32_t aligned_bytes = align_flash_page_64k(slot->summary.image_size_bytes);
    if (!ensure_flash_xip_space(aligned_bytes)) {
      return foundation::StatusCode::QuotaExceeded;
    }
    slot->summary.xip_residency = api::application::FlashXipResidency::CachedLruInFlash;
    xip_occupied_bytes_ += aligned_bytes;
    ++xip_cached_count_;
    slot->lru_touch_generation = ++lru_clock_;
    return foundation::Status::ok();
  }

  [[nodiscard]] api::application::FlashXipPartitionTelemetry flash_xip_telemetry() const noexcept {
    return api::application::FlashXipPartitionTelemetry{
        xip_partition_capacity_bytes_,
        xip_occupied_bytes_,
        xip_pinned_bytes_,
        xip_cached_count_,
        xip_pinned_count_,
    };
  }

  // --- World1 3-Strike Crash-Loop Quarantine ---

  // Records an abnormal World1 process fault; automatically quarantines the package on its 3rd
  // consecutive crash without a clean healthy session reset.
  [[nodiscard]] foundation::Expected<api::application::PackageQuarantineState> record_package_crash(
      std::string_view app_id,
      std::uint32_t exception_cause,
      foundation::MonotonicTime fault_time,
      const api::storage::Path& minidump_path = {}) noexcept {
    CatalogPackageSlot* slot = find_package_slot_mut(app_id);
    if (slot == nullptr) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
    }
    if (slot->summary.consecutive_crash_count < 0xFFFFU) {
      ++slot->summary.consecutive_crash_count;
    }
    slot->last_exception_cause = exception_cause;
    slot->last_fault_timestamp = fault_time;
    slot->latest_minidump_path.clear();
    if (!minidump_path.empty()) {
      (void)slot->latest_minidump_path.assign(minidump_path.view());
    }
    if (slot->summary.consecutive_crash_count >=
        api::application::PackageQuarantineState::kDefaultQuarantineThreshold) {
      slot->summary.is_quarantined = true;
    }
    return slot->quarantine_state();
  }

  // Resets consecutive crash count once an application runs healthily past startup stabilization.
  void note_healthy_session(std::string_view app_id) noexcept {
    if (CatalogPackageSlot* slot = find_package_slot_mut(app_id); slot != nullptr) {
      slot->lru_touch_generation = ++lru_clock_;
      if (!slot->summary.is_quarantined) {
        slot->summary.consecutive_crash_count = 0U;
      }
    }
  }

  [[nodiscard]] foundation::Status clear_quarantine(std::string_view app_id) noexcept {
    CatalogPackageSlot* slot = find_package_slot_mut(app_id);
    if (slot == nullptr) {
      return foundation::StatusCode::NotFound;
    }
    slot->summary.is_quarantined = false;
    slot->summary.consecutive_crash_count = 0U;
    return foundation::Status::ok();
  }

  [[nodiscard]] coroutines::Task<foundation::Status> run_service_loop(
      api::ipc::ServiceDirectory& directory,
      api::ipc::EventBusClient& event_bus) noexcept;

 private:
  [[nodiscard]] bool is_slot_launchable(const CatalogPackageSlot& slot) const noexcept {
    if (!slot.summary.is_launchable()) {
      return false;
    }
    if (slot.summary.signature_status == api::application::PackageSignatureStatus::UntrustedSignerKey) {
      return false;
    }
    if (!allow_unsigned_dev_ &&
        slot.summary.signature_status ==
            api::application::PackageSignatureStatus::UnsignedDevelopment) {
      return false;
    }
    return true;
  }

  [[nodiscard]] static constexpr std::uint32_t align_flash_page_64k(
      std::uint32_t raw_bytes) noexcept {
    constexpr std::uint32_t kMmuPage = 65'536U;
    return ((raw_bytes + (kMmuPage - 1U)) / kMmuPage) * kMmuPage;
  }

  [[nodiscard]] const CatalogPackageSlot* find_package_slot(
      std::string_view app_id) const noexcept {
    for (const auto& slot : packages_) {
      if (slot.occupied && slot.summary.app_id.view() == app_id) {
        return &slot;
      }
    }
    return nullptr;
  }

  [[nodiscard]] CatalogPackageSlot* find_package_slot_mut(std::string_view app_id) noexcept {
    for (auto& slot : packages_) {
      if (slot.occupied && slot.summary.app_id.view() == app_id) {
        return &slot;
      }
    }
    return nullptr;
  }

  void evict_package_from_xip_accounting(CatalogPackageSlot& slot) noexcept {
    const std::uint32_t aligned = align_flash_page_64k(slot.summary.image_size_bytes);
    if (slot.summary.xip_residency == api::application::FlashXipResidency::PinnedInFlashXip) {
      xip_pinned_bytes_ = (xip_pinned_bytes_ >= aligned) ? (xip_pinned_bytes_ - aligned) : 0U;
      if (xip_pinned_count_ > 0U) {
        --xip_pinned_count_;
      }
    }
    if (slot.summary.xip_residency == api::application::FlashXipResidency::PinnedInFlashXip ||
        slot.summary.xip_residency == api::application::FlashXipResidency::CachedLruInFlash) {
      xip_occupied_bytes_ = (xip_occupied_bytes_ >= aligned) ? (xip_occupied_bytes_ - aligned) : 0U;
      if (xip_cached_count_ > 0U) {
        --xip_cached_count_;
      }
      slot.summary.xip_residency = api::application::FlashXipResidency::PsramXipDefault;
    }
  }

  [[nodiscard]] bool ensure_flash_xip_space(std::uint32_t required_aligned_bytes) noexcept {
    if (required_aligned_bytes > xip_partition_capacity_bytes_) {
      return false;
    }
    while ((xip_partition_capacity_bytes_ - xip_occupied_bytes_) < required_aligned_bytes) {
      CatalogPackageSlot* victim = nullptr;
      for (auto& slot : packages_) {
        if (slot.occupied &&
            slot.summary.xip_residency == api::application::FlashXipResidency::CachedLruInFlash) {
          if (victim == nullptr || slot.lru_touch_generation < victim->lru_touch_generation) {
            victim = &slot;
          }
        }
      }
      if (victim == nullptr) {
        return false;  // Remaining space is occupied strictly by pinned modules.
      }
      evict_package_from_xip_accounting(*victim);
    }
    return true;
  }

  coroutines::CoroutineFramePool<128U, 32U, 256U, 16U, 512U, 8U> frame_pool_{};
  api::system::EventLoop event_loop_;

  std::array<CatalogPackageSlot, kMaxInstalledPackages> packages_{};
  std::size_t package_count_{0U};
  std::array<CatalogSharedLibrarySlot, kMaxSharedLibraries> libraries_{};
  std::size_t library_count_{0U};

  api::security::Ed25519PublicKey system_root_key_{};
  std::array<api::security::Ed25519PublicKey, kMaxUserTrustedSigners> user_trusted_signers_{};
  std::size_t trusted_signer_count_{0U};
  bool allow_unsigned_dev_{false};  // Fail-closed by default; requires explicit privileged opt-in.

  std::uint32_t xip_partition_capacity_bytes_{kDefaultFlashXipPartitionBytes};
  std::uint32_t xip_occupied_bytes_{0U};
  std::uint32_t xip_pinned_bytes_{0U};
  std::uint16_t xip_cached_count_{0U};
  std::uint16_t xip_pinned_count_{0U};
  std::uint64_t lru_clock_{0ULL};
  std::uint64_t catalog_generation_{1ULL};
};

static_assert(sizeof(PackageRegistryService) <= 64U * 1024U,
              "PackageRegistryService must stay compact (<= 64 KB) for ESP32-S3 daemon PSRAM quota");

}  // namespace gbx::environment::package_registry_service
