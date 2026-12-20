#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Application/ApplicationRuntime.hpp"
#include "gbx/Api/Application/Intent.hpp"
#include "gbx/Api/Application/InvocationClient.hpp"
#include "gbx/Api/Application/LocaleCatalog.hpp"
#include "gbx/Api/Application/NotificationClient.hpp"
#include "gbx/Api/Application/PackageManifest.hpp"
#include "gbx/Api/Application/PackageRegistryClient.hpp"
#include "gbx/Api/Application/ServiceCapability.hpp"
#include "gbx/Api/Application/StateCheckpoint.hpp"
#include "gbx/Api/Application/TaskDirectoryClient.hpp"
#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/Painter.hpp"
#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/Graphics/TextMetrics.hpp"
#include "gbx/Api/Input/GestureRecognizer.hpp"
#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Api/Input/KeyboardEvent.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/Input/TrackballEvent.hpp"
#include "gbx/Api/MeshRadio/MeshProtocol.hpp"
#include "gbx/Api/MeshRadio/ModemPreset.hpp"
#include "gbx/Api/MeshRadio/ProtocolSwitchState.hpp"
#include "gbx/Api/MeshRadio/ProtocolSwitcher.hpp"
#include "gbx/Api/MeshRadio/RadioRegion.hpp"
#include "gbx/Api/Power/BatteryMonitor.hpp"
#include "gbx/Api/Power/BatteryStatus.hpp"
#include "gbx/Api/Power/CommunicationProfile.hpp"
#include "gbx/Api/Power/ProfileClient.hpp"
#include "gbx/Api/Storage/Directory.hpp"
#include "gbx/Api/Storage/DirectoryEntry.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/Storage/SystemDirectories.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Api/UserInterface/Container.hpp"
#include "gbx/Api/UserInterface/LayoutConstraints.hpp"
#include "gbx/Api/UserInterface/ListView.hpp"
#include "gbx/Api/UserInterface/ModalDialog.hpp"
#include "gbx/Api/UserInterface/ShortcutTable.hpp"
#include "gbx/Api/UserInterface/SoftKeyBar.hpp"
#include "gbx/Api/UserInterface/StatusBarModel.hpp"
#include "gbx/Api/UserInterface/TextField.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Api/UserInterface/ToastOverlay.hpp"
#include "gbx/Api/UserInterface/VirtualListModel.hpp"
#include "gbx/Api/UserInterface/Widget.hpp"
#include "gbx/Api/UserInterface/Window.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::applications::launcher {

enum class LauncherViewMode : std::uint8_t {
  HomeGrid = 0U,
  UniversalSearch = 1U,
  SymbianTaskSwitcher = 2U,
};

enum class SearchHitKind : std::uint8_t {
  InstalledApplication = 0U,
  ActiveOrCheckpointedTask = 1U,
  NokiaProfileSwitch = 2U,
  RadioProtocolToggle = 3U,
  DirectIntentInvocation = 4U,
  DeviceContact = 5U,
  NoteDocument = 6U,
  ConversationThread = 7U,
  EmailMessage = 8U,
  SdFileEntry = 9U,
};

struct LauncherGridTile {
  foundation::StaticString<31U> app_id{};
  foundation::StaticString<39U> title_en{};
  foundation::StaticString<63U> title_ru{};
  api::input::PhysicalKeyCode shortcut_key{api::input::PhysicalKeyCode::None};
  api::application::ApplicationCategory category{
      api::application::ApplicationCategory::Communication};
  api::application::FlashXipResidency xip_residency{
      api::application::FlashXipResidency::PsramXipDefault};
  std::uint16_t unread_count{0U};
  bool has_priority_direct{false};
  bool quarantined{false};
  bool resident_in_psram{false};
  bool checkpointed_on_sd{false};

  [[nodiscard]] std::string_view localized_title(
      api::application::LocaleId locale) const noexcept {
    if (locale == api::application::LocaleId::Russian && !title_ru.empty()) {
      return title_ru.view();
    }
    return !title_en.empty() ? title_en.view() : app_id.view();
  }
};

// Compact indexed device record for Universal Search across Contacts, `/sd/notes` Markdown notes,
// Telegram/Mesh threads, Emails, and microSD files (`PRODUCT_VISION.md` §4).
struct IndexedSearchEntry {
  SearchHitKind kind{SearchHitKind::NoteDocument};
  foundation::StaticString<47U> title{};
  foundation::StaticString<63U> subtitle{};
  foundation::StaticString<31U> target_app_id{};
  foundation::StaticString<95U> payload_uri_or_path{};
  std::uint64_t recency_timestamp_ms{0ULL};
  std::uint16_t unread_count{0U};
};

struct UniversalSearchHit {
  SearchHitKind kind{SearchHitKind::InstalledApplication};
  std::uint16_t relevance_score{0U};
  std::uint64_t recency_timestamp_ms{0ULL};
  foundation::StaticString<63U> primary_title{};
  foundation::StaticString<79U> subtitle{};
  foundation::StaticString<19U> trailing_badge{};
  foundation::StaticString<31U> target_app_id{};
  foundation::StaticString<127U> invocation_payload{};
  api::power::CommunicationProfile target_profile{api::power::CommunicationProfile::Normal};
  api::mesh_radio::MeshProtocolKind target_protocol{api::mesh_radio::MeshProtocolKind::MeshCore};
  std::uint16_t unread_count{0U};
  bool enabled{true};
};

// Pluggable zero-heap Universal Search provider interface allowing external PIM / Mail / Mesh /
// Telegram / VFS indexers to contribute ranked results without coupling `LauncherApplication`.
class IUniversalSearchProvider {
 public:
  virtual ~IUniversalSearchProvider() = default;

  virtual void query_hits(
      std::string_view utf8_query, api::application::LocaleId active_locale,
      foundation::FunctionView<void(const UniversalSearchHit&)> emit_hit) const noexcept = 0;
};

namespace detail {

// Delegates UTF-8 NFC + full Cyrillic (`А-Я`, `Ё`/`ё` <-> `е`) case-folding directly to
// `Api/Application/LocaleCatalog.hpp`. Returns `2` for prefix match, `1` for substring match, `0`
// for no match.
[[nodiscard]] constexpr std::uint8_t utf8_match_rank(std::string_view haystack,
                                                     std::string_view needle) noexcept {
  if (needle.empty()) {
    return 1U;
  }
  if (haystack.empty()) {
    return 0U;
  }
  if (api::application::utf8_starts_with_case_insensitive(haystack, needle, true)) {
    return 2U;
  }
  if (api::application::utf8_contains_case_insensitive(haystack, needle, true)) {
    return 1U;
  }
  return 0U;
}

// Strict weak ordering for Universal Search hits:
//   1. `relevance_score` descending
//   2. `recency_timestamp_ms` descending
//   3. `primary_title` lexicographically ascending (deterministic tie-break)
[[nodiscard]] inline bool search_hit_comes_before(const UniversalSearchHit& lhs,
                                                  const UniversalSearchHit& rhs) noexcept {
  if (lhs.relevance_score != rhs.relevance_score) {
    return lhs.relevance_score > rhs.relevance_score;
  }
  if (lhs.recency_timestamp_ms != rhs.recency_timestamp_ms) {
    return lhs.recency_timestamp_ms > rhs.recency_timestamp_ms;
  }
  return lhs.primary_title.view() < rhs.primary_title.view();
}

[[nodiscard]] constexpr std::string_view badge_for_search_kind(SearchHitKind kind) noexcept {
  switch (kind) {
    case SearchHitKind::DeviceContact:
      return "КОНТ";
    case SearchHitKind::NoteDocument:
      return "ЗАМЕТ";
    case SearchHitKind::ConversationThread:
      return "ЧАТ";
    case SearchHitKind::EmailMessage:
      return "ПОЧТА";
    case SearchHitKind::SdFileEntry:
      return "SD";
    case SearchHitKind::NokiaProfileSwitch:
      return "ПРОФ";
    case SearchHitKind::RadioProtocolToggle:
      return "LORA";
    case SearchHitKind::DirectIntentInvocation:
      return "URI";
    case SearchHitKind::ActiveOrCheckpointedTask:
      return "RAM";
    case SearchHitKind::InstalledApplication:
      return "APP";
  }
  return "";
}

}  // namespace detail

// 320x240 4-column BlackBerry / Symbian Communicator Home Grid widget rendering tactile icon tiles
// with BBOS single-letter shortcut badges (`[M]`, `[T]`, `[S]`), red unread pills (`99+`), Flash
// XIP residency indicators, and fine-grained single-tile dirty rectangle invalidation.
class LauncherHomeGridWidget final : public api::user_interface::Widget {
 public:
  static constexpr std::size_t kColumns = 4U;
  static constexpr std::size_t kVisibleRows = 3U;
  static constexpr std::size_t kMaxTiles = 32U;

  using TileActivatedCallback = foundation::InlineFunction<void(std::size_t), 32U>;

  explicit LauncherHomeGridWidget(
      api::user_interface::WidgetId widget_id = api::user_interface::WidgetId{100U}) noexcept
      : Widget(widget_id, api::user_interface::WidgetKind::Custom,
               api::user_interface::WidgetStateFlag::Visible |
                   api::user_interface::WidgetStateFlag::Enabled |
                   api::user_interface::WidgetStateFlag::Focusable) {}

  void set_locale(api::application::LocaleId locale) noexcept {
    if (locale_ != locale) {
      locale_ = locale;
      invalidate();
    }
  }

  void bind_tiles(std::span<const LauncherGridTile> tiles) noexcept {
    tiles_ = tiles;
    clamp_selection();
    invalidate();
  }

  void set_on_tile_activated(TileActivatedCallback callback) noexcept {
    on_activated_ = std::move(callback);
  }

  [[nodiscard]] std::size_t selected_index() const noexcept { return selected_index_; }
  [[nodiscard]] std::size_t top_row_index() const noexcept { return top_row_; }

  void set_selected_index(std::size_t index) noexcept {
    if (tiles_.empty()) {
      selected_index_ = 0U;
      top_row_ = 0U;
      return;
    }
    const std::size_t clamped = (index < tiles_.size()) ? index : (tiles_.size() - 1U);
    if (selected_index_ != clamped) {
      const std::size_t old_idx = selected_index_;
      const std::size_t old_top = top_row_;
      selected_index_ = clamped;
      ensure_selected_row_visible();
      if (top_row_ != old_top) {
        invalidate();
      } else {
        invalidate_subrect(tile_screen_rect(old_idx));
        invalidate_subrect(tile_screen_rect(selected_index_));
      }
    }
  }

  void paint(api::graphics::Painter& painter,
             const api::user_interface::ThemeTokens& theme) noexcept override {
    if (!is_visible() || bounds().is_empty()) {
      return;
    }
    api::graphics::Painter::ScopedClip clip{painter, bounds()};
    if (!clip.is_visible()) {
      return;
    }
    painter.fill_rect(bounds(), theme.colors.surface);

    if (tiles_.empty()) {
      (void)painter.draw_text_ellipsized(
          bounds().inset(12, 16), theme.typography.bold,
          (locale_ == api::application::LocaleId::Russian)
              ? "Нет установленных пакетов /sd/apps"
              : "No /sd/apps packages indexed",
          theme.colors.text_muted, api::graphics::TextEllipsisMode::End,
          api::graphics::TextAlignment::Center);
      return;
    }

    const std::size_t first_idx = top_row_ * kColumns;
    const std::size_t max_visible = kVisibleRows * kColumns;
    for (std::size_t slot = 0U; slot < max_visible; ++slot) {
      const std::size_t idx = first_idx + slot;
      if (idx >= tiles_.size()) {
        break;
      }
      const api::graphics::Rectangle cell = tile_screen_rect(idx);
      if (cell.is_empty() || !cell.intersects(painter.current_clip())) {
        continue;
      }
      paint_tile(painter, theme, idx, cell, tiles_[idx]);
    }
  }

  [[nodiscard]] api::user_interface::EventOutcome on_key_event(
      const api::input::KeyboardEvent& event) noexcept override {
    if (!is_enabled() || event.woke_from_sleep || tiles_.empty()) {
      return api::user_interface::EventOutcome::Ignored;
    }
    if (event.is_release()) {
      if (is_pressed()) {
        set_pressed(false);
        return api::user_interface::EventOutcome::HandledNeedsRepaint;
      }
      return api::user_interface::EventOutcome::Ignored;
    }
    switch (event.physical_key) {
      case api::input::PhysicalKeyCode::TrackballLeft:
        return move_grid_cursor(-1, 0) ? api::user_interface::EventOutcome::HandledNeedsRepaint
                                       : api::user_interface::EventOutcome::Handled;
      case api::input::PhysicalKeyCode::TrackballRight:
        return move_grid_cursor(1, 0) ? api::user_interface::EventOutcome::HandledNeedsRepaint
                                      : api::user_interface::EventOutcome::Handled;
      case api::input::PhysicalKeyCode::TrackballUp:
        return move_grid_cursor(0, -1) ? api::user_interface::EventOutcome::HandledNeedsRepaint
                                       : api::user_interface::EventOutcome::Handled;
      case api::input::PhysicalKeyCode::TrackballDown:
        return move_grid_cursor(0, 1) ? api::user_interface::EventOutcome::HandledNeedsRepaint
                                      : api::user_interface::EventOutcome::Handled;
      case api::input::PhysicalKeyCode::Enter:
      case api::input::PhysicalKeyCode::TrackballClick:
        if (event.is_press()) {
          set_pressed(true);
          if (on_activated_) {
            on_activated_(selected_index_);
          }
          return api::user_interface::EventOutcome::HandledNeedsRepaint;
        }
        return api::user_interface::EventOutcome::Handled;
      default:
        break;
    }
    return api::user_interface::EventOutcome::Ignored;
  }

  [[nodiscard]] api::user_interface::EventOutcome on_trackball_event(
      const api::input::TrackballEvent& event) noexcept override {
    if (!is_enabled() || event.woke_from_sleep || tiles_.empty()) {
      return api::user_interface::EventOutcome::Ignored;
    }
    if (event.is_click_press()) {
      set_pressed(true);
      if (on_activated_) {
        on_activated_(selected_index_);
      }
      return api::user_interface::EventOutcome::HandledNeedsRepaint;
    }
    if (event.is_click_release()) {
      set_pressed(false);
      return api::user_interface::EventOutcome::HandledNeedsRepaint;
    }
    if (event.delta_x != 0 || event.delta_y != 0) {
      const int dx = (event.delta_x > 0) ? 1 : ((event.delta_x < 0) ? -1 : 0);
      const int dy = (event.delta_y > 0) ? 1 : ((event.delta_y < 0) ? -1 : 0);
      return move_grid_cursor(dx, dy) ? api::user_interface::EventOutcome::HandledNeedsRepaint
                                      : api::user_interface::EventOutcome::Handled;
    }
    return api::user_interface::EventOutcome::Ignored;
  }

  [[nodiscard]] api::user_interface::EventOutcome on_touch_event(
      const api::input::TouchEvent& event) noexcept override {
    if (!is_visible() || !is_enabled() || event.woke_from_sleep || tiles_.empty()) {
      tap_tracker_.reset();
      if (is_pressed()) {
        set_pressed(false);
        return api::user_interface::EventOutcome::HandledNeedsRepaint;
      }
      return api::user_interface::EventOutcome::Ignored;
    }

    const api::graphics::Point origin_before = tap_tracker_.origin();
    const bool was_tracking = tap_tracker_.is_tracking();
    bool tracking = false;
    const auto tap_pt = tap_tracker_.feed(event, bounds(), &tracking);
    if (tap_pt.has_value()) {
      const bool was_pressed = is_pressed();
      set_pressed(false);
      const api::graphics::Point start_pt = was_tracking ? origin_before : tap_pt.value();
      const auto start_idx = hit_test_tile_index(start_pt);
      const auto end_idx = hit_test_tile_index(tap_pt.value());
      if (start_idx.has_value() && end_idx.has_value() && start_idx.value() == end_idx.value()) {
        set_selected_index(end_idx.value());
        if (on_activated_) {
          on_activated_(selected_index_);
        }
        return api::user_interface::EventOutcome::HandledNeedsRepaint;
      }
      return was_pressed ? api::user_interface::EventOutcome::HandledNeedsRepaint
                         : api::user_interface::EventOutcome::Handled;
    }

    if (tracking) {
      const auto down_idx = hit_test_tile_index(tap_tracker_.origin());
      if (!down_idx.has_value()) {
        tap_tracker_.reset();
        set_pressed(false);
        return api::user_interface::EventOutcome::Ignored;
      }
      const bool changed = (selected_index_ != down_idx.value()) || !is_pressed();
      if (selected_index_ != down_idx.value()) {
        set_selected_index(down_idx.value());
      }
      set_pressed(true);
      return changed ? api::user_interface::EventOutcome::HandledNeedsRepaint
                     : api::user_interface::EventOutcome::Handled;
    }

    if (is_pressed()) {
      set_pressed(false);
      return api::user_interface::EventOutcome::HandledNeedsRepaint;
    }
    return api::user_interface::EventOutcome::Ignored;
  }

 private:
  [[nodiscard]] foundation::Optional<std::size_t> hit_test_tile_index(
      api::graphics::Point pt) const noexcept {
    if (!bounds().contains(pt) || tiles_.empty()) {
      return foundation::kNullOpt;
    }
    const std::size_t first_idx = top_row_ * kColumns;
    const std::size_t max_vis = kVisibleRows * kColumns;
    for (std::size_t slot = 0U; slot < max_vis; ++slot) {
      const std::size_t idx = first_idx + slot;
      if (idx >= tiles_.size()) {
        break;
      }
      if (tile_screen_rect(idx).contains(pt)) {
        return idx;
      }
    }
    return foundation::kNullOpt;
  }
  void clamp_selection() noexcept {
    if (tiles_.empty()) {
      selected_index_ = 0U;
      top_row_ = 0U;
      return;
    }
    if (selected_index_ >= tiles_.size()) {
      selected_index_ = tiles_.size() - 1U;
    }
    ensure_selected_row_visible();
  }

  void ensure_selected_row_visible() noexcept {
    const std::size_t sel_row = selected_index_ / kColumns;
    if (sel_row < top_row_) {
      top_row_ = sel_row;
    } else if (sel_row >= top_row_ + kVisibleRows) {
      top_row_ = (sel_row + 1U) - kVisibleRows;
    }
  }

  [[nodiscard]] bool move_grid_cursor(int dx, int dy) noexcept {
    if (tiles_.empty() || (dx == 0 && dy == 0)) {
      return false;
    }
    std::int32_t next_idx = static_cast<std::int32_t>(selected_index_);
    if (dx != 0) {
      next_idx += dx;
    }
    if (dy != 0) {
      next_idx += dy * static_cast<std::int32_t>(kColumns);
    }
    if (next_idx < 0) {
      next_idx = 0;
    } else if (static_cast<std::size_t>(next_idx) >= tiles_.size()) {
      next_idx = static_cast<std::int32_t>(tiles_.size() - 1U);
    }
    if (static_cast<std::size_t>(next_idx) == selected_index_) {
      return false;
    }
    set_selected_index(static_cast<std::size_t>(next_idx));
    return true;
  }

  [[nodiscard]] api::graphics::Rectangle tile_screen_rect(std::size_t tile_idx) const noexcept {
    const std::size_t row = tile_idx / kColumns;
    if (row < top_row_ || row >= top_row_ + kVisibleRows || bounds().is_empty()) {
      return api::graphics::Rectangle{};
    }
    const std::size_t vis_row = row - top_row_;
    const std::size_t col = tile_idx % kColumns;
    const std::uint16_t cell_w = static_cast<std::uint16_t>(bounds().width / kColumns);
    const std::uint16_t cell_h = static_cast<std::uint16_t>(bounds().height / kVisibleRows);
    return api::graphics::Rectangle{
        api::graphics::Point::saturate_i16(bounds().left() + static_cast<std::int32_t>(col * cell_w)),
        api::graphics::Point::saturate_i16(
            bounds().top() + static_cast<std::int32_t>(vis_row * cell_h)),
        cell_w,
        cell_h,
    };
  }

  void paint_tile(api::graphics::Painter& painter, const api::user_interface::ThemeTokens& theme,
                  std::size_t idx, const api::graphics::Rectangle& outer_cell,
                  const LauncherGridTile& tile) const noexcept {
    const api::graphics::Rectangle box = outer_cell.inset(2, 2);
    const bool selected = is_focused() && (idx == selected_index_);

    if (selected) {
      painter.draw_focus_cursor(box, theme.colors.focus_border, theme.colors.focus_fill_top,
                                theme.colors.focus_fill_bottom, theme.colors.focus_glint,
                                is_pressed());
    } else {
      painter.fill_rect(box, theme.colors.surface_elevated);
      painter.stroke_rect(box, theme.colors.border, 1U);
    }

    const api::graphics::ColorRgb565 fg =
        selected ? theme.colors.focus_text
                 : (tile.quarantined ? theme.colors.error_accent : theme.colors.text_primary);
    const api::graphics::ColorRgb565 muted_fg =
        selected ? theme.colors.focus_text : theme.colors.text_muted;

    if (tile.shortcut_key != api::input::PhysicalKeyCode::None) {
      foundation::StaticString<7U> key_tag{};
      (void)key_tag.append_char('[');
      (void)key_tag.append(api::input::key_code_name(tile.shortcut_key));
      (void)key_tag.append_char(']');
      (void)painter.draw_text(
          api::graphics::Point{static_cast<std::int16_t>(box.x + 4),
                               static_cast<std::int16_t>(box.y + 3)},
          theme.typography.mono, key_tag.view(), muted_fg);
    }

    if (tile.resident_in_psram) {
      painter.fill_rect(
          api::graphics::Rectangle{static_cast<std::int16_t>(box.x + 4),
                                   static_cast<std::int16_t>(box.y + 18), 5U, 5U},
          selected ? theme.colors.focus_text : theme.colors.status_ready);
    } else if (tile.checkpointed_on_sd) {
      painter.fill_rect(
          api::graphics::Rectangle{static_cast<std::int16_t>(box.x + 4),
                                   static_cast<std::int16_t>(box.y + 18), 5U, 5U},
          selected ? theme.colors.focus_text : theme.colors.status_accent);
    }

    if (tile.quarantined) {
      const api::graphics::Rectangle q_pill{
          static_cast<std::int16_t>(box.right() - 16), static_cast<std::int16_t>(box.y + 3), 13U,
          13U};
      painter.fill_rounded_rect(q_pill, 2U, theme.colors.error_accent);
      (void)painter.draw_text_ellipsized(q_pill, theme.typography.bold, "!",
                                         theme.colors.unread_badge_text,
                                         api::graphics::TextEllipsisMode::None,
                                         api::graphics::TextAlignment::Center);
    } else if (tile.unread_count > 0U) {
      foundation::StaticString<7U> badge{};
      if (tile.unread_count > 99U) {
        (void)badge.assign("99+");
      } else {
        (void)badge.append_unsigned(tile.unread_count);
      }
      const std::uint16_t bw =
          (tile.unread_count > 99U) ? 24U : ((tile.unread_count > 9U) ? 18U : 13U);
      const api::graphics::Rectangle pill{
          static_cast<std::int16_t>(box.right() - static_cast<std::int16_t>(bw) - 3),
          static_cast<std::int16_t>(box.y + 3), bw, 13U};
      painter.fill_rounded_rect(pill, 2U, theme.colors.unread_badge_fill);
      (void)painter.draw_text_ellipsized(pill, theme.typography.bold, badge.view(),
                                         theme.colors.unread_badge_text,
                                         api::graphics::TextEllipsisMode::None,
                                         api::graphics::TextAlignment::Center);
    }

    if (box.height >= 44U && box.width >= 36U) {
      const api::graphics::Rectangle emblem{
          static_cast<std::int16_t>(box.x + ((box.width - 26U) / 2U)),
          static_cast<std::int16_t>(box.y + 13), 26U, 18U};
      painter.stroke_rect(emblem, muted_fg, 1U);
      const std::string_view title_sv = tile.localized_title(locale_);
      const auto first_cp = foundation::utf8::decode_one(title_sv);
      const std::string_view monogram =
          first_cp.valid ? title_sv.substr(0U, first_cp.byte_length) : std::string_view{"?"};
      (void)painter.draw_text_ellipsized(emblem, theme.typography.bold, monogram, fg,
                                         api::graphics::TextEllipsisMode::None,
                                         api::graphics::TextAlignment::Center);
    }

    const api::graphics::Rectangle label_box{
        static_cast<std::int16_t>(box.x + 3),
        static_cast<std::int16_t>(box.bottom() - 16),
        static_cast<std::uint16_t>((box.width > 6U) ? (box.width - 6U) : 0U),
        14U,
    };
    (void)painter.draw_text_ellipsized(label_box, theme.typography.regular,
                                       tile.localized_title(locale_), fg,
                                       api::graphics::TextEllipsisMode::End,
                                       api::graphics::TextAlignment::Center);
  }

  std::span<const LauncherGridTile> tiles_{};
  api::application::LocaleId locale_{api::application::LocaleId::Russian};
  std::size_t selected_index_{0U};
  std::size_t top_row_{0U};
  api::input::TapSlopTracker tap_tracker_{};
  TileActivatedCallback on_activated_{};
};

// Virtualized O(1)-RAM list adapter projecting Universal Search hits across Apps, Tasks, Profiles,
// LoRa Radio, Contacts, Notes, Telegram/Mesh threads, Emails, SD files, and direct Intents.
class UniversalSearchListModel final : public api::user_interface::IVirtualListModel {
 public:
  constexpr UniversalSearchListModel() noexcept = default;

  constexpr void bind_hits(std::span<const UniversalSearchHit> hits) noexcept { hits_ = hits; }

  [[nodiscard]] std::size_t row_count() const noexcept override { return hits_.size(); }

  [[nodiscard]] bool fetch_row(std::size_t row_index,
                               api::user_interface::VirtualListRow& out_row) const noexcept override {
    if (row_index >= hits_.size()) {
      return false;
    }
    const UniversalSearchHit& hit = hits_[row_index];
    out_row.reset();
    (void)out_row.title.assign(hit.primary_title.view());
    (void)out_row.subtitle.assign(hit.subtitle.view());
    (void)out_row.trailing_metadata.assign(hit.trailing_badge.view());
    out_row.unread_count = hit.unread_count;
    out_row.enabled = hit.enabled;
    return true;
  }

  [[nodiscard]] std::string_view empty_reason() const noexcept override {
    return "Ничего не найдено";
  }

  [[nodiscard]] std::string_view empty_action_prompt() const noexcept override {
    return "Введите имя, контакт, заметку или >команду";
  }

 private:
  std::span<const UniversalSearchHit> hits_{};
};

// Virtualized O(1)-RAM list adapter projecting live PSRAM processes alongside zero-PSRAM frozen
// `/sd/sys/state/*.chk` tasks inside the Symbian E90/E71-inspired Task Switcher overlay.
class SymbianTaskListModel final : public api::user_interface::IVirtualListModel {
 public:
  constexpr SymbianTaskListModel() noexcept = default;

  constexpr void bind_tasks(std::span<const api::application::TaskDirectoryEntry> tasks,
                            api::application::LocaleId locale) noexcept {
    tasks_ = tasks;
    locale_ = locale;
  }

  [[nodiscard]] std::size_t row_count() const noexcept override { return tasks_.size(); }

  [[nodiscard]] bool fetch_row(std::size_t row_index,
                               api::user_interface::VirtualListRow& out_row) const noexcept override {
    if (row_index >= tasks_.size()) {
      return false;
    }
    const api::application::TaskDirectoryEntry& entry = tasks_[row_index];
    out_row.reset();
    (void)out_row.title.assign(entry.localized_title(locale_));
    out_row.unread_count = entry.unread_badge_count;
    out_row.unread_dot = entry.has_priority_unread;
    out_row.checked = (entry.residency == api::application::TaskResidency::ForegroundActive);

    switch (entry.residency) {
      case api::application::TaskResidency::ForegroundActive:
        (void)out_row.subtitle.assign("Активно на экране • PSRAM ");
        (void)out_row.subtitle.append_unsigned(entry.psram_footprint_bytes / 1024U);
        (void)out_row.subtitle.append(" КБ");
        (void)out_row.trailing_metadata.assign("ACTIVE");
        break;
      case api::application::TaskResidency::BackgroundLivePsram:
        (void)out_row.subtitle.assign("В фоне PSRAM • мгновенный возврат (");
        (void)out_row.subtitle.append_unsigned(entry.psram_footprint_bytes / 1024U);
        (void)out_row.subtitle.append(" КБ)");
        (void)out_row.trailing_metadata.assign("RAM");
        break;
      case api::application::TaskResidency::CheckpointedOnSdCard:
        (void)out_row.subtitle.assign("Снимок на microSD (.chk) • 0 КБ PSRAM");
        (void)out_row.trailing_metadata.assign("SD .chk");
        break;
      case api::application::TaskResidency::BackgroundSystemDaemon:
        (void)out_row.subtitle.assign("Системная служба World1");
        (void)out_row.trailing_metadata.assign("SVC");
        break;
    }
    return true;
  }

  [[nodiscard]] std::string_view empty_reason() const noexcept override {
    return "Нет открытых приложений";
  }

  [[nodiscard]] std::string_view empty_action_prompt() const noexcept override {
    return "Нажмите Назад для возврата на главный экран";
  }

 private:
  std::span<const api::application::TaskDirectoryEntry> tasks_{};
  api::application::LocaleId locale_{api::application::LocaleId::Russian};
};

// Starter World1 Home Screen, Universal Search, Symbian Task Switcher, and Quick Radio / Nokia
// Profile Switcher `.gbx` application (`gbx.launcher`).
// Strictly isolated to Layer 4: depends ONLY on `gbx/Api/*`, `gbx/Foundation/*`, `gbx/Coroutines/*`.
class LauncherApplication final : public api::application::IApplicationDelegate {
 public:
  static constexpr std::string_view kAppId = "gbx.launcher";
  static constexpr std::uint16_t kCheckpointSchemaVersion = 1U;
  static constexpr std::size_t kMaxInstalledCatalog = 32U;
  static constexpr std::size_t kMaxRunningTasks = 24U;
  static constexpr std::size_t kMaxSearchHits = 24U;
  static constexpr std::size_t kMaxIndexedEntries = 24U;
  static constexpr std::size_t kMaxSearchProviders = 4U;

  // Context-sensitive shortcut / modal command identifiers.
  static constexpr api::user_interface::ShortcutActionId kActionOpenMenu{1U};
  static constexpr api::user_interface::ShortcutActionId kActionActivateSelected{2U};
  static constexpr api::user_interface::ShortcutActionId kActionBackOrHome{3U};
  static constexpr api::user_interface::ShortcutActionId kActionOpenSearch{4U};
  static constexpr api::user_interface::ShortcutActionId kActionOpenTaskSwitcher{5U};
  static constexpr api::user_interface::ShortcutActionId kActionOpenQuickProfilePopup{6U};
  static constexpr api::user_interface::ShortcutActionId kActionToggleRadioProtocol{7U};
  static constexpr api::user_interface::ShortcutActionId kActionFreezeSelectedTask{8U};
  static constexpr api::user_interface::ShortcutActionId kActionCloseSelectedTask{9U};
  static constexpr api::user_interface::ShortcutActionId kActionPinSelectedInFlashXip{10U};

  static constexpr api::user_interface::ShortcutActionId kActionSelectProfileNormal{20U};
  static constexpr api::user_interface::ShortcutActionId kActionSelectProfileSilent{21U};
  static constexpr api::user_interface::ShortcutActionId kActionSelectProfileOutdoor{22U};
  static constexpr api::user_interface::ShortcutActionId kActionSelectProfileEco{23U};
  static constexpr api::user_interface::ShortcutActionId kActionSelectProfileAirplane{24U};
  static constexpr api::user_interface::ShortcutActionId kActionSilentTimedOneHour{25U};

  explicit LauncherApplication(api::application::ApplicationRuntime* runtime = nullptr) noexcept
      : runtime_(runtime),
        search_container_(api::user_interface::Container::vertical_stack(
            api::user_interface::WidgetId{110U}, 2U)) {
    init_static_widgets();
    if (runtime_ != nullptr) {
      attach_runtime(*runtime_);
    }
  }

  LauncherApplication(const LauncherApplication&) = delete;
  LauncherApplication& operator=(const LauncherApplication&) = delete;
  ~LauncherApplication() noexcept override = default;

  [[nodiscard]] static api::application::ApplicationRuntimeConfig make_runtime_config() noexcept {
    api::application::ApplicationRuntimeConfig cfg{kAppId, "Gearbox6"};
    cfg.with_checkpoint_schema_version(kCheckpointSchemaVersion)
        .with_auto_checkpoint(true)
        .with_touch_input(true)
        .with_initial_locale(api::application::LocaleId::Russian);
    return cfg;
  }

  [[nodiscard]] static foundation::Status populate_manifest(
      api::application::PackageManifest& out) noexcept {
    using api::application::ServiceCapability;
    using api::application::ServiceCapabilityMask;
    const ServiceCapabilityMask caps =
        ServiceCapabilityMask::standard_interactive_app() |
        ServiceCapabilityMask{ServiceCapability::GlobalHotkeys} |
        ServiceCapabilityMask{ServiceCapability::PackageAdmin} |
        ServiceCapabilityMask{ServiceCapability::ProfileControl} |
        ServiceCapabilityMask{ServiceCapability::MeshRadioAdmin};

    return api::application::PackageManifestInPlaceUpdater{out}
        .with_app_id(kAppId)
        .with_titles("Home Launcher", "Главный экран")
        .with_version(1U, 0U, 0U)
        .with_kind(api::application::PackageKind::InteractiveApplication)
        .with_category(api::application::ApplicationCategory::System)
        .with_psram_quota_bytes(384U * 1024U)
        .with_checkpoint_support(true)
        .with_prefer_flash_xip(true)
        .with_capabilities(caps)
        .add_directory_scope(api::storage::StandardDirectory::SdRoot,
                             api::application::StorageScopeAccess::ReadOnly)
        .add_directory_scope(api::storage::StandardDirectory::Notes,
                             api::application::StorageScopeAccess::ReadOnly)
        .add_service_scope(api::application::kPackageRegistryServiceName)
        .add_service_scope(api::application::kTaskDirectoryServiceName)
        .add_service_scope(api::application::kInvocationServiceName)
        .add_service_scope(api::power::kProfileServiceName)
        .add_service_scope(api::mesh_radio::kMeshRadioServiceName)
        .finish();
  }

  void attach_runtime(api::application::ApplicationRuntime& runtime) noexcept {
    if (runtime_ == &runtime && runtime_wired_) {
      return;
    }
    runtime_ = &runtime;
    wire_runtime_window();
    runtime_wired_ = true;
  }

  [[nodiscard]] api::application::ApplicationRuntime* runtime() noexcept { return runtime_; }
  [[nodiscard]] const api::application::ApplicationRuntime* runtime() const noexcept {
    return runtime_;
  }
  [[nodiscard]] LauncherViewMode view_mode() const noexcept { return mode_; }
  [[nodiscard]] std::span<const LauncherGridTile> grid_tiles() const noexcept {
    return std::span<const LauncherGridTile>{tiles_.data(), tile_count_};
  }
  [[nodiscard]] std::span<const UniversalSearchHit> search_hits() const noexcept {
    return std::span<const UniversalSearchHit>{search_hits_.data(), search_hit_count_};
  }
  [[nodiscard]] std::span<const api::application::TaskDirectoryEntry> running_tasks()
      const noexcept {
    return std::span<const api::application::TaskDirectoryEntry>{tasks_.data(), task_count_};
  }
  [[nodiscard]] api::mesh_radio::MeshProtocolKind active_mesh_protocol() const noexcept {
    return active_protocol_;
  }

  // Dependency injection hooks enabling deterministic Linux Host ASan/UBSan unit testing.
  void bind_clients(api::application::PackageRegistryClient&& package_registry,
                    api::application::TaskDirectoryClient&& task_directory,
                    api::application::InvocationClient&& invocation_client,
                    api::power::ProfileClient&& profile_client,
                    api::mesh_radio::ProtocolSwitcher&& protocol_switcher) noexcept {
    package_registry_ = std::move(package_registry);
    task_directory_ = std::move(task_directory);
    invocation_client_ = std::move(invocation_client);
    profile_client_ = std::move(profile_client);
    protocol_switcher_ = std::move(protocol_switcher);
  }

  // Registers a pluggable zero-heap Universal Search provider (contacts, notes, chats, mail, SD).
  [[nodiscard]] bool register_search_provider(const IUniversalSearchProvider* provider) noexcept {
    if (provider == nullptr) {
      return false;
    }
    for (std::size_t i = 0U; i < provider_count_; ++i) {
      if (search_providers_[i] == provider) {
        return true;
      }
    }
    if (provider_count_ >= kMaxSearchProviders) {
      return false;
    }
    search_providers_[provider_count_++] = provider;
    return true;
  }

  // Feeds indexed contacts, `/sd/notes` documents, Telegram/Mesh threads, emails, or SD files into
  // the built-in Universal Search index.
  [[nodiscard]] bool add_indexed_search_entry(const IndexedSearchEntry& entry) noexcept {
    if (entry.title.empty()) {
      return false;
    }
    for (std::size_t i = 0U; i < indexed_count_; ++i) {
      if (indexed_entries_[i].kind == entry.kind &&
          indexed_entries_[i].payload_uri_or_path.view() == entry.payload_uri_or_path.view() &&
          indexed_entries_[i].title.view() == entry.title.view()) {
        indexed_entries_[i] = entry;
        return true;
      }
    }
    if (indexed_count_ >= kMaxIndexedEntries) {
      return false;
    }
    indexed_entries_[indexed_count_++] = entry;
    return true;
  }

  void clear_indexed_search_entries() noexcept { indexed_count_ = 0U; }

  void set_sd_directory_search_enabled(bool enabled) noexcept {
    scan_sd_on_search_ = enabled;
  }

  // Updates running/checkpointed task table and propagates unread badges + residency onto tiles
  // immediately (works even when `package_registry_` is offline!).
  void ingest_task_snapshot(
      std::span<const api::application::TaskDirectoryEntry> active_tasks) noexcept {
    task_count_ = (active_tasks.size() <= kMaxRunningTasks) ? active_tasks.size() : kMaxRunningTasks;
    for (std::size_t i = 0U; i < task_count_; ++i) {
      tasks_[i] = active_tasks[i];
    }
    task_list_model_.bind_tasks(running_tasks(), locale_);
    sync_task_state_onto_tiles();
    rebuild_universal_search_results(search_field_.text());
  }

  // Populates the Home Grid from compact `PackageCatalogSummary` entries + running task snapshot.
  void ingest_catalog_summaries(
      std::span<const api::application::PackageCatalogSummary> summaries,
      std::span<const api::application::TaskDirectoryEntry> active_tasks = {}) noexcept {
    if (!active_tasks.empty()) {
      task_count_ =
          (active_tasks.size() <= kMaxRunningTasks) ? active_tasks.size() : kMaxRunningTasks;
      for (std::size_t i = 0U; i < task_count_; ++i) {
        tasks_[i] = active_tasks[i];
      }
      task_list_model_.bind_tasks(running_tasks(), locale_);
    }

    tile_count_ = 0U;
    for (const api::application::PackageCatalogSummary& summary : summaries) {
      append_summary_tile(summary);
    }
    sync_task_state_onto_tiles();
    rebuild_universal_search_results(search_field_.text());
  }

  // Backwards-compatible helper ingesting full `InstalledPackageInfo` snapshots.
  void ingest_catalog_snapshot(
      std::span<const api::application::InstalledPackageInfo> packages,
      std::span<const api::application::TaskDirectoryEntry> active_tasks = {}) noexcept {
    if (!active_tasks.empty()) {
      task_count_ =
          (active_tasks.size() <= kMaxRunningTasks) ? active_tasks.size() : kMaxRunningTasks;
      for (std::size_t i = 0U; i < task_count_; ++i) {
        tasks_[i] = active_tasks[i];
      }
      task_list_model_.bind_tasks(running_tasks(), locale_);
    }

    tile_count_ = 0U;
    for (const api::application::InstalledPackageInfo& pkg : packages) {
      append_summary_tile(pkg.to_summary());
    }
    sync_task_state_onto_tiles();
    rebuild_universal_search_results(search_field_.text());
  }

  // Switches between `HomeGrid`, `UniversalSearch`, and `SymbianTaskSwitcher` overlay.
  void switch_view_mode(LauncherViewMode target_mode) noexcept {
    mode_ = target_mode;
    if (mode_ == LauncherViewMode::UniversalSearch) {
      rebuild_universal_search_results(search_field_.text());
    } else if (mode_ == LauncherViewMode::SymbianTaskSwitcher) {
      task_list_model_.bind_tasks(running_tasks(), locale_);
      task_list_.set_model(&task_list_model_);
    }

    if (runtime_ == nullptr) {
      return;
    }

    api::user_interface::Window& win = runtime_->window();
    win.focus_navigator().clear();

    switch (mode_) {
      case LauncherViewMode::HomeGrid:
        win.set_title((locale_ == api::application::LocaleId::Russian) ? "Главный экран"
                                                                       : "Home Screen",
                      active_protocol_ == api::mesh_radio::MeshProtocolKind::MeshCore ? "MC" : "MT");
        win.set_content_root(&home_grid_);
        (void)win.focus_navigator().register_widget(&home_grid_);
        (void)win.focus_navigator().request_focus(home_grid_.id());
        break;

      case LauncherViewMode::UniversalSearch:
        win.set_title((locale_ == api::application::LocaleId::Russian) ? "Универсальный поиск"
                                                                       : "Universal Search");
        win.set_content_root(&search_container_);
        (void)win.focus_navigator().register_widget(&search_field_);
        (void)win.focus_navigator().register_widget(&search_results_list_);
        (void)win.focus_navigator().request_focus(search_field_.id());
        break;

      case LauncherViewMode::SymbianTaskSwitcher: {
        foundation::StaticString<23U> task_meta{};
        (void)task_meta.append_unsigned(task_count_);
        (void)task_meta.append(" задач");
        win.set_title((locale_ == api::application::LocaleId::Russian) ? "Диспетчер задач"
                                                                       : "Task Switcher",
                      task_meta.view());
        win.set_content_root(&task_list_);
        (void)win.focus_navigator().register_widget(&task_list_);
        (void)win.focus_navigator().request_focus(task_list_.id());
        break;
      }
    }
    refresh_shortcuts_for_active_mode();
  }

  // Opens the Nokia Communicator Profile & LoRa Protocol quick-switcher popup (`ModalDialog`).
  void open_quick_radio_profile_switcher() noexcept {
    if (runtime_ == nullptr) {
      return;
    }
    api::user_interface::ModalDialog& modal = runtime_->window().modal_dialog();
    modal.clear_commands();
    modal.set_title((locale_ == api::application::LocaleId::Russian) ? "Профиль и радио"
                                                                     : "Profile / Radio");
    const std::string_view proto_label =
        (active_protocol_ == api::mesh_radio::MeshProtocolKind::MeshCore)
            ? "LoRa: MeshCore -> Meshtastic"
            : "LoRa: Meshtastic -> MeshCore";
    modal.set_detail_message(
        api::power::profile_metadata(active_profile_)
            .localized_title(locale_ == api::application::LocaleId::Russian));

    (void)modal.add_command(kActionToggleRadioProtocol, proto_label, "Sym+P",
                            api::user_interface::ModalActionStyle::Standard,
                            active_profile_ != api::power::CommunicationProfile::Airplane);
    (void)modal.add_command(kActionSelectProfileNormal, "1. Обычный (Normal)", "1");
    (void)modal.add_command(kActionSelectProfileSilent, "2. Тихий (Silent)", "2");
    (void)modal.add_command(kActionSelectProfileOutdoor, "3. Улица (Outdoor)", "3");
    (void)modal.add_command(kActionSelectProfileEco, "4. Эко (Eco)", "4");
    (void)modal.add_command(kActionSelectProfileAirplane, "5. В самолёте (Полёт)", "5",
                            api::user_interface::ModalActionStyle::Destructive);
    (void)modal.add_command(kActionSilentTimedOneHour, "Тихий на 60 минут", "60m");

    const auto initial_idx = static_cast<std::size_t>(active_profile_) + 1U;
    runtime_->window().open_modal_dialog(initial_idx);
  }

  // Executes a `<50ms` Nokia `CommunicationProfile` switch via `ProfileClient` and updates chrome.
  [[nodiscard]] foundation::Status switch_nokia_profile(
      api::power::CommunicationProfile target_profile) noexcept {
    if (profile_client_.is_connected()) {
      const foundation::Status st = profile_client_.switch_profile(
          target_profile, api::power::ProfileTransitionReason::UserSelected);
      if (!st.is_ok()) {
        return st;
      }
    }
    apply_local_profile_indicator(target_profile);
    return foundation::Status::ok();
  }

  // Executes a `<200ms` one-chord `MeshCore <-> Meshtastic` hot-switch via `ProtocolSwitcher`.
  [[nodiscard]] foundation::Expected<api::mesh_radio::ProtocolSwitchTimingReport>
  toggle_lora_protocol() noexcept {
    if (active_profile_ == api::power::CommunicationProfile::Airplane) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::DeviceOffline});
    }
    const api::mesh_radio::MeshProtocolKind next_proto =
        api::mesh_radio::opposite_mesh_protocol(active_protocol_);
    const api::mesh_radio::ModemPresetKind next_preset =
        api::mesh_radio::protocol_descriptor_for(next_proto).default_modem_preset;

    api::mesh_radio::ProtocolSwitchTimingReport report{};
    report.previous_protocol = active_protocol_;
    report.active_protocol = next_proto;
    report.target_region = active_region_;
    report.target_preset = next_preset;

    if (protocol_switcher_.is_connected()) {
      const auto rpc_res =
          protocol_switcher_.switch_protocol(next_proto, active_region_, next_preset);
      if (!rpc_res.has_value()) {
        return foundation::unexpected(rpc_res.error());
      }
      report = rpc_res.value();
    }

    active_protocol_ = report.active_protocol;
    sync_status_bar_lora_pill();
    if (runtime_ != nullptr) {
      if (mode_ == LauncherViewMode::HomeGrid) {
        runtime_->window().set_title(
            (locale_ == api::application::LocaleId::Russian) ? "Главный экран" : "Home Screen",
            active_protocol_ == api::mesh_radio::MeshProtocolKind::MeshCore ? "MC" : "MT");
      }

      foundation::StaticString<63U> toast_msg{};
      (void)toast_msg.assign("LoRa: ");
      (void)toast_msg.append(
          api::mesh_radio::protocol_descriptor_for(active_protocol_).display_name);
      (void)toast_msg.append(" (");
      (void)toast_msg.append_unsigned(report.switch_duration_ms);
      (void)toast_msg.append(" мс)");
      runtime_->window().toast_overlay().post_radio_hud(
          toast_msg.view(), api::system::SystemClock::now_monotonic());
    }
    return report;
  }

  // Rebuilds Universal Search hits across installed apps, running/checkpointed tasks, Nokia
  // profiles, LoRa protocols, direct Intents, indexed contacts/notes/threads/emails/SD files,
  // live `/sd/notes` & `/sd` directories, and pluggable `IUniversalSearchProvider`s.
  // Deterministically sorted descending by `(relevance_score, recency_timestamp_ms, title)`.
  void rebuild_universal_search_results(std::string_view raw_query) noexcept {
    search_hit_count_ = 0U;
    std::string_view query = trim_ascii(raw_query);

    // 1. Direct Shell Command (`> ...`), Path (`/sd/...`), `ssh://`, or `geo:` URI invocation hit!
    if (!query.empty()) {
      if (query.front() == '>' && query.size() > 1U) {
        append_direct_intent_hit(
            trim_ascii(query.substr(1U)), "Выполнить команду в Terminal", "SHELL");
      } else if (query.starts_with("/sd/") || query.starts_with("/flash/")) {
        append_direct_intent_hit(query, "Открыть путь VFS", "PATH");
      } else if (query.starts_with("ssh://") || query.starts_with("geo:") ||
                 query.starts_with("tg:") || query.starts_with("mailto:")) {
        append_direct_intent_hit(query, "Перейти по URI через Invocation", "URI");
      }
    }

    // 2. Installed `.gbx` applications & active/checkpointed tasks (matching RU, EN, or app_id).
    for (std::size_t i = 0U; i < tile_count_; ++i) {
      const LauncherGridTile& tile = tiles_[i];
      const std::uint8_t r_ru = detail::utf8_match_rank(tile.title_ru.view(), query);
      const std::uint8_t r_en = detail::utf8_match_rank(tile.title_en.view(), query);
      const std::uint8_t r_id = detail::utf8_match_rank(tile.app_id.view(), query);
      const std::uint8_t best_rank =
          (r_ru >= r_en && r_ru >= r_id) ? r_ru : ((r_en >= r_id) ? r_en : r_id);
      if (best_rank == 0U) {
        continue;
      }

      std::uint64_t recency_ms = 0ULL;
      for (std::size_t t = 0U; t < task_count_; ++t) {
        if (tasks_[t].app_id.view() == tile.app_id.view()) {
          recency_ms = tasks_[t].last_focused_at.milliseconds();
          break;
        }
      }

      UniversalSearchHit hit{};
      hit.kind = (tile.resident_in_psram || tile.checkpointed_on_sd)
                     ? SearchHitKind::ActiveOrCheckpointedTask
                     : SearchHitKind::InstalledApplication;
      hit.relevance_score = static_cast<std::uint16_t>(
          (best_rank * 100U) + (tile.resident_in_psram ? 25U : (tile.checkpointed_on_sd ? 10U : 0U)) +
          ((tile.unread_count > 0U) ? 15U : 0U));
      hit.recency_timestamp_ms = recency_ms;
      (void)hit.primary_title.assign(tile.localized_title(locale_));
      (void)hit.subtitle.assign(tile.app_id.view());
      if (tile.resident_in_psram) {
        (void)hit.subtitle.append(" • В памяти PSRAM");
      } else if (tile.checkpointed_on_sd) {
        (void)hit.subtitle.append(" • Снимок на microSD");
      }
      if (tile.shortcut_key != api::input::PhysicalKeyCode::None) {
        (void)hit.trailing_badge.assign("[");
        (void)hit.trailing_badge.append(api::input::key_code_name(tile.shortcut_key));
        (void)hit.trailing_badge.append("]");
      }
      hit.target_app_id = tile.app_id;
      hit.unread_count = tile.unread_count;
      hit.enabled = !tile.quarantined;
      insert_ranked_hit(hit);
    }

    // 2b. Any live/checkpointed tasks not currently represented in `tiles_`.
    for (std::size_t t = 0U; t < task_count_; ++t) {
      bool in_tiles = false;
      for (std::size_t i = 0U; i < tile_count_; ++i) {
        if (tiles_[i].app_id.view() == tasks_[t].app_id.view()) {
          in_tiles = true;
          break;
        }
      }
      if (in_tiles || tasks_[t].app_id.view() == kAppId) {
        continue;
      }
      const std::uint8_t r_ru = detail::utf8_match_rank(tasks_[t].display_title_ru.view(), query);
      const std::uint8_t r_en = detail::utf8_match_rank(tasks_[t].display_title_en.view(), query);
      const std::uint8_t r_id = detail::utf8_match_rank(tasks_[t].app_id.view(), query);
      const std::uint8_t best_rank =
          (r_ru >= r_en && r_ru >= r_id) ? r_ru : ((r_en >= r_id) ? r_en : r_id);
      if (best_rank == 0U) {
        continue;
      }
      UniversalSearchHit hit{};
      hit.kind = SearchHitKind::ActiveOrCheckpointedTask;
      hit.relevance_score = static_cast<std::uint16_t>((best_rank * 100U) + 20U);
      hit.recency_timestamp_ms = tasks_[t].last_focused_at.milliseconds();
      (void)hit.primary_title.assign(tasks_[t].localized_title(locale_));
      (void)hit.subtitle.assign(tasks_[t].is_resident_in_psram() ? "Открыто в PSRAM"
                                                                 : "Снимок на microSD (.chk)");
      (void)hit.trailing_badge.assign(tasks_[t].is_resident_in_psram() ? "RAM" : ".CHK");
      hit.target_app_id = tasks_[t].app_id;
      hit.unread_count = tasks_[t].unread_badge_count;
      insert_ranked_hit(hit);
    }

    // 3. Nokia Communication Profiles, LoRa protocol switch, indexed PIM/comms/SD entries, live
    //    `/sd/notes` & `/sd` filenames, and pluggable providers (active when query is non-empty).
    if (!query.empty()) {
      for (const api::power::CommunicationProfile prof :
           api::power::all_communication_profiles()) {
        const auto meta = api::power::profile_metadata(prof);
        const std::uint8_t r_ru = detail::utf8_match_rank(meta.title_russian, query);
        const std::uint8_t r_en = detail::utf8_match_rank(meta.title_english, query);
        const std::uint8_t best_rank = (r_ru >= r_en) ? r_ru : r_en;
        if (best_rank == 0U) {
          continue;
        }
        UniversalSearchHit hit{};
        hit.kind = SearchHitKind::NokiaProfileSwitch;
        hit.relevance_score = static_cast<std::uint16_t>(80U + (best_rank * 40U));
        (void)hit.primary_title.assign("Профиль: ");
        (void)hit.primary_title.append(
            meta.localized_title(locale_ == api::application::LocaleId::Russian));
        (void)hit.subtitle.assign(
            (prof == active_profile_) ? "Активный профиль связи" : "Переключить за <50 мс");
        (void)hit.trailing_badge.assign("ПРОФ");
        hit.target_profile = prof;
        insert_ranked_hit(hit);
      }

      for (const api::mesh_radio::MeshProtocolKind proto :
           {api::mesh_radio::MeshProtocolKind::MeshCore,
            api::mesh_radio::MeshProtocolKind::Meshtastic}) {
        const auto desc = api::mesh_radio::protocol_descriptor_for(proto);
        const std::uint8_t r_name = detail::utf8_match_rank(desc.display_name, query);
        const std::uint8_t r_badge = detail::utf8_match_rank(desc.short_badge, query);
        const std::uint8_t best_rank = (r_name >= r_badge) ? r_name : r_badge;
        if (best_rank == 0U) {
          continue;
        }
        UniversalSearchHit hit{};
        hit.kind = SearchHitKind::RadioProtocolToggle;
        hit.relevance_score = static_cast<std::uint16_t>(85U + (best_rank * 40U));
        (void)hit.primary_title.assign("LoRa: переключить на ");
        (void)hit.primary_title.append(desc.display_name);
        (void)hit.subtitle.assign("Горячее переключение SX1262 (<200 мс)");
        (void)hit.trailing_badge.assign(desc.short_badge);
        hit.target_protocol = proto;
        hit.enabled = (active_profile_ != api::power::CommunicationProfile::Airplane);
        insert_ranked_hit(hit);
      }

      // 4. Indexed Contacts, Notes (`/sd/notes`), Telegram/Mesh threads, Emails, and SD files.
      for (std::size_t idx = 0U; idx < indexed_count_; ++idx) {
        const IndexedSearchEntry& entry = indexed_entries_[idx];
        const std::uint8_t r_title = detail::utf8_match_rank(entry.title.view(), query);
        const std::uint8_t r_sub = detail::utf8_match_rank(entry.subtitle.view(), query);
        const std::uint8_t r_path =
            detail::utf8_match_rank(entry.payload_uri_or_path.view(), query);
        const std::uint8_t best_rank =
            (r_title >= r_sub && r_title >= r_path) ? r_title : ((r_sub >= r_path) ? r_sub : r_path);
        if (best_rank == 0U) {
          continue;
        }
        UniversalSearchHit hit{};
        hit.kind = entry.kind;
        hit.relevance_score = static_cast<std::uint16_t>(
            (best_rank * 90U) + ((r_title == 2U) ? 45U : 0U) +
            ((entry.unread_count > 0U) ? 10U : 0U));
        hit.recency_timestamp_ms = entry.recency_timestamp_ms;
        (void)hit.primary_title.assign(entry.title.view());
        (void)hit.subtitle.assign(entry.subtitle.view());
        (void)hit.trailing_badge.assign(detail::badge_for_search_kind(entry.kind));
        hit.target_app_id = entry.target_app_id;
        (void)hit.invocation_payload.assign(entry.payload_uri_or_path.view());
        hit.unread_count = entry.unread_count;
        insert_ranked_hit(hit);
      }

      // 5. Live bounded microSD filename search across `/sd/notes` and `/sd` root.
      if (scan_sd_on_search_) {
        scan_sd_directory_for_hits("/sd/notes", SearchHitKind::NoteDocument, query);
        scan_sd_directory_for_hits("/sd", SearchHitKind::SdFileEntry, query);
      }

      // 6. External pluggable Universal Search providers.
      LauncherApplication* self = this;
      auto emit_external = [self](const UniversalSearchHit& external_hit) noexcept {
        self->insert_ranked_hit(external_hit);
      };
      for (std::size_t p = 0U; p < provider_count_; ++p) {
        if (search_providers_[p] != nullptr) {
          search_providers_[p]->query_hits(query, locale_, emit_external);
        }
      }
    }

    search_list_model_.bind_hits(search_hits());
    search_results_list_.set_model(&search_list_model_);
  }

  // --- `IApplicationDelegate` Lifecycle & Event Hooks ---

  [[nodiscard]] foundation::Status on_initialize(
      api::application::ApplicationRuntime& rt, bool /*restored*/) noexcept override {
    attach_runtime(rt);
    connect_optional_daemon_clients();
    refresh_catalog_from_daemons();
    switch_view_mode(mode_);
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status on_restore_checkpoint(
      api::application::ApplicationRuntime& /*rt*/,
      api::application::CheckpointReader& reader) noexcept override {
    auto sec = reader.find_section(api::application::checkpoint_tags::kApplicationModel);
    if (!sec.has_value()) {
      return foundation::Status::ok();
    }
    const auto raw_mode = sec.value().read_u8();
    const auto sel_tile = sec.value().read_u16();
    const auto raw_proto = sec.value().read_u8();
    const auto query_sv = sec.value().read_string(true);
    if (!raw_mode.has_value() || !sel_tile.has_value() || !raw_proto.has_value() ||
        !query_sv.has_value()) {
      return foundation::StatusCode::CheckpointCorrupt;
    }
    if (raw_mode.value() <= static_cast<std::uint8_t>(LauncherViewMode::SymbianTaskSwitcher)) {
      mode_ = static_cast<LauncherViewMode>(raw_mode.value());
    }
    home_grid_.set_selected_index(sel_tile.value());
    active_protocol_ = (raw_proto.value() == 0U) ? api::mesh_radio::MeshProtocolKind::MeshCore
                                                 : api::mesh_radio::MeshProtocolKind::Meshtastic;
    search_field_.set_text(query_sv.value());
    switch_view_mode(mode_);
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status on_save_checkpoint(
      api::application::ApplicationRuntime& /*rt*/,
      api::application::CheckpointWriter& writer) noexcept override {
    const foundation::Status begin_st =
        writer.begin_section(api::application::checkpoint_tags::kApplicationModel);
    if (!begin_st.is_ok()) {
      return begin_st;
    }
    (void)writer.write_u8(static_cast<std::uint8_t>(mode_));
    (void)writer.write_u16(static_cast<std::uint16_t>(home_grid_.selected_index()));
    (void)writer.write_u8(static_cast<std::uint8_t>(active_protocol_));
    (void)writer.write_string(search_field_.text());
    return writer.end_section();
  }

  void on_activated_foreground(api::application::ApplicationRuntime& /*rt*/,
                               bool /*restored*/) noexcept override {
    refresh_catalog_from_daemons();
  }

  void on_locale_changed(api::application::ApplicationRuntime& /*rt*/,
                         api::application::LocaleId updated_locale,
                         bool /*use_24h*/) noexcept override {
    locale_ = updated_locale;
    home_grid_.set_locale(locale_);
    task_list_model_.bind_tasks(running_tasks(), locale_);
    switch_view_mode(mode_);
  }

  void on_communication_profile_changed(
      api::application::ApplicationRuntime& /*rt*/,
      api::power::CommunicationProfile /*previous*/,
      api::power::CommunicationProfile active_profile) noexcept override {
    apply_local_profile_indicator(active_profile);
  }

  [[nodiscard]] bool on_unhandled_input(
      api::application::ApplicationRuntime& /*rt*/,
      const api::input::InputEvent& event) noexcept override {
    const auto* key_ev = event.get_if<api::input::KeyboardEvent>();
    if (key_ev == nullptr || !key_ev->is_press() || key_ev->woke_from_sleep) {
      return false;
    }

    // From `HomeGrid`: pressing a mapped BBOS single-letter shortcut launches that app immediately;
    // pressing any unmapped printable character (including `'x'` / `'ч'`) enters Universal Search!
    if (mode_ == LauncherViewMode::HomeGrid && !key_ev->modifiers.has_command_modifier()) {
      if (api::input::is_letter_key(key_ev->physical_key)) {
        for (std::size_t i = 0U; i < tile_count_; ++i) {
          if (tiles_[i].shortcut_key == key_ev->physical_key && !tiles_[i].quarantined) {
            home_grid_.set_selected_index(i);
            (void)activate_or_launch_package(tiles_[i].app_id.view());
            return true;
          }
        }
      }
      if (key_ev->has_text()) {
        search_field_.set_text(key_ev->utf8_view());
        switch_view_mode(LauncherViewMode::UniversalSearch);
        return true;
      }
    }
    return false;
  }

 private:
  [[nodiscard]] static constexpr std::string_view trim_ascii(std::string_view sv) noexcept {
    std::size_t b = 0U;
    while (b < sv.size() && (sv[b] == ' ' || sv[b] == '\t')) {
      ++b;
    }
    std::size_t e = sv.size();
    while (e > b && (sv[e - 1U] == ' ' || sv[e - 1U] == '\t')) {
      --e;
    }
    return sv.substr(b, e - b);
  }

  void append_summary_tile(const api::application::PackageCatalogSummary& summary) noexcept {
    if (tile_count_ >= kMaxInstalledCatalog ||
        summary.kind != api::application::PackageKind::InteractiveApplication ||
        summary.app_id.view() == kAppId) {
      return;
    }
    LauncherGridTile& tile = tiles_[tile_count_++];
    tile = LauncherGridTile{};
    tile.app_id = summary.app_id;
    tile.title_en = summary.display_title_en;
    tile.title_ru = summary.display_title_ru;
    tile.shortcut_key = summary.launcher_shortcut_key;
    tile.category = summary.category;
    tile.xip_residency = summary.xip_residency;
    tile.quarantined = summary.is_quarantined;
  }

  // Propagates `tasks_` unread badges and PSRAM/SD residency flags onto `tiles_` even when
  // `package_registry_` is offline (e.g. seeded starter tiles + live `TaskDirectoryClient`).
  void sync_task_state_onto_tiles() noexcept {
    for (std::size_t i = 0U; i < tile_count_; ++i) {
      tiles_[i].unread_count = 0U;
      tiles_[i].has_priority_direct = false;
      tiles_[i].resident_in_psram = false;
      tiles_[i].checkpointed_on_sd = false;
      for (std::size_t t = 0U; t < task_count_; ++t) {
        if (tasks_[t].app_id.view() == tiles_[i].app_id.view()) {
          tiles_[i].unread_count = tasks_[t].unread_badge_count;
          tiles_[i].has_priority_direct = tasks_[t].has_priority_unread;
          tiles_[i].resident_in_psram = tasks_[t].is_resident_in_psram();
          tiles_[i].checkpointed_on_sd = tasks_[t].is_frozen_on_sd();
          break;
        }
      }
    }
    home_grid_.bind_tiles(grid_tiles());
  }

  // Bounded top-K insertion keeping `search_hits_[0..search_hit_count_-1]` sorted strictly by
  // `(relevance_score desc, recency_timestamp_ms desc, primary_title asc)`.
  void insert_ranked_hit(const UniversalSearchHit& candidate) noexcept {
    std::size_t pos = search_hit_count_;
    while (pos > 0U && detail::search_hit_comes_before(candidate, search_hits_[pos - 1U])) {
      --pos;
    }
    if (pos >= kMaxSearchHits) {
      return;
    }
    const std::size_t new_count =
        (search_hit_count_ < kMaxSearchHits) ? (search_hit_count_ + 1U) : kMaxSearchHits;
    for (std::size_t i = new_count - 1U; i > pos; --i) {
      search_hits_[i] = search_hits_[i - 1U];
    }
    search_hits_[pos] = candidate;
    search_hit_count_ = new_count;
  }

  [[gnu::noinline]] void append_sd_file_hit(const api::storage::DirectoryEntry& entry,
                                            const api::storage::Path& parent_dir,
                                            SearchHitKind hit_kind, std::uint8_t rank) noexcept {
    const auto full = entry.full_path_under(parent_dir);
    if (!full.has_value()) {
      return;
    }
    UniversalSearchHit hit{};
    hit.kind = hit_kind;
    hit.relevance_score = static_cast<std::uint16_t>((rank * 85U) + ((rank == 2U) ? 30U : 0U));
    (void)hit.primary_title.assign(entry.name());
    (void)hit.subtitle.assign(full.value().view());
    (void)hit.trailing_badge.assign(detail::badge_for_search_kind(hit_kind));
    (void)hit.invocation_payload.assign(full.value().view());
    insert_ranked_hit(hit);
  }

  // Bounded `< 1.5 KB` stack directory scan over `/sd/notes` or `/sd` root for Universal Search.
  void scan_sd_directory_for_hits(std::string_view dir_path_str, SearchHitKind hit_kind,
                                  std::string_view query) noexcept {
    auto dir = api::storage::Directory::open(dir_path_str);
    if (!dir.has_value()) {
      return;
    }
    std::size_t scanned = 0U;
    constexpr std::size_t kMaxScannedEntries = 16U;
    for (const api::storage::DirectoryEntry& entry : dir.value()) {
      if (scanned++ >= kMaxScannedEntries) {
        break;
      }
      if (!entry.is_regular_file()) {
        continue;
      }
      const std::uint8_t rank = detail::utf8_match_rank(entry.name(), query);
      if (rank == 0U) {
        continue;
      }
      append_sd_file_hit(entry, dir.value().path(), hit_kind, rank);
    }
  }

  void init_static_widgets() noexcept {
    search_field_.set_placeholder("Поиск приложений, контактов, заметок, >команд...");
    search_results_list_.set_row_density(api::user_interface::ListRowDensity::DetailedTwoLine34Px);
    search_results_list_.set_model(&search_list_model_);
    (void)search_container_.add_child(&search_field_, 0U);
    (void)search_container_.add_child(&search_results_list_, 1U);

    task_list_.set_row_density(api::user_interface::ListRowDensity::DetailedTwoLine34Px);
    task_list_.set_model(&task_list_model_);

    LauncherApplication* self = this;
    home_grid_.set_on_tile_activated([self](std::size_t idx) noexcept {
      if (idx < self->tile_count_) {
        (void)self->activate_or_launch_package(self->tiles_[idx].app_id.view());
      }
    });

    search_field_.set_on_changed([self](std::string_view txt) noexcept {
      self->rebuild_universal_search_results(txt);
    });
    search_field_.set_on_submitted([self](std::string_view /*txt*/) noexcept {
      self->execute_search_hit(self->search_results_list_.selected_index());
    });
    search_results_list_.set_on_row_activated([self](std::size_t idx) noexcept {
      self->execute_search_hit(idx);
    });

    task_list_.set_on_row_activated([self](std::size_t idx) noexcept {
      if (idx < self->task_count_) {
        (void)self->activate_or_launch_package(self->tasks_[idx].app_id.view());
      }
    });

    seed_default_builtin_tiles_if_empty();
  }

  void wire_runtime_window() noexcept {
    if (runtime_ == nullptr) {
      return;
    }
    LauncherApplication* self = this;
    runtime_->window().status_bar().set_on_profile_tapped([self]() noexcept {
      self->open_quick_radio_profile_switcher();
    });
    runtime_->window().soft_key_bar().set_command_callback(
        [self](api::user_interface::SoftKeySlot /*slot*/,
               api::user_interface::ShortcutActionId act) noexcept {
          (void)self->handle_shortcut_action(act);
        });
    runtime_->window().shortcuts().set_action_handler(
        [self](api::user_interface::ShortcutActionId act) noexcept {
          return self->handle_shortcut_action(act);
        });
    runtime_->window().modal_dialog().set_on_action_selected(
        [self](api::user_interface::ShortcutActionId act) noexcept {
          (void)self->handle_shortcut_action(act);
        });
    sync_status_bar_lora_pill();
    switch_view_mode(mode_);
  }

  void seed_default_builtin_tiles_if_empty() noexcept {
    if (tile_count_ > 0U) {
      return;
    }
    struct SeedSpec {
      std::string_view id;
      std::string_view en;
      std::string_view ru;
      api::input::PhysicalKeyCode key;
      api::application::ApplicationCategory cat;
    };
    static constexpr std::array<SeedSpec, 4U> kStarterApps{{
        {"gbx.mesh", "Mesh Radio", "Mesh Радио", api::input::PhysicalKeyCode::M,
         api::application::ApplicationCategory::Communication},
        {"gbx.telegram", "Telegram", "Телеграм", api::input::PhysicalKeyCode::T,
         api::application::ApplicationCategory::Communication},
        {"gbx.terminal", "Terminal", "Терминал", api::input::PhysicalKeyCode::S,
         api::application::ApplicationCategory::DeveloperTools},
        {"gbx.maps", "Offline Maps", "Карты", api::input::PhysicalKeyCode::G,
         api::application::ApplicationCategory::Navigation},
    }};
    for (const SeedSpec& s : kStarterApps) {
      LauncherGridTile& tile = tiles_[tile_count_++];
      (void)tile.app_id.assign(s.id);
      (void)tile.title_en.assign(s.en);
      (void)tile.title_ru.assign(s.ru);
      tile.shortcut_key = s.key;
      tile.category = s.cat;
    }
    home_grid_.bind_tiles(grid_tiles());
  }

  void connect_optional_daemon_clients() noexcept {
    if (!package_registry_.is_connected()) {
      if (auto c = api::application::PackageRegistryClient::connect(
              foundation::Deadline::immediate());
          c.has_value()) {
        package_registry_ = std::move(c.value());
      }
    }
    if (!task_directory_.is_connected()) {
      if (auto c =
              api::application::TaskDirectoryClient::connect(foundation::Deadline::immediate());
          c.has_value()) {
        task_directory_ = std::move(c.value());
      }
    }
    if (!invocation_client_.is_connected()) {
      if (auto c = api::application::InvocationClient::connect(foundation::Deadline::immediate());
          c.has_value()) {
        invocation_client_ = std::move(c.value());
      }
    }
    if (!profile_client_.is_connected()) {
      if (auto c = api::power::ProfileClient::connect(foundation::Deadline::immediate());
          c.has_value()) {
        profile_client_ = std::move(c.value());
      }
    }
    if (!protocol_switcher_.is_connected()) {
      if (auto c = api::mesh_radio::ProtocolSwitcher::connect(foundation::Deadline::immediate());
          c.has_value()) {
        protocol_switcher_ = std::move(c.value());
      }
    }
  }

  // Zero-bloat daemon refresh: reads tasks directly into `tasks_` (0 B stack) and streams compact
  // `PackageCatalogSummary` pages (`4 * <= 208 B == <= 832 B` stack, eliminating the 167.5 KB
  // stack allocation!). Propagates `tasks_` badges/residency even when `package_registry_` is offline.
  void refresh_catalog_from_daemons() noexcept {
    if (profile_client_.is_connected()) {
      if (const auto snap = profile_client_.query_active_profile(); snap.has_value()) {
        apply_local_profile_indicator(snap.value().active_profile);
      }
    }
    if (protocol_switcher_.is_connected()) {
      if (const auto radio = protocol_switcher_.radio_state_summary(); radio.has_value()) {
        active_protocol_ = radio.value().active_protocol;
        if (radio.value().region != api::mesh_radio::RadioRegionCode::Unset) {
          active_region_ = radio.value().region;
        }
        sync_status_bar_lora_pill();
      }
    }
    if (task_directory_.is_connected()) {
      if (const auto n = task_directory_.list_tasks(tasks_, false); n.has_value()) {
        task_count_ = (n.value() <= kMaxRunningTasks) ? n.value() : kMaxRunningTasks;
        task_list_model_.bind_tasks(running_tasks(), locale_);
      }
    }
    if (package_registry_.is_connected()) {
      api::application::PackageCatalogCursor cursor =
          api::application::PackageCatalogCursor::from_start();
      std::array<api::application::PackageCatalogSummary, 4U> summary_page{};
      std::size_t fetched_any = 0U;
      constexpr std::size_t kMaxPages = 12U;
      for (std::size_t pg = 0U; pg < kMaxPages && cursor.has_more(); ++pg) {
        const auto cnt = package_registry_.enumerate_catalog_summaries(
            summary_page, cursor, foundation::Deadline::immediate());
        if (!cnt.has_value() || cnt.value() == 0U) {
          break;
        }
        if (fetched_any == 0U) {
          tile_count_ = 0U;
        }
        for (std::size_t i = 0U; i < cnt.value(); ++i) {
          append_summary_tile(summary_page[i]);
        }
        fetched_any += cnt.value();
        if (tile_count_ >= kMaxInstalledCatalog) {
          break;
        }
      }
    }
    // Always propagate unread counts & residency onto `tiles_` even if `package_registry_` is offline.
    sync_task_state_onto_tiles();
    rebuild_universal_search_results(search_field_.text());
  }

  void refresh_shortcuts_for_active_mode() noexcept {
    if (runtime_ == nullptr) {
      return;
    }
    api::user_interface::ShortcutTable& table = runtime_->window().shortcuts();
    table.clear();
    const api::input::KeyModifiers sym_mod{api::input::KeyModifierFlag::Sym};
    const api::input::KeyModifiers alt_mod{api::input::KeyModifierFlag::Alt};

    (void)table.bind_chord(kActionOpenMenu, api::input::PhysicalKeyCode::M, alt_mod, "Меню",
                           "Alt+M", api::user_interface::SoftKeySlot::LeftMenu);
    (void)table.bind_chord(kActionOpenSearch, api::input::PhysicalKeyCode::F, sym_mod, "Поиск",
                           "Sym+F");
    (void)table.bind_chord(kActionOpenTaskSwitcher, api::input::PhysicalKeyCode::Tab, sym_mod,
                           "Задачи", "Sym+Tab");
    (void)table.bind_chord(kActionOpenQuickProfilePopup,
                           api::input::PhysicalKeyCode::CurrencySpeaker, sym_mod, "Профили",
                           "Sym+$");
    (void)table.bind_chord(kActionToggleRadioProtocol, api::input::PhysicalKeyCode::P, sym_mod,
                           "LoRa MC/MT", "Sym+P");

    if (mode_ == LauncherViewMode::HomeGrid) {
      (void)table.bind_single_key(kActionActivateSelected, api::input::PhysicalKeyCode::Enter,
                                  "Открыть", api::user_interface::SoftKeySlot::CenterPrimary);
      (void)table.bind_single_key(kActionOpenQuickProfilePopup,
                                  api::input::PhysicalKeyCode::CurrencySpeaker, "Профиль",
                                  api::user_interface::SoftKeySlot::RightBackOrCancel);
      // Chord `Alt+X` (and modal menu action) instead of bare `X` so `X`-hotkey apps work and
      // typing `'x'` / `'ч'` enters Universal Search cleanly!
      (void)table.bind_chord(kActionPinSelectedInFlashXip, api::input::PhysicalKeyCode::X, alt_mod,
                             "Закрепить в Flash XIP", "Alt+X");
    } else if (mode_ == LauncherViewMode::UniversalSearch) {
      (void)table.bind_chord(kActionActivateSelected, api::input::PhysicalKeyCode::Enter, alt_mod,
                             "Выбрать", "Enter",
                             api::user_interface::SoftKeySlot::CenterPrimary);
      (void)table.bind_chord(kActionBackOrHome, api::input::PhysicalKeyCode::Backspace, sym_mod,
                             "Назад", "Esc",
                             api::user_interface::SoftKeySlot::RightBackOrCancel);
    } else if (mode_ == LauncherViewMode::SymbianTaskSwitcher) {
      (void)table.bind_single_key(kActionActivateSelected, api::input::PhysicalKeyCode::Enter,
                                  "Перейти", api::user_interface::SoftKeySlot::CenterPrimary);
      (void)table.bind_chord(kActionBackOrHome, api::input::PhysicalKeyCode::Backspace, sym_mod,
                             "Домой", "Esc",
                             api::user_interface::SoftKeySlot::RightBackOrCancel);
      (void)table.bind_single_key(kActionFreezeSelectedTask, api::input::PhysicalKeyCode::F,
                                  "Свернуть в .chk");
      (void)table.bind_single_key(kActionCloseSelectedTask, api::input::PhysicalKeyCode::Backspace,
                                  "Закрыть задачу");
    }

    runtime_->window().soft_key_bar().sync_from_shortcut_table(table);
  }

  void append_direct_intent_hit(std::string_view payload, std::string_view subtitle_desc,
                                std::string_view badge) noexcept {
    if (payload.empty()) {
      return;
    }
    UniversalSearchHit hit{};
    hit.kind = SearchHitKind::DirectIntentInvocation;
    hit.relevance_score = 300U;
    (void)hit.primary_title.assign(payload);
    (void)hit.subtitle.assign(subtitle_desc);
    (void)hit.trailing_badge.assign(badge);
    (void)hit.invocation_payload.assign(payload);
    insert_ranked_hit(hit);
  }

  void execute_search_hit(std::size_t hit_index) noexcept {
    if (hit_index >= search_hit_count_) {
      return;
    }
    const UniversalSearchHit& hit = search_hits_[hit_index];
    if (!hit.enabled) {
      return;
    }
    switch (hit.kind) {
      case SearchHitKind::InstalledApplication:
      case SearchHitKind::ActiveOrCheckpointedTask:
        (void)activate_or_launch_package(hit.target_app_id.view());
        break;
      case SearchHitKind::NokiaProfileSwitch:
        (void)switch_nokia_profile(hit.target_profile);
        switch_view_mode(LauncherViewMode::HomeGrid);
        break;
      case SearchHitKind::RadioProtocolToggle:
        if (hit.target_protocol != active_protocol_) {
          (void)toggle_lora_protocol();
        }
        switch_view_mode(LauncherViewMode::HomeGrid);
        break;
      case SearchHitKind::DirectIntentInvocation:
        dispatch_direct_search_invocation(hit.invocation_payload.view(),
                                          hit.trailing_badge.view());
        break;
      case SearchHitKind::DeviceContact:
      case SearchHitKind::NoteDocument:
      case SearchHitKind::ConversationThread:
      case SearchHitKind::EmailMessage:
      case SearchHitKind::SdFileEntry:
        if (!hit.invocation_payload.empty() && invocation_client_.is_connected()) {
          const std::string_view payload = hit.invocation_payload.view();
          if (payload.starts_with("/sd/") || payload.starts_with("/flash/")) {
            dispatch_direct_search_invocation(payload, "PATH");
          } else {
            dispatch_direct_search_invocation(payload, "URI");
          }
        } else if (!hit.target_app_id.empty()) {
          (void)activate_or_launch_package(hit.target_app_id.view());
        }
        break;
    }
  }

  void reset_scratch_intent(api::application::IntentAction action) noexcept {
    scratch_intent_.~Intent();
    ::new (static_cast<void*>(&scratch_intent_)) api::application::Intent{action};
  }

  void dispatch_direct_search_invocation(std::string_view payload,
                                         std::string_view badge_tag) noexcept {
    if (!invocation_client_.is_connected() || payload.empty()) {
      return;
    }
    if (badge_tag == "SHELL") {
      reset_scratch_intent(api::application::IntentAction::RunTerminalCommand);
      if (scratch_intent_.set_parameter("command", payload).is_ok()) {
        (void)invocation_client_.invoke(scratch_intent_);
      }
      return;
    }
    if (badge_tag == "PATH") {
      if (const auto parsed = api::storage::Path::parse_normalized(payload); parsed.has_value()) {
        reset_scratch_intent(api::application::IntentAction::OpenDocument);
        scratch_intent_.set_file_path(parsed.value());
        (void)invocation_client_.invoke(scratch_intent_);
      }
      return;
    }
    if (payload.starts_with("geo:")) {
      if (const auto coord = api::application::GeoCoordinate::parse_geo_uri(payload);
          coord.has_value()) {
        reset_scratch_intent(api::application::IntentAction::ViewCoordinate);
        const auto geo_uri = coord.value().to_geo_uri();
        if (scratch_intent_.set_uri(geo_uri.view())) {
          (void)invocation_client_.invoke(scratch_intent_);
        }
      }
      return;
    }
    reset_scratch_intent(api::application::IntentAction::OpenUrl);
    if (scratch_intent_.set_uri(payload)) {
      (void)invocation_client_.invoke(scratch_intent_);
    }
  }

  [[nodiscard]] foundation::Status activate_or_launch_package(std::string_view target_app) noexcept {
    if (target_app.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    last_launched_app_id_.clear();
    (void)last_launched_app_id_.assign(target_app);
    if (task_directory_.is_connected()) {
      const auto pid_res = task_directory_.activate_or_launch(target_app);
      if (!pid_res.has_value()) {
        return pid_res.error();
      }
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] bool handle_shortcut_action(
      api::user_interface::ShortcutActionId action_id) noexcept {
    if (action_id == kActionOpenMenu) {
      if (runtime_ != nullptr) {
        runtime_->window().modal_dialog().configure_context_menu(
            "Gearbox6 Launcher", runtime_->window().shortcuts());
        runtime_->window().open_modal_dialog(0U);
      }
      return true;
    }
    if (action_id == kActionOpenSearch) {
      switch_view_mode(LauncherViewMode::UniversalSearch);
      return true;
    }
    if (action_id == kActionOpenTaskSwitcher) {
      switch_view_mode((mode_ == LauncherViewMode::SymbianTaskSwitcher)
                           ? LauncherViewMode::HomeGrid
                           : LauncherViewMode::SymbianTaskSwitcher);
      return true;
    }
    if (action_id == kActionOpenQuickProfilePopup) {
      open_quick_radio_profile_switcher();
      return true;
    }
    if (action_id == kActionToggleRadioProtocol) {
      (void)toggle_lora_protocol();
      return true;
    }
    if (action_id == kActionBackOrHome) {
      if (mode_ != LauncherViewMode::HomeGrid) {
        search_field_.set_text({});
        switch_view_mode(LauncherViewMode::HomeGrid);
        return true;
      }
      return false;
    }
    if (action_id == kActionActivateSelected) {
      if (mode_ == LauncherViewMode::HomeGrid && home_grid_.selected_index() < tile_count_) {
        (void)activate_or_launch_package(tiles_[home_grid_.selected_index()].app_id.view());
        return true;
      }
      if (mode_ == LauncherViewMode::UniversalSearch) {
        execute_search_hit(search_results_list_.selected_index());
        return true;
      }
      if (mode_ == LauncherViewMode::SymbianTaskSwitcher &&
          task_list_.selected_index() < task_count_) {
        (void)activate_or_launch_package(tasks_[task_list_.selected_index()].app_id.view());
        return true;
      }
      return false;
    }
    if (action_id == kActionFreezeSelectedTask && mode_ == LauncherViewMode::SymbianTaskSwitcher) {
      const std::size_t idx = task_list_.selected_index();
      if (idx < task_count_) {
        if (task_directory_.is_connected()) {
          (void)task_directory_.freeze_task_to_checkpoint(tasks_[idx].app_id.view());
        }
        tasks_[idx].residency = api::application::TaskResidency::CheckpointedOnSdCard;
        tasks_[idx].psram_footprint_bytes = 0U;
        sync_task_state_onto_tiles();
        task_list_.invalidate();
      }
      return true;
    }
    if (action_id == kActionCloseSelectedTask && mode_ == LauncherViewMode::SymbianTaskSwitcher) {
      const std::size_t idx = task_list_.selected_index();
      if (idx < task_count_) {
        if (task_directory_.is_connected()) {
          (void)task_directory_.close_task(
              tasks_[idx].app_id.view(),
              api::application::TaskClosePolicy::SaveCheckpointThenClose);
        }
        for (std::size_t j = idx + 1U; j < task_count_; ++j) {
          tasks_[j - 1U] = tasks_[j];
        }
        --task_count_;
        task_list_model_.bind_tasks(running_tasks(), locale_);
        task_list_.set_model(&task_list_model_);
        sync_task_state_onto_tiles();
      }
      return true;
    }
    if (action_id == kActionPinSelectedInFlashXip && mode_ == LauncherViewMode::HomeGrid) {
      const std::size_t idx = home_grid_.selected_index();
      if (idx < tile_count_) {
        const bool already_pinned =
            (tiles_[idx].xip_residency == api::application::FlashXipResidency::PinnedInFlashXip);
        if (package_registry_.is_connected()) {
          if (already_pinned) {
            (void)package_registry_.unpin_from_flash_xip(tiles_[idx].app_id.view());
          } else {
            (void)package_registry_.pin_in_flash_xip(tiles_[idx].app_id.view());
          }
        }
        tiles_[idx].xip_residency =
            already_pinned ? api::application::FlashXipResidency::CachedLruInFlash
                           : api::application::FlashXipResidency::PinnedInFlashXip;
        home_grid_.invalidate();
      }
      return true;
    }

    if (action_id == kActionSelectProfileNormal) {
      (void)switch_nokia_profile(api::power::CommunicationProfile::Normal);
      return true;
    }
    if (action_id == kActionSelectProfileSilent) {
      (void)switch_nokia_profile(api::power::CommunicationProfile::Silent);
      return true;
    }
    if (action_id == kActionSelectProfileOutdoor) {
      (void)switch_nokia_profile(api::power::CommunicationProfile::Outdoor);
      return true;
    }
    if (action_id == kActionSelectProfileEco) {
      (void)switch_nokia_profile(api::power::CommunicationProfile::Eco);
      return true;
    }
    if (action_id == kActionSelectProfileAirplane) {
      (void)switch_nokia_profile(api::power::CommunicationProfile::Airplane);
      return true;
    }
    if (action_id == kActionSilentTimedOneHour) {
      if (profile_client_.is_connected()) {
        (void)profile_client_.switch_profile_timed(api::power::CommunicationProfile::Silent,
                                                   foundation::Duration::from_seconds(3600));
      }
      apply_local_profile_indicator(api::power::CommunicationProfile::Silent);
      return true;
    }
    return false;
  }

  void apply_local_profile_indicator(api::power::CommunicationProfile prof) noexcept {
    active_profile_ = prof;
    if (runtime_ == nullptr) {
      return;
    }
    api::user_interface::StatusBarSnapshot snap = runtime_->window().status_bar().snapshot();
    snap.profile = static_cast<api::user_interface::CommunicatorProfile>(
        static_cast<std::uint8_t>(active_profile_));
    if (active_profile_ == api::power::CommunicationProfile::Airplane) {
      snap.lora_protocol = api::user_interface::ActiveLoraProtocol::Off;
      snap.wifi_state = api::user_interface::WifiBurstState::Sleeping;
    } else {
      snap.lora_protocol = (active_protocol_ == api::mesh_radio::MeshProtocolKind::MeshCore)
                               ? api::user_interface::ActiveLoraProtocol::MeshCore
                               : api::user_interface::ActiveLoraProtocol::Meshtastic;
    }
    runtime_->window().status_bar().update_snapshot(snap);
  }

  void sync_status_bar_lora_pill() noexcept {
    if (runtime_ == nullptr) {
      return;
    }
    api::user_interface::StatusBarSnapshot snap = runtime_->window().status_bar().snapshot();
    if (active_profile_ == api::power::CommunicationProfile::Airplane) {
      snap.lora_protocol = api::user_interface::ActiveLoraProtocol::Off;
    } else {
      snap.lora_protocol = (active_protocol_ == api::mesh_radio::MeshProtocolKind::MeshCore)
                               ? api::user_interface::ActiveLoraProtocol::MeshCore
                               : api::user_interface::ActiveLoraProtocol::Meshtastic;
    }
    runtime_->window().status_bar().update_snapshot(snap);
  }

  api::application::ApplicationRuntime* runtime_{nullptr};
  bool runtime_wired_{false};
  bool scan_sd_on_search_{true};
  api::application::LocaleId locale_{api::application::LocaleId::Russian};
  LauncherViewMode mode_{LauncherViewMode::HomeGrid};

  api::power::CommunicationProfile active_profile_{api::power::CommunicationProfile::Normal};
  api::mesh_radio::MeshProtocolKind active_protocol_{api::mesh_radio::MeshProtocolKind::MeshCore};
  api::mesh_radio::RadioRegionCode active_region_{api::mesh_radio::RadioRegionCode::Eu868};

  api::application::PackageRegistryClient package_registry_{};
  api::application::TaskDirectoryClient task_directory_{};
  api::application::InvocationClient invocation_client_{};
  api::power::ProfileClient profile_client_{};
  api::mesh_radio::ProtocolSwitcher protocol_switcher_{};

  std::array<LauncherGridTile, kMaxInstalledCatalog> tiles_{};
  std::size_t tile_count_{0U};

  std::array<api::application::TaskDirectoryEntry, kMaxRunningTasks> tasks_{};
  std::size_t task_count_{0U};

  std::array<UniversalSearchHit, kMaxSearchHits> search_hits_{};
  std::size_t search_hit_count_{0U};

  std::array<IndexedSearchEntry, kMaxIndexedEntries> indexed_entries_{};
  std::size_t indexed_count_{0U};

  std::array<const IUniversalSearchProvider*, kMaxSearchProviders> search_providers_{};
  std::size_t provider_count_{0U};

  LauncherHomeGridWidget home_grid_{api::user_interface::WidgetId{100U}};
  api::user_interface::Container search_container_;
  api::user_interface::TextField search_field_{api::user_interface::WidgetId{111U}};
  UniversalSearchListModel search_list_model_{};
  api::user_interface::ListView search_results_list_{api::user_interface::WidgetId{112U}};

  SymbianTaskListModel task_list_model_{};
  api::user_interface::ListView task_list_{api::user_interface::WidgetId{120U}};

  api::application::Intent scratch_intent_{};
  foundation::StaticString<31U> last_launched_app_id_{};
};

static_assert(sizeof(LauncherApplication) <= 32768U,
              "LauncherApplication must remain <= 32 KB for ESP32-S3 stack/arena safety");
static_assert(detail::utf8_match_rank("Телеграм", "теле") == 2U);
static_assert(detail::utf8_match_rank("В самолёте", "ЛЁТ") == 1U);
static_assert(detail::utf8_match_rank("В самолёте", "самолет") == 1U);
static_assert(detail::utf8_match_rank("MeshCore Radio", "core") == 1U);

}  // namespace gbx::applications::launcher
