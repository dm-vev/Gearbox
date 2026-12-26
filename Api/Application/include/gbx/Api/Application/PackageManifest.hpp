/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiApplication
 * File:   PackageManifest.hpp
 *
 * Layer 2 application lifecycle, manifest, settings, and runtime API header for package manifest.
 * Primary types: PackageKind, ApplicationCategory, StorageScopeAccess, SemanticPackageVersion.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Application/IntentFilter.hpp"
#include "gbx/Api/Application/ServiceCapability.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Storage/SystemDirectories.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::application {

enum class PackageKind : std::uint8_t {
  InteractiveApplication = 0U,
  BackgroundDaemon = 1U,
  CommandLineTool = 2U,
  SharedLibrary = 3U,
};

enum class ApplicationCategory : std::uint8_t {
  System = 0U,
  Communication = 1U,
  ArtificialIntelligence = 2U,
  Navigation = 3U,
  DeveloperTools = 4U,
  PersonalInformation = 5U,
  Security = 6U,
  Media = 7U,
  Games = 8U,
};

enum class StorageScopeAccess : std::uint8_t {
  ReadOnly = 0U,
  ReadWrite = 1U,
};

struct SemanticPackageVersion {
  std::uint16_t major{1U};
  std::uint16_t minor{0U};
  std::uint16_t patch{0U};

  [[nodiscard]] constexpr bool is_valid() const noexcept {
    return major != 0U || minor != 0U || patch != 0U;
  }

  [[nodiscard]] foundation::StaticString<23U> format() const noexcept {
    foundation::StaticString<23U> text{};
    (void)text.append_unsigned(major);
    (void)text.append_char('.');
    (void)text.append_unsigned(minor);
    (void)text.append_char('.');
    (void)text.append_unsigned(patch);
    return text;
  }

  [[nodiscard]] constexpr auto operator<=>(const SemanticPackageVersion&) const noexcept = default;
};

// Scoped VFS directory permission grant declared inside a `.gbx` package manifest
// (e.g. ReadOnly on `/sd/books`, ReadWrite on `/sd/notes`).
struct DirectoryScopeRule {
  storage::StandardDirectory directory{storage::StandardDirectory::Notes};
  StorageScopeAccess access{StorageScopeAccess::ReadOnly};
  foundation::StaticString<47U> relative_subpath{};
};

// Validates canonical `.gbx` `app_id` slugs (`[a-z0-9._-]+`, 2..31 ASCII chars, e.g. `"gbx.mail"`).
[[nodiscard]] constexpr bool is_valid_app_identifier(std::string_view candidate_id) noexcept {
  if (candidate_id.size() < 2U || candidate_id.size() > 31U) {
    return false;
  }
  if (candidate_id.front() == '.' || candidate_id.front() == '-' ||
      candidate_id.back() == '.' || candidate_id.back() == '-') {
    return false;
  }
  for (char ch : candidate_id) {
    const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
                    ch == '.' || ch == '_' || ch == '-';
    if (!ok) {
      return false;
    }
  }
  return true;
}

// Complete `.gbx` user-space application & daemon manifest defining localized EN/RU display
// titles, BBOS single-letter launcher hotkey, PSRAM TLSF arena quota, SD checkpointing support,
// Internal Flash XIP preference, requested `ServiceCapabilityMask`, VFS/IPC scopes, and Intents.
struct PackageManifest {
  static constexpr std::size_t kMaxAppIdBytes = 31U;
  static constexpr std::size_t kMaxTitleEnBytes = 39U;
  static constexpr std::size_t kMaxTitleRuBytes = 63U;
  static constexpr std::uint32_t kMinPsramQuotaBytes = 32U * 1024U;          // 32 KB floor
  static constexpr std::uint32_t kDefaultPsramQuotaBytes = 512U * 1024U;     // 512 KB typical app
  static constexpr std::uint32_t kMaxPsramQuotaBytes = 6U * 1024U * 1024U;   // 6 MB cap on 8 MB SoC
  static constexpr std::size_t kMaxDirectoryScopes = 8U;
  static constexpr std::size_t kMaxServiceScopes = 8U;
  static constexpr std::size_t kMaxIntentFilters = 6U;

  foundation::StaticString<kMaxAppIdBytes> app_id{};
  foundation::StaticString<kMaxTitleEnBytes> display_title_en{};
  foundation::StaticString<kMaxTitleRuBytes> display_title_ru{};
  SemanticPackageVersion version{1U, 0U, 0U};
  PackageKind kind{PackageKind::InteractiveApplication};
  ApplicationCategory category{ApplicationCategory::PersonalInformation};
  input::PhysicalKeyCode launcher_shortcut_key{input::PhysicalKeyCode::None};

  std::uint32_t psram_quota_bytes{kDefaultPsramQuotaBytes};
  std::uint32_t main_thread_stack_bytes{16U * 1024U};
  bool supports_checkpoint{true};
  bool prefer_flash_xip{false};
  bool sensitive_display_surface{false};

  ServiceCapabilityMask requested_capabilities{};

  std::uint8_t directory_scope_count{0U};
  std::array<DirectoryScopeRule, kMaxDirectoryScopes> directory_scopes{};

  std::uint8_t service_scope_count{0U};
  std::array<foundation::StaticString<ipc::kMaxServiceNameBytes>, kMaxServiceScopes>
      service_scopes{};

  std::uint8_t intent_filter_count{0U};
  std::array<IntentFilter, kMaxIntentFilters> intent_filters{};

  // Resets all manifest fields to safe defaults in place without constructing a 4.7 KB temporary
  // `PackageManifest` on the calling thread's stack.
  void reset() noexcept {
    app_id.clear();
    display_title_en.clear();
    display_title_ru.clear();
    version = SemanticPackageVersion{1U, 0U, 0U};
    kind = PackageKind::InteractiveApplication;
    category = ApplicationCategory::PersonalInformation;
    launcher_shortcut_key = input::PhysicalKeyCode::None;
    psram_quota_bytes = kDefaultPsramQuotaBytes;
    main_thread_stack_bytes = 16U * 1024U;
    supports_checkpoint = true;
    prefer_flash_xip = false;
    sensitive_display_surface = false;
    requested_capabilities = ServiceCapabilityMask{};
    for (std::uint8_t idx = 0U; idx < directory_scope_count && idx < kMaxDirectoryScopes; ++idx) {
      directory_scopes[idx].directory = storage::StandardDirectory::Notes;
      directory_scopes[idx].access = StorageScopeAccess::ReadOnly;
      directory_scopes[idx].relative_subpath.clear();
    }
    directory_scope_count = 0U;
    for (std::uint8_t idx = 0U; idx < service_scope_count && idx < kMaxServiceScopes; ++idx) {
      service_scopes[idx].clear();
    }
    service_scope_count = 0U;
    for (std::uint8_t idx = 0U; idx < intent_filter_count && idx < kMaxIntentFilters; ++idx) {
      intent_filters[idx] = IntentFilter{};
    }
    intent_filter_count = 0U;
  }

  [[nodiscard]] std::string_view localized_title(bool prefer_russian) const noexcept {
    if (prefer_russian && !display_title_ru.empty()) {
      return display_title_ru.view();
    }
    return !display_title_en.empty() ? display_title_en.view() : app_id.view();
  }

  [[nodiscard]] std::span<const DirectoryScopeRule> granted_directory_scopes() const noexcept {
    const std::size_t n =
        (directory_scope_count <= kMaxDirectoryScopes) ? directory_scope_count : kMaxDirectoryScopes;
    return std::span<const DirectoryScopeRule>{directory_scopes.data(), n};
  }

  [[nodiscard]] std::span<const IntentFilter> registered_intent_filters() const noexcept {
    const std::size_t n =
        (intent_filter_count <= kMaxIntentFilters) ? intent_filter_count : kMaxIntentFilters;
    return std::span<const IntentFilter>{intent_filters.data(), n};
  }

  // Derives the combined 64-bit `system::ProcessCapabilityMask` (`bits 0..31` kernel + `32..63` OS).
  [[nodiscard]] system::ProcessCapabilityMask derive_process_capability_mask() const noexcept {
    system::ProcessCapabilityMask kernel_bits{};
    if (service_scope_count > 0U || !requested_capabilities.empty()) {
      kernel_bits |= system::ProcessCapabilityMask{system::ProcessCapability::EndpointConnect};
    }
    if (kind == PackageKind::BackgroundDaemon) {
      kernel_bits |= system::ProcessCapabilityMask{system::ProcessCapability::EndpointBind};
    }
    for (const DirectoryScopeRule& rule : granted_directory_scopes()) {
      kernel_bits |= system::ProcessCapabilityMask{system::ProcessCapability::FileSystemRead};
      if (rule.access == StorageScopeAccess::ReadWrite) {
        kernel_bits |= system::ProcessCapabilityMask{system::ProcessCapability::FileSystemWrite};
      }
      if (rule.directory == storage::StandardDirectory::FlashConfig) {
        kernel_bits |= system::ProcessCapabilityMask{system::ProcessCapability::FlashSystemAccess};
      }
    }
    return requested_capabilities.to_process_capability_mask(kernel_bits);
  }

  [[nodiscard]] std::uint16_t best_intent_match_score(const Intent& candidate) const noexcept {
    std::uint16_t best = 0U;
    for (const IntentFilter& filter : registered_intent_filters()) {
      const std::uint16_t score = filter.match_specificity_score(candidate);
      if (score > best) {
        best = score;
      }
    }
    return best;
  }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (!is_valid_app_identifier(app_id.view())) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (display_title_en.empty() || !version.is_valid()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (launcher_shortcut_key != input::PhysicalKeyCode::None &&
        !input::is_letter_key(launcher_shortcut_key)) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (psram_quota_bytes < kMinPsramQuotaBytes || psram_quota_bytes > kMaxPsramQuotaBytes) {
      return foundation::StatusCode::OutOfRange;
    }
    if (main_thread_stack_bytes < 4096U || main_thread_stack_bytes > psram_quota_bytes) {
      return foundation::StatusCode::OutOfRange;
    }
    if (!requested_capabilities.contains_only_valid_user_bits()) {
      return foundation::StatusCode::CapabilityScopeViolation;
    }
    if (directory_scope_count > kMaxDirectoryScopes || service_scope_count > kMaxServiceScopes ||
        intent_filter_count > kMaxIntentFilters) {
      return foundation::StatusCode::OutOfRange;
    }
    for (const DirectoryScopeRule& scope : granted_directory_scopes()) {
      if (scope.directory == storage::StandardDirectory::Devices &&
          !requested_capabilities.has(ServiceCapability::SerialHardware) &&
          !requested_capabilities.has(ServiceCapability::ExpansionBusHardware)) {
        return foundation::StatusCode::CapabilityScopeViolation;
      }
    }
    for (const IntentFilter& filter : registered_intent_filters()) {
      const foundation::Status st = filter.validate();
      if (!st.is_ok()) {
        return st;
      }
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_string(app_id.view());
    (void)writer.write_string(display_title_en.view());
    (void)writer.write_string(display_title_ru.view());
    (void)writer.write_u16(version.major);
    (void)writer.write_u16(version.minor);
    (void)writer.write_u16(version.patch);
    (void)writer.write_u8(static_cast<std::uint8_t>(kind));
    (void)writer.write_u8(static_cast<std::uint8_t>(category));
    (void)writer.write_u8(static_cast<std::uint8_t>(launcher_shortcut_key));
    (void)writer.write_u32(psram_quota_bytes);
    (void)writer.write_u32(main_thread_stack_bytes);
    (void)writer.write_bool(supports_checkpoint);
    (void)writer.write_bool(prefer_flash_xip);
    (void)writer.write_bool(sensitive_display_surface);
    (void)writer.write_u64(requested_capabilities.bits());

    (void)writer.write_u8(directory_scope_count);
    for (std::uint8_t idx = 0U; idx < directory_scope_count; ++idx) {
      (void)writer.write_u8(static_cast<std::uint8_t>(directory_scopes[idx].directory));
      (void)writer.write_u8(static_cast<std::uint8_t>(directory_scopes[idx].access));
      (void)writer.write_string(directory_scopes[idx].relative_subpath.view());
    }

    (void)writer.write_u8(service_scope_count);
    for (std::uint8_t idx = 0U; idx < service_scope_count; ++idx) {
      (void)writer.write_string(service_scopes[idx].view());
    }

    (void)writer.write_u8(intent_filter_count);
    for (std::uint8_t idx = 0U; idx < intent_filter_count; ++idx) {
      const foundation::Status fst = intent_filters[idx].encode(writer);
      if (!fst.is_ok()) {
        return fst;
      }
    }
    return writer.status();
  }

  // Decodes a wire `PackageManifest` directly into caller-owned `out` (`< 512 B` stack frame;
  // avoids placing a 4.7 KB `PackageManifest` return object on ESP32-S3 16 KB thread stacks).
  [[nodiscard]] static foundation::Status decode_into(ipc::MessageReader& reader,
                                                      PackageManifest& out) noexcept {
    out.reset();
    const auto id_sv = reader.read_string(kMaxAppIdBytes);
    const auto en_sv = reader.read_string(kMaxTitleEnBytes);
    const auto ru_sv = reader.read_string(kMaxTitleRuBytes);
    const auto v_maj = reader.read_u16();
    const auto v_min = reader.read_u16();
    const auto v_pat = reader.read_u16();
    const auto raw_kind = reader.read_u8();
    const auto raw_cat = reader.read_u8();
    const auto raw_key = reader.read_u8();
    const auto quota_b = reader.read_u32();
    const auto stack_b = reader.read_u32();
    const auto sup_chk = reader.read_bool();
    const auto pref_xip = reader.read_bool();
    const auto sens_surf = reader.read_bool();
    const auto cap_bits = reader.read_u64();

    if (!id_sv.has_value() || !en_sv.has_value() || !ru_sv.has_value() || !v_maj.has_value() ||
        !v_min.has_value() || !v_pat.has_value() || !raw_kind.has_value() || !raw_cat.has_value() ||
        !raw_key.has_value() || !quota_b.has_value() || !stack_b.has_value() ||
        !sup_chk.has_value() || !pref_xip.has_value() || !sens_surf.has_value() ||
        !cap_bits.has_value()) {
      return foundation::StatusCode::MalformedPayload;
    }

    (void)out.app_id.assign(id_sv.value());
    (void)out.display_title_en.assign(en_sv.value());
    (void)out.display_title_ru.assign(ru_sv.value());
    out.version = SemanticPackageVersion{v_maj.value(), v_min.value(), v_pat.value()};
    out.kind = static_cast<PackageKind>(raw_kind.value());
    out.category = static_cast<ApplicationCategory>(raw_cat.value());
    out.launcher_shortcut_key = static_cast<input::PhysicalKeyCode>(raw_key.value());
    out.psram_quota_bytes = quota_b.value();
    out.main_thread_stack_bytes = stack_b.value();
    out.supports_checkpoint = sup_chk.value();
    out.prefer_flash_xip = pref_xip.value();
    out.sensitive_display_surface = sens_surf.value();
    out.requested_capabilities = ServiceCapabilityMask{cap_bits.value()};

    const auto dir_cnt = reader.read_u8();
    if (!dir_cnt.has_value() || dir_cnt.value() > kMaxDirectoryScopes) {
      return foundation::StatusCode::MalformedPayload;
    }
    out.directory_scope_count = dir_cnt.value();
    for (std::uint8_t idx = 0U; idx < dir_cnt.value(); ++idx) {
      const auto d_enum = reader.read_u8();
      const auto d_acc = reader.read_u8();
      const auto d_sub = reader.read_string(47U);
      if (!d_enum.has_value() || !d_acc.has_value() || !d_sub.has_value()) {
        return foundation::StatusCode::MalformedPayload;
      }
      out.directory_scopes[idx].directory = static_cast<storage::StandardDirectory>(d_enum.value());
      out.directory_scopes[idx].access = static_cast<StorageScopeAccess>(d_acc.value());
      (void)out.directory_scopes[idx].relative_subpath.assign(d_sub.value());
    }

    const auto srv_cnt = reader.read_u8();
    if (!srv_cnt.has_value() || srv_cnt.value() > kMaxServiceScopes) {
      return foundation::StatusCode::MalformedPayload;
    }
    out.service_scope_count = srv_cnt.value();
    for (std::uint8_t idx = 0U; idx < srv_cnt.value(); ++idx) {
      const auto srv_sv = reader.read_string(ipc::kMaxServiceNameBytes);
      if (!srv_sv.has_value()) {
        return srv_sv.error();
      }
      (void)out.service_scopes[idx].assign(srv_sv.value());
    }

    const auto flt_cnt = reader.read_u8();
    if (!flt_cnt.has_value() || flt_cnt.value() > kMaxIntentFilters) {
      return foundation::StatusCode::MalformedPayload;
    }
    out.intent_filter_count = flt_cnt.value();
    for (std::uint8_t idx = 0U; idx < flt_cnt.value(); ++idx) {
      auto flt = IntentFilter::decode(reader);
      if (!flt.has_value()) {
        return flt.error();
      }
      out.intent_filters[idx] = flt.value();
    }

    return out.validate();
  }

  [[nodiscard]] static foundation::Expected<PackageManifest> decode(
      ipc::MessageReader& reader) noexcept {
    PackageManifest out{};
    const foundation::Status st = decode_into(reader, out);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return out;
  }
};

// Lightweight (`<= 32 B`) in-place fluent updater operating directly on a caller-owned
// `PackageManifest&` (e.g. PSRAM or static storage) without placing a 4.7 KB builder or return
// object on ESP32-S3 16 KB thread stacks.
class PackageManifestInPlaceUpdater {
 public:
  explicit PackageManifestInPlaceUpdater(PackageManifest& target,
                                         bool reset_target = true) noexcept
      : target_(&target) {
    if (reset_target) {
      target_->reset();
    }
  }

  PackageManifestInPlaceUpdater& with_app_id(std::string_view identifier) noexcept {
    if (!target_->app_id.assign(identifier) || target_->app_id.size() != identifier.size()) {
      fail(foundation::StatusCode::BufferTooSmall);
    }
    return *this;
  }

  PackageManifestInPlaceUpdater& with_titles(std::string_view english_title,
                                             std::string_view russian_title) noexcept {
    if (!target_->display_title_en.assign(english_title) ||
        target_->display_title_en.size() != english_title.size() ||
        !target_->display_title_ru.assign(russian_title) ||
        target_->display_title_ru.size() != russian_title.size()) {
      fail(foundation::StatusCode::BufferTooSmall);
    }
    return *this;
  }

  PackageManifestInPlaceUpdater& with_version(std::uint16_t major_ver, std::uint16_t minor_ver,
                                              std::uint16_t patch_ver = 0U) noexcept {
    target_->version = SemanticPackageVersion{major_ver, minor_ver, patch_ver};
    return *this;
  }

  PackageManifestInPlaceUpdater& with_kind(PackageKind package_kind) noexcept {
    target_->kind = package_kind;
    return *this;
  }

  PackageManifestInPlaceUpdater& with_category(ApplicationCategory app_category) noexcept {
    target_->category = app_category;
    return *this;
  }

  PackageManifestInPlaceUpdater& with_launcher_shortcut(
      input::PhysicalKeyCode letter_key) noexcept {
    target_->launcher_shortcut_key = letter_key;
    return *this;
  }

  PackageManifestInPlaceUpdater& with_psram_quota_bytes(std::uint32_t quota_bytes) noexcept {
    target_->psram_quota_bytes = quota_bytes;
    return *this;
  }

  PackageManifestInPlaceUpdater& with_main_thread_stack_bytes(std::uint32_t stack_bytes) noexcept {
    target_->main_thread_stack_bytes = stack_bytes;
    return *this;
  }

  PackageManifestInPlaceUpdater& with_checkpoint_support(bool supported) noexcept {
    target_->supports_checkpoint = target_->sensitive_display_surface ? false : supported;
    return *this;
  }

  PackageManifestInPlaceUpdater& with_prefer_flash_xip(bool prefer_xip) noexcept {
    target_->prefer_flash_xip = prefer_xip;
    return *this;
  }

  PackageManifestInPlaceUpdater& with_sensitive_surface(bool sensitive) noexcept {
    target_->sensitive_display_surface = sensitive;
    if (sensitive) {
      target_->supports_checkpoint = false;
    }
    return *this;
  }

  PackageManifestInPlaceUpdater& with_capabilities(ServiceCapabilityMask cap_mask) noexcept {
    target_->requested_capabilities |= cap_mask;
    return *this;
  }

  PackageManifestInPlaceUpdater& add_directory_scope(storage::StandardDirectory dir,
                                                     StorageScopeAccess access_mode,
                                                     std::string_view subpath = {}) noexcept {
    if (target_->directory_scope_count >= PackageManifest::kMaxDirectoryScopes) {
      fail(foundation::StatusCode::OutOfRange);
      return *this;
    }
    DirectoryScopeRule& slot = target_->directory_scopes[target_->directory_scope_count++];
    slot.directory = dir;
    slot.access = access_mode;
    if (!slot.relative_subpath.assign(subpath) || slot.relative_subpath.size() != subpath.size()) {
      fail(foundation::StatusCode::BufferTooSmall);
    }
    return *this;
  }

  PackageManifestInPlaceUpdater& add_service_scope(std::string_view service_name) noexcept {
    if (target_->service_scope_count >= PackageManifest::kMaxServiceScopes) {
      fail(foundation::StatusCode::OutOfRange);
      return *this;
    }
    auto& slot = target_->service_scopes[target_->service_scope_count++];
    if (!slot.assign(service_name) || slot.size() != service_name.size()) {
      fail(foundation::StatusCode::BufferTooSmall);
    }
    return *this;
  }

  PackageManifestInPlaceUpdater& add_intent_filter(const IntentFilter& filter) noexcept {
    if (target_->intent_filter_count >= PackageManifest::kMaxIntentFilters) {
      fail(foundation::StatusCode::OutOfRange);
      return *this;
    }
    target_->intent_filters[target_->intent_filter_count++] = filter;
    return *this;
  }

  [[nodiscard]] foundation::Status finish() const noexcept {
    if (!sticky_error_.is_ok()) {
      return sticky_error_;
    }
    return target_->validate();
  }

 private:
  void fail(foundation::StatusCode code) noexcept {
    if (sticky_error_.is_ok()) {
      sticky_error_ = foundation::Status{code};
    }
  }

  PackageManifest* target_;
  foundation::Status sticky_error_{foundation::Status::ok()};
};

static_assert(sizeof(PackageManifestInPlaceUpdater) <= 32U);

// Fluent builder constructing validated `PackageManifest` descriptors.
// On ESP32-S3 16 KB thread stacks, prefer `PackageManifestBuilder::populate(out_manifest)` or
// `PackageManifestInPlaceUpdater` to avoid allocating a 4.7 KB builder on the stack.
class PackageManifestBuilder {
 public:
  PackageManifestBuilder() noexcept = default;

  [[nodiscard]] static PackageManifestInPlaceUpdater populate(
      PackageManifest& out, bool reset_target = true) noexcept {
    return PackageManifestInPlaceUpdater{out, reset_target};
  }

  PackageManifestBuilder& with_app_id(std::string_view identifier) noexcept {
    if (!manifest_.app_id.assign(identifier) || manifest_.app_id.size() != identifier.size()) {
      fail(foundation::StatusCode::BufferTooSmall);
    }
    return *this;
  }

  PackageManifestBuilder& with_titles(std::string_view english_title,
                                      std::string_view russian_title) noexcept {
    if (!manifest_.display_title_en.assign(english_title) ||
        manifest_.display_title_en.size() != english_title.size() ||
        !manifest_.display_title_ru.assign(russian_title) ||
        manifest_.display_title_ru.size() != russian_title.size()) {
      fail(foundation::StatusCode::BufferTooSmall);
    }
    return *this;
  }

  PackageManifestBuilder& with_version(std::uint16_t major_ver, std::uint16_t minor_ver,
                                       std::uint16_t patch_ver = 0U) noexcept {
    manifest_.version = SemanticPackageVersion{major_ver, minor_ver, patch_ver};
    return *this;
  }

  PackageManifestBuilder& with_kind(PackageKind package_kind) noexcept {
    manifest_.kind = package_kind;
    return *this;
  }

  PackageManifestBuilder& with_category(ApplicationCategory app_category) noexcept {
    manifest_.category = app_category;
    return *this;
  }

  PackageManifestBuilder& with_launcher_shortcut(input::PhysicalKeyCode letter_key) noexcept {
    manifest_.launcher_shortcut_key = letter_key;
    return *this;
  }

  PackageManifestBuilder& with_psram_quota_bytes(std::uint32_t quota_bytes) noexcept {
    manifest_.psram_quota_bytes = quota_bytes;
    return *this;
  }

  PackageManifestBuilder& with_checkpoint_support(bool supported) noexcept {
    manifest_.supports_checkpoint = manifest_.sensitive_display_surface ? false : supported;
    return *this;
  }

  PackageManifestBuilder& with_prefer_flash_xip(bool prefer_xip) noexcept {
    manifest_.prefer_flash_xip = prefer_xip;
    return *this;
  }

  PackageManifestBuilder& with_sensitive_surface(bool sensitive) noexcept {
    manifest_.sensitive_display_surface = sensitive;
    if (sensitive) {
      manifest_.supports_checkpoint = false;
    }
    return *this;
  }

  PackageManifestBuilder& with_capabilities(ServiceCapabilityMask cap_mask) noexcept {
    manifest_.requested_capabilities |= cap_mask;
    return *this;
  }

  PackageManifestBuilder& add_directory_scope(storage::StandardDirectory dir,
                                              StorageScopeAccess access_mode,
                                              std::string_view subpath = {}) noexcept {
    if (manifest_.directory_scope_count >= PackageManifest::kMaxDirectoryScopes) {
      fail(foundation::StatusCode::OutOfRange);
      return *this;
    }
    DirectoryScopeRule& slot = manifest_.directory_scopes[manifest_.directory_scope_count++];
    slot.directory = dir;
    slot.access = access_mode;
    if (!slot.relative_subpath.assign(subpath) || slot.relative_subpath.size() != subpath.size()) {
      fail(foundation::StatusCode::BufferTooSmall);
    }
    return *this;
  }

  PackageManifestBuilder& add_service_scope(std::string_view service_name) noexcept {
    if (manifest_.service_scope_count >= PackageManifest::kMaxServiceScopes) {
      fail(foundation::StatusCode::OutOfRange);
      return *this;
    }
    auto& slot = manifest_.service_scopes[manifest_.service_scope_count++];
    if (!slot.assign(service_name) || slot.size() != service_name.size()) {
      fail(foundation::StatusCode::BufferTooSmall);
    }
    return *this;
  }

  PackageManifestBuilder& add_intent_filter(const IntentFilter& filter) noexcept {
    if (manifest_.intent_filter_count >= PackageManifest::kMaxIntentFilters) {
      fail(foundation::StatusCode::OutOfRange);
      return *this;
    }
    manifest_.intent_filters[manifest_.intent_filter_count++] = filter;
    return *this;
  }

  [[nodiscard]] foundation::Expected<PackageManifest> build() const noexcept {
    if (!sticky_error_.is_ok()) {
      return foundation::unexpected(sticky_error_);
    }
    const foundation::Status valid_st = manifest_.validate();
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }
    return manifest_;
  }

 private:
  void fail(foundation::StatusCode code) noexcept {
    if (sticky_error_.is_ok()) {
      sticky_error_ = foundation::Status{code};
    }
  }

  PackageManifest manifest_{};
  foundation::Status sticky_error_{foundation::Status::ok()};
};

static_assert(is_valid_app_identifier("gbx.telegram"));
static_assert(is_valid_app_identifier("gbx.mesh_chat"));
static_assert(!is_valid_app_identifier("../escape"));
static_assert(!is_valid_app_identifier("UPPERCASE"));

}  // namespace gbx::api::application
