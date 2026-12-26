/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiStorage
 * File:   SystemDirectories.hpp
 *
 * Layer 2 VFS file, directory, path, locking, and key-value storage API header for system directories.
 * Primary types: StandardDirectory, SessionProfileLayout, ClassifiedDirectoryPath, SystemDirectories.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::storage {

// Canonical Gearbox6 OS user-space storage hierarchy roots.
// Ordinals `0..13` are ABI-frozen (`PackageManifest` binary serialization); `14..17` expose
// first-class `/sd/sys/{cache,state,crash}` and `/flash` roots.
enum class StandardDirectory : std::uint8_t {
  SdRoot = 0,            // /sd
  Applications = 1,      // /sd/apps        (.gbx dynamically loadable application packages)
  SharedLibraries = 2,   // /sd/lib         (.gbdl shared platform libraries)
  SystemData = 3,        // /sd/sys         (profile-isolated outbox/, vault.enc, caches, state)
  OfflineMaps = 4,       // /sd/maps        (offline vector/raster map tiles & GNSS tracks)
  Notes = 5,             // /sd/notes       (UTF-8 Markdown notes & journals)
  PersonalInfo = 6,      // /sd/pim         (contacts, calendar, tasks, vault containers)
  Books = 7,             // /sd/books       (FB2, EPUB, TXT offline e-book library)
  Media = 8,             // /sd/media       (voice memos, images, audio attachments)
  Games = 9,             // /sd/games       (Game Boy, NES, CHIP-8 ROMs & save states)
  Downloads = 10,        // /sd/downloads   (incoming mesh / companion bridge file transfers)
  FlashConfig = 11,      // /flash/config   (internal LittleFS persistent OS & radio settings)
  Devices = 12,          // /dev            (kernel character & block hardware device nodes)
  Services = 13,         // /srv            (mounted user-space Environment/* virtual trees)
  SystemCache = 14,      // /sd/sys/cache   (profile-isolated Telegram/Mail/RSS/media caches)
  SystemState = 15,      // /sd/sys/state   (profile-isolated .chk PSRAM hibernation checkpoints)
  SystemCrashDumps = 16, // /sd/sys/crash   (global kernel/World1 crash & panic diagnostics)
  FlashRoot = 17,        // /flash          (internal LittleFS root volume)
};

// Per-session user profile context binding a numeric `SecurityDomainId` to an isolated profile
// slug when running under a secondary / decoy / guest / compartmentalized profile.
class SessionProfileLayout {
 public:
  static constexpr std::size_t kMaxProfileSlugBytes = 31U;

  [[nodiscard]] static constexpr bool is_valid_profile_slug(std::string_view slug) noexcept {
    if (slug.empty() || slug.size() > kMaxProfileSlugBytes) {
      return false;
    }
    for (char ch : slug) {
      const bool alpha_num = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
                             (ch == '_') || (ch == '-');
      if (!alpha_num) {
        return false;
      }
    }
    return true;
  }

  SessionProfileLayout() noexcept
      : domain_id_(system::SecurityDomainId::default_user_domain()),
        isolated_profile_(false) {
    (void)profile_slug_.assign("default");
  }

  [[nodiscard]] static SessionProfileLayout system_global() noexcept {
    SessionProfileLayout layout{};
    layout.domain_id_ = system::SecurityDomainId::system_domain();
    layout.isolated_profile_ = false;
    (void)layout.profile_slug_.assign("system");
    return layout;
  }

  [[nodiscard]] static SessionProfileLayout primary_user() noexcept {
    return SessionProfileLayout{};
  }

  // Creates an isolated profile layout scoping private user directories (`SystemData`,
  // `SystemCache`, `SystemState`, `Notes`, `PersonalInfo`, `Media`, `Downloads`, `FlashConfig`)
  // into `/sd/sys/profiles/<slug>/...` and `/flash/config/profiles/<slug>` so primary-owner
  // caches, `.chk` hibernation snapshots, `outbox/`, and `vault.enc` never leak into Decoy/Guest
  // sessions.
  [[nodiscard]] static foundation::Expected<SessionProfileLayout> isolated_profile(
      system::SecurityDomainId domain_id, std::string_view slug) noexcept {
    if (domain_id.is_system_domain() || !is_valid_profile_slug(slug)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    SessionProfileLayout layout{};
    layout.domain_id_ = domain_id;
    layout.isolated_profile_ = true;
    (void)layout.profile_slug_.assign(slug);
    return layout;
  }

  [[nodiscard]] system::SecurityDomainId security_domain() const noexcept { return domain_id_; }
  [[nodiscard]] bool is_isolated_profile() const noexcept { return isolated_profile_; }
  [[nodiscard]] std::string_view profile_slug() const noexcept { return profile_slug_.view(); }

 private:
  system::SecurityDomainId domain_id_;
  bool isolated_profile_;
  foundation::StaticString<kMaxProfileSlugBytes> profile_slug_{};
};

// Detailed classification of a VFS path into its owning `StandardDirectory` and profile scope.
struct ClassifiedDirectoryPath {
  StandardDirectory directory{StandardDirectory::SdRoot};
  bool is_isolated_profile{false};
  foundation::StaticString<SessionProfileLayout::kMaxProfileSlugBytes> profile_slug{};
};

// Canonical Gearbox6 OS directory layout resolver with per-session profile isolation.
class SystemDirectories {
 public:
  static constexpr std::string_view kSdRoot = "/sd";
  static constexpr std::string_view kAppsRoot = "/sd/apps";
  static constexpr std::string_view kLibRoot = "/sd/lib";
  static constexpr std::string_view kSysRoot = "/sd/sys";
  static constexpr std::string_view kSysCacheRoot = "/sd/sys/cache";
  static constexpr std::string_view kSysStateRoot = "/sd/sys/state";
  static constexpr std::string_view kSysCrashRoot = "/sd/sys/crash";
  static constexpr std::string_view kSysProfilesRoot = "/sd/sys/profiles";
  static constexpr std::string_view kMapsRoot = "/sd/maps";
  static constexpr std::string_view kNotesRoot = "/sd/notes";
  static constexpr std::string_view kPimRoot = "/sd/pim";
  static constexpr std::string_view kBooksRoot = "/sd/books";
  static constexpr std::string_view kMediaRoot = "/sd/media";
  static constexpr std::string_view kGamesRoot = "/sd/games";
  static constexpr std::string_view kDownloadsRoot = "/sd/downloads";
  static constexpr std::string_view kFlashRoot = "/flash";
  static constexpr std::string_view kFlashConfigRoot = "/flash/config";
  static constexpr std::string_view kFlashProfilesRoot = "/flash/config/profiles";
  static constexpr std::string_view kDevicesRoot = "/dev";
  static constexpr std::string_view kServicesRoot = "/srv";

  // Returns the canonical unisolated base path literal for `directory`.
  [[nodiscard]] static constexpr std::string_view canonical_root_literal(
      StandardDirectory directory) noexcept {
    switch (directory) {
      case StandardDirectory::SdRoot:
        return kSdRoot;
      case StandardDirectory::Applications:
        return kAppsRoot;
      case StandardDirectory::SharedLibraries:
        return kLibRoot;
      case StandardDirectory::SystemData:
        return kSysRoot;
      case StandardDirectory::OfflineMaps:
        return kMapsRoot;
      case StandardDirectory::Notes:
        return kNotesRoot;
      case StandardDirectory::PersonalInfo:
        return kPimRoot;
      case StandardDirectory::Books:
        return kBooksRoot;
      case StandardDirectory::Media:
        return kMediaRoot;
      case StandardDirectory::Games:
        return kGamesRoot;
      case StandardDirectory::Downloads:
        return kDownloadsRoot;
      case StandardDirectory::FlashConfig:
        return kFlashConfigRoot;
      case StandardDirectory::Devices:
        return kDevicesRoot;
      case StandardDirectory::Services:
        return kServicesRoot;
      case StandardDirectory::SystemCache:
        return kSysCacheRoot;
      case StandardDirectory::SystemState:
        return kSysStateRoot;
      case StandardDirectory::SystemCrashDumps:
        return kSysCrashRoot;
      case StandardDirectory::FlashRoot:
        return kFlashRoot;
    }
    return kSdRoot;
  }

  // Returns true if `directory` contains private user state partitioned across isolated profiles
  // (including `SystemData`, `SystemCache`, and `SystemState` so per-profile `cache/`,
  // `state/*.chk`, `outbox/`, and `vault.enc` remain strictly compartmentalized).
  [[nodiscard]] static constexpr bool is_profile_scoped(StandardDirectory directory) noexcept {
    switch (directory) {
      case StandardDirectory::SystemData:
      case StandardDirectory::SystemCache:
      case StandardDirectory::SystemState:
      case StandardDirectory::Notes:
      case StandardDirectory::PersonalInfo:
      case StandardDirectory::Media:
      case StandardDirectory::Downloads:
      case StandardDirectory::FlashConfig:
        return true;
      case StandardDirectory::SdRoot:
      case StandardDirectory::Applications:
      case StandardDirectory::SharedLibraries:
      case StandardDirectory::SystemCrashDumps:
      case StandardDirectory::OfflineMaps:
      case StandardDirectory::Books:
      case StandardDirectory::Games:
      case StandardDirectory::FlashRoot:
      case StandardDirectory::Devices:
      case StandardDirectory::Services:
        return false;
    }
    return false;
  }

  // Resolves `directory` under `profile` (defaults to the primary user layout).
  [[nodiscard]] static foundation::Expected<Path> resolve(
      StandardDirectory directory,
      const SessionProfileLayout& profile = SessionProfileLayout::primary_user()) noexcept {
    if (!profile.is_isolated_profile() || !is_profile_scoped(directory)) {
      return Path::parse_normalized(canonical_root_literal(directory));
    }

    if (directory == StandardDirectory::FlashConfig) {
      const auto base = Path::parse_normalized(kFlashProfilesRoot);
      if (!base.has_value()) {
        return foundation::unexpected(base.error());
      }
      return base.value().join_single_component(profile.profile_slug());
    }

    const auto profiles_root = Path::parse_normalized(kSysProfilesRoot);
    if (!profiles_root.has_value()) {
      return foundation::unexpected(profiles_root.error());
    }
    const auto user_root = profiles_root.value().join_single_component(profile.profile_slug());
    if (!user_root.has_value()) {
      return foundation::unexpected(user_root.error());
    }

    if (directory == StandardDirectory::SystemData) {
      return user_root.value().join_single_component("sys");
    }
    if (directory == StandardDirectory::SystemCache) {
      const auto sys_dir = user_root.value().join_single_component("sys");
      if (!sys_dir.has_value()) {
        return foundation::unexpected(sys_dir.error());
      }
      return sys_dir.value().join_single_component("cache");
    }
    if (directory == StandardDirectory::SystemState) {
      const auto sys_dir = user_root.value().join_single_component("sys");
      if (!sys_dir.has_value()) {
        return foundation::unexpected(sys_dir.error());
      }
      return sys_dir.value().join_single_component("state");
    }

    const foundation::PathView canonical_view{canonical_root_literal(directory)};
    return user_root.value().join_single_component(canonical_view.file_name());
  }

  // Resolves `relative_subpath` strictly inside `directory` (forbidding `..` escape outside root
  // and preventing unisolated `SystemData` / `FlashConfig` subpaths from crossing into `profiles/`).
  [[nodiscard]] static foundation::Expected<Path> resolve_subpath(
      StandardDirectory directory, std::string_view relative_subpath,
      const SessionProfileLayout& profile = SessionProfileLayout::primary_user()) noexcept {
    const auto base = resolve(directory, profile);
    if (!base.has_value()) {
      return foundation::unexpected(base.error());
    }
    const auto joined = base.value().join(relative_subpath);
    if (!joined.has_value()) {
      return foundation::unexpected(joined.error());
    }
    if (!joined.value().has_prefix(base.value())) {
      return foundation::unexpected(
          foundation::Status{foundation::StatusCode::CapabilityScopeViolation});
    }
    if (!profile.is_isolated_profile()) {
      if ((directory == StandardDirectory::SystemData &&
           joined.value().has_prefix(kSysProfilesRoot)) ||
          (directory == StandardDirectory::FlashConfig &&
           joined.value().has_prefix(kFlashProfilesRoot))) {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::CapabilityScopeViolation});
      }
    }
    return joined;
  }

  // Classifies `target_path` into both its logical `StandardDirectory` and its isolated profile
  // ownership (correctly distinguishing `/sd/sys/profiles/<slug>/...` and
  // `/flash/config/profiles/<slug>/...` from shared `/sd/sys` and `/flash/config`).
  [[nodiscard]] static foundation::Optional<ClassifiedDirectoryPath> classify_path_detailed(
      const Path& target_path) noexcept {
    if (target_path.empty()) {
      return foundation::kNullOpt;
    }
    const auto norm_res = target_path.normalize();
    if (!norm_res.has_value()) {
      return foundation::kNullOpt;
    }
    const Path& norm = norm_res.value();

    // 1. Check isolated SD profile subtrees (`/sd/sys/profiles/<slug>/<bucket>[/...]`) BEFORE `/sd/sys`.
    if (norm.has_prefix(kSysProfilesRoot)) {
      if (norm.view().size() <= kSysProfilesRoot.size()) {
        return foundation::kNullOpt;
      }
      const std::string_view tail = norm.view().substr(kSysProfilesRoot.size() + 1U);
      const std::size_t slug_sep = tail.find('/');
      if (slug_sep == std::string_view::npos) {
        return foundation::kNullOpt;
      }
      const std::string_view slug = tail.substr(0U, slug_sep);
      if (!SessionProfileLayout::is_valid_profile_slug(slug)) {
        return foundation::kNullOpt;
      }
      const std::string_view after_slug = tail.substr(slug_sep + 1U);
      const std::size_t bucket_sep = after_slug.find('/');
      const std::string_view bucket =
          (bucket_sep == std::string_view::npos) ? after_slug : after_slug.substr(0U, bucket_sep);

      ClassifiedDirectoryPath out{};
      out.is_isolated_profile = true;
      (void)out.profile_slug.assign(slug);

      if (bucket == "notes") {
        out.directory = StandardDirectory::Notes;
        return out;
      }
      if (bucket == "pim") {
        out.directory = StandardDirectory::PersonalInfo;
        return out;
      }
      if (bucket == "media") {
        out.directory = StandardDirectory::Media;
        return out;
      }
      if (bucket == "downloads") {
        out.directory = StandardDirectory::Downloads;
        return out;
      }
      if (bucket == "sys") {
        if (bucket_sep != std::string_view::npos) {
          const std::string_view sys_tail = after_slug.substr(bucket_sep + 1U);
          const std::size_t sub_sep = sys_tail.find('/');
          const std::string_view sys_child =
              (sub_sep == std::string_view::npos) ? sys_tail : sys_tail.substr(0U, sub_sep);
          if (sys_child == "cache") {
            out.directory = StandardDirectory::SystemCache;
            return out;
          }
          if (sys_child == "state") {
            out.directory = StandardDirectory::SystemState;
            return out;
          }
          if (sys_child == "crash") {
            out.directory = StandardDirectory::SystemCrashDumps;
            return out;
          }
        }
        out.directory = StandardDirectory::SystemData;
        return out;
      }
      return foundation::kNullOpt;
    }

    // 2. Check isolated Flash config profile subtrees (`/flash/config/profiles/<slug>[/...]`).
    if (norm.has_prefix(kFlashProfilesRoot)) {
      if (norm.view().size() <= kFlashProfilesRoot.size()) {
        return foundation::kNullOpt;
      }
      const std::string_view tail = norm.view().substr(kFlashProfilesRoot.size() + 1U);
      const std::size_t slug_sep = tail.find('/');
      const std::string_view slug =
          (slug_sep == std::string_view::npos) ? tail : tail.substr(0U, slug_sep);
      if (!SessionProfileLayout::is_valid_profile_slug(slug)) {
        return foundation::kNullOpt;
      }
      ClassifiedDirectoryPath out{};
      out.directory = StandardDirectory::FlashConfig;
      out.is_isolated_profile = true;
      (void)out.profile_slug.assign(slug);
      return out;
    }

    // 3. Match canonical global/primary roots ordered strictly from deepest child to broadest root.
    static constexpr StandardDirectory kSpecificOrder[] = {
        StandardDirectory::SystemCache,
        StandardDirectory::SystemState,
        StandardDirectory::SystemCrashDumps,
        StandardDirectory::Applications,
        StandardDirectory::SharedLibraries,
        StandardDirectory::SystemData,
        StandardDirectory::OfflineMaps,
        StandardDirectory::Notes,
        StandardDirectory::PersonalInfo,
        StandardDirectory::Books,
        StandardDirectory::Media,
        StandardDirectory::Games,
        StandardDirectory::Downloads,
        StandardDirectory::FlashConfig,
        StandardDirectory::FlashRoot,
        StandardDirectory::Devices,
        StandardDirectory::Services,
        StandardDirectory::SdRoot,
    };
    for (StandardDirectory candidate : kSpecificOrder) {
      if (norm.has_prefix(canonical_root_literal(candidate))) {
        ClassifiedDirectoryPath out{};
        out.directory = candidate;
        out.is_isolated_profile = false;
        return out;
      }
    }
    return foundation::kNullOpt;
  }

  // Identifies which logical `StandardDirectory` owns `target_path` across both primary and
  // isolated profile directory trees.
  [[nodiscard]] static foundation::Optional<StandardDirectory> classify_path(
      const Path& target_path) noexcept {
    const auto detailed = classify_path_detailed(target_path);
    if (!detailed.has_value()) {
      return foundation::kNullOpt;
    }
    return detailed.value().directory;
  }
};

static_assert(SystemDirectories::canonical_root_literal(StandardDirectory::Applications) ==
              "/sd/apps");
static_assert(SystemDirectories::canonical_root_literal(StandardDirectory::SystemCache) ==
              "/sd/sys/cache");
static_assert(SystemDirectories::canonical_root_literal(StandardDirectory::SystemState) ==
              "/sd/sys/state");
static_assert(SystemDirectories::canonical_root_literal(StandardDirectory::SystemCrashDumps) ==
              "/sd/sys/crash");
static_assert(SystemDirectories::canonical_root_literal(StandardDirectory::FlashConfig) ==
              "/flash/config");
static_assert(SystemDirectories::canonical_root_literal(StandardDirectory::FlashRoot) ==
              "/flash");
static_assert(SystemDirectories::is_profile_scoped(StandardDirectory::SystemData));
static_assert(SystemDirectories::is_profile_scoped(StandardDirectory::SystemCache));
static_assert(SystemDirectories::is_profile_scoped(StandardDirectory::SystemState));
static_assert(SystemDirectories::is_profile_scoped(StandardDirectory::PersonalInfo));
static_assert(!SystemDirectories::is_profile_scoped(StandardDirectory::SystemCrashDumps));
static_assert(!SystemDirectories::is_profile_scoped(StandardDirectory::FlashRoot));
static_assert(!SystemDirectories::is_profile_scoped(StandardDirectory::SharedLibraries));

}  // namespace gbx::api::storage
