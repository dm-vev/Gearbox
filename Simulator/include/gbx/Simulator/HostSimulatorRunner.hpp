/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: GbxHostSystemRuntime
 * File:   HostSimulatorRunner.hpp
 *
 * End-to-end host smoke-test pipeline exercising allocators, RGB565 graphics,
 * UI focus/list rendering, EN/RU IME input, and dual-protocol mesh radio math.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/Painter.hpp"
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/Graphics/Surface.hpp"
#include "gbx/Api/Input/InputMethodEngine.hpp"
#include "gbx/Api/MeshRadio/ModemPreset.hpp"
#include "gbx/Api/MeshRadio/ProtocolSwitchState.hpp"
#include "gbx/Api/MeshRadio/RadioRegion.hpp"
#include "gbx/Api/UserInterface/FocusNavigator.hpp"
#include "gbx/Api/UserInterface/ListView.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Api/UserInterface/VirtualListModel.hpp"
#include "gbx/Api/UserInterface/Window.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/MemoryManagement/PhysicalFrameAllocator.hpp"
#include "gbx/MemoryManagement/SlabCache.hpp"
#include "gbx/MemoryManagement/TlsfAllocator.hpp"

namespace gbx::simulator {

struct HostSimulatorConfig {
  bool headless{false};
  bool smoke_test{false};
  std::uint8_t window_scale{3U};
};

struct HostSimulatorReport {
  bool tlsf_ok{false};
  bool slab_ok{false};
  bool physical_frames_ok{false};
  bool graphics_ui_ok{false};
  bool ime_en_ru_ok{false};
  bool mesh_radio_ok{false};
  std::size_t rendered_non_black_pixels{0U};
  std::uint32_t meshcore_airtime_ms{0U};
  std::uint32_t meshtastic_airtime_ms{0U};
  std::uint32_t protocol_switch_ms{0U};

  [[nodiscard]] constexpr bool all_passed() const noexcept {
    return tlsf_ok && slab_ok && physical_frames_ok && graphics_ui_ok && ime_en_ru_ok &&
           mesh_radio_ok;
  }
};

struct DemoChannelItem {
  std::string_view title;
  std::string_view subtitle;
  std::string_view meta;
  std::string_view protocol_pill;
  std::uint16_t unread_count;
};

class HostSimulatorRunner {
 public:
  HostSimulatorRunner() noexcept = default;
  HostSimulatorRunner(const HostSimulatorRunner&) = delete;
  HostSimulatorRunner& operator=(const HostSimulatorRunner&) = delete;

  // Runs deterministic memory, graphics/UI, EN/RU IME, and MeshCore/Meshtastic radio verification
  // while leaving the rendered 320x240 RGB565 surface ready for optional SDL2 presentation.
  [[nodiscard]] foundation::Expected<HostSimulatorReport> run_smoke_pipeline() noexcept {
    HostSimulatorReport report{};

    // 1. Exercise TLSF per-app arena (alloc, free, coalesce, quota enforcement, integrity check).
    report.tlsf_ok = exercise_tlsf_arena();
    if (!report.tlsf_ok) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::IntegrityCheckFailed});
    }

    // 2. Exercise SRAM SlabCache and 64 KB PhysicalFrameAllocator.
    report.slab_ok = exercise_slab_cache();
    report.physical_frames_ok = exercise_physical_frames();
    if (!report.slab_ok || !report.physical_frames_ok) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::IntegrityCheckFailed});
    }

    // 3. Exercise 320x240 RGB565 Surface + Painter + Window + ThemeTokens + FocusNavigator + ListView.
    report.graphics_ui_ok = exercise_ui_render(report.rendered_non_black_pixels);
    if (!report.graphics_ui_ok) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InternalError});
    }

    // 4. Exercise InputMethodEngine (EN <-> RU toggle via Sym+Space, Cyrillic typing, wake guard).
    report.ime_en_ru_ok = exercise_ime_en_ru();
    if (!report.ime_en_ru_ok) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InternalError});
    }

    // 5. Exercise Api/MeshRadio (MeshCore & Meshtastic airtime + <200ms hot-switch state machine).
    report.mesh_radio_ok = exercise_mesh_radio(report.meshcore_airtime_ms,
                                               report.meshtastic_airtime_ms,
                                               report.protocol_switch_ms);
    if (!report.mesh_radio_ok) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InternalError});
    }

    return report;
  }

  [[nodiscard]] api::graphics::ConstPixelBuffer front_framebuffer() const noexcept {
    return surface_.is_valid() ? surface_.front_buffer() : api::graphics::ConstPixelBuffer{};
  }

 private:
  [[nodiscard]] bool exercise_tlsf_arena() noexcept {
    alignas(16) std::array<std::uint8_t, 16'384U> backing{};
    memory::TlsfAllocator arena{};
    if (!arena.initialize(backing.data(), backing.size(), 8'192U).is_ok()) {
      return false;
    }

    void* p1 = arena.allocate(512U);
    void* p2 = arena.allocate(1'024U, 64U);
    void* p3 = arena.allocate(2'048U);
    if (p1 == nullptr || p2 == nullptr || p3 == nullptr) {
      return false;
    }
    if ((reinterpret_cast<std::uintptr_t>(p2) % 64U) != 0U) {
      return false;
    }

    // Request exceeding hard quota (8192 bytes) must be deterministically rejected.
    void* over_quota = arena.allocate(6'000U);
    if (over_quota != nullptr) {
      return false;
    }

    if (!arena.deallocate(p2).is_ok() || !arena.deallocate(p1).is_ok() ||
        !arena.deallocate(p3).is_ok()) {
      return false;
    }
    if (!arena.verify_integrity().is_ok()) {
      return false;
    }

    const GbxHeapStats st = arena.stats();
    if (st.used_bytes != 0U || st.allocation_count != 0U || st.largest_free_block_bytes < 15'000U) {
      return false;
    }
    arena.revoke_all();
    return true;
  }

  [[nodiscard]] bool exercise_slab_cache() noexcept {
    memory::SlabCache<64U, 16U> cache{};
    void* a = cache.allocate();
    void* b = cache.allocate();
    if (a == nullptr || b == nullptr || a == b || !cache.owns(a) || !cache.owns(b)) {
      return false;
    }
    if (!cache.deallocate(a).is_ok() || !cache.deallocate(b).is_ok()) {
      return false;
    }
    return cache.telemetry().active_blocks == 0U && cache.telemetry().peak_active_blocks == 2U;
  }

  [[nodiscard]] bool exercise_physical_frames() noexcept {
    memory::PhysicalFrameAllocator<64U> frames{};
    frames.initialize(0x3C000000U, 65'536U, 32U);
    const auto f0 = frames.allocate_one();
    const auto f_run = frames.allocate_contiguous(3U);
    if (!f0.has_value() || !f_run.has_value()) {
      return false;
    }
    if (!frames.retain_frame(f0.value().frame_index).is_ok() ||
        frames.frame_reference_count(f0.value().frame_index) != 2U) {
      return false;
    }
    if (!frames.free_frames(f0.value().frame_index, 1U).is_ok() ||
        frames.frame_reference_count(f0.value().frame_index) != 1U) {
      return false;
    }
    if (!frames.free_frames(f0.value().frame_index, 1U).is_ok() ||
        !frames.free_frames(f_run.value().frame_index, 3U).is_ok()) {
      return false;
    }
    return frames.free_frame_count() == 32U;
  }

  [[nodiscard]] bool exercise_ui_render(std::size_t& out_non_black_pixels) noexcept {
    auto surf_res = api::graphics::Surface::allocate_shared(
        api::graphics::SurfaceId{1U},
        api::graphics::SurfaceConfig{}
            .with_bounds(api::graphics::Rectangle::full_tdeck_screen())
            .with_double_buffering(true)
            .with_title("gbx_sim"));
    if (!surf_res.has_value()) {
      return false;
    }
    surface_ = std::move(surf_res).value();

    static constexpr std::array<DemoChannelItem, 4U> kDemoItems{{
        {"Gearbox6 Mesh", "Узел готов • 869.618 МГц", "12:04", "MC", 3U},
        {"LongFast EU868", "Радиоэфир активен • -82 dBm", "11:58", "MT", 1U},
        {"Telegram Bridge", "Синхронизация Wi-Fi Burst", "11:45", "", 0U},
        {"Terminal /srv", "Готов к локальным командам", "11:30", "", 0U},
    }};

    auto model = api::user_interface::SpanVirtualListModel<
        DemoChannelItem,
        void (*)(std::size_t, const DemoChannelItem&, api::user_interface::VirtualListRow&)>{
        std::span<const DemoChannelItem>{kDemoItems.data(), kDemoItems.size()},
        [](std::size_t, const DemoChannelItem& item, api::user_interface::VirtualListRow& row) {
          (void)row.title.assign(item.title);
          (void)row.subtitle.assign(item.subtitle);
          (void)row.trailing_metadata.assign(item.meta);
          (void)row.protocol_pill.assign(item.protocol_pill);
          row.unread_count = item.unread_count;
        }};

    api::user_interface::Window win{api::user_interface::ThemeTokens::night_obsidian_amber()};
    win.attach_surface(&surface_);
    win.set_title("Gearbox6 OS", "RU • MC");
    win.soft_key_bar().set_slot(api::user_interface::SoftKeySlot::LeftMenu, "Меню");
    win.soft_key_bar().set_slot(api::user_interface::SoftKeySlot::CenterPrimary, "Открыть");
    win.soft_key_bar().set_slot(api::user_interface::SoftKeySlot::RightBackOrCancel, "Назад");

    api::user_interface::ListView list{
        api::user_interface::WidgetId{10U},
        &model,
        api::user_interface::ListRowDensity::DetailedTwoLine34Px,
    };
    win.set_content_root(&list);
    if (!win.focus_navigator().register_widget(&list)) {
      return false;
    }

    if (!win.render_damaged()) {
      return false;
    }
    surface_.complete_present_flip(true);

    // Move selection via simulated trackball down event and confirm incremental repaint works.
    api::input::TrackballEvent down_ev{};
    down_ev.delta_y = 1;
    down_ev.accelerated_steps_y = 1;
    down_ev.timestamp = foundation::MonotonicTime{10'000'000ULL};
    const auto outcome = win.handle_trackball_event(down_ev);
    if (outcome != api::user_interface::EventOutcome::HandledNeedsRepaint ||
        list.selected_index() != 1U) {
      return false;
    }
    if (!win.render_damaged()) {
      return false;
    }
    surface_.complete_present_flip(true);

    // Draw an explicit verification accent stripe via Painter directly on back buffer as well.
    {
      api::graphics::Painter painter = surface_.begin_paint();
      painter.draw_hline(api::graphics::Point{0, 17}, 320U,
                         api::graphics::colors::kNightPendingAmber);
    }
    surface_.complete_present_flip(true);

    const api::graphics::ConstPixelBuffer front = surface_.front_buffer();
    if (front.width() != 320U || front.height() != 240U) {
      return false;
    }
    std::size_t non_black = 0U;
    for (std::uint16_t y = 0U; y < front.height(); ++y) {
      const auto row = front.row_span(y);
      for (const api::graphics::ColorRgb565 px : row) {
        if (px.raw() != 0U) {
          ++non_black;
        }
      }
    }
    out_non_black_pixels = non_black;
    return non_black > 50'000U;
  }

  [[nodiscard]] bool exercise_ime_en_ru() noexcept {
    api::input::InputMethodEngine ime{api::input::KeyboardLayoutId::EnglishQwerty,
                                      api::input::KeyboardLayoutId::RussianJcuken};
    const auto t0 = foundation::MonotonicTime{1'000'000ULL};
    const auto t1 = foundation::MonotonicTime{20'000'000ULL};
    const auto t2 = foundation::MonotonicTime{40'000'000ULL};

    // English key 'A' -> 'a'
    const auto en_a = ime.process_physical_key(api::input::PhysicalKeyCode::A,
                                               api::input::KeyAction::Press, t0);
    (void)ime.process_physical_key(api::input::PhysicalKeyCode::A,
                                   api::input::KeyAction::Release, t0);
    if (!en_a.event.has_value() || en_a.event.value().translated_codepoint_utf32 != U'a') {
      return false;
    }

    // Sym + Space switches EN -> RU (JCUKEN)
    (void)ime.process_physical_key(api::input::PhysicalKeyCode::Sym,
                                   api::input::KeyAction::Press, t1);
    const auto sw = ime.process_physical_key(api::input::PhysicalKeyCode::Space,
                                             api::input::KeyAction::Press, t1);
    (void)ime.process_physical_key(api::input::PhysicalKeyCode::Space,
                                   api::input::KeyAction::Release, t1);
    (void)ime.process_physical_key(api::input::PhysicalKeyCode::Sym,
                                   api::input::KeyAction::Release, t1);
    if (!sw.layout_switched ||
        ime.active_layout() != api::input::KeyboardLayoutId::RussianJcuken) {
      return false;
    }

    // Physical key 'G' on Russian JCUKEN produces Cyrillic 'п' (U+043F).
    const auto ru_g = ime.process_physical_key(api::input::PhysicalKeyCode::G,
                                               api::input::KeyAction::Press, t2);
    return ru_g.event.has_value() && ru_g.event.value().translated_codepoint_utf32 == U'п';
  }

  [[nodiscard]] bool exercise_mesh_radio(std::uint32_t& out_meshcore_ms,
                                         std::uint32_t& out_meshtastic_ms,
                                         std::uint32_t& out_switch_ms) noexcept {
    const auto mc_mod =
        api::mesh_radio::modulation_for_preset(api::mesh_radio::ModemPresetKind::MeshCoreEuNarrow);
    const auto mt_mod =
        api::mesh_radio::modulation_for_preset(api::mesh_radio::ModemPresetKind::LongFast);
    if (!mc_mod.validate().is_ok() || !mt_mod.validate().is_ok()) {
      return false;
    }
    out_meshcore_ms = api::mesh_radio::calculate_packet_airtime_milliseconds(mc_mod, 48U);
    out_meshtastic_ms = api::mesh_radio::calculate_packet_airtime_milliseconds(mt_mod, 48U);
    if (out_meshcore_ms == 0U || out_meshtastic_ms == 0U) {
      return false;
    }

    api::mesh_radio::AirtimeBudgetTracker tracker{api::mesh_radio::RadioRegionCode::Eu868};
    const auto t_tx = foundation::MonotonicTime{60'000'000'000ULL};
    if (!tracker.record_transmission(out_meshtastic_ms, t_tx).is_ok()) {
      return false;
    }

    api::mesh_radio::ProtocolSwitchStateMachine fsm{api::mesh_radio::MeshProtocolKind::Meshtastic,
                                                    api::mesh_radio::RadioRegionCode::Eu868,
                                                    api::mesh_radio::ModemPresetKind::LongFast};
    const auto t_start = foundation::MonotonicTime{100'000'000ULL};
    if (!fsm.begin_switch(api::mesh_radio::MeshProtocolKind::MeshCore,
                          api::mesh_radio::RadioRegionCode::Eu868,
                          api::mesh_radio::ModemPresetKind::MeshCoreEuNarrow, t_start)
             .is_ok()) {
      return false;
    }
    if (!fsm.advance_to_persisting_context(foundation::MonotonicTime{112'000'000ULL}, 2U).is_ok() ||
        !fsm.advance_to_reconfiguring_modem(foundation::MonotonicTime{135'000'000ULL}).is_ok() ||
        !fsm.advance_to_restoring_session(foundation::MonotonicTime{158'000'000ULL}).is_ok()) {
      return false;
    }
    const auto report_res = fsm.complete_switch(foundation::MonotonicTime{182'000'000ULL});
    if (!report_res.has_value() || !report_res.value().met_realtime_budget()) {
      return false;
    }
    out_switch_ms = report_res.value().switch_duration_ms;
    fsm.settle_to_idle();
    return fsm.active_protocol() == api::mesh_radio::MeshProtocolKind::MeshCore;
  }

  api::graphics::Surface surface_{};
};

}  // namespace gbx::simulator
