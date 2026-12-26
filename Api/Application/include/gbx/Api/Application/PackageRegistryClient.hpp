/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiApplication
 * File:   PackageRegistryClient.hpp
 *
 * Layer 2 application lifecycle, manifest, settings, and runtime API header for package registry client.
 * Primary types: PackageSignatureStatus, FlashXipResidency, PackageQuarantineState, PackageCatalogCursor.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Application/PackageManifest.hpp"
#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::application {

inline constexpr std::string_view kPackageRegistryServiceName = "gbx.app.package_registry";
inline constexpr ipc::ProtocolId kPackageRegistryProtocol =
    ipc::protocol_id_from_name(kPackageRegistryServiceName);

enum class PackageSignatureStatus : std::uint8_t {
  UnsignedDevelopment = 0U,
  VerifiedSystemKey = 1U,
  VerifiedUserTrustedKey = 2U,
  UntrustedSignerKey = 3U,
  SignatureMismatchCorrupt = 4U,
};

// Placement state of a `.gbx` application or `.gbdl` library in the ~8.8 MB Internal Flash XIP
// cache partition (`0x720000 - 0xFFFFFF`), freeing 8 MB External PSRAM for maps/emulators/data.
enum class FlashXipResidency : std::uint8_t {
  PsramXipDefault = 0U,      // Loaded on demand from microSD directly into 64 KB PSRAM MMU pages
  CachedLruInFlash = 1U,     // Opportunistically cached in Internal Flash XIP (evictable via LRU)
  PinnedInFlashXip = 2U,     // Explicitly pinned in Internal Flash XIP for zero-PSRAM hot launch
  IneligibleOversized = 3U,  // Binary exceeds Flash XIP single-module slot budget
};

// World1 fault isolation & automatic crash-loop quarantine telemetry for a `.gbx` package.
struct PackageQuarantineState {
  static constexpr std::uint16_t kDefaultQuarantineThreshold = 3U;

  bool is_quarantined{false};
  std::uint16_t consecutive_crash_count{0U};
  std::uint32_t last_exception_cause{0U};
  foundation::MonotonicTime last_fault_timestamp{};
  storage::Path latest_minidump_path{};

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_bool(is_quarantined);
    (void)writer.write_u16(consecutive_crash_count);
    (void)writer.write_u32(last_exception_cause);
    (void)writer.write_monotonic_time(last_fault_timestamp);
    return writer.write_string(latest_minidump_path.view());
  }

  [[nodiscard]] static foundation::Expected<PackageQuarantineState> decode(
      ipc::MessageReader& reader) noexcept {
    const auto quar = reader.read_bool();
    const auto count = reader.read_u16();
    const auto cause = reader.read_u32();
    const auto ts = reader.read_monotonic_time();
    const auto dump_sv = reader.read_string(storage::Path::kMaxPathBytes);
    if (!quar.has_value() || !count.has_value() || !cause.has_value() || !ts.has_value() ||
        !dump_sv.has_value()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    PackageQuarantineState out{};
    out.is_quarantined = quar.value();
    out.consecutive_crash_count = count.value();
    out.last_exception_cause = cause.value();
    out.last_fault_timestamp = ts.value();
    if (!dump_sv.value().empty()) {
      const auto parsed = storage::Path::parse_normalized(dump_sv.value());
      if (!parsed.has_value()) {
        return foundation::unexpected(parsed.error());
      }
      out.latest_minidump_path = parsed.value();
    }
    return out;
  }
};

// Pagination cursor tracking catalog generation and item offset across bounded IPC pages so callers
// never allocate `N * sizeof(InstalledPackageInfo)` (`5.3 KB` each) on stack or overflow sync RPC
// buffers when scanning large microSD `/sd/apps` catalogs.
struct PackageCatalogCursor {
  std::uint16_t next_offset{0U};
  std::uint16_t total_matching{0U};
  std::uint64_t catalog_generation{0ULL};
  bool reached_end{false};

  [[nodiscard]] static constexpr PackageCatalogCursor from_start() noexcept {
    return PackageCatalogCursor{};
  }

  [[nodiscard]] constexpr bool has_more() const noexcept { return !reached_end; }

  constexpr void reset() noexcept {
    next_offset = 0U;
    total_matching = 0U;
    catalog_generation = 0ULL;
    reached_end = false;
  }

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_u16(next_offset);
    (void)writer.write_u16(total_matching);
    (void)writer.write_u64(catalog_generation);
    return writer.write_bool(reached_end);
  }

  [[nodiscard]] static foundation::Expected<PackageCatalogCursor> decode(
      ipc::MessageReader& reader) noexcept {
    const auto off = reader.read_u16();
    const auto tot = reader.read_u16();
    const auto gen = reader.read_u64();
    const auto end = reader.read_bool();
    if (!off.has_value() || !tot.has_value() || !gen.has_value() || !end.has_value()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return PackageCatalogCursor{off.value(), tot.value(), gen.value(), end.value()};
  }
};

struct InstalledPackageInfo;

// Compact `<= 208`-byte catalog summary for Home Launcher grids, single-letter BBOS quick-launch
// tables, Settings XIP manager rows, and Terminal `pkg list` views (over 26x smaller than
// `InstalledPackageInfo` by omitting variable VFS scope arrays, service arrays, and IntentFilters).
struct PackageCatalogSummary {
  foundation::StaticString<PackageManifest::kMaxAppIdBytes> app_id{};
  foundation::StaticString<PackageManifest::kMaxTitleEnBytes> display_title_en{};
  foundation::StaticString<PackageManifest::kMaxTitleRuBytes> display_title_ru{};
  ServiceCapabilityMask requested_capabilities{};
  std::uint32_t image_size_bytes{0U};
  std::uint32_t psram_quota_bytes{PackageManifest::kDefaultPsramQuotaBytes};
  SemanticPackageVersion version{1U, 0U, 0U};
  std::uint16_t consecutive_crash_count{0U};
  PackageKind kind{PackageKind::InteractiveApplication};
  ApplicationCategory category{ApplicationCategory::PersonalInformation};
  input::PhysicalKeyCode launcher_shortcut_key{input::PhysicalKeyCode::None};
  PackageSignatureStatus signature_status{PackageSignatureStatus::UnsignedDevelopment};
  FlashXipResidency xip_residency{FlashXipResidency::PsramXipDefault};
  bool is_quarantined{false};
  bool supports_checkpoint{true};
  bool prefer_flash_xip{false};
  bool sensitive_display_surface{false};

  [[nodiscard]] std::string_view localized_title(bool prefer_russian) const noexcept {
    if (prefer_russian && !display_title_ru.empty()) {
      return display_title_ru.view();
    }
    return !display_title_en.empty() ? display_title_en.view() : app_id.view();
  }

  [[nodiscard]] constexpr bool is_launchable() const noexcept {
    return !is_quarantined &&
           signature_status != PackageSignatureStatus::SignatureMismatchCorrupt;
  }

  [[nodiscard]] constexpr bool requests_high_privilege() const noexcept {
    return requested_capabilities.requests_high_privilege();
  }

  [[nodiscard]] static PackageCatalogSummary from_installed_info(
      const InstalledPackageInfo& full_info) noexcept;

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_string(app_id.view());
    (void)writer.write_string(display_title_en.view());
    (void)writer.write_string(display_title_ru.view());
    (void)writer.write_u64(requested_capabilities.bits());
    (void)writer.write_u32(image_size_bytes);
    (void)writer.write_u32(psram_quota_bytes);
    (void)writer.write_u16(version.major);
    (void)writer.write_u16(version.minor);
    (void)writer.write_u16(version.patch);
    (void)writer.write_u16(consecutive_crash_count);
    (void)writer.write_u8(static_cast<std::uint8_t>(kind));
    (void)writer.write_u8(static_cast<std::uint8_t>(category));
    (void)writer.write_u8(static_cast<std::uint8_t>(launcher_shortcut_key));
    (void)writer.write_u8(static_cast<std::uint8_t>(signature_status));
    (void)writer.write_u8(static_cast<std::uint8_t>(xip_residency));
    (void)writer.write_bool(is_quarantined);
    (void)writer.write_bool(supports_checkpoint);
    (void)writer.write_bool(prefer_flash_xip);
    return writer.write_bool(sensitive_display_surface);
  }

  [[nodiscard]] static foundation::Expected<PackageCatalogSummary> decode(
      ipc::MessageReader& reader) noexcept {
    const auto id_sv = reader.read_string(PackageManifest::kMaxAppIdBytes);
    const auto en_sv = reader.read_string(PackageManifest::kMaxTitleEnBytes);
    const auto ru_sv = reader.read_string(PackageManifest::kMaxTitleRuBytes);
    const auto cap_bits = reader.read_u64();
    const auto img_sz = reader.read_u32();
    const auto quota_sz = reader.read_u32();
    const auto v_maj = reader.read_u16();
    const auto v_min = reader.read_u16();
    const auto v_pat = reader.read_u16();
    const auto crashes = reader.read_u16();
    const auto raw_kind = reader.read_u8();
    const auto raw_cat = reader.read_u8();
    const auto raw_key = reader.read_u8();
    const auto raw_sig = reader.read_u8();
    const auto raw_xip = reader.read_u8();
    const auto quar = reader.read_bool();
    const auto sup_chk = reader.read_bool();
    const auto pref_xip = reader.read_bool();
    const auto sens = reader.read_bool();

    if (!id_sv.has_value() || !en_sv.has_value() || !ru_sv.has_value() || !cap_bits.has_value() ||
        !img_sz.has_value() || !quota_sz.has_value() || !v_maj.has_value() || !v_min.has_value() ||
        !v_pat.has_value() || !crashes.has_value() || !raw_kind.has_value() ||
        !raw_cat.has_value() || !raw_key.has_value() || !raw_sig.has_value() ||
        !raw_xip.has_value() || !quar.has_value() || !sup_chk.has_value() ||
        !pref_xip.has_value() || !sens.has_value() ||
        !is_valid_app_identifier(id_sv.value()) ||
        raw_sig.value() >
            static_cast<std::uint8_t>(PackageSignatureStatus::SignatureMismatchCorrupt) ||
        raw_xip.value() > static_cast<std::uint8_t>(FlashXipResidency::IneligibleOversized)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    PackageCatalogSummary out{};
    (void)out.app_id.assign(id_sv.value());
    (void)out.display_title_en.assign(en_sv.value());
    (void)out.display_title_ru.assign(ru_sv.value());
    out.requested_capabilities = ServiceCapabilityMask{cap_bits.value()};
    out.image_size_bytes = img_sz.value();
    out.psram_quota_bytes = quota_sz.value();
    out.version = SemanticPackageVersion{v_maj.value(), v_min.value(), v_pat.value()};
    out.consecutive_crash_count = crashes.value();
    out.kind = static_cast<PackageKind>(raw_kind.value());
    out.category = static_cast<ApplicationCategory>(raw_cat.value());
    out.launcher_shortcut_key = static_cast<input::PhysicalKeyCode>(raw_key.value());
    out.signature_status = static_cast<PackageSignatureStatus>(raw_sig.value());
    out.xip_residency = static_cast<FlashXipResidency>(raw_xip.value());
    out.is_quarantined = quar.value();
    out.supports_checkpoint = sup_chk.value();
    out.prefer_flash_xip = pref_xip.value();
    out.sensitive_display_surface = sens.value();
    return out;
  }
};

// Full installed `/sd/apps/<app_id>/app.gbx` package descriptor returned by `inspect_package` and
// paginated `enumerate_packages_page`. Prefer `PackageCatalogSummary` for UI list/grid views.
struct InstalledPackageInfo {
  PackageManifest manifest{};
  storage::Path binary_path{};
  std::uint32_t image_size_bytes{0U};
  std::array<std::uint8_t, 32U> sha256_digest{};
  PackageSignatureStatus signature_status{PackageSignatureStatus::UnsignedDevelopment};
  FlashXipResidency xip_residency{FlashXipResidency::PsramXipDefault};
  PackageQuarantineState quarantine{};

  [[nodiscard]] constexpr bool is_launchable() const noexcept {
    return !quarantine.is_quarantined &&
           signature_status != PackageSignatureStatus::SignatureMismatchCorrupt;
  }

  [[nodiscard]] PackageCatalogSummary to_summary() const noexcept {
    return PackageCatalogSummary::from_installed_info(*this);
  }

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    const foundation::Status mst = manifest.encode(writer);
    if (!mst.is_ok()) {
      return mst;
    }
    (void)writer.write_string(binary_path.view());
    (void)writer.write_u32(image_size_bytes);
    for (std::uint8_t b : sha256_digest) {
      (void)writer.write_u8(b);
    }
    (void)writer.write_u8(static_cast<std::uint8_t>(signature_status));
    (void)writer.write_u8(static_cast<std::uint8_t>(xip_residency));
    return quarantine.encode(writer);
  }

  [[nodiscard]] static foundation::Expected<InstalledPackageInfo> decode(
      ipc::MessageReader& reader) noexcept {
    auto man_res = PackageManifest::decode(reader);
    if (!man_res.has_value()) {
      return foundation::unexpected(man_res.error());
    }
    const auto bin_sv = reader.read_string(storage::Path::kMaxPathBytes);
    const auto img_sz = reader.read_u32();
    if (!bin_sv.has_value() || !img_sz.has_value()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const auto bin_path = storage::Path::parse_normalized(bin_sv.value());
    if (!bin_path.has_value()) {
      return foundation::unexpected(bin_path.error());
    }

    InstalledPackageInfo out{};
    out.manifest = man_res.value();
    out.binary_path = bin_path.value();
    out.image_size_bytes = img_sz.value();
    for (std::size_t idx = 0U; idx < out.sha256_digest.size(); ++idx) {
      const auto b = reader.read_u8();
      if (!b.has_value()) {
        return foundation::unexpected(b.error());
      }
      out.sha256_digest[idx] = b.value();
    }
    const auto raw_sig = reader.read_u8();
    const auto raw_xip = reader.read_u8();
    if (!raw_sig.has_value() || !raw_xip.has_value() ||
        raw_sig.value() >
            static_cast<std::uint8_t>(PackageSignatureStatus::SignatureMismatchCorrupt) ||
        raw_xip.value() > static_cast<std::uint8_t>(FlashXipResidency::IneligibleOversized)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    out.signature_status = static_cast<PackageSignatureStatus>(raw_sig.value());
    out.xip_residency = static_cast<FlashXipResidency>(raw_xip.value());
    auto quar_res = PackageQuarantineState::decode(reader);
    if (!quar_res.has_value()) {
      return foundation::unexpected(quar_res.error());
    }
    out.quarantine = quar_res.value();
    return out;
  }
};

inline PackageCatalogSummary PackageCatalogSummary::from_installed_info(
    const InstalledPackageInfo& full_info) noexcept {
  PackageCatalogSummary summary{};
  summary.app_id = full_info.manifest.app_id;
  summary.display_title_en = full_info.manifest.display_title_en;
  summary.display_title_ru = full_info.manifest.display_title_ru;
  summary.requested_capabilities = full_info.manifest.requested_capabilities;
  summary.image_size_bytes = full_info.image_size_bytes;
  summary.psram_quota_bytes = full_info.manifest.psram_quota_bytes;
  summary.version = full_info.manifest.version;
  summary.consecutive_crash_count = full_info.quarantine.consecutive_crash_count;
  summary.kind = full_info.manifest.kind;
  summary.category = full_info.manifest.category;
  summary.launcher_shortcut_key = full_info.manifest.launcher_shortcut_key;
  summary.signature_status = full_info.signature_status;
  summary.xip_residency = full_info.xip_residency;
  summary.is_quarantined = full_info.quarantine.is_quarantined;
  summary.supports_checkpoint = full_info.manifest.supports_checkpoint;
  summary.prefer_flash_xip = full_info.manifest.prefer_flash_xip;
  summary.sensitive_display_surface = full_info.manifest.sensitive_display_surface;
  return summary;
}

// Installed `/sd/lib/*.gbdl` shared dynamic library record.
struct InstalledSharedLibraryInfo {
  foundation::StaticString<47U> library_name{};
  SemanticPackageVersion version{1U, 0U, 0U};
  storage::Path library_path{};
  std::uint32_t code_size_bytes{0U};
  PackageSignatureStatus signature_status{PackageSignatureStatus::UnsignedDevelopment};
  FlashXipResidency xip_residency{FlashXipResidency::PsramXipDefault};
  std::uint16_t active_dependent_processes{0U};

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_string(library_name.view());
    (void)writer.write_u16(version.major);
    (void)writer.write_u16(version.minor);
    (void)writer.write_u16(version.patch);
    (void)writer.write_string(library_path.view());
    (void)writer.write_u32(code_size_bytes);
    (void)writer.write_u8(static_cast<std::uint8_t>(signature_status));
    (void)writer.write_u8(static_cast<std::uint8_t>(xip_residency));
    return writer.write_u16(active_dependent_processes);
  }

  [[nodiscard]] static foundation::Expected<InstalledSharedLibraryInfo> decode(
      ipc::MessageReader& reader) noexcept {
    const auto name_sv = reader.read_string(47U);
    const auto v_maj = reader.read_u16();
    const auto v_min = reader.read_u16();
    const auto v_pat = reader.read_u16();
    const auto path_sv = reader.read_string(storage::Path::kMaxPathBytes);
    const auto code_sz = reader.read_u32();
    const auto raw_sig = reader.read_u8();
    const auto raw_xip = reader.read_u8();
    const auto deps = reader.read_u16();
    if (!name_sv.has_value() || !v_maj.has_value() || !v_min.has_value() || !v_pat.has_value() ||
        !path_sv.has_value() || !code_sz.has_value() || !raw_sig.has_value() ||
        !raw_xip.has_value() || !deps.has_value() ||
        raw_sig.value() >
            static_cast<std::uint8_t>(PackageSignatureStatus::SignatureMismatchCorrupt) ||
        raw_xip.value() > static_cast<std::uint8_t>(FlashXipResidency::IneligibleOversized)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const auto parsed_path = storage::Path::parse_normalized(path_sv.value());
    if (!parsed_path.has_value()) {
      return foundation::unexpected(parsed_path.error());
    }
    InstalledSharedLibraryInfo out{};
    (void)out.library_name.assign(name_sv.value());
    out.version = SemanticPackageVersion{v_maj.value(), v_min.value(), v_pat.value()};
    out.library_path = parsed_path.value();
    out.code_size_bytes = code_sz.value();
    out.signature_status = static_cast<PackageSignatureStatus>(raw_sig.value());
    out.xip_residency = static_cast<FlashXipResidency>(raw_xip.value());
    out.active_dependent_processes = deps.value();
    return out;
  }
};

// Utilization telemetry of the Internal Flash XIP module cache partition.
struct FlashXipPartitionTelemetry {
  std::uint32_t total_partition_bytes{0U};
  std::uint32_t occupied_bytes{0U};
  std::uint32_t pinned_bytes{0U};
  std::uint16_t cached_package_count{0U};
  std::uint16_t pinned_package_count{0U};

  [[nodiscard]] constexpr std::uint32_t reclaimable_lru_bytes() const noexcept {
    return (occupied_bytes >= pinned_bytes) ? (occupied_bytes - pinned_bytes) : 0U;
  }

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_u32(total_partition_bytes);
    (void)writer.write_u32(occupied_bytes);
    (void)writer.write_u32(pinned_bytes);
    (void)writer.write_u16(cached_package_count);
    return writer.write_u16(pinned_package_count);
  }

  [[nodiscard]] static foundation::Expected<FlashXipPartitionTelemetry> decode(
      ipc::MessageReader& reader) noexcept {
    const auto tot = reader.read_u32();
    const auto occ = reader.read_u32();
    const auto pin = reader.read_u32();
    const auto c_cnt = reader.read_u16();
    const auto p_cnt = reader.read_u16();
    if (!tot.has_value() || !occ.has_value() || !pin.has_value() || !c_cnt.has_value() ||
        !p_cnt.has_value()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return FlashXipPartitionTelemetry{
        tot.value(), occ.value(), pin.value(), c_cnt.value(), p_cnt.value()};
  }
};

static_assert(sizeof(PackageCatalogSummary) <= 208U,
              "PackageCatalogSummary must remain compact (<= 208 B) for bounded stack/IPC pages");
static_assert(sizeof(PackageCatalogSummary) * 20U < sizeof(InstalledPackageInfo),
              "PackageCatalogSummary must be >20x smaller than full InstalledPackageInfo");

// Client inspecting installed `/sd/apps/*.gbx` applications and `/sd/lib/*.gbdl` shared libraries,
// verifying signatures, pinning hot modules into Internal Flash XIP cache, and managing World1
// crash-quarantine state.
// Supports both compact paginated `PackageCatalogSummary` enumeration (8 summaries / `<= 2 KB`
// IPC page) and 1-item-per-page full `InstalledPackageInfo` streaming (`<= 6 KB` IPC page), with
// every `async_*` method suspending non-blockingly on `WaitSet` / `EventLoop` via `ipc::RpcClient`.
class PackageRegistryClient {
 public:
  static constexpr ipc::MethodOrdinal kMethodEnumerateSummariesPage = 1U;
  static constexpr ipc::MethodOrdinal kMethodEnumerateFullPackagesPage = 2U;
  static constexpr ipc::MethodOrdinal kMethodEnumerateSharedLibrariesPage = 3U;
  static constexpr ipc::MethodOrdinal kMethodInspectPackage = 4U;
  static constexpr ipc::MethodOrdinal kMethodVerifyPackageFile = 5U;
  static constexpr ipc::MethodOrdinal kMethodPinInFlashXip = 6U;
  static constexpr ipc::MethodOrdinal kMethodUnpinFromFlashXip = 7U;
  static constexpr ipc::MethodOrdinal kMethodQueryFlashXipTelemetry = 8U;
  static constexpr ipc::MethodOrdinal kMethodQueryQuarantineState = 9U;
  static constexpr ipc::MethodOrdinal kMethodClearQuarantine = 10U;
  static constexpr ipc::MethodOrdinal kMethodRescanSdCatalog = 11U;

  static constexpr std::size_t kMaxSummariesPerRpcPage = 8U;
  static constexpr std::size_t kMaxSharedLibrariesPerRpcPage = 4U;

  PackageRegistryClient() noexcept = default;
  explicit PackageRegistryClient(system::DescriptorHandle registry_endpoint) noexcept
      : rpc_(std::move(registry_endpoint), kPackageRegistryProtocol) {}
  explicit PackageRegistryClient(ipc::RpcClient rpc_client) noexcept
      : rpc_(std::move(rpc_client)) {}

  PackageRegistryClient(const PackageRegistryClient&) = delete;
  PackageRegistryClient& operator=(const PackageRegistryClient&) = delete;
  PackageRegistryClient(PackageRegistryClient&&) noexcept = default;
  PackageRegistryClient& operator=(PackageRegistryClient&&) noexcept = default;
  ~PackageRegistryClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<PackageRegistryClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<PackageRegistryClient>> async_connect(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto dir = ipc::ServiceDirectory::connect(foundation::Deadline::immediate());
    if (!dir.has_value()) {
      co_return foundation::unexpected(dir.error());
    }
    auto endpoint_res = co_await dir.value().async_connect_service(
        kPackageRegistryServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!endpoint_res.has_value()) {
      co_return foundation::unexpected(endpoint_res.error());
    }
    co_return PackageRegistryClient{std::move(endpoint_res).value()};
  }

  [[nodiscard]] static PackageRegistryClient adopt(
      system::DescriptorHandle registry_endpoint) noexcept {
    return PackageRegistryClient{std::move(registry_endpoint)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  // --- Compact `PackageCatalogSummary` enumeration (recommended for UI grids & CLI listings) ---

  // Fetches one bounded page of compact `PackageCatalogSummary` records advancing `inout_cursor`.
  [[nodiscard]] foundation::Expected<std::size_t> enumerate_catalog_summaries(
      std::span<PackageCatalogSummary> out_page,
      PackageCatalogCursor& inout_cursor,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (out_page.empty() || inout_cursor.reached_end) {
      inout_cursor.reached_end = inout_cursor.reached_end || out_page.empty();
      return std::size_t{0U};
    }
    const auto page_limit = static_cast<std::uint16_t>(
        (out_page.size() < kMaxSummariesPerRpcPage) ? out_page.size() : kMaxSummariesPerRpcPage);

    ipc::InlineMessageWriter<48U> req{};
    const foundation::Status cur_st = inout_cursor.encode(req);
    if (!cur_st.is_ok()) {
      return foundation::unexpected(cur_st);
    }
    (void)req.write_u16(page_limit);

    ipc::InlineMessageReceiveBuffer<2048U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status call_st =
        rpc_.call(kMethodEnumerateSummariesPage, req, rep, deadline);
    if (!call_st.is_ok()) {
      return foundation::unexpected(call_st);
    }

    const auto next_cur = PackageCatalogCursor::decode(rep);
    const auto item_count = rep.read_u16();
    if (!next_cur.has_value() || !item_count.has_value() || item_count.value() > page_limit) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    for (std::uint16_t idx = 0U; idx < item_count.value(); ++idx) {
      auto item = PackageCatalogSummary::decode(rep);
      if (!item.has_value()) {
        return foundation::unexpected(item.error());
      }
      out_page[idx] = item.value();
    }
    inout_cursor = next_cur.value();
    if (item_count.value() == 0U) {
      inout_cursor.reached_end = true;
    }
    return static_cast<std::size_t>(item_count.value());
  }

  // Fills `out_summaries` across automatic 8-item `<= 2 KB` cursor pages.
  [[nodiscard]] foundation::Expected<std::size_t> enumerate_catalog_summaries(
      std::span<PackageCatalogSummary> out_summaries,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    PackageCatalogCursor cursor = PackageCatalogCursor::from_start();
    std::size_t total = 0U;
    while (total < out_summaries.size() && cursor.has_more()) {
      const auto fetched = enumerate_catalog_summaries(out_summaries.subspan(total), cursor,
                                                       deadline);
      if (!fetched.has_value()) {
        return foundation::unexpected(fetched.error());
      }
      if (fetched.value() == 0U) {
        break;
      }
      total += fetched.value();
    }
    return total;
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>>
  async_enumerate_catalog_summaries(
      std::span<PackageCatalogSummary> out_page, PackageCatalogCursor& inout_cursor,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (out_page.empty() || inout_cursor.reached_end) {
      co_return std::size_t{0U};
    }
    const auto page_limit = static_cast<std::uint16_t>(
        (out_page.size() < kMaxSummariesPerRpcPage) ? out_page.size() : kMaxSummariesPerRpcPage);

    ipc::InlineMessageWriter<48U> req{};
    const foundation::Status cur_st = inout_cursor.encode(req);
    if (!cur_st.is_ok()) {
      co_return foundation::unexpected(cur_st);
    }
    (void)req.write_u16(page_limit);

    ipc::InlineMessageReceiveBuffer<2048U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status call_st =
        co_await rpc_.async_call(kMethodEnumerateSummariesPage, req, rep, deadline, executor);
    if (!call_st.is_ok()) {
      co_return foundation::unexpected(call_st);
    }

    const auto next_cur = PackageCatalogCursor::decode(rep);
    const auto item_count = rep.read_u16();
    if (!next_cur.has_value() || !item_count.has_value() || item_count.value() > page_limit) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    for (std::uint16_t idx = 0U; idx < item_count.value(); ++idx) {
      auto item = PackageCatalogSummary::decode(rep);
      if (!item.has_value()) {
        co_return foundation::unexpected(item.error());
      }
      out_page[idx] = item.value();
    }
    inout_cursor = next_cur.value();
    if (item_count.value() == 0U) {
      inout_cursor.reached_end = true;
    }
    co_return static_cast<std::size_t>(item_count.value());
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>>
  async_enumerate_catalog_summaries(
      std::span<PackageCatalogSummary> out_summaries,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    PackageCatalogCursor cursor = PackageCatalogCursor::from_start();
    std::size_t total = 0U;
    while (total < out_summaries.size() && cursor.has_more()) {
      const auto fetched = co_await async_enumerate_catalog_summaries(
          out_summaries.subspan(total), cursor, executor, deadline);
      if (!fetched.has_value()) {
        co_return foundation::unexpected(fetched.error());
      }
      if (fetched.value() == 0U) {
        break;
      }
      total += fetched.value();
    }
    co_return total;
  }

  // --- Full `InstalledPackageInfo` paginated & full-span enumeration ---

  // Streams full `InstalledPackageInfo` records strictly 1 package per `<= 6 KB` RPC transaction
  // so no single IPC message ever overflows kernel synchronous endpoint buffers.
  [[nodiscard]] foundation::Expected<std::size_t> enumerate_packages_page(
      std::span<InstalledPackageInfo> out_page, PackageCatalogCursor& inout_cursor,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (out_page.empty() || inout_cursor.reached_end) {
      return std::size_t{0U};
    }
    std::size_t written = 0U;
    while (written < out_page.size() && inout_cursor.has_more()) {
      ipc::InlineMessageWriter<48U> req{};
      const foundation::Status cur_st = inout_cursor.encode(req);
      if (!cur_st.is_ok()) {
        return foundation::unexpected(cur_st);
      }

      ipc::InlineMessageReceiveBuffer<6144U> rep_buf{};
      ipc::MessageReader rep = rep_buf.prepare_reader();
      const foundation::Status call_st =
          rpc_.call(kMethodEnumerateFullPackagesPage, req, rep, deadline);
      if (!call_st.is_ok()) {
        return foundation::unexpected(call_st);
      }

      const auto next_cur = PackageCatalogCursor::decode(rep);
      const auto has_pkg = rep.read_bool();
      if (!next_cur.has_value() || !has_pkg.has_value()) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
      }
      inout_cursor = next_cur.value();
      if (!has_pkg.value()) {
        inout_cursor.reached_end = true;
        break;
      }
      auto pkg = InstalledPackageInfo::decode(rep);
      if (!pkg.has_value()) {
        return foundation::unexpected(pkg.error());
      }
      out_page[written++] = pkg.value();
    }
    return written;
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_enumerate_packages_page(
      std::span<InstalledPackageInfo> out_page, PackageCatalogCursor& inout_cursor,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (out_page.empty() || inout_cursor.reached_end) {
      co_return std::size_t{0U};
    }
    std::size_t written = 0U;
    while (written < out_page.size() && inout_cursor.has_more()) {
      ipc::InlineMessageWriter<48U> req{};
      const foundation::Status cur_st = inout_cursor.encode(req);
      if (!cur_st.is_ok()) {
        co_return foundation::unexpected(cur_st);
      }

      ipc::InlineMessageReceiveBuffer<6144U> rep_buf{};
      ipc::MessageReader rep = rep_buf.prepare_reader();
      const foundation::Status call_st =
          co_await rpc_.async_call(kMethodEnumerateFullPackagesPage, req, rep, deadline, executor);
      if (!call_st.is_ok()) {
        co_return foundation::unexpected(call_st);
      }

      const auto next_cur = PackageCatalogCursor::decode(rep);
      const auto has_pkg = rep.read_bool();
      if (!next_cur.has_value() || !has_pkg.has_value()) {
        co_return foundation::unexpected(
            foundation::Status{foundation::StatusCode::MalformedPayload});
      }
      inout_cursor = next_cur.value();
      if (!has_pkg.value()) {
        inout_cursor.reached_end = true;
        break;
      }
      auto pkg = InstalledPackageInfo::decode(rep);
      if (!pkg.has_value()) {
        co_return foundation::unexpected(pkg.error());
      }
      out_page[written++] = pkg.value();
    }
    co_return written;
  }

  // Enumerates installed `/sd/apps/*.gbx` packages into `out_packages` and returns total written.
  [[nodiscard]] foundation::Expected<std::size_t> enumerate_packages(
      std::span<InstalledPackageInfo> out_packages) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_enumerate_packages(
      std::span<InstalledPackageInfo> out_packages,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    PackageCatalogCursor cursor = PackageCatalogCursor::from_start();
    co_return co_await async_enumerate_packages_page(out_packages, cursor, executor, deadline);
  }

  // Enumerates installed `/sd/lib/*.gbdl` shared platform libraries.
  [[nodiscard]] foundation::Expected<std::size_t> enumerate_shared_libraries(
      std::span<InstalledSharedLibraryInfo> out_libraries) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>>
  async_enumerate_shared_libraries(
      std::span<InstalledSharedLibraryInfo> out_libraries,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (out_libraries.empty()) {
      co_return std::size_t{0U};
    }
    std::size_t total = 0U;
    std::uint16_t offset = 0U;
    while (total < out_libraries.size()) {
      const std::size_t rem = out_libraries.size() - total;
      const auto page_lim = static_cast<std::uint16_t>(
          (rem < kMaxSharedLibrariesPerRpcPage) ? rem : kMaxSharedLibrariesPerRpcPage);

      ipc::InlineMessageWriter<32U> req{};
      (void)req.write_u16(offset);
      (void)req.write_u16(page_lim);

      ipc::InlineMessageReceiveBuffer<2048U> rep_buf{};
      ipc::MessageReader rep = rep_buf.prepare_reader();
      const foundation::Status st = co_await rpc_.async_call(
          kMethodEnumerateSharedLibrariesPage, req, rep, deadline, executor);
      if (!st.is_ok()) {
        co_return foundation::unexpected(st);
      }

      const auto cnt = rep.read_u16();
      const auto more = rep.read_bool();
      if (!cnt.has_value() || !more.has_value() || cnt.value() > page_lim) {
        co_return foundation::unexpected(
            foundation::Status{foundation::StatusCode::MalformedPayload});
      }
      for (std::uint16_t idx = 0U; idx < cnt.value(); ++idx) {
        auto lib = InstalledSharedLibraryInfo::decode(rep);
        if (!lib.has_value()) {
          co_return foundation::unexpected(lib.error());
        }
        out_libraries[total++] = lib.value();
      }
      if (!more.value() || cnt.value() == 0U) {
        break;
      }
      offset = static_cast<std::uint16_t>(offset + cnt.value());
    }
    co_return total;
  }

  [[nodiscard]] foundation::Expected<InstalledPackageInfo> inspect_package(
      std::string_view app_id) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<InstalledPackageInfo>> async_inspect_package(
      std::string_view app_id, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_valid_app_identifier(app_id)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    ipc::InlineMessageWriter<64U> req{};
    (void)req.write_string(app_id);

    ipc::InlineMessageReceiveBuffer<6144U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status st =
        co_await rpc_.async_call(kMethodInspectPackage, req, rep, deadline, executor);
    if (!st.is_ok()) {
      co_return foundation::unexpected(st);
    }
    co_return InstalledPackageInfo::decode(rep);
  }

  [[nodiscard]] foundation::Expected<InstalledPackageInfo> verify_package_file(
      const storage::Path& gbx_file_path) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<InstalledPackageInfo>>
  async_verify_package_file(
      storage::Path gbx_file_path, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (gbx_file_path.empty()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    ipc::InlineMessageWriter<320U> req{};
    (void)req.write_string(gbx_file_path.view());

    ipc::InlineMessageReceiveBuffer<6144U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status st =
        co_await rpc_.async_call(kMethodVerifyPackageFile, req, rep, deadline, executor);
    if (!st.is_ok()) {
      co_return foundation::unexpected(st);
    }
    co_return InstalledPackageInfo::decode(rep);
  }

  // Pins or unpins a frequently used `.gbx` module in the Internal Flash XIP cache partition.
  // Requires `ServiceCapability::PackageAdmin`.
  [[nodiscard]] foundation::Status pin_in_flash_xip(std::string_view app_id) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_pin_in_flash_xip(
      std::string_view app_id, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_valid_app_identifier(app_id)) {
      co_return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    ipc::InlineMessageWriter<64U> req{};
    (void)req.write_string(app_id);

    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(kMethodPinInFlashXip, req, rep, deadline, executor);
  }

  [[nodiscard]] foundation::Status unpin_from_flash_xip(std::string_view app_id) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_unpin_from_flash_xip(
      std::string_view app_id, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_valid_app_identifier(app_id)) {
      co_return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    ipc::InlineMessageWriter<64U> req{};
    (void)req.write_string(app_id);

    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(kMethodUnpinFromFlashXip, req, rep, deadline, executor);
  }

  [[nodiscard]] foundation::Expected<FlashXipPartitionTelemetry> query_flash_xip_telemetry()
      const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<FlashXipPartitionTelemetry>>
  async_query_flash_xip_telemetry(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    ipc::InlineMessageWriter<16U> req{};
    ipc::InlineMessageReceiveBuffer<64U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status st =
        co_await rpc_.async_call(kMethodQueryFlashXipTelemetry, req, rep, deadline, executor);
    if (!st.is_ok()) {
      co_return foundation::unexpected(st);
    }
    co_return FlashXipPartitionTelemetry::decode(rep);
  }

  // Queries or resets crash-loop quarantine state after an application fault in World1.
  [[nodiscard]] foundation::Expected<PackageQuarantineState> query_quarantine_state(
      std::string_view app_id) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<PackageQuarantineState>>
  async_query_quarantine_state(
      std::string_view app_id, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_valid_app_identifier(app_id)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    ipc::InlineMessageWriter<64U> req{};
    (void)req.write_string(app_id);

    ipc::InlineMessageReceiveBuffer<384U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status st =
        co_await rpc_.async_call(kMethodQueryQuarantineState, req, rep, deadline, executor);
    if (!st.is_ok()) {
      co_return foundation::unexpected(st);
    }
    co_return PackageQuarantineState::decode(rep);
  }

  [[nodiscard]] foundation::Status clear_quarantine(std::string_view app_id) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_clear_quarantine(
      std::string_view app_id, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_valid_app_identifier(app_id)) {
      co_return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    ipc::InlineMessageWriter<64U> req{};
    (void)req.write_string(app_id);

    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    co_return co_await rpc_.async_call(kMethodClearQuarantine, req, rep, deadline, executor);
  }

  // Triggers an incremental `/sd/apps` and `/sd/lib` rescan (e.g. after USB MSC unmount or SD swap).
  [[nodiscard]] foundation::Expected<std::uint16_t> rescan_sd_catalog() const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::uint16_t>> async_rescan_sd_catalog(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    ipc::InlineMessageWriter<16U> req{};
    ipc::InlineMessageReceiveBuffer<32U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status st =
        co_await rpc_.async_call(kMethodRescanSdCatalog, req, rep, deadline, executor);
    if (!st.is_ok()) {
      co_return foundation::unexpected(st);
    }
    const auto count = rep.read_u16();
    if (!count.has_value()) {
      co_return foundation::unexpected(count.error());
    }
    co_return count.value();
  }

 private:
  ipc::RpcClient rpc_{};
};

}  // namespace gbx::api::application
