/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiApplication
 * File:   ApplicationRuntime.hpp
 *
 * Layer 2 application lifecycle, manifest, settings, and runtime API header for application runtime.
 * Primary types: ApplicationRuntime, WindowChromeMode, WindowChromeContract, QuitDecision.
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
#include <type_traits>
#include <utility>

#include "gbx/Api/Application/InvocationHandler.hpp"
#include "gbx/Api/Application/LifecycleSignal.hpp"
#include "gbx/Api/Application/LocaleCatalog.hpp"
#include "gbx/Api/Application/PackageManifest.hpp"
#include "gbx/Api/Application/StateCheckpoint.hpp"
#include "gbx/Api/Graphics/DirtyRegionBatch.hpp"
#include "gbx/Api/Graphics/DisplaySession.hpp"
#include "gbx/Api/Graphics/Painter.hpp"
#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/Graphics/Surface.hpp"
#include "gbx/Api/Input/InputSession.hpp"
#include "gbx/Api/Input/KeyboardEvent.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/Input/TrackballEvent.hpp"
#include "gbx/Api/Ipc/Channel.hpp"
#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Power/CommunicationProfile.hpp"
#include "gbx/Api/Power/ProfileClient.hpp"
#include "gbx/Api/Power/SleepObserver.hpp"
#include "gbx/Api/Power/SleepState.hpp"
#include "gbx/Api/Power/WakeReasonReport.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/Storage/SystemDirectories.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Api/UserInterface/ModalDialog.hpp"
#include "gbx/Api/UserInterface/ShortcutTable.hpp"
#include "gbx/Api/UserInterface/StatusBarModel.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Api/UserInterface/ToastOverlay.hpp"
#include "gbx/Api/UserInterface/Widget.hpp"
#include "gbx/Api/UserInterface/Window.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::application {

class ApplicationRuntime;

// Explicit client-vs-compositor chrome ownership contract on the 320x240 communicator display:
//   - `SystemCompositedChrome` (default under `DisplayCompositorService`):
//       * `DisplayCompositorService` owns and paints the persistent 18px `StatusBarModel`
//         (`y = 0..18`) and system-level notification `ToastOverlay` banners (`y = 204..222`).
//       * The application allocates a `320x222` workspace surface at screen `{0, 18, 320, 222}`,
//         hides its redundant local `window_.status_bar()` (saving `23,040 B` of double-buffered
//         PSRAM and zero duplicate status-bar blits), translates workspace `TouchEvent`s by
//         `(0, -18)`, and routes taps in the top-left `StatusBar` profile zone (`0, 0, 170, 18`)
//         to either the app's `status_bar().set_on_profile_tapped` handler / delegate hook or
//         `ApplicationRuntime`'s built-in 5-profile Nokia Communicator selector!
//   - `StandaloneFullWindow` (for single-surface recovery tools & off-screen simulator tests):
//       * The application allocates a full `320x240` surface at `{0, 0, 320, 240}` and paints its
//         own local `StatusBarModel` (`y = 0..18`) and `ToastOverlay`.
enum class WindowChromeMode : std::uint8_t {
  SystemCompositedChrome = 0U,
  StandaloneFullWindow = 1U,
};

struct WindowChromeContract {
  WindowChromeContract() = delete;

  [[nodiscard]] static constexpr graphics::Rectangle system_status_bar_screen_bounds(
      const user_interface::ThemeTokens& theme =
          user_interface::ThemeTokens::night_obsidian_amber()) noexcept {
    return graphics::Rectangle{
        0,
        0,
        graphics::kTDeckDisplaySize.width,
        theme.geometry.status_bar_height_px,
    };
  }

  [[nodiscard]] static constexpr graphics::Rectangle system_profile_tap_screen_bounds(
      const user_interface::ThemeTokens& theme =
          user_interface::ThemeTokens::night_obsidian_amber()) noexcept {
    return graphics::Rectangle{
        0,
        0,
        static_cast<std::uint16_t>(user_interface::StatusBarModel::kSlotLayout.x),
        theme.geometry.status_bar_height_px,
    };
  }

  [[nodiscard]] static constexpr graphics::Rectangle client_surface_screen_bounds(
      WindowChromeMode mode,
      const user_interface::ThemeTokens& theme =
          user_interface::ThemeTokens::night_obsidian_amber()) noexcept {
    if (mode == WindowChromeMode::StandaloneFullWindow) {
      return graphics::Rectangle::full_tdeck_screen();
    }
    const std::uint16_t sb_h = theme.geometry.status_bar_height_px;
    const auto client_h = static_cast<std::uint16_t>(
        (graphics::kTDeckDisplaySize.height > sb_h) ? (graphics::kTDeckDisplaySize.height - sb_h)
                                                    : graphics::kTDeckDisplaySize.height);
    return graphics::Rectangle{
        0,
        static_cast<std::int16_t>(sb_h),
        graphics::kTDeckDisplaySize.width,
        client_h,
    };
  }

  [[nodiscard]] static constexpr bool paints_local_status_bar(
      WindowChromeMode mode) noexcept {
    return mode == WindowChromeMode::StandaloneFullWindow;
  }
};

static_assert(WindowChromeContract::client_surface_screen_bounds(
                  WindowChromeMode::SystemCompositedChrome) ==
              graphics::Rectangle{0, 18, 320U, 222U});
static_assert(WindowChromeContract::client_surface_screen_bounds(
                  WindowChromeMode::StandaloneFullWindow) ==
              graphics::Rectangle{0, 0, 320U, 240U});

// Return disposition for `IApplicationDelegate::on_quit_requested` (`DESIGN_SYSTEM.md` §1:
// modified editor buffers may veto immediate exit to display `'Save / Cancel / Discard'`).
enum class QuitDecision : std::uint8_t {
  AllowImmediateExit = 0U,
  VetoExitPromptUser = 1U,
};

// Fluent startup configuration for a World1 `.gbx` application or headless daemon runtime.
class ApplicationRuntimeConfig {
 public:
  ApplicationRuntimeConfig() noexcept = default;

  explicit ApplicationRuntimeConfig(std::string_view identifier,
                                    std::string_view initial_window_title = {}) noexcept {
    id_valid_ = app_id_.assign(identifier) && is_valid_app_identifier(identifier);
    (void)initial_title_.assign(initial_window_title);
  }

  ApplicationRuntimeConfig& with_app_id(std::string_view identifier) noexcept {
    id_valid_ = app_id_.assign(identifier) && is_valid_app_identifier(identifier);
    return *this;
  }

  ApplicationRuntimeConfig& with_initial_title(std::string_view title_utf8) noexcept {
    (void)initial_title_.assign(title_utf8);
    return *this;
  }

  constexpr ApplicationRuntimeConfig& with_checkpoint_schema_version(
      std::uint16_t schema_version) noexcept {
    checkpoint_schema_version_ = schema_version;
    if (min_supported_checkpoint_schema_ > checkpoint_schema_version_ &&
        checkpoint_schema_version_ > 0U) {
      min_supported_checkpoint_schema_ = checkpoint_schema_version_;
    }
    return *this;
  }

  constexpr ApplicationRuntimeConfig& with_min_supported_checkpoint_schema(
      std::uint16_t min_schema_version) noexcept {
    min_supported_checkpoint_schema_ = min_schema_version;
    return *this;
  }

  constexpr ApplicationRuntimeConfig& with_checkpoint_schema_range(
      std::uint16_t min_schema_version, std::uint16_t current_schema_version) noexcept {
    min_supported_checkpoint_schema_ = min_schema_version;
    checkpoint_schema_version_ = current_schema_version;
    return *this;
  }

  // Note: `sensitive_surface_` unconditionally disables automatic plaintext SD `.chk` snapshots
  // so PIN, TOTP, and Vault buffers are never serialized onto unencrypted microSD files.
  constexpr ApplicationRuntimeConfig& with_auto_checkpoint(bool enabled = true) noexcept {
    auto_checkpoint_enabled_ = sensitive_surface_ ? false : enabled;
    return *this;
  }

  constexpr ApplicationRuntimeConfig& with_headless_mode(bool headless = true) noexcept {
    headless_mode_ = headless;
    return *this;
  }

  constexpr ApplicationRuntimeConfig& with_sensitive_surface(bool sensitive = true) noexcept {
    sensitive_surface_ = sensitive;
    if (sensitive) {
      auto_checkpoint_enabled_ = false;
    }
    return *this;
  }

  constexpr ApplicationRuntimeConfig& with_touch_input(bool receive_touch = true) noexcept {
    receive_touch_ = receive_touch;
    return *this;
  }

  constexpr ApplicationRuntimeConfig& with_initial_theme(
      user_interface::ThemeVariant variant) noexcept {
    initial_theme_ = variant;
    return *this;
  }

  constexpr ApplicationRuntimeConfig& with_initial_locale(LocaleId locale_id) noexcept {
    initial_locale_ = locale_id;
    return *this;
  }

  constexpr ApplicationRuntimeConfig& with_chrome_mode(WindowChromeMode mode) noexcept {
    chrome_mode_ = mode;
    chrome_mode_explicit_ = true;
    return *this;
  }

  ApplicationRuntimeConfig& with_session_profile(
      const storage::SessionProfileLayout& profile_layout) noexcept {
    explicit_session_profile_.emplace(profile_layout);
    return *this;
  }

  constexpr ApplicationRuntimeConfig& with_sleep_observation(
      bool observe = true,
      foundation::Duration prepare_ack_budget =
          power::SleepObserverConfig::kDefaultAckBudget) noexcept {
    observe_sleep_transitions_ = observe;
    sleep_ack_budget_ = prepare_ack_budget;
    return *this;
  }

  [[nodiscard]] std::string_view app_id() const noexcept { return app_id_.view(); }
  [[nodiscard]] std::string_view initial_title() const noexcept { return initial_title_.view(); }
  [[nodiscard]] constexpr std::uint16_t checkpoint_schema_version() const noexcept {
    return checkpoint_schema_version_;
  }
  [[nodiscard]] constexpr std::uint16_t min_supported_checkpoint_schema() const noexcept {
    return min_supported_checkpoint_schema_;
  }
  [[nodiscard]] constexpr bool auto_checkpoint_enabled() const noexcept {
    return auto_checkpoint_enabled_ && !sensitive_surface_;
  }
  [[nodiscard]] constexpr bool headless_mode() const noexcept { return headless_mode_; }
  [[nodiscard]] constexpr bool sensitive_surface() const noexcept { return sensitive_surface_; }
  [[nodiscard]] constexpr bool receive_touch() const noexcept { return receive_touch_; }
  [[nodiscard]] constexpr user_interface::ThemeVariant initial_theme() const noexcept {
    return initial_theme_;
  }
  [[nodiscard]] constexpr LocaleId initial_locale() const noexcept { return initial_locale_; }
  [[nodiscard]] constexpr WindowChromeMode chrome_mode() const noexcept { return chrome_mode_; }
  [[nodiscard]] constexpr bool has_explicit_chrome_mode() const noexcept {
    return chrome_mode_explicit_;
  }
  [[nodiscard]] const foundation::Optional<storage::SessionProfileLayout>&
  explicit_session_profile() const noexcept {
    return explicit_session_profile_;
  }
  [[nodiscard]] constexpr bool observe_sleep_transitions() const noexcept {
    return observe_sleep_transitions_;
  }
  [[nodiscard]] constexpr foundation::Duration sleep_ack_budget() const noexcept {
    return sleep_ack_budget_;
  }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (!id_valid_ || checkpoint_schema_version_ == 0U ||
        min_supported_checkpoint_schema_ == 0U ||
        min_supported_checkpoint_schema_ > checkpoint_schema_version_) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (observe_sleep_transitions_ &&
        (sleep_ack_budget_.is_infinite() ||
         sleep_ack_budget_ < power::SleepObserverConfig::kMinAckBudget ||
         sleep_ack_budget_ > power::SleepObserverConfig::kMaxAckBudget)) {
      return foundation::StatusCode::OutOfRange;
    }
    return foundation::Status::ok();
  }

 private:
  foundation::StaticString<31U> app_id_{};
  foundation::StaticString<47U> initial_title_{};
  bool id_valid_{false};
  std::uint16_t min_supported_checkpoint_schema_{1U};
  std::uint16_t checkpoint_schema_version_{1U};
  bool auto_checkpoint_enabled_{true};
  bool headless_mode_{false};
  bool sensitive_surface_{false};
  bool receive_touch_{true};
  user_interface::ThemeVariant initial_theme_{user_interface::ThemeVariant::NightObsidianAmber};
  LocaleId initial_locale_{LocaleId::English};
  WindowChromeMode chrome_mode_{WindowChromeMode::SystemCompositedChrome};
  bool chrome_mode_explicit_{false};
  foundation::Optional<storage::SessionProfileLayout> explicit_session_profile_{};
  bool observe_sleep_transitions_{true};
  foundation::Duration sleep_ack_budget_{power::SleepObserverConfig::kDefaultAckBudget};
};

// Structured delegate hooks implemented by concrete `.gbx` applications (zero RTTI, zero heap).
class IApplicationDelegate {
 public:
  virtual ~IApplicationDelegate() = default;

  // Called once after `EventLoop`, `Window`, `InputSession`, and `LocaleCatalog` are initialized,
  // and BEFORE `on_restore_checkpoint` runs so daemon connections and backing list/thread models
  // are already populated when restored indices/drafts are validated.
  [[nodiscard]] virtual foundation::Status on_initialize(
      ApplicationRuntime& /*runtime*/, bool /*restored_from_checkpoint*/) noexcept {
    return foundation::Status::ok();
  }

  // Invoked during startup AFTER `on_initialize` when a verified `<SystemState>/<app_id>.chk`
  // snapshot was preflighted and consumed from microSD.
  [[nodiscard]] virtual foundation::Status on_restore_checkpoint(
      ApplicationRuntime& /*runtime*/, CheckpointReader& /*reader*/) noexcept {
    return foundation::Status::ok();
  }

  // Invoked when a corrupt, oversized, schema-mismatched, or rejected `.chk` file was quarantined
  // and the application automatically fell back to `'Open Fresh'` (`DESIGN_SYSTEM.md` §1).
  // Return `true` if handled with a custom UI flow; default `false` posts a localized
  // `'Открыто заново'` / `'Opened fresh'` banner toast.
  [[nodiscard]] virtual bool on_checkpoint_recovery(
      ApplicationRuntime& /*runtime*/, const CheckpointRecoveryReport& /*report*/) noexcept {
    return false;
  }

  // Invoked automatically on `SaveCheckpointBeforeSuspend` (or Deep Sleep entry) before yielding
  // the PSRAM arena.
  [[nodiscard]] virtual foundation::Status on_save_checkpoint(
      ApplicationRuntime& /*runtime*/, CheckpointWriter& /*writer*/) noexcept {
    return foundation::Status::ok();
  }

  virtual void on_activated_foreground(ApplicationRuntime& /*runtime*/,
                                       bool /*restored_from_checkpoint*/) noexcept {}

  virtual void on_moved_to_background(ApplicationRuntime& /*runtime*/,
                                      bool /*display_entering_sleep*/) noexcept {}

  virtual void on_memory_pressure(ApplicationRuntime& /*runtime*/,
                                  std::uint8_t /*severity_1_to_3*/,
                                  std::uint32_t /*suggested_reclaim_bytes*/) noexcept {}

  virtual void on_theme_changed(ApplicationRuntime& /*runtime*/,
                                const user_interface::ThemeTokens& /*updated_theme*/) noexcept {}

  virtual void on_locale_changed(ApplicationRuntime& /*runtime*/,
                                 LocaleId /*updated_locale*/,
                                 bool /*use_24_hour_clock*/) noexcept {}

  virtual void on_communication_profile_changed(
      ApplicationRuntime& /*runtime*/, power::CommunicationProfile /*previous_profile*/,
      power::CommunicationProfile /*active_profile*/) noexcept {}

  virtual void on_invocation_received(ApplicationRuntime& /*runtime*/,
                                      IncomingInvocation&& /*invocation*/,
                                      InvocationReplyToken&& /*reply_token*/) noexcept {}

  // Pre-sleep flush hook delivering an RAII `ScopedSleepPrepareAck` token from `SleepObserver`.
  // Leaving `prepare_ack` untouched acknowledges sleep readiness automatically on return; apps
  // performing an async VFS/radio flush may move `prepare_ack` into a spawned coroutine.
  virtual void on_prepare_for_sleep(
      ApplicationRuntime& /*runtime*/, const power::SleepTransitionEvent& /*event*/,
      power::ScopedSleepPrepareAck&& /*prepare_ack*/) noexcept {}

  virtual void on_resumed_from_sleep(ApplicationRuntime& /*runtime*/,
                                     const power::WakeReasonReport& /*wake_report*/) noexcept {}

  // Optional override when the user taps the top-left `StatusBar` profile slot (`x < 170, y < 18`).
  // Return `true` if handled; default `false` opens the built-in 5-profile Nokia selector modal.
  [[nodiscard]] virtual bool on_status_bar_profile_tap(
      ApplicationRuntime& /*runtime*/) noexcept {
    return false;
  }

  // Fallback hook for input events not consumed by `Window` / focused `Widget` / `ShortcutTable`.
  [[nodiscard]] virtual bool on_unhandled_input(ApplicationRuntime& /*runtime*/,
                                                const input::InputEvent& /*event*/) noexcept {
    return false;
  }

  // Vetoable pre-quit hook invoked on `GracefulQuitRequestedSignal`. Return `VetoExitPromptUser`
  // (e.g. after calling `runtime.open_unsaved_changes_quit_prompt(...)`) to defer exit while an
  // editor buffer has unsaved modifications (`DESIGN_SYSTEM.md` §1).
  [[nodiscard]] virtual QuitDecision on_quit_requested(
      ApplicationRuntime& /*runtime*/,
      const GracefulQuitRequestedSignal& /*request*/) noexcept {
    return QuitDecision::AllowImmediateExit;
  }

  virtual void on_graceful_quit(ApplicationRuntime& /*runtime*/) noexcept {}
};

// Ergonomic bare-metal C++20 runtime for `.gbx` applications integrating:
//   - Deterministic `coroutines::CoroutineFramePool` + `system::EventLoop`
//   - `SystemCompositedChrome` (`320x222` workspace under `DisplayCompositorService`) &
//     `StandaloneFullWindow` (`320x240`) chrome modes with automatic touch translation & top-left
//     `StatusBar` profile-switcher tap routing
//   - Demand-driven `EventLoop` timer ticking `ToastOverlay` expirations and kinetic scrolling
//     strictly while active (zero timers and zero redraws in idle rest!)
//   - Built-in `.gblang` `LocaleCatalog` loader/swapper on startup and `LocaleChangedSignal`
//   - Profile-isolated (`Primary` vs `Decoy/Clean`), volatile-zeroed, crash-loop-safe
//     `StateCheckpoint` freeze & thaw (`on_initialize` -> `on_restore_checkpoint`)
//   - `SleepObserver` pre-sleep `ScopedSleepPrepareAck` flushing and vetoable unsaved-draft quit
class ApplicationRuntime {
 public:
  static constexpr std::size_t kCheckpointScratchBytes = 8192U;
  static constexpr std::size_t kLocaleCatalogArenaBytes = 4096U;
  static constexpr std::uint64_t kInputWatchKey = 0x4742585F'494E5054ULL;      // "GBX_INPT"
  static constexpr std::uint64_t kLifecycleWatchKey = 0x4742585F'4C464359ULL;  // "GBX_LFCY"
  static constexpr std::uint64_t kSleepWatchKey = 0x4742585F'534C5052ULL;      // "GBX_SLPR"
  static constexpr ipc::ProtocolId kSupervisorLifecycleProtocol =
      ipc::protocol_id_from_name("gbx.app.lifecycle_supervisor");
  static constexpr ipc::MethodOrdinal kMethodAckCheckpointSaved = 1U;
  static constexpr ipc::MethodOrdinal kMethodNotifyQuitDeferred = 2U;

  static constexpr foundation::Duration kKineticAnimationTickPeriod =
      foundation::Duration::from_milliseconds(16);
  static constexpr foundation::Duration kToastExpiryTickPeriod =
      foundation::Duration::from_milliseconds(100);

  using UnsavedChangesSaveCallback = foundation::InlineFunction<foundation::Status(), 24U>;

  ApplicationRuntime(const ApplicationRuntimeConfig& runtime_config,
                     IApplicationDelegate& app_delegate) noexcept
      : config_(runtime_config),
        delegate_(app_delegate),
        event_loop_(frame_pool_),
        window_(user_interface::ThemeTokens::for_variant(runtime_config.initial_theme())),
        active_locale_(runtime_config.initial_locale()),
        active_locale_catalog_(LocaleCatalog::empty_for_locale(runtime_config.initial_locale())),
        effective_chrome_mode_(runtime_config.chrome_mode()) {
    if (!config_.initial_title().empty()) {
      window_.set_title(config_.initial_title());
    }
    window_.status_bar().set_on_profile_tapped([this]() noexcept {
      handle_default_status_bar_profile_tap();
    });
    apply_chrome_mode(effective_chrome_mode_);
  }

  ApplicationRuntime(const ApplicationRuntime&) = delete;
  ApplicationRuntime& operator=(const ApplicationRuntime&) = delete;

  ~ApplicationRuntime() noexcept {
    shutdown_watches();
    security::secure_zero_bytes(checkpoint_scratch_);
  }

  [[nodiscard]] std::string_view app_id() const noexcept { return config_.app_id(); }
  [[nodiscard]] const ApplicationRuntimeConfig& config() const noexcept { return config_; }
  [[nodiscard]] system::EventLoop& event_loop() noexcept { return event_loop_; }
  [[nodiscard]] const system::EventLoop& event_loop() const noexcept { return event_loop_; }
  [[nodiscard]] user_interface::Window& window() noexcept { return window_; }
  [[nodiscard]] const user_interface::Window& window() const noexcept { return window_; }
  [[nodiscard]] graphics::DisplaySession& display_session() noexcept { return display_session_; }
  [[nodiscard]] graphics::Surface& surface() noexcept { return surface_; }
  [[nodiscard]] input::InputSession& input_session() noexcept { return input_session_; }
  [[nodiscard]] InvocationHandler& invocation_handler() noexcept { return invocation_handler_; }
  [[nodiscard]] power::SleepObserver& sleep_observer() noexcept { return sleep_observer_; }
  [[nodiscard]] const power::SleepObserver& sleep_observer() const noexcept {
    return sleep_observer_;
  }

  [[nodiscard]] WindowChromeMode effective_chrome_mode() const noexcept {
    return effective_chrome_mode_;
  }
  [[nodiscard]] LocaleId active_locale() const noexcept { return active_locale_; }
  [[nodiscard]] const LocaleCatalog& locale_catalog() const noexcept {
    return active_locale_catalog_;
  }
  [[nodiscard]] bool use_24_hour_clock() const noexcept { return use_24_hour_clock_; }
  [[nodiscard]] power::CommunicationProfile active_profile() const noexcept {
    return active_profile_;
  }
  [[nodiscard]] bool is_foreground() const noexcept { return is_foreground_; }
  [[nodiscard]] bool is_quit_prompt_pending() const noexcept { return quit_prompt_pending_; }
  [[nodiscard]] const CheckpointRecoveryReport& last_checkpoint_report() const noexcept {
    return last_checkpoint_report_;
  }

  // Localized `.gblang` string lookup against the active `LocaleCatalog` (swapped automatically
  // whenever `LocaleChangedSignal` arrives).
  [[nodiscard]] std::string_view tr(StringId id,
                                    std::string_view fallback_text = {}) const noexcept {
    return active_locale_catalog_.lookup(id, fallback_text);
  }

  [[nodiscard]] std::string_view tr_key(std::string_view resource_key,
                                        std::string_view fallback_text = {}) const noexcept {
    return active_locale_catalog_.lookup_key(resource_key, fallback_text);
  }

  // Registers an XIP/rodata-resident `.gblang` binary table for `locale_id` so locale switching
  // performs zero microSD I/O.
  [[nodiscard]] foundation::Status register_embedded_locale_catalog(
      LocaleId locale_id, std::span<const std::uint8_t> gblang_bytes,
      bool reload_if_active = true) noexcept {
    const auto validated = LocaleCatalog::from_gblang_bytes(gblang_bytes, true);
    if (!validated.has_value()) {
      return validated.error();
    }
    const std::size_t slot = (locale_id == LocaleId::Russian) ? 1U : 0U;
    embedded_locale_blobs_[slot] = gblang_bytes;
    if (reload_if_active && locale_id == active_locale_) {
      active_locale_catalog_ = validated.value();
    }
    return foundation::Status::ok();
  }

  // Loads or hot-swaps the `.gblang` `LocaleCatalog` for `target_locale` from registered embedded
  // bytes or `/sd/apps/<app_id>/lang/<en-US|ru-RU>.gblang` into `locale_catalog_arena_` (zero heap).
  [[nodiscard]] foundation::Status load_locale_catalog_for(LocaleId target_locale) noexcept {
    const std::size_t slot = (target_locale == LocaleId::Russian) ? 1U : 0U;
    if (!embedded_locale_blobs_[slot].empty()) {
      const auto parsed = LocaleCatalog::from_gblang_bytes(embedded_locale_blobs_[slot], true);
      if (parsed.has_value()) {
        active_locale_catalog_ = parsed.value();
        return foundation::Status::ok();
      }
    }

    const auto path_res = locale_catalog_path_for_app(config_.app_id(), target_locale);
    if (!path_res.has_value()) {
      active_locale_catalog_ = LocaleCatalog::empty_for_locale(target_locale);
      return path_res.error();
    }
    const auto loaded =
        LocaleCatalog::load_from_file_into(path_res.value(), locale_catalog_arena_, true);
    if (!loaded.has_value()) {
      active_locale_catalog_ = LocaleCatalog::empty_for_locale(target_locale);
      return loaded.error();
    }
    active_locale_catalog_ = loaded.value();
    return foundation::Status::ok();
  }

  // Resolves the compartmentalized `SessionProfileLayout` governing this process's `.chk` paths.
  [[nodiscard]] foundation::Expected<storage::SessionProfileLayout>
  resolve_effective_session_profile() const noexcept {
    if (config_.explicit_session_profile().has_value()) {
      return config_.explicit_session_profile().value();
    }
    return resolve_current_process_session_profile();
  }

  // Injects pre-connected sessions (enabling deterministic ASan/UBSan host testing without live
  // compositor daemons). Automatically adapts `effective_chrome_mode_` to match an injected full
  // 320x240 surface versus a 320x222 composited workspace surface unless explicitly overridden.
  void bind_injected_sessions(graphics::DisplaySession&& display_conn,
                              graphics::Surface&& surface_buf,
                              input::InputSession&& input_conn,
                              ipc::Channel&& lifecycle_channel,
                              InvocationHandler&& invocations = InvocationHandler{},
                              power::SleepObserver&& sleep_obs = power::SleepObserver{}) noexcept {
    display_session_ = std::move(display_conn);
    surface_ = std::move(surface_buf);
    if (surface_.is_valid() && !config_.has_explicit_chrome_mode()) {
      effective_chrome_mode_ = (surface_.bounds().y > 0)
                                   ? WindowChromeMode::SystemCompositedChrome
                                   : WindowChromeMode::StandaloneFullWindow;
    } else {
      effective_chrome_mode_ = config_.chrome_mode();
    }
    window_.set_status_bar_visible(
        WindowChromeContract::paints_local_status_bar(effective_chrome_mode_));
    window_.attach_surface(surface_.is_valid() ? &surface_ : nullptr);
    input_session_ = std::move(input_conn);
    lifecycle_channel_ = std::move(lifecycle_channel);
    invocation_handler_ = std::move(invocations);
    if (sleep_obs.is_subscribed()) {
      sleep_observer_ = std::move(sleep_obs);
    }
    sessions_pre_injected_ = true;
  }

  void bind_sleep_observer(power::SleepObserver&& observer) noexcept {
    sleep_observer_.detach_from_event_loop();
    sleep_observer_ = std::move(observer);
    if (event_loop_.is_initialized() && sleep_observer_.is_subscribed()) {
      (void)attach_sleep_observer_watch();
    }
  }

  // Spawns a stackless background coroutine task onto this application's `EventLoop`.
  [[nodiscard]] foundation::Status spawn_task(coroutines::Task<void> background_task) noexcept {
    return coroutines::DetachedTask::spawn(event_loop_, std::move(background_task));
  }

  // Posts a transient non-focus-stealing banner toast, renders it, and arms the demand-driven
  // `EventLoop` expiration timer so the banner clears deterministically even when completely idle.
  void post_toast(
      user_interface::ToastPriority priority, std::string_view text_utf8,
      std::uint32_t source_coalesce_key = 0U,
      foundation::Duration duration = user_interface::ToastOverlay::kDefaultDisplayDuration,
      std::string_view redacted_when_locked = "Новое уведомление") noexcept {
    window_.toast_overlay().post_toast(priority, text_utf8, system::SystemClock::now_monotonic(),
                                       source_coalesce_key, duration, redacted_when_locked);
    (void)present_if_damaged();
    reconcile_ui_timer();
  }

  void post_radio_hud(std::string_view status_line) noexcept {
    window_.toast_overlay().post_radio_hud(status_line, system::SystemClock::now_monotonic());
    (void)present_if_damaged();
    reconcile_ui_timer();
  }

  // Incrementally paints ONLY dirty regions and commits them to ST7789 DMA when damaged, while
  // synchronizing the demand-driven `EventLoop` timer for active `ToastOverlay` / kinetic animations.
  // Performs ZERO pixel or SPI work and schedules ZERO timers when clean in idle rest.
  [[nodiscard]] foundation::Status present_if_damaged() noexcept {
    if (config_.headless_mode() || !surface_.is_valid() || !is_foreground_) {
      reconcile_ui_timer();
      return foundation::Status::ok();
    }

    bool painted = window_.render_damaged();
    if (runtime_modal_.is_open()) {
      graphics::DirtyRegionBatch modal_damage{surface_.local_bounds()};
      if (painted || surface_.has_damage()) {
        for (const graphics::Rectangle& surf_rect : surface_.dirty_regions().regions()) {
          modal_damage.mark_dirty(surf_rect);
        }
      }
      if (runtime_modal_.is_dirty()) {
        runtime_modal_.collect_dirty_regions(modal_damage);
      }
      if (!modal_damage.empty()) {
        graphics::Painter painter = surface_.begin_paint();
        const graphics::Rectangle modal_bounds = runtime_modal_.bounds();
        for (const graphics::Rectangle& damage_rect : modal_damage.regions()) {
          if (!modal_bounds.intersects(damage_rect)) {
            continue;
          }
          graphics::Painter::ScopedClip clip_guard{painter, damage_rect};
          if (clip_guard.is_visible()) {
            runtime_modal_.paint(painter, window_.theme());
          }
        }
        painted = true;
      }
      runtime_modal_.clear_tree_dirty();
    }

    reconcile_ui_timer();
    if (!painted && !surface_.has_damage()) {
      return foundation::Status::ok();
    }
    if (display_session_.is_connected()) {
      const auto receipt = display_session_.present(surface_);
      if (!receipt.has_value()) {
        return receipt.error();
      }
    } else {
      surface_.complete_present_flip();
    }
    return foundation::Status::ok();
  }

  void request_quit() noexcept {
    cancel_ui_timer();
    event_loop_.request_stop();
  }

  // Opens the runtime-managed `'Save / Cancel / Discard'` (`DESIGN_SYSTEM.md` §1) modal prompt
  // without clobbering any `window_.modal_dialog()` callbacks bound by the application.
  void open_unsaved_changes_quit_prompt(std::string_view document_title,
                                        UnsavedChangesSaveCallback on_save_document) noexcept {
    if (config_.headless_mode()) {
      return;
    }
    quit_prompt_pending_ = true;
    unsaved_save_callback_ = std::move(on_save_document);
    runtime_modal_kind_ = RuntimeModalKind::UnsavedChangesQuit;

    constexpr user_interface::ShortcutActionId kActSave{0x7F01U};
    constexpr user_interface::ShortcutActionId kActCancel{0x7F02U};
    constexpr user_interface::ShortcutActionId kActDiscard{0x7F03U};

    const std::string_view resolved_title =
        !document_title.empty()
            ? document_title
            : (!config_.initial_title().empty() ? config_.initial_title() : config_.app_id());
    if (active_locale_ == LocaleId::Russian) {
      runtime_modal_.configure_unsaved_changes_prompt(resolved_title, kActSave, kActCancel,
                                                      kActDiscard);
    } else {
      runtime_modal_.clear_commands();
      runtime_modal_.set_title(resolved_title);
      runtime_modal_.set_detail_message("Unsaved changes will be lost");
      (void)runtime_modal_.add_command(kActSave, "Save", "Enter",
                                       user_interface::ModalActionStyle::Standard, true);
      (void)runtime_modal_.add_command(kActCancel, "Cancel Exit", "Esc",
                                       user_interface::ModalActionStyle::DefaultCancel, true);
      (void)runtime_modal_.add_command(kActDiscard, "! Discard", {},
                                       user_interface::ModalActionStyle::Destructive, true);
    }

    ApplicationRuntime* self_ptr = this;
    runtime_modal_.set_on_action_selected(
        [self_ptr](user_interface::ShortcutActionId chosen) noexcept {
          self_ptr->handle_unsaved_quit_modal_choice(chosen);
        });
    runtime_modal_.set_on_dismissed([self_ptr]() noexcept {
      self_ptr->on_runtime_modal_closed();
      self_ptr->cancel_pending_quit();
    });
    present_runtime_modal(0U);
  }

  void confirm_quit_after_prompt(bool save_checkpoint_before_exit = false) noexcept {
    quit_prompt_pending_ = false;
    pending_quit_save_checkpoint_ = false;
    unsaved_save_callback_.reset();
    if (runtime_modal_.is_open()) {
      runtime_modal_.set_on_dismissed({});
      runtime_modal_.dismiss();
      on_runtime_modal_closed();
    }
    execute_confirmed_quit(save_checkpoint_before_exit);
  }

  void cancel_pending_quit() noexcept {
    quit_prompt_pending_ = false;
    pending_quit_save_checkpoint_ = false;
    unsaved_save_callback_.reset();
    if (runtime_modal_.is_open() && runtime_modal_kind_ == RuntimeModalKind::UnsavedChangesQuit) {
      runtime_modal_.set_on_dismissed({});
      runtime_modal_.dismiss();
      on_runtime_modal_closed();
    }
    (void)present_if_damaged();
  }

  // Saves current application state to profile-scoped `<SystemState>/<app_id>.chk` via crash-safe
  // atomic commit and unconditionally volatile-zeroes `checkpoint_scratch_` before returning.
  [[nodiscard]] foundation::Status save_checkpoint_now() noexcept {
    security::ScopedMemoryZeroizer scratch_guard{checkpoint_scratch_};
    if (config_.sensitive_surface() || surface_.is_sensitive()) {
      return foundation::StatusCode::CheckpointUnsupported;
    }
    const auto session_profile = resolve_effective_session_profile();
    if (!session_profile.has_value()) {
      return session_profile.error();
    }
    if (!domain_allows_checkpoint_write(session_profile.value().security_domain())) {
      return foundation::StatusCode::AccessDenied;
    }
    const auto chk_path = checkpoint_path_for_app(config_.app_id(), session_profile.value());
    if (!chk_path.has_value()) {
      return chk_path.error();
    }
    CheckpointWriter writer{checkpoint_scratch_, config_.app_id(),
                            config_.checkpoint_schema_version()};
    const foundation::Status delegate_st = delegate_.on_save_checkpoint(*this, writer);
    if (!delegate_st.is_ok()) {
      return delegate_st;
    }
    return writer.commit_to_file(chk_path.value());
  }

  // Initializes sessions, preflights & consumes any profile-scoped `.chk` snapshot, wires
  // `EventLoop` handles, calls `delegate_.on_initialize` BEFORE `delegate_.on_restore_checkpoint`,
  // scrubs `checkpoint_scratch_`, presents the initial frame, and runs ticklessly until quit.
  [[nodiscard]] foundation::Status run() noexcept {
    const foundation::Status cfg_st = config_.validate();
    if (!cfg_st.is_ok()) {
      return cfg_st;
    }
    const foundation::Status loop_st = event_loop_.initialize();
    if (!loop_st.is_ok()) {
      return loop_st;
    }

    if (!sessions_pre_injected_) {
      const foundation::Status conn_st = connect_standard_sessions();
      if (!conn_st.is_ok()) {
        return conn_st;
      }
    }

    (void)load_locale_catalog_for(active_locale_);

    bool has_preflighted_checkpoint = false;
    bool notify_recovery_after_init = false;
    CheckpointReader preflighted_reader{};
    last_checkpoint_report_ = CheckpointRecoveryReport{};

    {
      security::ScopedMemoryZeroizer scratch_guard{checkpoint_scratch_};
      if (config_.auto_checkpoint_enabled() && !surface_.is_sensitive()) {
        has_preflighted_checkpoint = preflight_and_consume_checkpoint(
            preflighted_reader, last_checkpoint_report_, notify_recovery_after_init);
      }

      const foundation::Status wire_st = register_event_loop_watches();
      if (!wire_st.is_ok()) {
        return wire_st;
      }

      const foundation::Status init_st =
          delegate_.on_initialize(*this, has_preflighted_checkpoint);
      if (!init_st.is_ok()) {
        shutdown_watches();
        return init_st;
      }

      if (has_preflighted_checkpoint) {
        const foundation::Status restore_st =
            delegate_.on_restore_checkpoint(*this, preflighted_reader);
        if (!restore_st.is_ok()) {
          last_checkpoint_report_.disposition =
              CheckpointRestoreDisposition::QuarantinedDelegateRejected;
          last_checkpoint_report_.failure_status = restore_st;
          last_checkpoint_report_.opened_fresh = true;
          notify_checkpoint_recovery(last_checkpoint_report_);
        }
      } else if (notify_recovery_after_init) {
        notify_checkpoint_recovery(last_checkpoint_report_);
      }
      preflighted_reader = CheckpointReader{};
    }

    (void)present_if_damaged();
    const foundation::Status run_st = event_loop_.run();
    shutdown_watches();
    security::secure_zero_bytes(checkpoint_scratch_);
    return run_st;
  }

  // Dispatches a decoded `LifecycleSignal` directly (also usable in deterministic unit tests).
  void dispatch_lifecycle_signal(const LifecycleSignal& signal) noexcept {
    signal.payload().visit([this](const auto& concrete) noexcept {
      using PayloadType = std::decay_t<decltype(concrete)>;
      if constexpr (std::is_same_v<PayloadType, ActivatedForegroundSignal>) {
        is_foreground_ = true;
        if (surface_.is_valid()) {
          surface_.set_visible(true);
          surface_.damage_all();
          if (display_session_.is_connected()) {
            (void)display_session_.set_surface_visibility(surface_.id(), true);
            (void)display_session_.raise_surface(surface_.id());
          }
        }
        delegate_.on_activated_foreground(*this, concrete.restored_from_checkpoint);
        (void)present_if_damaged();
      } else if constexpr (std::is_same_v<PayloadType, MovedToBackgroundSignal>) {
        is_foreground_ = false;
        cancel_ui_timer();
        status_bar_touch_captured_ = false;
        if (surface_.is_valid()) {
          if (surface_.is_sensitive()) {
            surface_.scrub_sensitive_buffers();
          }
          surface_.set_visible(false);
          if (display_session_.is_connected()) {
            (void)display_session_.set_surface_visibility(surface_.id(), false);
          }
        }
        delegate_.on_moved_to_background(*this, concrete.display_entering_sleep);
      } else if constexpr (std::is_same_v<PayloadType, SaveCheckpointBeforeSuspendSignal>) {
        foundation::Status chk_status = foundation::StatusCode::CheckpointUnsupported;
        if (config_.auto_checkpoint_enabled() && !surface_.is_sensitive()) {
          chk_status = save_checkpoint_now();
        }
        acknowledge_suspend_checkpoint(concrete.suspend_token, chk_status);
        if (chk_status.is_ok()) {
          cancel_ui_timer();
          event_loop_.request_stop();
        }
      } else if constexpr (std::is_same_v<PayloadType, MemoryPressureTrimCachesSignal>) {
        delegate_.on_memory_pressure(*this, concrete.severity_1_to_3,
                                     concrete.suggested_reclaim_bytes);
      } else if constexpr (std::is_same_v<PayloadType, ThemeChangedSignal>) {
        const auto next_tokens = user_interface::ThemeTokens::for_variant(concrete.active_theme);
        window_.set_theme(next_tokens);
        if (runtime_modal_.is_open()) {
          runtime_modal_.layout(compute_runtime_modal_workspace_bounds(), window_.theme());
        }
        delegate_.on_theme_changed(*this, window_.theme());
        (void)present_if_damaged();
      } else if constexpr (std::is_same_v<PayloadType, LocaleChangedSignal>) {
        active_locale_ = concrete.active_locale;
        use_24_hour_clock_ = concrete.use_24_hour_clock;
        (void)load_locale_catalog_for(active_locale_);
        delegate_.on_locale_changed(*this, active_locale_, use_24_hour_clock_);
        window_.set_theme(window_.theme());
        (void)present_if_damaged();
      } else if constexpr (std::is_same_v<PayloadType, CommunicationProfileChangedSignal>) {
        active_profile_ = concrete.active_profile;
        user_interface::StatusBarSnapshot bar = window_.status_bar().snapshot();
        bar.profile = static_cast<user_interface::CommunicatorProfile>(
            static_cast<std::uint8_t>(active_profile_));
        window_.status_bar().update_snapshot(bar);
        delegate_.on_communication_profile_changed(*this, concrete.previous_profile,
                                                   concrete.active_profile);
        (void)present_if_damaged();
      } else if constexpr (std::is_same_v<PayloadType, GracefulQuitRequestedSignal>) {
        const QuitDecision decision = delegate_.on_quit_requested(*this, concrete);
        if (decision == QuitDecision::VetoExitPromptUser) {
          quit_prompt_pending_ = true;
          pending_quit_save_checkpoint_ = concrete.save_checkpoint_before_exit;
          notify_supervisor_quit_deferred();
          (void)present_if_damaged();
          return;
        }
        execute_confirmed_quit(concrete.save_checkpoint_before_exit);
      }
    });
  }

 private:
  enum class RuntimeModalKind : std::uint8_t {
    None = 0U,
    ProfileSelector = 1U,
    UnsavedChangesQuit = 2U,
  };

  void apply_chrome_mode(WindowChromeMode mode) noexcept {
    effective_chrome_mode_ = mode;
    window_.set_status_bar_visible(WindowChromeContract::paints_local_status_bar(mode));
  }

  [[nodiscard]] foundation::Status connect_standard_sessions() noexcept {
    const system::BorrowedHandle boot_h = system::CurrentProcess::bootstrap_handle();
    if (boot_h.is_valid()) {
      auto dup = boot_h.duplicate();
      if (dup.has_value()) {
        lifecycle_channel_ = ipc::Channel::adopt(std::move(dup.value()));
      }
    }

    if (!config_.headless_mode()) {
      graphics::DisplaySessionConfig disp_cfg{};
      disp_cfg.with_client_name(config_.app_id());
      auto disp = graphics::DisplaySession::connect(disp_cfg);
      if (!disp.has_value()) {
        return disp.error();
      }
      display_session_ = std::move(disp.value());

      apply_chrome_mode(config_.chrome_mode());
      const graphics::Rectangle surf_bounds = WindowChromeContract::client_surface_screen_bounds(
          effective_chrome_mode_, window_.theme());

      graphics::SurfaceConfig surf_cfg{};
      surf_cfg.with_bounds(surf_bounds)
          .with_title(config_.app_id())
          .with_double_buffering(true)
          .with_sensitive_content(config_.sensitive_surface());
      auto surf = display_session_.create_surface(surf_cfg);
      if (!surf.has_value()) {
        return surf.error();
      }
      surface_ = std::move(surf.value());
      window_.attach_surface(&surface_);

      input::InputSessionConfig in_cfg{};
      in_cfg.with_client_name(config_.app_id()).with_touch_events(config_.receive_touch());
      auto in_sess = input::InputSession::connect(in_cfg);
      if (!in_sess.has_value()) {
        return in_sess.error();
      }
      input_session_ = std::move(in_sess.value());
    }

    auto inv_h = InvocationHandler::bind_for_current_app();
    if (inv_h.has_value()) {
      invocation_handler_ = std::move(inv_h.value());
    }

    if (config_.observe_sleep_transitions() && !sleep_observer_.is_subscribed()) {
      power::SleepObserverConfig slp_cfg{};
      slp_cfg.with_observer_name(config_.app_id())
          .with_prepare_ack_window(true, config_.sleep_ack_budget())
          .with_light_sleep_notifications(true)
          .with_deep_sleep_notifications(true);
      auto obs = power::SleepObserver::subscribe(slp_cfg);
      if (obs.has_value()) {
        sleep_observer_ = std::move(obs.value());
      }
    }
    return foundation::Status::ok();
  }

  // Preflights `<SystemState>/<app_id>.chk` using active `SessionProfileLayout` and configured
  // `[min_supported_checkpoint_schema, checkpoint_schema_version]` bounds:
  //   - Quarantines corrupt, oversized, or version-incompatible `.chk` files immediately.
  //   - Unlinks valid `.chk` files immediately upon loading into `checkpoint_scratch_` so poisoned
  //     state can never induce a 3-strike crash loop across restarts.
  [[nodiscard]] bool preflight_and_consume_checkpoint(CheckpointReader& out_reader,
                                                      CheckpointRecoveryReport& out_report,
                                                      bool& out_notify_recovery) noexcept {
    out_notify_recovery = false;
    const auto session_profile = resolve_effective_session_profile();
    if (!session_profile.has_value()) {
      return false;
    }
    if (!domain_allows_checkpoint_write(session_profile.value().security_domain())) {
      return false;
    }
    const auto chk_path = checkpoint_path_for_app(config_.app_id(), session_profile.value());
    if (!chk_path.has_value()) {
      return false;
    }
    out_report.source_checkpoint_path = chk_path.value();

    auto reader_res = CheckpointReader::load_from_file(
        chk_path.value(), checkpoint_scratch_, config_.app_id(),
        config_.min_supported_checkpoint_schema(), config_.checkpoint_schema_version());
    if (!reader_res.has_value()) {
      const foundation::Status err = reader_res.error();
      if (err.code() == foundation::StatusCode::NotFound) {
        out_report.disposition = CheckpointRestoreDisposition::NoCheckpointPresent;
        return false;
      }

      out_report.failure_status = err;
      out_report.opened_fresh = true;
      out_notify_recovery = true;

      if (err.code() == foundation::StatusCode::CheckpointCorrupt ||
          err.code() == foundation::StatusCode::CheckpointVersionMismatch ||
          err.code() == foundation::StatusCode::BufferTooSmall) {
        out_report.disposition =
            (err.code() == foundation::StatusCode::CheckpointVersionMismatch)
                ? CheckpointRestoreDisposition::QuarantinedVersionMismatch
                : ((err.code() == foundation::StatusCode::BufferTooSmall)
                       ? CheckpointRestoreDisposition::QuarantinedOversized
                       : CheckpointRestoreDisposition::QuarantinedCorrupt);
        const foundation::Status q_st = quarantine_bad_checkpoint_file(
            config_.app_id(), chk_path.value(), session_profile.value(),
            &out_report.quarantined_path);
        out_report.quarantine_succeeded = q_st.is_ok();
      } else {
        out_report.disposition = CheckpointRestoreDisposition::IoFailureOpenedFresh;
      }
      return false;
    }

    // Consume (unlink) the active `.chk` before executing application restore/runtime logic so a
    // crash triggered by poisoned restored data cannot repeat on the next launch.
    (void)consume_active_checkpoint_file(chk_path.value());
    out_reader = reader_res.value();
    out_report.disposition = CheckpointRestoreDisposition::RestoredConsumed;
    return true;
  }

  void notify_checkpoint_recovery(const CheckpointRecoveryReport& report) noexcept {
    if (delegate_.on_checkpoint_recovery(*this, report)) {
      return;
    }
    if (!config_.headless_mode()) {
      const std::string_view banner =
          (active_locale_ == LocaleId::Russian)
              ? "Снимок повреждён — открыто заново"
              : "Snapshot reset — opened fresh";
      window_.toast_overlay().post_toast(
          user_interface::ToastPriority::CriticalStorageOrPower, banner,
          system::SystemClock::now_monotonic(), 0x43484B52U);
      reconcile_ui_timer();
    }
  }

  [[nodiscard]] foundation::Status register_event_loop_watches() noexcept {
    ApplicationRuntime* self_ptr = this;

    if (input_session_.is_connected()) {
      const foundation::Status st = event_loop_.watch_handle(
          input_session_.channel_handle(), kInputWatchKey,
          system::SignalMask::channel_readable_or_closed(),
          [self_ptr](const system::ReadyEvent&) noexcept { self_ptr->drain_input_events(); });
      if (!st.is_ok()) {
        return st;
      }
      watching_input_ = true;
    }

    if (lifecycle_channel_.is_valid()) {
      const foundation::Status st = event_loop_.watch_handle(
          lifecycle_channel_.handle(), kLifecycleWatchKey,
          system::SignalMask::channel_readable_or_closed(),
          [self_ptr](const system::ReadyEvent&) noexcept { self_ptr->drain_lifecycle_signals(); });
      if (!st.is_ok()) {
        return st;
      }
      watching_lifecycle_ = true;
    }

    if (invocation_handler_.is_bound()) {
      const foundation::Status st = invocation_handler_.attach_to_event_loop(
          event_loop_,
          [self_ptr](IncomingInvocation&& incoming, InvocationReplyToken&& reply_tok) noexcept {
            self_ptr->delegate_.on_invocation_received(*self_ptr, std::move(incoming),
                                                       std::move(reply_tok));
            (void)self_ptr->present_if_damaged();
          });
      if (!st.is_ok()) {
        return st;
      }
    }

    if (sleep_observer_.is_subscribed()) {
      const foundation::Status st = attach_sleep_observer_watch();
      if (!st.is_ok()) {
        return st;
      }
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status attach_sleep_observer_watch() noexcept {
    ApplicationRuntime* self_ptr = this;
    return sleep_observer_.attach_to_event_loop(
        event_loop_,
        [self_ptr](const power::SleepTransitionEvent& ev,
                   power::ScopedSleepPrepareAck&& ack) noexcept {
          self_ptr->handle_sleep_transition(ev, std::move(ack));
        },
        kSleepWatchKey);
  }

  void handle_sleep_transition(const power::SleepTransitionEvent& ev,
                               power::ScopedSleepPrepareAck&& ack) noexcept {
    switch (ev.phase) {
      case power::SleepTransitionPhase::PrepareForSleep: {
        cancel_ui_timer();
        if (surface_.is_valid() && surface_.is_sensitive()) {
          surface_.scrub_sensitive_buffers();
        }
        if (!power::retains_psram_contents(ev.target_or_prior_state) &&
            config_.auto_checkpoint_enabled() && !surface_.is_sensitive()) {
          (void)save_checkpoint_now();
        }
        delegate_.on_prepare_for_sleep(*this, ev, std::move(ack));
        break;
      }
      case power::SleepTransitionPhase::SleepAborted:
        reconcile_ui_timer();
        (void)present_if_damaged();
        break;
      case power::SleepTransitionPhase::ResumedFromSleep:
        delegate_.on_resumed_from_sleep(*this, ev.wake_report);
        reconcile_ui_timer();
        (void)present_if_damaged();
        break;
    }
  }

  void shutdown_watches() noexcept {
    cancel_ui_timer();
    sleep_observer_.detach_from_event_loop();
    invocation_handler_.detach_from_event_loop();
    if (watching_input_) {
      (void)event_loop_.unwatch_handle(kInputWatchKey);
      watching_input_ = false;
    }
    if (watching_lifecycle_) {
      (void)event_loop_.unwatch_handle(kLifecycleWatchKey);
      watching_lifecycle_ = false;
    }
  }

  [[nodiscard]] bool has_active_kinetic_animation() const noexcept {
    const user_interface::Widget* root = window_.content_root();
    return root != nullptr && root->is_visible() && root->has_active_animation();
  }

  // Arms or cancels the demand-driven `EventLoop` UI timer:
  //   - `16 ms` while kinetic touch inertia is active in `content_root()`
  //   - `100 ms` while only transient `ToastOverlay` expiration deadlines are pending
  //   - Disarmed (`0` active timers!) when idle or backgrounded (`DESIGN_SYSTEM.md` §8)
  void reconcile_ui_timer() noexcept {
    if (config_.headless_mode() || !is_foreground_ || !event_loop_.is_initialized() ||
        !window_.has_active_animation()) {
      cancel_ui_timer();
      return;
    }
    const foundation::Duration desired_period =
        has_active_kinetic_animation() ? kKineticAnimationTickPeriod : kToastExpiryTickPeriod;
    if (ui_timer_id_.is_valid() && ui_timer_period_ == desired_period) {
      return;
    }
    cancel_ui_timer();
    ApplicationRuntime* self_ptr = this;
    const auto scheduled = event_loop_.schedule_periodic(
        desired_period, [self_ptr]() noexcept { self_ptr->on_ui_timer_fired(); });
    if (scheduled.has_value()) {
      ui_timer_id_ = scheduled.value();
      ui_timer_period_ = desired_period;
    }
  }

  void cancel_ui_timer() noexcept {
    if (ui_timer_id_.is_valid()) {
      (void)event_loop_.cancel_timer(ui_timer_id_);
      ui_timer_id_ = system::ScheduledTimerId::invalid();
      ui_timer_period_ = foundation::Duration::zero();
    }
  }

  void on_ui_timer_fired() noexcept {
    if (window_.on_timer_tick(system::SystemClock::now_monotonic())) {
      (void)present_if_damaged();
    } else {
      reconcile_ui_timer();
    }
  }

  // Translates physical 320x240 GT911 screen touch coordinates into `surface_`-local coordinates
  // (`(0, -18)` in `SystemCompositedChrome` mode) and routes top-bar (`y < 18`) gestures to the
  // status-bar profile tap tracker.
  [[nodiscard]] bool dispatch_input_with_chrome_routing(const input::InputEvent& ev) noexcept {
    if (const auto* key_ev = ev.get_if<input::KeyboardEvent>();
        key_ev != nullptr && runtime_modal_.is_open()) {
      if (key_ev->woke_from_sleep) {
        return false;
      }
      const auto out = runtime_modal_.on_key_event(*key_ev);
      return out == user_interface::EventOutcome::HandledNeedsRepaint || runtime_modal_.is_dirty();
    }
    if (const auto* tb_ev = ev.get_if<input::TrackballEvent>();
        tb_ev != nullptr && runtime_modal_.is_open()) {
      if (tb_ev->woke_from_sleep) {
        return false;
      }
      const auto out = runtime_modal_.on_trackball_event(*tb_ev);
      return out == user_interface::EventOutcome::HandledNeedsRepaint || runtime_modal_.is_dirty();
    }

    const auto* touch_ev = ev.get_if<input::TouchEvent>();
    if (touch_ev == nullptr) {
      return window_.dispatch_input_event(ev) || delegate_.on_unhandled_input(*this, ev);
    }

    if (effective_chrome_mode_ == WindowChromeMode::SystemCompositedChrome) {
      const auto primary = touch_ev->primary_contact();
      const graphics::Rectangle sb_rect =
          WindowChromeContract::system_status_bar_screen_bounds(window_.theme());
      if (primary.has_value() && primary.value().phase == input::TouchPhase::Began &&
          !runtime_modal_.is_open() && !window_.modal_dialog().is_open() &&
          !window_.sym_symbol_picker().is_picker_open() &&
          sb_rect.contains(primary.value().position)) {
        status_bar_touch_captured_ = true;
      }

      if (status_bar_touch_captured_) {
        const bool ended = !primary.has_value() || touch_ev->down_contact_count() == 0U ||
                           primary.value().phase == input::TouchPhase::Ended ||
                           primary.value().phase == input::TouchPhase::Cancelled;
        if (ended) {
          status_bar_touch_captured_ = false;
        }
        return forward_touch_to_hidden_status_bar(*touch_ev);
      }
    }

    const input::TouchEvent local_touch = translate_touch_to_surface_local(*touch_ev);
    if (runtime_modal_.is_open()) {
      const auto out = runtime_modal_.on_touch_event(local_touch);
      return out == user_interface::EventOutcome::HandledNeedsRepaint || runtime_modal_.is_dirty();
    }
    const input::InputEvent translated_ev{local_touch};
    return window_.dispatch_input_event(translated_ev) ||
           delegate_.on_unhandled_input(*this, translated_ev);
  }

  [[nodiscard]] input::TouchEvent translate_touch_to_surface_local(
      const input::TouchEvent& screen_touch) const noexcept {
    if (effective_chrome_mode_ == WindowChromeMode::StandaloneFullWindow) {
      return screen_touch;
    }
    const graphics::Rectangle surf_bounds =
        surface_.is_valid()
            ? surface_.bounds()
            : WindowChromeContract::client_surface_screen_bounds(effective_chrome_mode_,
                                                                 window_.theme());
    if (surf_bounds.x == 0 && surf_bounds.y == 0) {
      return screen_touch;
    }
    input::TouchEvent translated = screen_touch;
    const std::size_t n =
        (translated.contact_count <= input::TouchEvent::kMaxContacts)
            ? translated.contact_count
            : input::TouchEvent::kMaxContacts;
    for (std::size_t idx = 0U; idx < n; ++idx) {
      translated.contacts[idx].position = graphics::Point{
          static_cast<std::int16_t>(translated.contacts[idx].position.x - surf_bounds.x),
          static_cast<std::int16_t>(translated.contacts[idx].position.y - surf_bounds.y),
      };
    }
    return translated;
  }

  // Invokes `window_.status_bar().on_touch_event` (preserving 7px `TapSlopTracker` physics and
  // any custom callback registered via `window_.status_bar().set_on_profile_tapped(...)`, or
  // falling back to `handle_default_status_bar_profile_tap`) without leaving `status_bar_` visible
  // or dirty in `SystemCompositedChrome` mode.
  [[nodiscard]] bool forward_touch_to_hidden_status_bar(
      const input::TouchEvent& screen_touch) noexcept {
    user_interface::StatusBarModel& sb = window_.status_bar();
    sb.layout(WindowChromeContract::system_status_bar_screen_bounds(window_.theme()),
              window_.theme());
    sb.set_visible(true);
    const user_interface::EventOutcome out = sb.on_touch_event(screen_touch);
    sb.set_visible(false);
    sb.clear_dirty();
    return out == user_interface::EventOutcome::HandledNeedsRepaint || runtime_modal_.is_open();
  }

  [[nodiscard]] graphics::Rectangle compute_runtime_modal_workspace_bounds() const noexcept {
    graphics::Rectangle area =
        surface_.is_valid()
            ? surface_.local_bounds()
            : graphics::Rectangle{
                  0,
                  0,
                  graphics::kTDeckDisplaySize.width,
                  WindowChromeContract::client_surface_screen_bounds(effective_chrome_mode_,
                                                                     window_.theme())
                      .height,
              };
    if (window_.status_bar().is_visible()) {
      (void)area.take_top(window_.theme().geometry.status_bar_height_px);
    }
    if (window_.soft_key_bar().is_visible()) {
      (void)area.take_bottom(window_.theme().geometry.soft_key_bar_height_px);
    }
    return area;
  }

  void present_runtime_modal(std::size_t initial_selection) noexcept {
    window_.close_sym_symbol_picker();
    runtime_modal_.layout(compute_runtime_modal_workspace_bounds(), window_.theme());
    runtime_modal_.open(initial_selection);
    window_.set_theme(window_.theme());
    (void)present_if_damaged();
  }

  void on_runtime_modal_closed() noexcept {
    runtime_modal_kind_ = RuntimeModalKind::None;
    window_.set_theme(window_.theme());
  }

  void handle_default_status_bar_profile_tap() noexcept {
    if (window_.is_screen_locked() || config_.headless_mode()) {
      return;
    }
    if (delegate_.on_status_bar_profile_tap(*this)) {
      (void)present_if_damaged();
      return;
    }
    open_builtin_profile_selector_modal();
  }

  void open_builtin_profile_selector_modal() noexcept {
    runtime_modal_kind_ = RuntimeModalKind::ProfileSelector;
    runtime_modal_.clear_commands();
    runtime_modal_.set_title(active_locale_ == LocaleId::Russian ? "Профиль связи"
                                                                 : "Communicator Profile");

    constexpr std::uint16_t kProfileActionBase = 0x7E00U;
    const bool prefer_ru = (active_locale_ == LocaleId::Russian);
    std::size_t initial_idx = 0U;
    std::size_t idx = 0U;
    for (power::CommunicationProfile candidate : power::all_communication_profiles()) {
      const power::CommunicationProfileMetadata meta = power::profile_metadata(candidate);
      const char hint_buf[2] = {meta.quick_select_digit, '\0'};
      (void)runtime_modal_.add_command(
          user_interface::ShortcutActionId{
              static_cast<std::uint16_t>(kProfileActionBase + static_cast<std::uint16_t>(idx))},
          meta.localized_title(prefer_ru), std::string_view{hint_buf, 1U},
          user_interface::ModalActionStyle::Standard, true);
      if (candidate == active_profile_) {
        initial_idx = idx;
      }
      ++idx;
    }

    ApplicationRuntime* self_ptr = this;
    runtime_modal_.set_on_action_selected(
        [self_ptr](user_interface::ShortcutActionId chosen) noexcept {
          self_ptr->on_runtime_modal_closed();
          const std::uint32_t raw_offset = chosen.raw() - 0x7E00U;
          if (raw_offset < power::kCommunicationProfileCount) {
            const auto target_prof =
                static_cast<power::CommunicationProfile>(static_cast<std::uint8_t>(raw_offset));
            (void)self_ptr->spawn_task(self_ptr->async_apply_selected_profile(target_prof));
          }
          (void)self_ptr->present_if_damaged();
        });
    runtime_modal_.set_on_dismissed([self_ptr]() noexcept {
      self_ptr->on_runtime_modal_closed();
      (void)self_ptr->present_if_damaged();
    });
    present_runtime_modal(initial_idx);
  }

  [[nodiscard]] coroutines::Task<void> async_apply_selected_profile(
      power::CommunicationProfile target_profile) noexcept {
    auto client = co_await power::ProfileClient::async_connect(
        &event_loop_, system::SystemClock::deadline_after(foundation::Duration::from_seconds(2)));
    if (!client.has_value()) {
      co_return;
    }
    const foundation::Status st = co_await client.value().async_switch_profile(
        target_profile, power::ProfileTransitionReason::UserSelected, &event_loop_,
        system::SystemClock::deadline_after(foundation::Duration::from_seconds(2)));
    if (st.is_ok()) {
      const power::CommunicationProfile previous = active_profile_;
      active_profile_ = target_profile;
      user_interface::StatusBarSnapshot bar = window_.status_bar().snapshot();
      bar.profile = static_cast<user_interface::CommunicatorProfile>(
          static_cast<std::uint8_t>(active_profile_));
      window_.status_bar().update_snapshot(bar);
      delegate_.on_communication_profile_changed(*this, previous, target_profile);
      (void)present_if_damaged();
    }
  }

  void handle_unsaved_quit_modal_choice(user_interface::ShortcutActionId chosen) noexcept {
    on_runtime_modal_closed();
    if (chosen.raw() == 0x7F01U) {  // Save
      foundation::Status save_st = foundation::Status::ok();
      if (unsaved_save_callback_) {
        save_st = unsaved_save_callback_();
      }
      if (save_st.is_ok()) {
        confirm_quit_after_prompt(pending_quit_save_checkpoint_);
        return;
      }
      post_toast(user_interface::ToastPriority::CriticalStorageOrPower,
                 active_locale_ == LocaleId::Russian ? "Ошибка сохранения — выход отменён"
                                                     : "Save failed — exit canceled",
                 0x53415645U);
      cancel_pending_quit();
      return;
    }
    if (chosen.raw() == 0x7F03U) {  // Discard
      confirm_quit_after_prompt(false);
      return;
    }
    cancel_pending_quit();
  }

  void execute_confirmed_quit(bool save_checkpoint_before_exit) noexcept {
    quit_prompt_pending_ = false;
    pending_quit_save_checkpoint_ = false;
    if (save_checkpoint_before_exit && config_.auto_checkpoint_enabled() &&
        !surface_.is_sensitive()) {
      (void)save_checkpoint_now();
    }
    delegate_.on_graceful_quit(*this);
    cancel_ui_timer();
    event_loop_.request_stop();
  }

  void drain_input_events() noexcept {
    bool needs_present = false;
    for (;;) {
      auto polled = input_session_.poll_event();
      if (!polled.has_value() || !polled.value().has_value()) {
        break;
      }
      const input::InputEvent& ev = polled.value().value();
      if (dispatch_input_with_chrome_routing(ev)) {
        needs_present = true;
      }
    }
    if (window_.on_timer_tick(system::SystemClock::now_monotonic())) {
      needs_present = true;
    }
    if (needs_present) {
      (void)present_if_damaged();
    } else {
      reconcile_ui_timer();
    }
  }

  void drain_lifecycle_signals() noexcept {
    ipc::InlineMessageReceiveBuffer<256U> rx_buf{};
    for (;;) {
      ipc::MessageReader reader = rx_buf.prepare_reader();
      const auto pkt =
          lifecycle_channel_.receive_into_reader(reader, ipc::ChannelReadMode::MayDiscardExcess);
      if (!pkt.has_value()) {
        break;
      }
      const auto decoded = LifecycleSignal::decode(reader);
      if (decoded.has_value()) {
        dispatch_lifecycle_signal(decoded.value());
      }
    }
  }

  void acknowledge_suspend_checkpoint(std::uint64_t suspend_token,
                                      foundation::Status save_status) noexcept {
    if (!lifecycle_channel_.is_valid()) {
      return;
    }
    ipc::InlineMessageWriter<64U> writer{};
    (void)writer.write_u64(suspend_token);
    (void)writer.write_status(save_status);
    const ipc::MessageHeader hdr =
        ipc::MessageHeader::make_one_way(kSupervisorLifecycleProtocol, kMethodAckCheckpointSaved);
    (void)lifecycle_channel_.send_writer(hdr, writer, true);
  }

  void notify_supervisor_quit_deferred() noexcept {
    if (!lifecycle_channel_.is_valid()) {
      return;
    }
    ipc::InlineMessageWriter<32U> writer{};
    (void)writer.write_bool(true);
    const ipc::MessageHeader hdr =
        ipc::MessageHeader::make_one_way(kSupervisorLifecycleProtocol, kMethodNotifyQuitDeferred);
    (void)lifecycle_channel_.send_writer(hdr, writer, true);
  }

  ApplicationRuntimeConfig config_{};
  IApplicationDelegate& delegate_;

  coroutines::CoroutineFramePool<128U, 32U, 256U, 16U, 512U, 8U> frame_pool_{};
  system::EventLoop event_loop_;

  graphics::DisplaySession display_session_{};
  graphics::Surface surface_{};
  user_interface::Window window_;
  user_interface::ModalDialog runtime_modal_{user_interface::WidgetId{0x7FFF'0001U}};
  input::InputSession input_session_{};
  ipc::Channel lifecycle_channel_{};
  InvocationHandler invocation_handler_{};
  power::SleepObserver sleep_observer_{};

  LocaleId active_locale_{LocaleId::English};
  LocaleCatalog active_locale_catalog_{};
  std::array<std::span<const std::uint8_t>, 2U> embedded_locale_blobs_{};
  alignas(4) std::array<std::uint8_t, kLocaleCatalogArenaBytes> locale_catalog_arena_{};

  bool use_24_hour_clock_{true};
  power::CommunicationProfile active_profile_{power::CommunicationProfile::Normal};
  WindowChromeMode effective_chrome_mode_{WindowChromeMode::SystemCompositedChrome};
  RuntimeModalKind runtime_modal_kind_{RuntimeModalKind::None};
  UnsavedChangesSaveCallback unsaved_save_callback_{};
  CheckpointRecoveryReport last_checkpoint_report_{};

  system::ScheduledTimerId ui_timer_id_{};
  foundation::Duration ui_timer_period_{foundation::Duration::zero()};

  bool is_foreground_{true};
  bool sessions_pre_injected_{false};
  bool watching_input_{false};
  bool watching_lifecycle_{false};
  bool status_bar_touch_captured_{false};
  bool quit_prompt_pending_{false};
  bool pending_quit_save_checkpoint_{false};

  alignas(8) std::array<std::uint8_t, kCheckpointScratchBytes> checkpoint_scratch_{};
};

}  // namespace gbx::api::application
