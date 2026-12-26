/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiInput
 * File:   GlobalHotkeyClient.hpp
 *
 * Layer 2 keyboard, trackball, touch, hotkey, and IME input API header for global hotkey client.
 * Primary types: HotkeyRegistrationIdTag, HotkeyScope, HotkeyChord, DefaultHomeShortcutSpec.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::input {

struct HotkeyRegistrationIdTag {};
using HotkeyRegistrationId = foundation::StrongId<HotkeyRegistrationIdTag, std::uint32_t>;

enum class HotkeyScope : std::uint8_t {
  // Active across every unlocked screen (`Sym+H` Home, `Alt+H` Tasks, `Sym+F` Global Search).
  SystemUnlockedGlobal = 0U,
  // DESIGN_SYSTEM.md §5 single-letter Home Launcher quick-launch (`M` Mesh, `T` Telegram, `E` Mail,
  // `G` Maps, `S` Shell, `F` Files, `N` Notes, `B` Books, `A` AI, `L` Games, `K` Security).
  HomeScreenSingleLetter = 1U,
  // Special emergency gesture/chord (DESIGN_SYSTEM.md §6: never assigned to a plain letter!).
  EmergencyPanicChord = 2U,
};

struct HotkeyChord {
  PhysicalKeyCode key{PhysicalKeyCode::None};
  KeyModifiers modifiers{};
  HotkeyScope scope{HotkeyScope::SystemUnlockedGlobal};

  [[nodiscard]] constexpr bool is_valid() const noexcept {
    if (key == PhysicalKeyCode::None || is_modifier_key(key)) {
      return false;
    }
    // DESIGN_SYSTEM.md §6 safety invariant: emergency scenario MUST NEVER bind to a bare letter!
    if (scope == HotkeyScope::EmergencyPanicChord && !modifiers.has_command_modifier()) {
      return false;
    }
    // Global hotkeys require a chord modifier so they never steal plain typing inside editors.
    if (scope == HotkeyScope::SystemUnlockedGlobal && is_letter_key(key) &&
        !modifiers.has_command_modifier()) {
      return false;
    }
    return true;
  }

  [[nodiscard]] constexpr bool operator==(const HotkeyChord&) const noexcept = default;
};

struct DefaultHomeShortcutSpec {
  PhysicalKeyCode letter_key{PhysicalKeyCode::None};
  std::string_view target_app_id{};
};

namespace hotkeys {

// Canonical DESIGN_SYSTEM.md §5 system chords.
inline constexpr HotkeyChord kBackOrCloseLayer{
    PhysicalKeyCode::Backspace, KeyModifiers{KeyModifierFlag::Sym},
    HotkeyScope::SystemUnlockedGlobal};
inline constexpr HotkeyChord kMinimizeToHome{
    PhysicalKeyCode::H, KeyModifiers{KeyModifierFlag::Sym}, HotkeyScope::SystemUnlockedGlobal};
inline constexpr HotkeyChord kOpenTaskSwitcher{
    PhysicalKeyCode::H, KeyModifiers{KeyModifierFlag::Alt}, HotkeyScope::SystemUnlockedGlobal};
inline constexpr HotkeyChord kOpenSystemMenu{
    PhysicalKeyCode::M, KeyModifiers{KeyModifierFlag::Alt}, HotkeyScope::SystemUnlockedGlobal};
inline constexpr HotkeyChord kOpenGlobalSearch{
    PhysicalKeyCode::F, KeyModifiers{KeyModifierFlag::Sym}, HotkeyScope::SystemUnlockedGlobal};

// Canonical DESIGN_SYSTEM.md §5 BlackBerry-style single-letter Home screen launcher table.
inline constexpr std::array<DefaultHomeShortcutSpec, 11U> kDefaultHomeSingleLetterBindings{{
    {PhysicalKeyCode::M, "mesh"},
    {PhysicalKeyCode::T, "telegram"},
    {PhysicalKeyCode::E, "mail"},
    {PhysicalKeyCode::G, "maps"},
    {PhysicalKeyCode::S, "shell"},
    {PhysicalKeyCode::F, "files"},
    {PhysicalKeyCode::N, "notes"},
    {PhysicalKeyCode::B, "books"},
    {PhysicalKeyCode::A, "ai"},
    {PhysicalKeyCode::L, "games"},
    {PhysicalKeyCode::K, "vault"},
}};

}  // namespace hotkeys

struct HotkeyActivationEvent {
  HotkeyRegistrationId registration_id{};
  HotkeyChord chord{};
  foundation::StaticString<31U> action_identifier{};
  foundation::MonotonicTime timestamp{};
};

// Move-only RAII client for registering and awaiting system-wide hotkeys and BBOS single-letter
// Home Launcher shortcuts with the Environment Input Router.
class GlobalHotkeyClient {
 public:
  GlobalHotkeyClient() noexcept = default;
  explicit GlobalHotkeyClient(system::DescriptorHandle ipc_channel) noexcept
      : channel_(std::move(ipc_channel)) {}

  GlobalHotkeyClient(const GlobalHotkeyClient&) = delete;
  GlobalHotkeyClient& operator=(const GlobalHotkeyClient&) = delete;
  GlobalHotkeyClient(GlobalHotkeyClient&&) noexcept = default;
  GlobalHotkeyClient& operator=(GlobalHotkeyClient&&) noexcept = default;
  ~GlobalHotkeyClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<GlobalHotkeyClient> connect() noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<GlobalHotkeyClient>> async_connect(
      coroutines::IAsyncExecutor* executor = nullptr) noexcept;

  [[nodiscard]] bool is_connected() const noexcept { return channel_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle channel_handle() const noexcept { return channel_.borrow(); }

  // Registers a hotkey chord; returns `StatusCode::AlreadyExists` on conflict so existing user
  // bindings are preserved until explicit resolution (DESIGN_SYSTEM.md §5).
  [[nodiscard]] foundation::Expected<HotkeyRegistrationId> register_hotkey(
      HotkeyChord chord, std::string_view action_identifier) noexcept;

  [[nodiscard]] foundation::Status unregister_hotkey(
      HotkeyRegistrationId registration_id) noexcept;

  [[nodiscard]] foundation::Expected<foundation::Optional<HotkeyActivationEvent>>
  poll_hotkey() noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<HotkeyActivationEvent>> async_next_hotkey(
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr) noexcept;

 private:
  system::DescriptorHandle channel_{};
};

static_assert(hotkeys::kMinimizeToHome.is_valid());
static_assert(!HotkeyChord{PhysicalKeyCode::P, KeyModifiers{}, HotkeyScope::EmergencyPanicChord}
                   .is_valid());

}  // namespace gbx::api::input
