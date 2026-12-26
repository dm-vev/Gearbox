/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   ShortcutTable.hpp
 *
 * Static key-chord to command dispatch table for keyboard-first navigation.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Api/Input/KeyboardEvent.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/StrongId.hpp"

namespace gbx::api::user_interface {

struct ShortcutActionIdTag {};
using ShortcutActionId = foundation::StrongId<ShortcutActionIdTag, std::uint16_t>;

enum class SoftKeySlot : std::uint8_t {
  None = 0U,
  LeftMenu = 1U,
  CenterPrimary = 2U,
  RightBackOrCancel = 3U,
};

struct ShortcutBinding {
  ShortcutActionId action_id{};
  input::PhysicalKeyCode key{input::PhysicalKeyCode::None};
  input::KeyModifiers modifiers{};
  SoftKeySlot soft_key_slot{SoftKeySlot::None};
  bool enabled{true};
  // Single-letter BBOS shortcuts (`C` compose, `R` reply, `P` radio switch, `J/K` list step)
  // are automatically suppressed while an editable text field owns focus (`DESIGN_SYSTEM.md` §5).
  bool suppressed_during_text_input{true};
  foundation::StaticString<23U> command_label{};
  foundation::StaticString<11U> shortcut_badge{};
};

// Context-sensitive BlackBerry/Nokia shortcut & command registry powering keyboard dispatch,
// `SoftKeyBar` 3-slot command labels, and `ModalDialog` context menus from one source of truth.
class ShortcutTable {
 public:
  static constexpr std::size_t kMaxBindings = 24U;
  using ActionHandler = foundation::InlineFunction<bool(ShortcutActionId), 32U>;

  ShortcutTable() noexcept = default;

  void clear() noexcept { count_ = 0U; }

  void set_action_handler(ActionHandler callback) noexcept { handler_ = std::move(callback); }

  // Binds a single-letter screen command (`C` Compose, `R` Reply, `S` Search, `P` Protocol).
  [[nodiscard]] bool bind_single_key(ShortcutActionId action_id, input::PhysicalKeyCode key,
                                     std::string_view label,
                                     SoftKeySlot slot = SoftKeySlot::None) noexcept {
    return upsert_binding(action_id, key, input::KeyModifiers{}, label,
                          input::key_code_name(key), slot, true);
  }

  // Binds a modifier chord (`Alt+Enter`, `Sym+F`, `Sym+Backspace`, `Sym+M`) that remains active
  // even while typing inside `TextField` / `TextArea`.
  [[nodiscard]] bool bind_chord(ShortcutActionId action_id, input::PhysicalKeyCode key,
                                input::KeyModifiers required_modifiers, std::string_view label,
                                std::string_view badge_text,
                                SoftKeySlot slot = SoftKeySlot::None) noexcept {
    return upsert_binding(action_id, key, required_modifiers, label, badge_text, slot, false);
  }

  bool set_action_enabled(ShortcutActionId action_id, bool enabled_state) noexcept {
    for (std::size_t i = 0U; i < count_; ++i) {
      if (bindings_[i].action_id == action_id) {
        bindings_[i].enabled = enabled_state;
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] std::span<const ShortcutBinding> bindings() const noexcept {
    return std::span<const ShortcutBinding>{bindings_.data(), count_};
  }

  [[nodiscard]] const ShortcutBinding* find_for_soft_key(SoftKeySlot slot) const noexcept {
    if (slot == SoftKeySlot::None) {
      return nullptr;
    }
    for (std::size_t i = 0U; i < count_; ++i) {
      if (bindings_[i].soft_key_slot == slot) {
        return &bindings_[i];
      }
    }
    return nullptr;
  }

  // Matches a physical key press against registered chords / single-key shortcuts.
  // DESIGN_SYSTEM.md §5: commands fire once on `KeyAction::Press` (never on auto-repeat or wake).
  [[nodiscard]] foundation::Optional<ShortcutActionId> match_key_event(
      const input::KeyboardEvent& event, bool text_input_active) const noexcept {
    if (!event.is_press() || event.woke_from_sleep) {
      return foundation::kNullOpt;
    }

    // Soft-key synthetic keys trigger bound slots directly.
    if (event.physical_key == input::PhysicalKeyCode::SoftKeyLeft) {
      if (const auto* b = find_for_soft_key(SoftKeySlot::LeftMenu); b != nullptr && b->enabled) {
        return b->action_id;
      }
    } else if (event.physical_key == input::PhysicalKeyCode::SoftKeyCenter) {
      if (const auto* b = find_for_soft_key(SoftKeySlot::CenterPrimary);
          b != nullptr && b->enabled) {
        return b->action_id;
      }
    } else if (event.physical_key == input::PhysicalKeyCode::SoftKeyRight) {
      if (const auto* b = find_for_soft_key(SoftKeySlot::RightBackOrCancel);
          b != nullptr && b->enabled) {
        return b->action_id;
      }
    }

    for (std::size_t i = 0U; i < count_; ++i) {
      const ShortcutBinding& entry = bindings_[i];
      if (!entry.enabled || entry.key != event.physical_key) {
        continue;
      }
      if (text_input_active && entry.suppressed_during_text_input) {
        continue;
      }
      if (event.matches_chord(entry.key, entry.modifiers.is_sym_active(),
                              entry.modifiers.is_alt_active(), entry.modifiers.is_shift_active(),
                              entry.modifiers.is_ctrl_active())) {
        return entry.action_id;
      }
    }
    return foundation::kNullOpt;
  }

  // Matches and invokes the bound handler if registered.
  [[nodiscard]] bool dispatch_key_event(const input::KeyboardEvent& event,
                                        bool text_input_active) noexcept {
    const auto matched = match_key_event(event, text_input_active);
    if (!matched.has_value()) {
      return false;
    }
    return trigger_action(matched.value());
  }

  [[nodiscard]] bool trigger_action(ShortcutActionId action_id) noexcept {
    for (std::size_t i = 0U; i < count_; ++i) {
      if (bindings_[i].action_id == action_id && bindings_[i].enabled) {
        if (handler_) {
          return handler_(action_id);
        }
        return true;
      }
    }
    return false;
  }

 private:
  [[nodiscard]] bool upsert_binding(ShortcutActionId action_id, input::PhysicalKeyCode key,
                                    input::KeyModifiers mods, std::string_view label,
                                    std::string_view badge, SoftKeySlot slot,
                                    bool suppress_in_editor) noexcept {
    if (!action_id.is_valid()) {
      return false;
    }
    for (std::size_t i = 0U; i < count_; ++i) {
      if (bindings_[i].action_id == action_id) {
        bindings_[i].key = key;
        bindings_[i].modifiers = mods;
        bindings_[i].soft_key_slot = slot;
        bindings_[i].suppressed_during_text_input = suppress_in_editor;
        (void)bindings_[i].command_label.assign(label);
        (void)bindings_[i].shortcut_badge.assign(badge);
        return true;
      }
    }
    if (count_ >= kMaxBindings) {
      return false;
    }
    ShortcutBinding& dst = bindings_[count_++];
    dst.action_id = action_id;
    dst.key = key;
    dst.modifiers = mods;
    dst.soft_key_slot = slot;
    dst.enabled = true;
    dst.suppressed_during_text_input = suppress_in_editor;
    (void)dst.command_label.assign(label);
    (void)dst.shortcut_badge.assign(badge);
    return true;
  }

  std::array<ShortcutBinding, kMaxBindings> bindings_{};
  std::size_t count_{0U};
  ActionHandler handler_{};
};

}  // namespace gbx::api::user_interface
