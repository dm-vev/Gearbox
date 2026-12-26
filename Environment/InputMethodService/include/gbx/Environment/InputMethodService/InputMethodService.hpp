/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   InputMethodService.hpp
 *
 * World1 input method daemon normalizing hardware keys, trackball/touch
 * gestures, modifier latches, and IME composition into input events.
 *
 * Invariants:
 *   - Uses Layer 2 Api/ and Libraries/{Foundation,Coroutines} only.
 *   - Fixed event buffers; bounded per-tick dispatch latency.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Application/ClipboardClient.hpp"
#include "gbx/Api/Graphics/Surface.hpp"
#include "gbx/Api/Input/GestureRecognizer.hpp"
#include "gbx/Api/Input/GlobalHotkeyClient.hpp"
#include "gbx/Api/Input/InputMethodEngine.hpp"
#include "gbx/Api/Input/InputSession.hpp"
#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Api/Input/KeyboardEvent.hpp"
#include "gbx/Api/Input/KeyboardLayout.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/Input/TrackballEvent.hpp"
#include "gbx/Api/Ipc/Channel.hpp"
#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/RpcServer.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Security/EmergencyWipeClient.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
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

namespace gbx::environment::input_method_service {

struct InputWindowTargetIdTag {};
using InputWindowTargetId = foundation::StrongId<InputWindowTargetIdTag, std::uint32_t>;

enum class KeyRoutingDisposition : std::uint8_t {
  ConsumedWakeFromSleep = 0U,
  TriggeredEmergencyPanicChord = 1U,
  TriggeredLockScreenChord = 2U,
  SwitchedKeyboardLayout = 3U,
  TriggeredGlobalHotkey = 4U,
  RoutedToFocusedWindow = 5U,
  DroppedNoFocusedTarget = 6U,
  ImeStateUpdated = 7U,
};

struct KeyRoutingOutcome {
  KeyRoutingDisposition disposition{KeyRoutingDisposition::DroppedNoFocusedTarget};
  InputWindowTargetId delivered_target{};
  api::input::HotkeyRegistrationId matched_hotkey_id{};
  foundation::Optional<api::input::KeyboardEvent> translated_event{foundation::kNullOpt};
  foundation::Optional<api::input::InputMethodStateNotification> state_notification{
      foundation::kNullOpt};
  foundation::Optional<api::input::InputEvent> routed_input_event{foundation::kNullOpt};
  std::uint8_t replace_previous_graphemes{0U};
  bool sym_layer_hint_visible{false};
  bool sym_picker_toggled{false};
  api::input::KeyboardLayoutId active_layout{api::input::KeyboardLayoutId::EnglishQwerty};
};

struct InputRouterTelemetry {
  std::uint64_t key_events_processed{0ULL};
  std::uint64_t trackball_events_processed{0ULL};
  std::uint64_t touch_events_processed{0ULL};
  std::uint32_t layout_toggles{0U};
  std::uint32_t global_hotkeys_dispatched{0U};
  std::uint32_t panic_chords_detected{0U};
  std::uint16_t keyboard_backlight_permille{350U};
};

// World1 input multiplexer & BlackBerry/Nokia Input Method daemon:
//   - Polls hardware QWERTY matrix, optical trackball, and GT911 capacitive touch device streams
//   - Runs `api::input::InputMethodEngine` (`EnglishQwerty`, `RussianJcuken`, `RussianTranslit`,
//     `Sym+Space` live layout switch, 3-state sticky `Shift`/`Alt`/`Sym`, long-press uppercase)
//   - Intercepts system lock chord (`Sym+L` while unlocked) & sustained `PanicChordConfiguration`
//     hold chords (`>= 750ms`) even when an app is unresponsive
//   - Matches registered `GlobalHotkeyClient` chords (`Sym+H`, `Alt+H`, `Sym+F`, Home single-key)
//   - Routes focus notifications and translated `InputEvent`s exclusively to the focused window
class InputMethodService {
 public:
  static constexpr std::size_t kMaxWindowTargets = 16U;
  static constexpr std::size_t kMaxGlobalHotkeys = 32U;
  static constexpr std::string_view kServiceName = "gbx.env.input_method";
  static constexpr std::string_view kClipboardServiceName =
      api::application::kClipboardServiceName;

  explicit InputMethodService(
      api::input::KeyboardLayoutId initial_layout = api::input::KeyboardLayoutId::EnglishQwerty,
      api::input::KeyboardLayoutId preferred_russian =
          api::input::KeyboardLayoutId::RussianJcuken) noexcept
      : event_loop_(frame_pool_), ime_(initial_layout, preferred_russian) {}

  InputMethodService(const InputMethodService&) = delete;
  InputMethodService& operator=(const InputMethodService&) = delete;
  ~InputMethodService() noexcept { clipboard_clear(); }

  [[nodiscard]] api::system::EventLoop& event_loop() noexcept { return event_loop_; }
  [[nodiscard]] api::input::InputMethodEngine& ime_engine() noexcept { return ime_; }
  [[nodiscard]] const api::input::InputMethodEngine& ime_engine() const noexcept { return ime_; }

  void configure_panic_chord(const api::security::PanicChordConfiguration& chord_cfg) noexcept {
    if (chord_cfg.validate().is_ok()) {
      panic_chord_ = chord_cfg;
    }
    panic_hold_armed_ = false;
  }

  void set_screen_locked(bool locked, bool home_screen_active = false) noexcept {
    screen_locked_ = locked;
    home_screen_focused_ = (!locked) && home_screen_active;
    ime_.reset_modifiers();
    panic_hold_armed_ = false;
    if (locked) {
      modal_input_trap_active_ = false;
      focused_window_captures_text_input_ = false;
      // Immediately scrub sensitive clipboard secrets on screen lock (`ClipboardClient` contract).
      if (clipboard_sensitive_) {
        clipboard_clear();
      }
    }
  }

  [[nodiscard]] bool is_screen_locked() const noexcept { return screen_locked_; }

  // Notifies the input router when the currently focused window (e.g. Home search field or inline
  // composer) is actively capturing text input so `HomeScreenSingleLetter` hotkeys are suppressed.
  void set_focused_window_captures_text_input(bool captures_text) noexcept {
    focused_window_captures_text_input_ = captures_text;
    for (auto& slot : window_targets_) {
      if (slot.occupied && slot.id == focused_target_) {
        slot.captures_text_input = captures_text;
        break;
      }
    }
  }

  [[nodiscard]] bool focused_window_captures_text_input() const noexcept {
    return focused_window_captures_text_input_;
  }

  void set_modal_input_trap(bool modal_active) noexcept { modal_input_trap_active_ = modal_active; }
  [[nodiscard]] bool is_modal_input_trap_active() const noexcept {
    return modal_input_trap_active_;
  }

  // --- Hosted `gbx.app.clipboard` IPC Endpoint & Auto-Expiring Volatile-Zeroed Secret Buffer ---

  [[nodiscard]] foundation::Status register_clipboard_ipc_endpoint(
      api::ipc::ServiceDirectory& directory,
      api::system::BorrowedHandle clipboard_server_endpoint,
      api::ipc::ServiceVersion version = api::ipc::ServiceVersion{1U, 0U}) noexcept {
    if (!directory.is_connected() || !clipboard_server_endpoint.is_valid()) {
      return foundation::StatusCode::InvalidHandle;
    }
    const api::ipc::ServiceRegistrationConfig cfg{kClipboardServiceName,
                                                  api::application::kClipboardProtocol, version};
    auto lease = directory.register_service(cfg, clipboard_server_endpoint);
    if (!lease.has_value()) {
      return lease.error();
    }
    clipboard_service_lease_ = std::move(lease.value());
    return foundation::Status::ok();
  }

  [[nodiscard]] bool is_clipboard_endpoint_registered() const noexcept {
    return clipboard_service_lease_.is_active();
  }

  [[nodiscard]] foundation::Status clipboard_write_entry(
      api::application::ClipboardMimeKind mime_kind,
      std::string_view utf8_payload,
      foundation::Optional<foundation::Duration> auto_clear_ttl,
      bool sensitive_secret,
      foundation::MonotonicTime now) noexcept {
    if (utf8_payload.size() > api::application::kMaxClipboardTextBytes) {
      return foundation::StatusCode::MessageTooLarge;
    }
    foundation::Optional<foundation::MonotonicTime> expiry{foundation::kNullOpt};
    if (sensitive_secret) {
      const foundation::Duration ttl =
          auto_clear_ttl.value_or(api::application::kDefaultSensitiveSecretTtl);
      if (ttl.is_infinite() || ttl < api::application::kMinClipboardAutoClearTtl ||
          ttl > api::application::kMaxSensitiveSecretTtl) {
        return foundation::StatusCode::OutOfRange;
      }
      expiry = now + ttl;
    } else if (auto_clear_ttl.has_value()) {
      const foundation::Duration ttl = auto_clear_ttl.value();
      if (ttl.is_infinite() || ttl < api::application::kMinClipboardAutoClearTtl ||
          ttl > api::application::kMaxStandardClipboardTtl) {
        return foundation::StatusCode::OutOfRange;
      }
      expiry = now + ttl;
    }

    clipboard_payload_.zeroize();
    const foundation::Status st = clipboard_payload_.assign_text(utf8_payload);
    if (!st.is_ok()) {
      clipboard_clear();
      return st;
    }
    clipboard_has_content_ = true;
    clipboard_mime_ = mime_kind;
    clipboard_sensitive_ = sensitive_secret;
    clipboard_expires_at_ = expiry;
    ++clipboard_revision_;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status clipboard_set_sensitive_secret(
      std::string_view secret_utf8,
      foundation::MonotonicTime now,
      foundation::Duration mandatory_auto_clear_ttl =
          api::application::kDefaultSensitiveSecretTtl) noexcept {
    return clipboard_write_entry(
        api::application::ClipboardMimeKind::PlainTextUtf8, secret_utf8,
        foundation::Optional<foundation::Duration>{mandatory_auto_clear_ttl}, true, now);
  }

  [[nodiscard]] foundation::Status clipboard_read_into(
      api::application::SensitiveClipboardBuffer& out_secret,
      foundation::MonotonicTime now) noexcept {
    out_secret.zeroize();
    (void)expire_clipboard_if_due(now);
    if (!clipboard_has_content_) {
      return foundation::Status::ok();
    }
    return out_secret.assign(clipboard_payload_.bytes());
  }

  void clipboard_read_snapshot(api::application::ClipboardItemSnapshot& out_snapshot,
                               foundation::MonotonicTime now) noexcept {
    out_snapshot.zeroize();
    (void)expire_clipboard_if_due(now);
    out_snapshot.has_content = clipboard_has_content_;
    out_snapshot.mime_kind = clipboard_mime_;
    out_snapshot.sensitive_secret = clipboard_sensitive_;
    out_snapshot.revision_sequence = clipboard_revision_;
    out_snapshot.auto_clear_at = clipboard_expires_at_;
    if (clipboard_has_content_) {
      (void)out_snapshot.text_utf8.assign(clipboard_payload_.as_string_view());
    }
  }

  void clipboard_clear() noexcept {
    clipboard_payload_.zeroize();
    clipboard_has_content_ = false;
    clipboard_mime_ = api::application::ClipboardMimeKind::PlainTextUtf8;
    clipboard_sensitive_ = false;
    clipboard_expires_at_.reset();
    ++clipboard_revision_;
  }

  [[nodiscard]] bool expire_clipboard_if_due(foundation::MonotonicTime now) noexcept {
    if (clipboard_has_content_ && clipboard_expires_at_.has_value() &&
        now >= clipboard_expires_at_.value()) {
      clipboard_clear();
      return true;
    }
    return false;
  }

  [[nodiscard]] bool clipboard_has_content(foundation::MonotonicTime now) noexcept {
    (void)expire_clipboard_if_due(now);
    return clipboard_has_content_;
  }

  // Registers a client window session eligible to receive routed `InputEvent`s when focused.
  [[nodiscard]] foundation::Expected<InputWindowTargetId> register_window_session(
      api::system::ProcessId owner_pid,
      const api::input::InputSessionConfig& session_cfg,
      bool is_lock_screen_target = false,
      bool is_home_launcher_target = false) noexcept {
    WindowTargetSlot* free_slot = nullptr;
    for (auto& slot : window_targets_) {
      if (!slot.occupied) {
        free_slot = &slot;
        break;
      }
    }
    if (free_slot == nullptr) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfMemory});
    }

    const InputWindowTargetId target_id{next_target_id_++};
    free_slot->occupied = true;
    free_slot->id = target_id;
    free_slot->owner_pid = owner_pid;
    free_slot->receive_touch = session_cfg.receive_touch();
    free_slot->raw_terminal_mode = session_cfg.raw_terminal_mode();
    free_slot->is_lock_screen = is_lock_screen_target;
    free_slot->is_home_launcher = is_home_launcher_target;
    free_slot->captures_text_input = false;
    (void)free_slot->client_name.assign(session_cfg.client_name());
    if (!focused_target_.is_valid()) {
      focused_target_ = target_id;
      home_screen_focused_ = is_home_launcher_target;
      focused_window_captures_text_input_ = false;
    }
    return target_id;
  }

  [[nodiscard]] foundation::Status unregister_window_session(
      InputWindowTargetId target_id) noexcept {
    for (auto& slot : window_targets_) {
      if (slot.occupied && slot.id == target_id) {
        slot = WindowTargetSlot{};
        if (focused_target_ == target_id) {
          focused_target_ = InputWindowTargetId::invalid();
          home_screen_focused_ = false;
          focused_window_captures_text_input_ = false;
        }
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::NotFound;
  }

  [[nodiscard]] foundation::Status set_focused_window(InputWindowTargetId target_id) noexcept {
    for (const auto& slot : window_targets_) {
      if (slot.occupied && slot.id == target_id) {
        focused_target_ = target_id;
        home_screen_focused_ = (!screen_locked_) && slot.is_home_launcher;
        focused_window_captures_text_input_ = slot.captures_text_input;
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::NotFound;
  }

  [[nodiscard]] InputWindowTargetId focused_window() const noexcept { return focused_target_; }

  // Registers a conflict-checked global hotkey or Home single-letter shortcut.
  [[nodiscard]] foundation::Expected<api::input::HotkeyRegistrationId> register_global_hotkey(
      api::input::HotkeyChord chord, std::string_view action_identifier) noexcept {
    if (!chord.is_valid() || action_identifier.empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    for (const auto& existing : hotkeys_) {
      if (existing.occupied && existing.chord == chord) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::AlreadyExists});
      }
    }
    for (auto& slot : hotkeys_) {
      if (!slot.occupied) {
        const api::input::HotkeyRegistrationId reg_id{next_hotkey_id_++};
        slot.occupied = true;
        slot.id = reg_id;
        slot.chord = chord;
        (void)slot.action_id.assign(action_identifier);
        return reg_id;
      }
    }
    return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfMemory});
  }

  [[nodiscard]] foundation::Status unregister_global_hotkey(
      api::input::HotkeyRegistrationId registration_id) noexcept {
    for (auto& slot : hotkeys_) {
      if (slot.occupied && slot.id == registration_id) {
        slot = HotkeySlot{};
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::NotFound;
  }

  // Processes a raw physical key press/release through the full priority chain:
  //   1. Wake-from-sleep guard
  //   2. Emergency Panic Chord hold tracker (`>= 750ms`)
  //   3. `InputMethodEngine` (`Sym+Space` layout toggle + Cyrillic/Alt/Sticky translation)
  //   4. Lock chord (`Sym+L`) and `SystemUnlockedGlobal` / `HomeScreenSingleLetter` hotkeys
  //   5. Active window target (`lock_screen` when locked, otherwise `focused_target_`)
  [[nodiscard]] KeyRoutingOutcome process_physical_key(
      api::input::PhysicalKeyCode key,
      api::input::KeyAction action,
      foundation::MonotonicTime now,
      bool woke_from_sleep = false) noexcept {
    ++telemetry_.key_events_processed;
    KeyRoutingOutcome outcome{};
    outcome.active_layout = ime_.active_layout();

    if (woke_from_sleep) {
      (void)ime_.process_physical_key(key, action, now, true);
      outcome.disposition = KeyRoutingDisposition::ConsumedWakeFromSleep;
      return outcome;
    }

    // Track sustained Emergency Panic Chord prior to normal key routing.
    if (panic_chord_.enabled && key == panic_chord_.trigger_key) {
      if (action == api::input::KeyAction::Press &&
          ime_.effective_modifiers().has_all(panic_chord_.required_modifiers)) {
        panic_hold_armed_ = true;
        panic_hold_started_at_ = now;
      } else if (action == api::input::KeyAction::Release) {
        panic_hold_armed_ = false;
      }
    }

    const api::input::InputMethodOutput ime_out = ime_.process_physical_key(key, action, now, false);
    outcome.active_layout = ime_.active_layout();
    outcome.replace_previous_graphemes = ime_out.replace_previous_graphemes;
    outcome.sym_layer_hint_visible = ime_out.sym_layer_hint_visible;
    outcome.sym_picker_toggled = ime_out.sym_picker_toggled;
    outcome.state_notification = ime_out.state_notification;

    if (ime_out.layout_switched) {
      ++telemetry_.layout_toggles;
      outcome.disposition = KeyRoutingDisposition::SwitchedKeyboardLayout;
      outcome.delivered_target = resolve_effective_window_target();
      if (ime_out.state_notification.has_value()) {
        outcome.routed_input_event = api::input::InputEvent{ime_out.state_notification.value()};
      }
      return outcome;
    }

    if (!ime_out.event.has_value()) {
      if (ime_out.state_notification.has_value()) {
        outcome.disposition = KeyRoutingDisposition::ImeStateUpdated;
        outcome.delivered_target = resolve_effective_window_target();
        outcome.routed_input_event = api::input::InputEvent{ime_out.state_notification.value()};
      }
      return outcome;
    }
    api::input::KeyboardEvent ev = ime_out.event.value();
    ev.replace_previous_graphemes = ime_out.replace_previous_graphemes;

    // Check instant manual screen lock chord (`Sym + L`) when unlocked.
    if (!screen_locked_ && ev.is_press() &&
        ev.matches_chord(api::input::PhysicalKeyCode::L, true, false)) {
      set_screen_locked(true, false);
      outcome.disposition = KeyRoutingDisposition::TriggeredLockScreenChord;
      return outcome;
    }

    // Check registered global hotkeys when unlocked (suppressing `HomeScreenSingleLetter`
    // whenever focused text input or a modal trap is active, or on non-home screens).
    if (!screen_locked_ && ev.is_press()) {
      const bool allow_home_single_letter = home_screen_focused_ &&
                                            !focused_window_captures_text_input_ &&
                                            !modal_input_trap_active_;
      for (const auto& hk : hotkeys_) {
        if (!hk.occupied || hk.chord.key != ev.physical_key) {
          continue;
        }
        if (hk.chord.scope == api::input::HotkeyScope::HomeScreenSingleLetter &&
            !allow_home_single_letter) {
          continue;
        }
        if (hk.chord.scope == api::input::HotkeyScope::EmergencyPanicChord) {
          continue;
        }
        if (ev.modifiers == hk.chord.modifiers) {
          ++telemetry_.global_hotkeys_dispatched;
          outcome.disposition = KeyRoutingDisposition::TriggeredGlobalHotkey;
          outcome.matched_hotkey_id = hk.id;
          return outcome;
        }
      }
    }

    const InputWindowTargetId route_id = resolve_effective_window_target();
    if (!route_id.is_valid()) {
      outcome.disposition = KeyRoutingDisposition::DroppedNoFocusedTarget;
      return outcome;
    }
    outcome.disposition = KeyRoutingDisposition::RoutedToFocusedWindow;
    outcome.delivered_target = route_id;
    outcome.translated_event = ev;
    outcome.routed_input_event = api::input::InputEvent{ev};
    return outcome;
  }

  // Evaluates periodic timer ticks for sustained Panic Chord hold expiration, sensitive clipboard
  // auto-wipe TTL expiration, and IME long-press uppercase / Sym layer hints.
  [[nodiscard]] KeyRoutingOutcome on_timer_tick(foundation::MonotonicTime now) noexcept {
    (void)expire_clipboard_if_due(now);

    KeyRoutingOutcome outcome{};
    outcome.active_layout = ime_.active_layout();

    if (panic_chord_.enabled && panic_hold_armed_ &&
        (now - panic_hold_started_at_) >= panic_chord_.hold_duration) {
      panic_hold_armed_ = false;
      ++telemetry_.panic_chords_detected;
      outcome.disposition = KeyRoutingDisposition::TriggeredEmergencyPanicChord;
      return outcome;
    }

    const api::input::InputMethodOutput tick_out = ime_.on_timer_tick(now);
    outcome.sym_layer_hint_visible = tick_out.sym_layer_hint_visible;
    outcome.sym_picker_toggled = tick_out.sym_picker_toggled;
    outcome.replace_previous_graphemes = tick_out.replace_previous_graphemes;
    outcome.state_notification = tick_out.state_notification;

    if (tick_out.event.has_value()) {
      const InputWindowTargetId route_id = resolve_effective_window_target();
      if (route_id.is_valid()) {
        api::input::KeyboardEvent ev = tick_out.event.value();
        ev.replace_previous_graphemes = tick_out.replace_previous_graphemes;
        outcome.disposition = KeyRoutingDisposition::RoutedToFocusedWindow;
        outcome.delivered_target = route_id;
        outcome.translated_event = ev;
        outcome.routed_input_event = api::input::InputEvent{ev};
      }
    } else if (tick_out.state_notification.has_value()) {
      outcome.disposition = KeyRoutingDisposition::ImeStateUpdated;
      outcome.delivered_target = resolve_effective_window_target();
      outcome.routed_input_event = api::input::InputEvent{tick_out.state_notification.value()};
    }
    return outcome;
  }

  [[nodiscard]] api::input::TrackballEvent process_trackball_delta(
      std::int16_t raw_dx, std::int16_t raw_dy,
      api::input::TrackballClickAction click_action,
      foundation::MonotonicTime now,
      bool woke_from_sleep = false) noexcept {
    ++telemetry_.trackball_events_processed;
    const auto clamped_dx = static_cast<std::int8_t>(
        (raw_dx < -127) ? -127 : ((raw_dx > 127) ? 127 : raw_dx));
    const auto clamped_dy = static_cast<std::int8_t>(
        (raw_dy < -127) ? -127 : ((raw_dy > 127) ? 127 : raw_dy));
    return ballistics_.transform_raw(
        clamped_dx, clamped_dy, click_action, ime_.effective_modifiers(), now, woke_from_sleep);
  }

  [[nodiscard]] foundation::Status set_keyboard_backlight_permille(std::uint16_t permille) noexcept {
    if (permille > api::input::InputSession::kMaxBacklightPermille) {
      return foundation::StatusCode::OutOfRange;
    }
    telemetry_.keyboard_backlight_permille = permille;
    return foundation::Status::ok();
  }

  [[nodiscard]] InputRouterTelemetry telemetry() const noexcept { return telemetry_; }

  [[nodiscard]] coroutines::Task<foundation::Status> run_service_loop(
      api::ipc::ServiceDirectory& directory,
      api::ipc::EventBusClient& event_bus) noexcept;

 private:
  struct WindowTargetSlot {
    bool occupied{false};
    InputWindowTargetId id{};
    api::system::ProcessId owner_pid{};
    bool receive_touch{true};
    bool raw_terminal_mode{false};
    bool is_lock_screen{false};
    bool is_home_launcher{false};
    bool captures_text_input{false};
    foundation::StaticString<31U> client_name{};
    api::ipc::Channel delivery_channel{};
  };

  struct HotkeySlot {
    bool occupied{false};
    api::input::HotkeyRegistrationId id{};
    api::input::HotkeyChord chord{};
    foundation::StaticString<31U> action_id{};
  };

  [[nodiscard]] InputWindowTargetId resolve_effective_window_target() const noexcept {
    if (screen_locked_) {
      for (const auto& slot : window_targets_) {
        if (slot.occupied && slot.is_lock_screen) {
          return slot.id;
        }
      }
      return InputWindowTargetId::invalid();
    }
    return focused_target_;
  }

  coroutines::CoroutineFramePool<128U, 32U, 256U, 16U, 512U, 8U> frame_pool_{};
  api::system::EventLoop event_loop_;

  api::input::InputMethodEngine ime_{};
  api::input::TrackballBallistics ballistics_{};
  api::security::PanicChordConfiguration panic_chord_{};

  std::array<WindowTargetSlot, kMaxWindowTargets> window_targets_{};
  std::array<HotkeySlot, kMaxGlobalHotkeys> hotkeys_{};
  std::uint32_t next_target_id_{1U};
  std::uint32_t next_hotkey_id_{1U};
  InputWindowTargetId focused_target_{};

  bool screen_locked_{false};
  bool home_screen_focused_{true};
  bool focused_window_captures_text_input_{false};
  bool modal_input_trap_active_{false};
  bool panic_hold_armed_{false};
  foundation::MonotonicTime panic_hold_started_at_{};
  InputRouterTelemetry telemetry_{};

  // Hosted `gbx.app.clipboard` volatile-zeroed secret buffer & registration lease.
  api::ipc::ServiceRegistrationLease clipboard_service_lease_{};
  api::application::SensitiveClipboardBuffer clipboard_payload_{};
  bool clipboard_has_content_{false};
  api::application::ClipboardMimeKind clipboard_mime_{
      api::application::ClipboardMimeKind::PlainTextUtf8};
  bool clipboard_sensitive_{false};
  std::uint64_t clipboard_revision_{0ULL};
  foundation::Optional<foundation::MonotonicTime> clipboard_expires_at_{foundation::kNullOpt};
};

}  // namespace gbx::environment::input_method_service
