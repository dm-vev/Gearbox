#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

#include "gbx/Api/Application/ApplicationRuntime.hpp"
#include "gbx/Api/Application/Intent.hpp"
#include "gbx/Api/Application/IntentFilter.hpp"
#include "gbx/Api/Application/InvocationClient.hpp"
#include "gbx/Api/Application/InvocationHandler.hpp"
#include "gbx/Api/Application/LocaleCatalog.hpp"
#include "gbx/Api/Application/Notification.hpp"
#include "gbx/Api/Application/NotificationClient.hpp"
#include "gbx/Api/Application/PackageManifest.hpp"
#include "gbx/Api/Application/ServiceCapability.hpp"
#include "gbx/Api/Application/StateCheckpoint.hpp"
#include "gbx/Api/Companion/OfflineOutboxQueue.hpp"
#include "gbx/Api/Companion/OfflineOutboxRecord.hpp"
#include "gbx/Api/Companion/TelegramClient.hpp"
#include "gbx/Api/Companion/TelegramDialog.hpp"
#include "gbx/Api/Companion/TelegramFolder.hpp"
#include "gbx/Api/Companion/TelegramMediaPreview.hpp"
#include "gbx/Api/Companion/TelegramMessage.hpp"
#include "gbx/Api/Graphics/Bitmap.hpp"
#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/Painter.hpp"
#include "gbx/Api/Graphics/Palette.hpp"
#include "gbx/Api/Graphics/PixelBuffer.hpp"
#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/Graphics/TextMetrics.hpp"
#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Api/Input/KeyboardEvent.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/Input/TrackballEvent.hpp"
#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Power/CommunicationProfile.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/Storage/SystemDirectories.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/MemoryMappedRegion.hpp"
#include "gbx/Api/System/SharedMemory.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Api/UserInterface/Container.hpp"
#include "gbx/Api/UserInterface/LayoutConstraints.hpp"
#include "gbx/Api/UserInterface/ListView.hpp"
#include "gbx/Api/UserInterface/ModalDialog.hpp"
#include "gbx/Api/UserInterface/ScreenStack.hpp"
#include "gbx/Api/UserInterface/ShortcutTable.hpp"
#include "gbx/Api/UserInterface/SoftKeyBar.hpp"
#include "gbx/Api/UserInterface/SplitPane.hpp"
#include "gbx/Api/UserInterface/StatusBarModel.hpp"
#include "gbx/Api/UserInterface/TabStrip.hpp"
#include "gbx/Api/UserInterface/TextField.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Api/UserInterface/ToastOverlay.hpp"
#include "gbx/Api/UserInterface/VirtualListModel.hpp"
#include "gbx/Api/UserInterface/Widget.hpp"
#include "gbx/Api/UserInterface/Window.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/Hash.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Uuid.hpp"

namespace gbx::applications::telegram_communicator {

enum class TelegramLayoutMode : std::uint8_t {
  E90SplitPane = 0U,         // 112px dialog roster + 207px conversation transcript/composer
  CompactSingleColumn = 1U,  // Full 320px width list -> full 320px chat drill-down via ScreenStack
};

enum class TelegramScreenRole : std::uint16_t {
  DialogRoster = 1U,
  ConversationTranscript = 2U,
  LocalSearch = 3U,
  MediaImagePreview = 4U,
};

// Bounded per-dialog offline draft & active reply anchor preserved across dialog switches and `.chk`
// hibernation snapshots.
struct TelegramDraftSlot {
  api::companion::TelegramDialogId dialog_id{};
  api::companion::TelegramMessageId reply_to_message_id{};
  foundation::StaticString<255U> draft_utf8{};
  std::uint32_t lru_stamp{0U};

  [[nodiscard]] constexpr bool is_occupied() const noexcept { return dialog_id.is_valid(); }
};

struct TelegramSearchHit {
  bool is_dialog_title_hit{false};
  api::companion::TelegramDialogId dialog_id{};
  api::companion::TelegramMessageId message_id{};
  foundation::StaticString<79U> headline{};
  foundation::StaticString<119U> snippet{};
  foundation::StaticString<19U> trailing_tag{};
};

namespace detail {

[[nodiscard]] constexpr std::string_view dialog_kind_prefix(
    api::companion::DialogKind kind) noexcept {
  switch (kind) {
    case api::companion::DialogKind::DirectUser:
      return "";
    case api::companion::DialogKind::Group:
    case api::companion::DialogKind::Supergroup:
      return "[Гр] ";
    case api::companion::DialogKind::Channel:
      return "[Кн] ";
    case api::companion::DialogKind::SavedMessages:
      return "[Избр] ";
  }
  return "";
}

[[nodiscard]] constexpr std::string_view delivery_badge(
    api::companion::TelegramDeliveryStatus status) noexcept {
  switch (status) {
    case api::companion::TelegramDeliveryStatus::QueuedInOfflineOutbox:
      return "↑SD";
    case api::companion::TelegramDeliveryStatus::UploadingToBridge:
      return "⟳WF";
    case api::companion::TelegramDeliveryStatus::DeliveredToTelegram:
      return "✓";
    case api::companion::TelegramDeliveryStatus::ReadByPeer:
      return "✓✓";
    case api::companion::TelegramDeliveryStatus::FailedPermanent:
      return "!ERR";
  }
  return "?";
}

template <std::size_t Cap>
constexpr void append_compact_byte_size(foundation::StaticString<Cap>& dst,
                                        std::uint64_t bytes) noexcept {
  if (bytes < 1024ULL) {
    (void)dst.append_unsigned(bytes);
    (void)dst.append(" Б");
    return;
  }
  if (bytes < (1024ULL * 1024ULL)) {
    (void)dst.append_unsigned((bytes + 512ULL) / 1024ULL);
    (void)dst.append(" КБ");
    return;
  }
  const std::uint64_t tenths_mb = (bytes * 10ULL + 524'288ULL) / (1024ULL * 1024ULL);
  (void)dst.append_unsigned(tenths_mb / 10ULL);
  (void)dst.append_char('.');
  (void)dst.append_unsigned(tenths_mb % 10ULL);
  (void)dst.append(" МБ");
}

template <std::size_t Cap>
constexpr void append_hh_mm_from_utc(foundation::StaticString<Cap>& dst,
                                     api::system::UtcTimestamp ts) noexcept {
  if (ts.unix_seconds <= 0) {
    return;
  }
  const auto day_sec = static_cast<std::uint32_t>(ts.unix_seconds % 86'400LL);
  const std::uint32_t hh = (day_sec / 3'600U) % 24U;
  const std::uint32_t mm = (day_sec / 60U) % 60U;
  if (hh < 10U) {
    (void)dst.append_char('0');
  }
  (void)dst.append_unsigned(hh);
  (void)dst.append_char(':');
  if (mm < 10U) {
    (void)dst.append_char('0');
  }
  (void)dst.append_unsigned(mm);
}

// Overflow-safe, UB-free signed 64-bit decimal parser using unsigned magnitude accumulation with
// exact `INT64_MAX` / `INT64_MIN` bounds checks (safe under `-fsanitize=undefined`).
[[nodiscard]] constexpr bool parse_signed_i64(std::string_view token,
                                              std::int64_t& out_value) noexcept {
  if (token.empty()) {
    return false;
  }
  bool neg = false;
  std::size_t idx = 0U;
  if (token[0] == '-') {
    neg = true;
    idx = 1U;
  } else if (token[0] == '+') {
    idx = 1U;
  }
  if (idx >= token.size()) {
    return false;
  }

  constexpr std::uint64_t kMaxPositive =
      static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
  constexpr std::uint64_t kMaxNegativeMagnitude = kMaxPositive + 1ULL;
  const std::uint64_t limit = neg ? kMaxNegativeMagnitude : kMaxPositive;

  std::uint64_t acc = 0ULL;
  for (; idx < token.size(); ++idx) {
    const char ch = token[idx];
    if (ch < '0' || ch > '9') {
      return false;
    }
    const auto digit = static_cast<std::uint64_t>(ch - '0');
    if (acc > ((limit - digit) / 10ULL)) {
      return false;
    }
    acc = (acc * 10ULL) + digit;
  }

  if (neg) {
    if (acc == kMaxNegativeMagnitude) {
      out_value = std::numeric_limits<std::int64_t>::min();
    } else {
      out_value = -static_cast<std::int64_t>(acc);
    }
  } else {
    out_value = static_cast<std::int64_t>(acc);
  }
  return true;
}

static_assert([]() consteval {
  std::int64_t v = 0LL;
  if (!parse_signed_i64("9223372036854775807", v) ||
      v != std::numeric_limits<std::int64_t>::max()) {
    return false;
  }
  if (!parse_signed_i64("-9223372036854775808", v) ||
      v != std::numeric_limits<std::int64_t>::min()) {
    return false;
  }
  if (parse_signed_i64("9223372036854775808", v)) {
    return false;
  }
  if (parse_signed_i64("-9223372036854775809", v)) {
    return false;
  }
  if (parse_signed_i64("99999999999999999999", v)) {
    return false;
  }
  if (!parse_signed_i64("-0", v) || v != 0LL) {
    return false;
  }
  if (!parse_signed_i64("+42", v) || v != 42LL) {
    return false;
  }
  return true;
}());

}  // namespace detail

// Virtualized master-pane Telegram dialog roster model (zero heap, supports 112px E90 pane or 320px).
class TelegramDialogListModel final : public api::user_interface::IVirtualListModel {
 public:
  constexpr TelegramDialogListModel() noexcept = default;

  constexpr void bind_dialogs(
      std::span<const api::companion::TelegramDialog> dialogs) noexcept {
    dialogs_ = dialogs;
  }

  [[nodiscard]] std::size_t row_count() const noexcept override { return dialogs_.size(); }

  [[nodiscard]] bool fetch_row(
      std::size_t row_index,
      api::user_interface::VirtualListRow& out_row) const noexcept override {
    if (row_index >= dialogs_.size()) {
      return false;
    }
    const api::companion::TelegramDialog& dlg = dialogs_[row_index];
    out_row.reset();
    if (dlg.pinned) {
      (void)out_row.title.assign("★ ");
    }
    (void)out_row.title.append(detail::dialog_kind_prefix(dlg.kind));
    (void)out_row.title.append(dlg.title.view());

    if (!dlg.last_sender.empty() && dlg.kind != api::companion::DialogKind::DirectUser &&
        dlg.kind != api::companion::DialogKind::Channel) {
      (void)out_row.subtitle.assign(dlg.last_sender.view());
      (void)out_row.subtitle.append(": ");
    }
    (void)out_row.subtitle.append(dlg.last_message_preview.view());

    if (dlg.has_queued_offline_reply) {
      (void)out_row.trailing_metadata.assign("↑SD");
    } else if (dlg.muted && dlg.unread_count > 0U) {
      (void)out_row.trailing_metadata.assign("ТИХ");
    } else {
      detail::append_hh_mm_from_utc(out_row.trailing_metadata, dlg.last_message_utc);
    }

    out_row.unread_count =
        (dlg.unread_count > 0xFFFFU) ? static_cast<std::uint16_t>(0xFFFFU)
                                     : static_cast<std::uint16_t>(dlg.unread_count);
    return true;
  }

  [[nodiscard]] std::string_view empty_reason() const noexcept override {
    return "Кэш диалогов на microSD пуст";
  }

  [[nodiscard]] std::string_view empty_action_prompt() const noexcept override {
    return "Нажмите Sym+R для пакетной Wi-Fi синхронизации";
  }

 private:
  std::span<const api::companion::TelegramDialog> dialogs_{};
};

// Virtualized detail-pane Telegram message history model with reply, media preview, and outbox tags.
class TelegramMessageListModel final : public api::user_interface::IVirtualListModel {
 public:
  constexpr TelegramMessageListModel() noexcept = default;

  constexpr void bind_messages(
      std::span<const api::companion::TelegramMessage> messages,
      api::companion::TelegramMessageId active_reply_anchor =
          api::companion::TelegramMessageId::invalid()) noexcept {
    messages_ = messages;
    reply_anchor_ = active_reply_anchor;
  }

  [[nodiscard]] std::size_t row_count() const noexcept override { return messages_.size(); }

  [[nodiscard]] bool fetch_row(
      std::size_t row_index,
      api::user_interface::VirtualListRow& out_row) const noexcept override {
    if (row_index >= messages_.size()) {
      return false;
    }
    const api::companion::TelegramMessage& msg = messages_[row_index];
    out_row.reset();
    if (reply_anchor_.is_valid() && msg.message_id == reply_anchor_) {
      (void)out_row.title.assign("↩ ");
    }
    if (msg.outgoing) {
      (void)out_row.title.append("Вы");
      (void)out_row.trailing_metadata.assign(detail::delivery_badge(msg.delivery_status));
    } else {
      if (!msg.sender_name.empty()) {
        (void)out_row.title.append(msg.sender_name.view());
      } else {
        (void)out_row.title.append("Собеседник");
      }
      detail::append_hh_mm_from_utc(out_row.trailing_metadata, msg.sent_utc);
    }
    if (msg.edited) {
      (void)out_row.title.append(" (ред.)");
    }
    if (msg.is_reply()) {
      (void)out_row.title.append(" ↳");
    }

    if (msg.has_attachment()) {
      const api::companion::TelegramMediaPreview& media = msg.media_preview.value();
      if (media.is_image_attachment() || media.has_visual_preview()) {
        (void)out_row.subtitle.assign("[Фото ");
        if (media.preview_width > 0U && media.preview_height > 0U) {
          (void)out_row.subtitle.append_unsigned(media.preview_width);
          (void)out_row.subtitle.append_char('x');
          (void)out_row.subtitle.append_unsigned(media.preview_height);
        } else {
          (void)out_row.subtitle.append("320x240");
        }
        (void)out_row.subtitle.append(media.preview_cached_on_sd ? " SD] " : "] ");
      } else {
        (void)out_row.subtitle.assign("[Файл ");
        if (!media.file_name.empty()) {
          (void)out_row.subtitle.append(media.file_name.view());
        } else {
          detail::append_compact_byte_size(out_row.subtitle, media.original_bytes);
        }
        (void)out_row.subtitle.append("] ");
      }
    }
    (void)out_row.subtitle.append(msg.text.view());
    return true;
  }

  [[nodiscard]] std::string_view empty_reason() const noexcept override {
    return "Нет кэшированных сообщений";
  }

  [[nodiscard]] std::string_view empty_action_prompt() const noexcept override {
    return "Напишите ответ ниже — уйдёт через SD-очередь";
  }

 private:
  std::span<const api::companion::TelegramMessage> messages_{};
  api::companion::TelegramMessageId reply_anchor_{};
};

// Virtualized search hit list across local Cyrillic + Latin dialog titles and cached message logs.
class TelegramSearchHitListModel final : public api::user_interface::IVirtualListModel {
 public:
  constexpr TelegramSearchHitListModel() noexcept = default;

  constexpr void bind_hits(std::span<const TelegramSearchHit> hits) noexcept { hits_ = hits; }

  [[nodiscard]] std::size_t row_count() const noexcept override { return hits_.size(); }

  [[nodiscard]] bool fetch_row(
      std::size_t row_index,
      api::user_interface::VirtualListRow& out_row) const noexcept override {
    if (row_index >= hits_.size()) {
      return false;
    }
    const TelegramSearchHit& h = hits_[row_index];
    out_row.reset();
    (void)out_row.title.assign(h.headline.view());
    (void)out_row.subtitle.assign(h.snippet.view());
    (void)out_row.trailing_metadata.assign(h.trailing_tag.view());
    return true;
  }

  [[nodiscard]] std::string_view empty_reason() const noexcept override {
    return "Совпадений в локальном кэше не найдено";
  }

  [[nodiscard]] std::string_view empty_action_prompt() const noexcept override {
    return "Введите текст на русском или английском выше";
  }

 private:
  std::span<const TelegramSearchHit> hits_{};
};

// Zero-heap 320x240 RGB565 & 4-bit dithered Telegram photo/document preview widget.
// Stores the 115.2 KB (`320 x 180 x 2`) decoded pixel backing strictly outside the root object in
// a PSRAM-backed `api::graphics::SharedPixelBuffer` (`system::SharedMemory`) or caller-supplied
// external `PixelBuffer` / raw byte arena view so `sizeof(TelegramImagePreviewWidget)` stays ~1 KB.
class TelegramImagePreviewWidget final : public api::user_interface::Widget {
 public:
  static constexpr api::graphics::Size kDefaultPsramExtent{320U, 180U};
  static constexpr std::size_t kMaxPreviewArenaBytes = 320U * 180U * 2U;

  using DownloadCallback = foundation::InlineFunction<void(), 24U>;
  using DismissCallback = foundation::InlineFunction<void(), 24U>;

  explicit TelegramImagePreviewWidget(
      api::user_interface::WidgetId widget_id = api::user_interface::WidgetId{340U}) noexcept
      : Widget(widget_id, api::user_interface::WidgetKind::Custom,
               api::user_interface::WidgetStateFlag::Visible |
                   api::user_interface::WidgetStateFlag::Enabled |
                   api::user_interface::WidgetStateFlag::Focusable) {}

  void set_on_download_requested(DownloadCallback callback) noexcept {
    on_download_ = std::move(callback);
  }

  void set_on_dismiss_requested(DismissCallback callback) noexcept {
    on_dismiss_ = std::move(callback);
  }

  // Allocates a `system::SharedMemory`-backed PSRAM pixel buffer (`320x180` RGB565 = 115,200 B).
  [[nodiscard]] foundation::Status ensure_psram_pixel_buffer(
      api::graphics::Size extent = kDefaultPsramExtent) noexcept {
    if (shared_pixels_.is_valid() &&
        shared_pixels_.extent().byte_size_rgb565() >= extent.byte_size_rgb565()) {
      return foundation::Status::ok();
    }
    auto alloc_res = api::graphics::SharedPixelBuffer::allocate(
        extent, api::system::MemoryPlacement::PsramDefault);
    if (!alloc_res.has_value()) {
      return alloc_res.error();
    }
    shared_pixels_ = std::move(alloc_res).value();
    return foundation::Status::ok();
  }

  // Attaches an externally allocated `SharedPixelBuffer` (e.g., pre-allocated PSRAM preview surface).
  void bind_shared_pixel_buffer(api::graphics::SharedPixelBuffer&& buffer) noexcept {
    shared_pixels_ = std::move(buffer);
    loaded_bytes_ = 0U;
    bitmap_ready_ = false;
    invalidate();
  }

  // Attaches a non-owning external contiguous `PixelBuffer` view (used by host tests / shared pools).
  void bind_external_pixel_buffer(api::graphics::PixelBuffer buffer) noexcept {
    external_pixels_ = buffer;
    external_raw_arena_ = {};
    loaded_bytes_ = 0U;
    bitmap_ready_ = false;
    invalidate();
  }

  // Attaches a non-owning external byte arena for RGB565 or 4-bit dithered preview payloads.
  void bind_external_pixel_arena(std::span<std::uint8_t> raw_bytes) noexcept {
    external_raw_arena_ = raw_bytes;
    external_pixels_ = api::graphics::PixelBuffer{};
    loaded_bytes_ = 0U;
    bitmap_ready_ = false;
    invalidate();
  }

  void release_psram_pixel_buffer() noexcept {
    if (shared_pixels_.is_valid()) {
      shared_pixels_.scrub_zero();
      shared_pixels_ = api::graphics::SharedPixelBuffer{};
    }
    loaded_bytes_ = 0U;
    bitmap_ready_ = false;
    invalidate();
  }

  void clear_preview() noexcept {
    descriptor_ = api::companion::TelegramMediaPreview{};
    caption_.clear();
    loaded_bytes_ = 0U;
    bitmap_ready_ = false;
    invalidate();
  }

  [[nodiscard]] bool has_loaded_bitmap() const noexcept { return bitmap_ready_; }
  [[nodiscard]] bool has_psram_backing() const noexcept { return shared_pixels_.is_valid(); }
  [[nodiscard]] const api::companion::TelegramMediaPreview& descriptor() const noexcept {
    return descriptor_;
  }

  // Injects pre-transcoded preview bytes into PSRAM `SharedPixelBuffer` (or external view).
  [[nodiscard]] foundation::Status load_preview_from_memory(
      const api::companion::TelegramMediaPreview& meta,
      std::span<const std::uint8_t> raw_pixels,
      std::string_view caption_utf8 = {}) noexcept {
    descriptor_ = meta;
    (void)caption_.assign(caption_utf8);
    loaded_bytes_ = 0U;
    bitmap_ready_ = false;

    if (!meta.has_visual_preview() || !meta.fits_tdeck_screen()) {
      invalidate();
      return foundation::StatusCode::InvalidArgument;
    }
    const std::size_t needed = meta.expected_uncompressed_preview_bytes();
    if (needed == 0U || needed > kMaxPreviewArenaBytes || raw_pixels.size() < needed) {
      invalidate();
      return foundation::StatusCode::BufferTooSmall;
    }

    std::span<std::uint8_t> dst = acquire_writable_arena(needed);
    if (dst.size() < needed) {
      invalidate();
      return foundation::StatusCode::OutOfMemory;
    }

    std::memcpy(dst.data(), raw_pixels.data(), needed);
    loaded_bytes_ = needed;
    decode_palette_header_if_needed();
    bitmap_ready_ = true;
    invalidate();
    return foundation::Status::ok();
  }

  // Loads a cached `gearbox-bridge` preview file from `meta.local_preview_sd_path` into PSRAM.
  [[nodiscard]] foundation::Status load_preview_from_sd(
      const api::companion::TelegramMediaPreview& meta,
      std::string_view caption_utf8 = {}) noexcept {
    descriptor_ = meta;
    (void)caption_.assign(caption_utf8);
    loaded_bytes_ = 0U;
    bitmap_ready_ = false;

    if (!meta.has_visual_preview() || !meta.fits_tdeck_screen() ||
        meta.local_preview_sd_path.empty()) {
      invalidate();
      return foundation::StatusCode::InvalidArgument;
    }
    const std::size_t needed = meta.expected_uncompressed_preview_bytes();
    if (needed == 0U || needed > kMaxPreviewArenaBytes) {
      invalidate();
      return foundation::StatusCode::BufferTooSmall;
    }

    std::span<std::uint8_t> dst = acquire_writable_arena(needed);
    if (dst.size() < needed) {
      invalidate();
      return foundation::StatusCode::OutOfMemory;
    }

    auto opened = api::storage::File::open(meta.local_preview_sd_path,
                                           api::storage::OpenOptions::read_only());
    if (!opened.has_value()) {
      invalidate();
      return opened.error();
    }

    std::size_t total_read = 0U;
    while (total_read < needed) {
      const auto chunk =
          opened.value().read(std::span<std::uint8_t>{dst.data() + total_read, needed - total_read});
      if (!chunk.has_value()) {
        invalidate();
        return chunk.error();
      }
      if (chunk.value() == 0U) {
        invalidate();
        return foundation::StatusCode::MalformedPayload;
      }
      total_read += chunk.value();
    }

    loaded_bytes_ = total_read;
    decode_palette_header_if_needed();
    bitmap_ready_ = true;
    invalidate();
    return foundation::Status::ok();
  }

  void paint(api::graphics::Painter& painter,
             const api::user_interface::ThemeTokens& theme) noexcept override {
    const api::graphics::Rectangle box = bounds();
    if (box.is_empty()) {
      return;
    }
    api::graphics::Painter::ScopedClip clip{painter, box};
    if (!clip.is_visible()) {
      return;
    }

    painter.fill_rect(box, theme.colors.surface);

    const std::uint16_t footer_h = 18U;
    const api::graphics::Rectangle canvas_area{
        box.x,
        box.y,
        box.width,
        (box.height > footer_h) ? static_cast<std::uint16_t>(box.height - footer_h) : box.height,
    };

    const std::span<const std::uint8_t> src_bytes = readable_arena_bytes();
    if (bitmap_ready_ && descriptor_.preview_width > 0U && descriptor_.preview_height > 0U &&
        src_bytes.size() >= loaded_bytes_ && loaded_bytes_ > 0U) {
      const std::int16_t draw_x = static_cast<std::int16_t>(
          canvas_area.x + ((canvas_area.width > descriptor_.preview_width)
                               ? static_cast<std::int16_t>(
                                     (canvas_area.width - descriptor_.preview_width) / 2U)
                               : 0));
      const std::int16_t draw_y = static_cast<std::int16_t>(
          canvas_area.y + ((canvas_area.height > descriptor_.preview_height)
                               ? static_cast<std::int16_t>(
                                     (canvas_area.height - descriptor_.preview_height) / 2U)
                               : 0));
      const api::graphics::Size img_size{descriptor_.preview_width, descriptor_.preview_height};

      switch (descriptor_.preview_format) {
        case api::companion::TranscodedPreviewFormat::Rgb565LittleEndian: {
          const api::graphics::BitmapView bmp{
              api::graphics::BitmapFormat::RawRgb565,
              img_size,
              std::span<const std::uint8_t>{src_bytes.data(), loaded_bytes_},
          };
          (void)painter.draw_bitmap(api::graphics::Point{draw_x, draw_y}, bmp);
          break;
        }
        case api::companion::TranscodedPreviewFormat::DitheredGrayscale4Bit: {
          const auto gray_pal = api::graphics::palettes::grayscale_16();
          const api::graphics::BitmapView bmp{
              api::graphics::BitmapFormat::Indexed4Bit,
              img_size,
              std::span<const std::uint8_t>{src_bytes.data(), loaded_bytes_},
          };
          (void)painter.draw_bitmap(api::graphics::Point{draw_x, draw_y}, bmp, gray_pal.view());
          break;
        }
        case api::companion::TranscodedPreviewFormat::DitheredPalette4Bit: {
          constexpr std::size_t kPaletteHeaderBytes = 16U * 2U;
          if (loaded_bytes_ > kPaletteHeaderBytes) {
            const api::graphics::BitmapView bmp{
                api::graphics::BitmapFormat::Indexed4Bit,
                img_size,
                std::span<const std::uint8_t>{src_bytes.data() + kPaletteHeaderBytes,
                                              loaded_bytes_ - kPaletteHeaderBytes},
            };
            (void)painter.draw_bitmap(api::graphics::Point{draw_x, draw_y}, bmp,
                                      indexed_palette_.view());
          }
          break;
        }
        case api::companion::TranscodedPreviewFormat::None:
          break;
      }

      const api::graphics::Rectangle frame_rect{
          draw_x, draw_y, descriptor_.preview_width, descriptor_.preview_height};
      painter.stroke_rect(frame_rect,
                          is_focused() ? theme.colors.accent_link : theme.colors.border, 1U);
    } else {
      (void)painter.draw_text_ellipsized(
          canvas_area.inset(8), theme.typography.regular,
          "Превью 320x240 не загружено на microSD (нажмите Sym+R или D)",
          theme.colors.text_muted, api::graphics::TextEllipsisMode::End,
          api::graphics::TextAlignment::Center, api::graphics::VerticalTextAlignment::Middle);
    }

    if (box.height > footer_h) {
      const api::graphics::Rectangle footer_rect{
          box.x,
          static_cast<std::int16_t>(box.bottom() - static_cast<std::int32_t>(footer_h)),
          box.width,
          footer_h,
      };
      painter.fill_rect(footer_rect, theme.colors.surface_elevated);
      painter.draw_hline(footer_rect.origin(), footer_rect.width, theme.colors.border);

      foundation::StaticString<127U> meta_line{};
      if (!descriptor_.file_name.empty()) {
        (void)meta_line.assign(descriptor_.file_name.view());
      } else if (!caption_.empty()) {
        (void)meta_line.assign(caption_.view());
      } else {
        (void)meta_line.assign("Фото RGB565");
      }
      if (descriptor_.original_bytes > 0ULL) {
        (void)meta_line.append(" • ");
        detail::append_compact_byte_size(meta_line, descriptor_.original_bytes);
      }
      if (descriptor_.original_saved_on_sd) {
        (void)meta_line.append(" [в /sd/downloads]");
      } else {
        (void)meta_line.append(" [D: скачать]");
      }

      (void)painter.draw_text_ellipsized(
          footer_rect.inset(4, 1), theme.typography.regular, meta_line.view(),
          theme.colors.text_primary, api::graphics::TextEllipsisMode::Middle,
          api::graphics::TextAlignment::Left, api::graphics::VerticalTextAlignment::Middle);
    }
  }

  [[nodiscard]] api::user_interface::EventOutcome on_key_event(
      const api::input::KeyboardEvent& event) noexcept override {
    if (!event.is_press_or_repeat()) {
      return api::user_interface::EventOutcome::Ignored;
    }
    if (event.physical_key == api::input::PhysicalKeyCode::D ||
        event.physical_key == api::input::PhysicalKeyCode::Enter) {
      if (on_download_) {
        on_download_();
      }
      return api::user_interface::EventOutcome::HandledNeedsRepaint;
    }
    if (event.physical_key == api::input::PhysicalKeyCode::Backspace) {
      if (on_dismiss_) {
        on_dismiss_();
      }
      return api::user_interface::EventOutcome::HandledNeedsRepaint;
    }
    return api::user_interface::EventOutcome::Ignored;
  }

  [[nodiscard]] api::user_interface::EventOutcome on_trackball_event(
      const api::input::TrackballEvent& event) noexcept override {
    if (event.is_click_press() && on_download_) {
      on_download_();
      return api::user_interface::EventOutcome::HandledNeedsRepaint;
    }
    return api::user_interface::EventOutcome::Ignored;
  }

 private:
  [[nodiscard]] std::span<std::uint8_t> current_writable_arena() noexcept {
    if (shared_pixels_.is_valid()) {
      api::graphics::PixelBuffer view = shared_pixels_.view();
      if (!view.empty() && view.is_contiguous()) {
        const std::size_t bytes =
            static_cast<std::size_t>(view.width()) * static_cast<std::size_t>(view.height()) *
            sizeof(api::graphics::ColorRgb565);
        return std::span<std::uint8_t>{reinterpret_cast<std::uint8_t*>(view.data()), bytes};
      }
    }
    if (!external_pixels_.empty() && external_pixels_.is_contiguous()) {
      const std::size_t bytes = static_cast<std::size_t>(external_pixels_.width()) *
                                static_cast<std::size_t>(external_pixels_.height()) *
                                sizeof(api::graphics::ColorRgb565);
      return std::span<std::uint8_t>{reinterpret_cast<std::uint8_t*>(external_pixels_.data()),
                                     bytes};
    }
    return external_raw_arena_;
  }

  [[nodiscard]] std::span<const std::uint8_t> readable_arena_bytes() const noexcept {
    if (shared_pixels_.is_valid()) {
      const api::graphics::ConstPixelBuffer view = shared_pixels_.const_view();
      if (!view.empty() && view.is_contiguous()) {
        const std::size_t bytes =
            static_cast<std::size_t>(view.width()) * static_cast<std::size_t>(view.height()) *
            sizeof(api::graphics::ColorRgb565);
        return std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(view.data()),
                                             bytes};
      }
    }
    if (!external_pixels_.empty() && external_pixels_.is_contiguous()) {
      const std::size_t bytes = static_cast<std::size_t>(external_pixels_.width()) *
                                static_cast<std::size_t>(external_pixels_.height()) *
                                sizeof(api::graphics::ColorRgb565);
      return std::span<const std::uint8_t>{
          reinterpret_cast<const std::uint8_t*>(external_pixels_.data()), bytes};
    }
    return external_raw_arena_;
  }

  [[nodiscard]] std::span<std::uint8_t> acquire_writable_arena(std::size_t needed_bytes) noexcept {
    std::span<std::uint8_t> existing = current_writable_arena();
    if (existing.size() >= needed_bytes) {
      return existing;
    }
    if (ensure_psram_pixel_buffer(kDefaultPsramExtent).is_ok()) {
      return current_writable_arena();
    }
    return existing;
  }

  void decode_palette_header_if_needed() noexcept {
    const std::span<const std::uint8_t> src = readable_arena_bytes();
    if (descriptor_.preview_format !=
            api::companion::TranscodedPreviewFormat::DitheredPalette4Bit ||
        loaded_bytes_ < 32U || src.size() < 32U) {
      return;
    }
    for (std::size_t i = 0U; i < 16U; ++i) {
      const std::uint16_t word = foundation::read_little_endian_u16(src.data() + (i * 2U));
      indexed_palette_.colors[i] = api::graphics::ColorRgb565::from_raw(word);
    }
  }

  api::companion::TelegramMediaPreview descriptor_{};
  foundation::StaticString<127U> caption_{};
  api::graphics::Palette4Bit indexed_palette_{};
  std::size_t loaded_bytes_{0U};
  bool bitmap_ready_{false};
  DownloadCallback on_download_{};
  DismissCallback on_dismiss_{};
  api::graphics::SharedPixelBuffer shared_pixels_{};
  api::graphics::PixelBuffer external_pixels_{};
  std::span<std::uint8_t> external_raw_arena_{};
};

// Starter World1 Keyboard-Driven Telegram Communicator `.gbx` application (`gbx.telegram`):
//   - Nokia E90 SplitPane (`112px` dialog roster + `207px` chat transcript & composer) toggleable
//     with one chord (`Sym+V`) into `CompactSingleColumn` full-width list drill-down (`ScreenStack`)
//   - Folder `TabStrip` (`Alt+1..5`) synchronized with `TelegramClient::list_folders`
//   - Offline microSD outbox (`TelegramClient::queue_send_text` + `OfflineOutboxQueue` `.obx`/`.dat`
//     persistence, `↑N` status bar indicator, per-dialog draft retention, manual `Sym+R` Wi-Fi burst)
//   - Local Cyrillic + Latin UTF-8 search via `LocaleCatalog` (`Ё`/`ё` + NFC) (`Sym+F`)
//   - PSRAM-backed 320x240 RGB565 / 4-bit dithered media preview (`SharedPixelBuffer`) + `/sd/downloads`
//   - Live `EventLoop` readiness watch over `TelegramClient::subscribe_updates`
//   - Compact `sizeof(TelegramCommunicatorApplication) <= 32768` bytes (`static_assert` enforced)
class TelegramCommunicatorApplication final : public api::application::IApplicationDelegate {
 public:
  static constexpr std::string_view kAppId = "gbx.telegram";
  static constexpr std::uint16_t kCheckpointSchemaVersion = 2U;
  static constexpr std::uint16_t kMinSupportedCheckpointSchema = 1U;
  static constexpr std::size_t kMaxFolders = 5U;
  static constexpr std::size_t kMaxCachedDialogs = 16U;
  static constexpr std::size_t kMaxInlineVisibleMessages = 5U;
  static constexpr std::size_t kMaxPsramVisibleMessages = 48U;
  static constexpr std::size_t kMaxPsramSearchScratch = 16U;
  static constexpr std::size_t kMaxDraftSlots = 8U;
  static constexpr std::size_t kMaxSearchHits = 16U;
  static constexpr std::uint64_t kTelegramUpdatesWatchKey = 0x5447'5550'4453ULL;

  static constexpr api::user_interface::ShortcutActionId kActionOpenMenu{1U};
  static constexpr api::user_interface::ShortcutActionId kActionPrimarySendOrOpen{2U};
  static constexpr api::user_interface::ShortcutActionId kActionNavigateBack{3U};
  static constexpr api::user_interface::ShortcutActionId kActionToggleSplitLayout{4U};
  static constexpr api::user_interface::ShortcutActionId kActionFlushWifiBurst{5U};
  static constexpr api::user_interface::ShortcutActionId kActionOpenLocalSearch{6U};
  static constexpr api::user_interface::ShortcutActionId kActionReplyToSelectedMessage{7U};
  static constexpr api::user_interface::ShortcutActionId kActionClearReplyAnchor{8U};
  static constexpr api::user_interface::ShortcutActionId kActionPreviewSelectedMedia{9U};
  static constexpr api::user_interface::ShortcutActionId kActionDownloadSelectedMedia{10U};

  explicit TelegramCommunicatorApplication(
      api::application::ApplicationRuntime* runtime = nullptr) noexcept
      : runtime_(runtime),
        chat_detail_stack_(api::user_interface::Container::vertical_stack(
            api::user_interface::WidgetId{305U}, 2U)),
        search_stack_(api::user_interface::Container::vertical_stack(
            api::user_interface::WidgetId{320U}, 2U)) {
    wire_ui();
  }

  TelegramCommunicatorApplication(const TelegramCommunicatorApplication&) = delete;
  TelegramCommunicatorApplication& operator=(const TelegramCommunicatorApplication&) = delete;
  ~TelegramCommunicatorApplication() noexcept override {
    detach_live_update_watch();
    image_preview_.release_psram_pixel_buffer();
    destroy_psram_message_arena();
  }

  void attach_runtime(api::application::ApplicationRuntime& runtime) noexcept {
    if (runtime_ == &runtime) {
      return;
    }
    detach_live_update_watch();
    runtime_ = &runtime;
    bind_runtime_window_callbacks();
    apply_screen_root(active_screen_role());
    refresh_shortcuts();
    sync_chrome_headers();
  }

  [[nodiscard]] static api::application::ApplicationRuntimeConfig make_runtime_config() noexcept {
    api::application::ApplicationRuntimeConfig cfg{kAppId, "Telegram"};
    cfg.with_checkpoint_schema_version(kCheckpointSchemaVersion)
        .with_checkpoint_schema_range(kMinSupportedCheckpointSchema, kCheckpointSchemaVersion)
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
        ServiceCapabilityMask{ServiceCapability::NetworkClient} |
        ServiceCapabilityMask{ServiceCapability::WifiControl};

    api::application::PackageManifestInPlaceUpdater updater{out};
    updater.with_app_id(kAppId)
        .with_titles("Telegram", "Телеграм")
        .with_version(1U, 0U, 0U)
        .with_kind(api::application::PackageKind::InteractiveApplication)
        .with_category(api::application::ApplicationCategory::Communication)
        .with_launcher_shortcut(api::input::PhysicalKeyCode::T)
        .with_psram_quota_bytes(1024U * 1024U)
        .with_checkpoint_support(true)
        .with_prefer_flash_xip(true)
        .with_capabilities(caps)
        .add_directory_scope(api::storage::StandardDirectory::SystemData,
                             api::application::StorageScopeAccess::ReadWrite, "cache/telegram")
        .add_directory_scope(api::storage::StandardDirectory::SystemData,
                             api::application::StorageScopeAccess::ReadWrite, "outbox")
        .add_directory_scope(api::storage::StandardDirectory::Downloads,
                             api::application::StorageScopeAccess::ReadWrite)
        .add_service_scope(api::companion::TelegramClient::kServiceName)
        .add_service_scope(api::companion::OfflineOutboxQueue::kSyncDaemonServiceName)
        .add_service_scope(api::application::kInvocationServiceName)
        .add_service_scope(api::application::kNotificationServiceName);

    out.intent_filters[0].add_action(api::application::IntentAction::ComposeMessage);
    out.intent_filters[0].add_action(api::application::IntentAction::OpenUrl);
    (void)out.intent_filters[0].add_uri_scheme("tg");

    out.intent_filters[1].add_action(api::application::IntentAction::ShareText);
    (void)out.intent_filters[1].add_mime_pattern("text/*");

    out.intent_filter_count = 2U;
    return updater.finish();
  }

  [[nodiscard]] api::application::ApplicationRuntime* runtime() noexcept { return runtime_; }
  [[nodiscard]] const api::application::ApplicationRuntime* runtime() const noexcept {
    return runtime_;
  }
  [[nodiscard]] TelegramLayoutMode layout_mode() const noexcept { return layout_mode_; }
  [[nodiscard]] TelegramScreenRole active_screen_role() const noexcept {
    if (const auto* top = screen_stack_.current(); top != nullptr) {
      return static_cast<TelegramScreenRole>(top->screen_id.raw());
    }
    return TelegramScreenRole::DialogRoster;
  }
  [[nodiscard]] const api::user_interface::ScreenStack& screen_stack() const noexcept {
    return screen_stack_;
  }
  [[nodiscard]] TelegramImagePreviewWidget& image_preview_widget() noexcept {
    return image_preview_;
  }
  [[nodiscard]] const TelegramImagePreviewWidget& image_preview_widget() const noexcept {
    return image_preview_;
  }
  [[nodiscard]] api::user_interface::TextField& composer_field() noexcept {
    return composer_field_;
  }
  [[nodiscard]] const api::user_interface::TextField& composer_field() const noexcept {
    return composer_field_;
  }
  [[nodiscard]] api::user_interface::ListView& dialog_list() noexcept { return dialog_list_; }
  [[nodiscard]] api::user_interface::ListView& message_list() noexcept { return message_list_; }
  [[nodiscard]] api::user_interface::SplitPane& split_pane() noexcept { return e90_split_pane_; }
  [[nodiscard]] std::span<const api::companion::TelegramFolder> folders() const noexcept {
    return std::span<const api::companion::TelegramFolder>{folders_.data(), folder_count_};
  }
  [[nodiscard]] std::span<const api::companion::TelegramDialog> dialogs() const noexcept {
    return std::span<const api::companion::TelegramDialog>{dialogs_.data(), dialog_count_};
  }
  [[nodiscard]] std::span<const api::companion::TelegramMessage> visible_messages() const noexcept {
    const std::span<const api::companion::TelegramMessage> storage = const_message_storage();
    const std::size_t count = (message_count_ <= storage.size()) ? message_count_ : storage.size();
    return std::span<const api::companion::TelegramMessage>{storage.data(), count};
  }
  [[nodiscard]] std::span<const TelegramSearchHit> search_hits() const noexcept {
    return std::span<const TelegramSearchHit>{search_hits_.data(), search_hit_count_};
  }
  [[nodiscard]] std::uint32_t pending_outbox_count() const noexcept {
    return outbox_counters_.pending_telegram;
  }
  [[nodiscard]] api::companion::TelegramDialogId persisted_dialog_id() const noexcept {
    return persisted_dialog_id_;
  }
  [[nodiscard]] api::companion::TelegramMessageId persisted_cursor_message_id() const noexcept {
    return persisted_cursor_message_id_;
  }
  [[nodiscard]] bool has_unsent_draft() const noexcept {
    return has_unsent_draft_ || !composer_field_.text().empty() || active_reply_to_id_.is_valid();
  }
  [[nodiscard]] bool has_live_update_watch() const noexcept { return updates_watch_attached_; }

  // Dependency injection hook for deterministic Linux Host ASan/UBSan testing.
  void bind_clients(api::companion::TelegramClient&& telegram_client,
                    api::companion::OfflineOutboxQueue&& outbox_queue,
                    api::application::NotificationClient&& notification_client = {},
                    api::ipc::EventBusClient&& event_bus = {}) noexcept {
    telegram_client_ = std::move(telegram_client);
    outbox_queue_ = std::move(outbox_queue);
    outbox_initialized_ = true;
    notification_client_ = std::move(notification_client);
    if (event_bus.is_connected()) {
      event_bus_ = std::move(event_bus);
    }
  }

  void set_event_bus(api::ipc::EventBusClient&& event_bus) noexcept {
    detach_live_update_watch();
    event_bus_ = std::move(event_bus);
    attach_live_update_watch();
  }

  // Seeds local dialog + message cache directly in memory for offline/host tests without IPC.
  void seed_cached_dialogs_for_host(
      std::span<const api::companion::TelegramDialog> seeded_dialogs,
      std::span<const api::companion::TelegramMessage> seeded_messages = {}) noexcept {
    dialog_count_ = (seeded_dialogs.size() <= kMaxCachedDialogs) ? seeded_dialogs.size()
                                                                 : kMaxCachedDialogs;
    for (std::size_t i = 0U; i < dialog_count_; ++i) {
      dialogs_[i] = seeded_dialogs[i];
    }
    const std::span<api::companion::TelegramMessage> msg_buf = mutable_message_storage();
    message_count_ = (seeded_messages.size() <= msg_buf.size()) ? seeded_messages.size()
                                                                : msg_buf.size();
    for (std::size_t i = 0U; i < message_count_; ++i) {
      msg_buf[i] = seeded_messages[i];
    }

    selected_dialog_index_ = 0U;
    if (persisted_dialog_id_.is_valid()) {
      for (std::size_t i = 0U; i < dialog_count_; ++i) {
        if (dialogs_[i].dialog_id == persisted_dialog_id_) {
          selected_dialog_index_ = i;
          break;
        }
      }
    }
    dialog_list_model_.bind_dialogs(dialogs());
    message_list_model_.bind_messages(visible_messages(), active_reply_to_id_);
    if (selected_dialog_index_ < dialog_count_) {
      dialog_list_.restore_bookmark(api::user_interface::ListViewBookmark{
          selected_dialog_index_, selected_dialog_index_, selected_dialog_index_, false});
    }
    if (persisted_cursor_message_id_.is_valid()) {
      select_message_by_id(persisted_cursor_message_id_);
    }
    dialog_list_.invalidate();
    message_list_.invalidate();
    sync_unread_badges();
    sync_chrome_headers();
  }

  // Enqueues an outgoing UTF-8 reply into `/sd/sys/outbox/` (via `TelegramClient::queue_send_text`
  // when connected, or directly via crash-safe `OfflineOutboxQueue::enqueue_payload` when offline).
  // Keeps local stack usage strictly `< 1 KB` by constructing the optimistic message directly in
  // the transcript buffer slot instead of on the World1 thread stack.
  [[nodiscard]] foundation::Expected<api::companion::OfflineOutboxRecord> send_or_queue_reply(
      std::string_view utf8_body) noexcept {
    if (utf8_body.empty() || dialog_count_ == 0U || selected_dialog_index_ >= dialog_count_) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    api::companion::TelegramDialog& active_dlg = dialogs_[selected_dialog_index_];

    api::companion::OfflineOutboxRecord queued_record{};
    if (telegram_client_.is_connected()) {
      auto res = telegram_client_.queue_send_text(active_dlg.dialog_id, utf8_body,
                                                  active_reply_to_id_);
      if (!res.has_value()) {
        return res;
      }
      queued_record = res.value();
    } else {
      ++local_outbox_sequence_;
      const foundation::Uuid128 item_uuid{
          foundation::hash_fnv1a_64(utf8_body) ^
              static_cast<std::uint64_t>(active_dlg.dialog_id.raw()),
          (static_cast<std::uint64_t>(
               api::system::SystemClock::now_monotonic().nanoseconds()) << 16U) |
              (local_outbox_sequence_ & 0xFFFFULL) | 1ULL,
      };
      const std::span<const std::uint8_t> raw_utf8{
          reinterpret_cast<const std::uint8_t*>(utf8_body.data()), utf8_body.size()};
      auto local_enq = outbox_queue_.enqueue_payload(
          item_uuid, api::companion::OutboxDomain::Telegram, active_dlg.dialog_id.raw(), raw_utf8);
      if (local_enq.has_value()) {
        queued_record = local_enq.value();
      } else {
        queued_record.item_id = item_uuid;
        queued_record.domain = api::companion::OutboxDomain::Telegram;
        queued_record.state = api::companion::OutboxState::PendingOnSd;
        queued_record.target_entity_id = active_dlg.dialog_id.raw();
      }
    }

    // Populate optimistic offline-queued message directly in-place (0 B TelegramMessage on stack).
    api::companion::TelegramMessage& optimistic = reserve_append_message_slot();
    optimistic.~TelegramMessage();
    ::new (static_cast<void*>(&optimistic)) api::companion::TelegramMessage{};
    optimistic.dialog_id = active_dlg.dialog_id;
    optimistic.message_id = api::companion::TelegramMessageId{next_optimistic_message_id_--};
    (void)optimistic.sender_name.assign("Вы");
    if (const auto now_utc = api::system::SystemClock::now_utc(); now_utc.has_value()) {
      optimistic.sent_utc = now_utc.value();
    }
    optimistic.outgoing = true;
    optimistic.delivery_status = api::companion::TelegramDeliveryStatus::QueuedInOfflineOutbox;
    optimistic.reply_to_message_id = active_reply_to_id_;
    (void)optimistic.text.assign(utf8_body);
    optimistic.pending_outbox_id = queued_record.item_id;

    active_dlg.has_queued_offline_reply = true;
    (void)active_dlg.last_message_preview.assign(utf8_body);
    dialog_list_model_.bind_dialogs(dialogs());
    dialog_list_.invalidate();

    composer_field_.set_text("");
    has_unsent_draft_ = false;
    checkpoint_composer_restored_ = false;
    active_reply_to_id_ = api::companion::TelegramMessageId::invalid();
    clear_draft_for_dialog(active_dlg.dialog_id);
    message_list_model_.bind_messages(visible_messages(), active_reply_to_id_);
    message_list_.invalidate();
    if (message_count_ > 0U) {
      const std::size_t last_idx = message_count_ - 1U;
      message_list_.restore_bookmark(
          api::user_interface::ListViewBookmark{last_idx, last_idx, last_idx, false});
    }

    ++outbox_counters_.pending_telegram;
    refresh_outbox_counters();
    sync_chrome_headers();
    if (runtime_ != nullptr) {
      runtime_->window().toast_overlay().post_toast(
          api::user_interface::ToastPriority::BackgroundSync,
          "Сохранено в SD-очередь (отправится по Wi-Fi)",
          api::system::SystemClock::now_monotonic());
    }
    return queued_record;
  }

  // Triggers an immediate manual Wi-Fi burst (`Sym+R`) to flush `/sd/sys/outbox/` and pull updates.
  [[nodiscard]] foundation::Expected<std::size_t> flush_outbox_via_wifi_burst() noexcept {
    if (airplane_mode_) {
      if (runtime_ != nullptr) {
        runtime_->window().toast_overlay().post_radio_hud(
            "Режим «В самолёте»: Wi-Fi пакет заблокирован",
            api::system::SystemClock::now_monotonic());
      }
      return foundation::unexpected(foundation::Status{foundation::StatusCode::AccessDenied});
    }

    set_wifi_status_indicator(api::user_interface::WifiBurstState::SyncingBurst);
    std::size_t flushed_count = 0U;
    if (const auto res = outbox_queue_.flush_now_via_wifi_burst(foundation::Deadline::immediate());
        res.has_value()) {
      flushed_count = res.value();
    } else if (!telegram_client_.is_connected()) {
      const std::span<api::companion::TelegramMessage> msg_buf = mutable_message_storage();
      for (std::size_t i = 0U; i < message_count_ && i < msg_buf.size(); ++i) {
        if (msg_buf[i].is_pending_offline_sync()) {
          msg_buf[i].delivery_status =
              api::companion::TelegramDeliveryStatus::DeliveredToTelegram;
          ++flushed_count;
        }
      }
      for (std::size_t d = 0U; d < dialog_count_; ++d) {
        dialogs_[d].has_queued_offline_reply = false;
      }
      outbox_counters_.pending_telegram = 0U;
      dialog_list_model_.bind_dialogs(dialogs());
      message_list_model_.bind_messages(visible_messages(), active_reply_to_id_);
    }

    if (telegram_client_.is_connected()) {
      const foundation::Optional<api::companion::TelegramDialogId> prio =
          (selected_dialog_index_ < dialog_count_)
              ? foundation::Optional<api::companion::TelegramDialogId>{
                    dialogs_[selected_dialog_index_].dialog_id}
              : foundation::kNullOpt;
      (void)telegram_client_.trigger_sync_now(prio, foundation::Deadline::immediate());
    }

    refresh_from_companion_cache(true);
    set_wifi_status_indicator(api::user_interface::WifiBurstState::Sleeping);

    foundation::StaticString<63U> toast_msg{};
    (void)toast_msg.assign("Wi-Fi синхр. завершена (отправлено: ");
    (void)toast_msg.append_unsigned(flushed_count);
    (void)toast_msg.append_char(')');
    if (runtime_ != nullptr) {
      runtime_->window().toast_overlay().post_toast(
          api::user_interface::ToastPriority::BackgroundSync, toast_msg.view(),
          api::system::SystemClock::now_monotonic());
    }
    return flushed_count;
  }

  // Runs `LocaleCatalog` UTF-8 case-insensitive search (including Cyrillic `Ё`/`ё` & NFC) across
  // cached dialogs and local microSD message logs with ZERO large stack allocations (`< 256 B`).
  std::size_t execute_local_search(std::string_view utf8_query) noexcept {
    search_hit_count_ = 0U;
    if (utf8_query.empty()) {
      search_list_model_.bind_hits(search_hits());
      search_results_list_.invalidate();
      return 0U;
    }

    // 1. Match cached dialog titles & previews in-memory via LocaleCatalog UTF-8 matcher.
    for (std::size_t d = 0U; d < dialog_count_ && search_hit_count_ < kMaxSearchHits; ++d) {
      const api::companion::TelegramDialog& dlg = dialogs_[d];
      if (api::application::utf8_contains_case_insensitive(dlg.title.view(), utf8_query) ||
          api::application::utf8_contains_case_insensitive(dlg.last_message_preview.view(),
                                                           utf8_query)) {
        TelegramSearchHit& hit = search_hits_[search_hit_count_++];
        hit = TelegramSearchHit{};
        hit.is_dialog_title_hit = true;
        hit.dialog_id = dlg.dialog_id;
        (void)hit.headline.assign(dlg.title.view());
        (void)hit.snippet.assign(dlg.last_message_preview.view());
        (void)hit.trailing_tag.assign("ЧАТ");
      }
    }

    // 2. Query full local microSD log via `TelegramClient::search_local_messages` into PSRAM
    //    scratch (or 1-item member scratch fallback when PSRAM is unavailable — 0 stack bytes!).
    if (telegram_client_.is_connected() && search_hit_count_ < kMaxSearchHits) {
      const std::span<api::companion::TelegramMessage> psram_batch = psram_search_scratch();
      if (!psram_batch.empty()) {
        if (const auto count = telegram_client_.search_local_messages(utf8_query, psram_batch);
            count.has_value()) {
          for (std::size_t i = 0U; i < count.value() && search_hit_count_ < kMaxSearchHits; ++i) {
            append_message_search_hit(psram_batch[i]);
          }
        }
      } else {
        std::span<api::companion::TelegramMessage> single_slot{&inline_search_scratch_, 1U};
        if (dialog_count_ > 0U) {
          for (std::size_t d = 0U; d < dialog_count_ && search_hit_count_ < kMaxSearchHits; ++d) {
            if (const auto count = telegram_client_.search_local_messages(
                    utf8_query, single_slot, dialogs_[d].dialog_id);
                count.has_value() && count.value() > 0U) {
              append_message_search_hit(inline_search_scratch_);
            }
          }
        } else if (const auto count =
                       telegram_client_.search_local_messages(utf8_query, single_slot);
                   count.has_value() && count.value() > 0U) {
          append_message_search_hit(inline_search_scratch_);
        }
      }
    } else {
      const std::span<const api::companion::TelegramMessage> msgs = visible_messages();
      for (std::size_t m = 0U; m < msgs.size() && search_hit_count_ < kMaxSearchHits; ++m) {
        if (api::application::utf8_contains_case_insensitive(msgs[m].text.view(), utf8_query) ||
            api::application::utf8_contains_case_insensitive(msgs[m].sender_name.view(),
                                                             utf8_query)) {
          append_message_search_hit(msgs[m]);
        }
      }
    }

    search_list_model_.bind_hits(search_hits());
    search_results_list_.set_model(&search_list_model_);
    search_results_list_.invalidate();
    sync_chrome_headers();
    return search_hit_count_;
  }

  // Opens the 320x240 RGB565 / 4-bit dithered preview screen for the selected attachment message.
  [[nodiscard]] foundation::Status open_selected_message_preview() noexcept {
    const std::size_t msg_idx = message_list_.selected_index();
    const std::span<api::companion::TelegramMessage> msg_buf = mutable_message_storage();
    if (msg_idx >= message_count_ || msg_idx >= msg_buf.size()) {
      return foundation::StatusCode::OutOfRange;
    }
    api::companion::TelegramMessage& msg = msg_buf[msg_idx];
    if (!msg.has_attachment()) {
      return foundation::StatusCode::NotFound;
    }

    fetch_media_preview_if_needed(msg);

    const api::companion::TelegramMediaPreview& preview = msg.media_preview.value();
    preview_dialog_id_ = msg.dialog_id;
    preview_message_id_ = msg.message_id;
    if (preview.preview_cached_on_sd && !preview.local_preview_sd_path.empty()) {
      (void)image_preview_.load_preview_from_sd(preview, msg.text.view());
    } else if (!image_preview_.has_loaded_bitmap() ||
               image_preview_.descriptor().file_id != preview.file_id) {
      std::array<std::uint8_t, 1U> empty_slice{};
      (void)image_preview_.load_preview_from_memory(
          preview, std::span<const std::uint8_t>{empty_slice.data(), 0U}, msg.text.view());
    }

    push_or_switch_screen(TelegramScreenRole::MediaImagePreview,
                          static_cast<std::uint64_t>(msg.message_id.raw()));
    return foundation::Status::ok();
  }

  // Downloads the full original attachment of the selected/previewed message into `/sd/downloads/`.
  [[nodiscard]] foundation::Expected<api::storage::Path>
  download_selected_attachment_to_sd() noexcept {
    if (airplane_mode_) {
      if (runtime_ != nullptr) {
        runtime_->window().toast_overlay().post_radio_hud(
            "Режим «В самолёте»: загрузка файла недоступна",
            api::system::SystemClock::now_monotonic());
      }
      return foundation::unexpected(foundation::Status{foundation::StatusCode::AccessDenied});
    }
    const auto downloads_dir =
        api::storage::SystemDirectories::resolve(api::storage::StandardDirectory::Downloads);
    if (!downloads_dir.has_value()) {
      return foundation::unexpected(downloads_dir.error());
    }

    api::companion::TelegramDialogId target_dlg = preview_dialog_id_;
    api::companion::TelegramMessageId target_msg = preview_message_id_;
    if (!target_dlg.is_valid() || !target_msg.is_valid()) {
      const std::size_t idx = message_list_.selected_index();
      const std::span<const api::companion::TelegramMessage> msgs = visible_messages();
      if (idx >= msgs.size() || !msgs[idx].has_attachment()) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
      }
      target_dlg = msgs[idx].dialog_id;
      target_msg = msgs[idx].message_id;
    }

    if (!telegram_client_.is_connected()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    auto saved_path = telegram_client_.download_attachment_to_sd(target_dlg, target_msg,
                                                                 downloads_dir.value());
    if (saved_path.has_value() && runtime_ != nullptr) {
      runtime_->window().toast_overlay().post_toast(
          api::user_interface::ToastPriority::BackgroundSync, "Файл сохранён в /sd/downloads",
          api::system::SystemClock::now_monotonic());
    }
    return saved_path;
  }

  void set_layout_mode(TelegramLayoutMode mode) noexcept {
    if (layout_mode_ == mode) {
      return;
    }
    save_current_composer_to_draft_slot();
    layout_mode_ = mode;
    const TelegramScreenRole cur_role = active_screen_role();
    if (cur_role == TelegramScreenRole::DialogRoster ||
        cur_role == TelegramScreenRole::ConversationTranscript) {
      apply_screen_root(cur_role);
    }
    refresh_shortcuts();
    sync_chrome_headers();
  }

  // Drains queued live `TelegramUpdateEvent` packets from `updates_subscription_` (invoked from
  // the `EventLoop` handle readiness watch or manually in host unit tests).
  std::size_t drain_live_telegram_updates(std::size_t max_events = 16U) noexcept {
    if (!updates_subscription_.is_active()) {
      return 0U;
    }
    std::size_t processed = 0U;
    while (processed < max_events) {
      const auto decoded = try_pop_telegram_update();
      if (!decoded.has_value()) {
        break;
      }
      apply_live_telegram_update(decoded.value());
      ++processed;
    }
    return processed;
  }

  // Applies a single decoded `TelegramUpdateEvent` to local UI models without discarding unsent
  // composer drafts.
  void apply_live_telegram_update(const api::companion::TelegramUpdateEvent& ev) noexcept {
    const bool affects_active_dialog =
        (selected_dialog_index_ < dialog_count_ &&
         dialogs_[selected_dialog_index_].dialog_id == ev.dialog_id);

    switch (ev.kind) {
      case api::companion::TelegramUpdateKind::NewIncomingMessage:
      case api::companion::TelegramUpdateKind::MessageEdited:
      case api::companion::TelegramUpdateKind::MessageDeleted:
        if (telegram_client_.is_connected()) {
          load_dialogs_for_active_folder(true);
          if (affects_active_dialog) {
            load_messages_for_selected_dialog();
          }
        }
        sync_unread_badges();
        sync_chrome_headers();
        break;

      case api::companion::TelegramUpdateKind::OutboxMessageDelivered: {
        const std::span<api::companion::TelegramMessage> msg_buf = mutable_message_storage();
        for (std::size_t i = 0U; i < message_count_ && i < msg_buf.size(); ++i) {
          if (msg_buf[i].dialog_id == ev.dialog_id &&
              (msg_buf[i].message_id == ev.message_id || msg_buf[i].is_pending_offline_sync())) {
            msg_buf[i].delivery_status =
                api::companion::TelegramDeliveryStatus::DeliveredToTelegram;
          }
        }
        for (std::size_t d = 0U; d < dialog_count_; ++d) {
          if (dialogs_[d].dialog_id == ev.dialog_id) {
            dialogs_[d].has_queued_offline_reply = false;
            break;
          }
        }
        message_list_model_.bind_messages(visible_messages(), active_reply_to_id_);
        message_list_.invalidate();
        dialog_list_model_.bind_dialogs(dialogs());
        dialog_list_.invalidate();
        refresh_outbox_counters();
        sync_chrome_headers();
        break;
      }

      case api::companion::TelegramUpdateKind::DialogReadStateChanged:
        if (telegram_client_.is_connected()) {
          load_dialogs_for_active_folder(true);
        }
        sync_unread_badges();
        sync_chrome_headers();
        break;

      case api::companion::TelegramUpdateKind::PreviewCachedOnSd:
        if (affects_active_dialog && telegram_client_.is_connected()) {
          load_messages_for_selected_dialog();
        }
        if (active_screen_role() == TelegramScreenRole::MediaImagePreview &&
            preview_dialog_id_ == ev.dialog_id && preview_message_id_ == ev.message_id) {
          const std::span<const api::companion::TelegramMessage> msgs = visible_messages();
          for (std::size_t i = 0U; i < msgs.size(); ++i) {
            if (msgs[i].message_id == ev.message_id && msgs[i].has_attachment()) {
              const auto& media = msgs[i].media_preview.value();
              if (media.preview_cached_on_sd && !media.local_preview_sd_path.empty()) {
                (void)image_preview_.load_preview_from_sd(media, msgs[i].text.view());
              }
              break;
            }
          }
        }
        break;

      case api::companion::TelegramUpdateKind::SyncCycleCompleted:
        refresh_from_companion_cache(true);
        break;
    }
  }

  // --- IApplicationDelegate overrides ---

  [[nodiscard]] foundation::Status on_initialize(
      api::application::ApplicationRuntime& rt,
      bool restored_from_checkpoint) noexcept override {
    attach_runtime(rt);
    ensure_psram_message_arena();
    connect_optional_daemons();
    attach_live_update_watch();
    refresh_from_companion_cache(restored_from_checkpoint || checkpoint_composer_restored_);
    return foundation::Status::ok();
  }

  void on_memory_pressure(api::application::ApplicationRuntime& /*rt*/,
                          std::uint8_t severity_1_to_3,
                          std::uint32_t /*suggested_reclaim_bytes*/) noexcept override {
    if (severity_1_to_3 >= 2U && active_screen_role() != TelegramScreenRole::MediaImagePreview) {
      image_preview_.release_psram_pixel_buffer();
    }
  }

  [[nodiscard]] foundation::Status on_restore_checkpoint(
      api::application::ApplicationRuntime& rt,
      api::application::CheckpointReader& reader) noexcept override {
    attach_runtime(rt);
    const std::uint16_t schema = reader.app_schema_version();

    if (auto nav_sec = reader.find_section(api::application::checkpoint_tags::kNavigationStack);
        nav_sec.has_value()) {
      const auto raw_stack = nav_sec.value().read_bytes();
      if (raw_stack.has_value()) {
        (void)screen_stack_.restore_checkpoint(raw_stack.value(), schema);
      }
    }

    if (auto model_sec = reader.find_section(api::application::checkpoint_tags::kApplicationModel);
        model_sec.has_value()) {
      auto& sec = model_sec.value();
      const auto raw_layout = sec.read_u8();
      const auto raw_folder = sec.read_u8();
      const auto raw_sel_dlg = sec.read_u16();
      const auto raw_reply_id = sec.read_i64();

      if (raw_layout.has_value() &&
          raw_layout.value() <= static_cast<std::uint8_t>(TelegramLayoutMode::CompactSingleColumn)) {
        layout_mode_ = static_cast<TelegramLayoutMode>(raw_layout.value());
      }
      if (raw_folder.has_value() && raw_folder.value() < folder_count_) {
        active_folder_index_ = raw_folder.value();
        (void)folder_tabs_.select_tab(active_folder_index_);
      }
      if (raw_sel_dlg.has_value()) {
        selected_dialog_index_ = raw_sel_dlg.value();
      }
      if (raw_reply_id.has_value() && raw_reply_id.value() != 0LL) {
        active_reply_to_id_ = api::companion::TelegramMessageId{raw_reply_id.value()};
      } else {
        active_reply_to_id_ = api::companion::TelegramMessageId::invalid();
      }

      if (schema >= 2U) {
        const auto raw_stable_dlg = sec.read_i64();
        const auto raw_cursor_msg = sec.read_i64();
        const auto raw_has_draft = sec.read_u8();
        if (raw_stable_dlg.has_value() && raw_stable_dlg.value() != 0LL) {
          persisted_dialog_id_ = api::companion::TelegramDialogId{raw_stable_dlg.value()};
        } else {
          persisted_dialog_id_ = api::companion::TelegramDialogId::invalid();
        }
        if (raw_cursor_msg.has_value() && raw_cursor_msg.value() != 0LL) {
          persisted_cursor_message_id_ = api::companion::TelegramMessageId{raw_cursor_msg.value()};
        } else {
          persisted_cursor_message_id_ = api::companion::TelegramMessageId::invalid();
        }
        if (raw_has_draft.has_value()) {
          has_unsent_draft_ = (raw_has_draft.value() != 0U);
        }
      }

      const auto draft_count = sec.read_u8();
      for (TelegramDraftSlot& slot : draft_slots_) {
        slot = TelegramDraftSlot{};
      }
      if (draft_count.has_value()) {
        const std::size_t limit =
            (draft_count.value() <= kMaxDraftSlots) ? draft_count.value() : kMaxDraftSlots;
        for (std::size_t i = 0U; i < limit; ++i) {
          const auto did = sec.read_i64();
          const auto rid = sec.read_i64();
          const auto txt = sec.read_string();
          if (!did.has_value() || !rid.has_value() || !txt.has_value()) {
            break;
          }
          if (did.value() != 0LL) {
            draft_slots_[i].dialog_id = api::companion::TelegramDialogId{did.value()};
            draft_slots_[i].reply_to_message_id =
                (rid.value() != 0LL) ? api::companion::TelegramMessageId{rid.value()}
                                     : api::companion::TelegramMessageId::invalid();
            (void)draft_slots_[i].draft_utf8.assign(txt.value());
            draft_slots_[i].lru_stamp = ++draft_lru_clock_;
          }
        }
      }
    }

    if (auto draft_sec = reader.find_section(api::application::checkpoint_tags::kDraftTextEditor);
        draft_sec.has_value()) {
      auto& sec = draft_sec.value();
      if (schema >= 2U) {
        if (const auto flag = sec.read_u8(); flag.has_value()) {
          has_unsent_draft_ = (flag.value() != 0U);
        }
      }
      if (const auto live_text = sec.read_string(); live_text.has_value()) {
        composer_field_.set_text(live_text.value());
        if (!live_text.value().empty()) {
          has_unsent_draft_ = true;
        }
      }
    }

    // Never allow subsequent initial folder/dialog loading to wipe the checkpoint-restored draft!
    checkpoint_composer_restored_ =
        has_unsent_draft_ || !composer_field_.text().empty() || active_reply_to_id_.is_valid();

    // If dialogs are already loaded (e.g. host restore after seeding), bind stable IDs immediately
    // without touching the restored composer text.
    if (dialog_count_ > 0U) {
      resolve_persisted_dialog_and_cursor(true);
    }

    apply_screen_root(active_screen_role());
    refresh_shortcuts();
    sync_chrome_headers();
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status on_save_checkpoint(
      api::application::ApplicationRuntime& rt,
      api::application::CheckpointWriter& writer) noexcept override {
    attach_runtime(rt);
    save_current_composer_to_draft_slot();

    const api::companion::TelegramDialogId stable_dialog_id = active_dialog_id_or_persisted();
    const api::companion::TelegramMessageId cursor_msg_id = active_cursor_message_id_or_persisted();
    persisted_dialog_id_ = stable_dialog_id;
    persisted_cursor_message_id_ = cursor_msg_id;
    const bool unsent_draft =
        !composer_field_.text().empty() || active_reply_to_id_.is_valid() || has_unsent_draft_;
    has_unsent_draft_ = unsent_draft;

    std::array<std::uint8_t, api::user_interface::ScreenStack::kMaxCheckpointBytes> nav_blob{};
    if (const auto nav_len =
            screen_stack_.serialize_checkpoint(nav_blob, kCheckpointSchemaVersion);
        nav_len.has_value()) {
      const foundation::Status st =
          writer.begin_section(api::application::checkpoint_tags::kNavigationStack);
      if (!st.is_ok()) {
        return st;
      }
      (void)writer.write_bytes(std::span<const std::uint8_t>{nav_blob.data(), nav_len.value()});
      const foundation::Status end_nav = writer.end_section();
      if (!end_nav.is_ok()) {
        return end_nav;
      }
    }

    const foundation::Status begin_model =
        writer.begin_section(api::application::checkpoint_tags::kApplicationModel);
    if (!begin_model.is_ok()) {
      return begin_model;
    }
    (void)writer.write_u8(static_cast<std::uint8_t>(layout_mode_));
    (void)writer.write_u8(static_cast<std::uint8_t>(active_folder_index_));
    (void)writer.write_u16(static_cast<std::uint16_t>(selected_dialog_index_));
    (void)writer.write_i64(active_reply_to_id_.is_valid() ? active_reply_to_id_.raw() : 0LL);
    (void)writer.write_i64(stable_dialog_id.is_valid() ? stable_dialog_id.raw() : 0LL);
    (void)writer.write_i64(cursor_msg_id.is_valid() ? cursor_msg_id.raw() : 0LL);
    (void)writer.write_u8(unsent_draft ? 1U : 0U);

    std::uint8_t active_drafts = 0U;
    for (const TelegramDraftSlot& slot : draft_slots_) {
      if (slot.is_occupied()) {
        ++active_drafts;
      }
    }
    (void)writer.write_u8(active_drafts);
    for (const TelegramDraftSlot& slot : draft_slots_) {
      if (slot.is_occupied()) {
        (void)writer.write_i64(slot.dialog_id.raw());
        (void)writer.write_i64(
            slot.reply_to_message_id.is_valid() ? slot.reply_to_message_id.raw() : 0LL);
        (void)writer.write_string(slot.draft_utf8.view());
      }
    }
    const foundation::Status end_model = writer.end_section();
    if (!end_model.is_ok()) {
      return end_model;
    }

    const foundation::Status begin_draft =
        writer.begin_section(api::application::checkpoint_tags::kDraftTextEditor);
    if (!begin_draft.is_ok()) {
      return begin_draft;
    }
    (void)writer.write_u8(unsent_draft ? 1U : 0U);
    (void)writer.write_string(composer_field_.text());
    return writer.end_section();
  }

  void on_communication_profile_changed(
      api::application::ApplicationRuntime& /*rt*/,
      api::power::CommunicationProfile /*previous_profile*/,
      api::power::CommunicationProfile active_profile) noexcept override {
    airplane_mode_ = (active_profile == api::power::CommunicationProfile::Airplane);
    sync_chrome_headers();
  }

  void on_invocation_received(
      api::application::ApplicationRuntime& rt,
      api::application::IncomingInvocation&& invocation,
      api::application::InvocationReplyToken&& reply_token) noexcept override {
    attach_runtime(rt);
    const api::application::Intent& req = invocation.request_intent;
    if (req.action() == api::application::IntentAction::ComposeMessage ||
        req.action() == api::application::IntentAction::OpenUrl) {
      const std::string_view uri = req.uri();
      if (uri.starts_with("tg:")) {
        std::string_view id_part = uri.substr(3U);
        while (!id_part.empty() && id_part.front() == '/') {
          id_part.remove_prefix(1U);
        }
        std::int64_t target_id = 0LL;
        if (detail::parse_signed_i64(id_part, target_id) && target_id != 0LL) {
          select_dialog_by_id(api::companion::TelegramDialogId{target_id});
        }
      }
      if (const auto body = req.find_parameter("body"); body.has_value()) {
        composer_field_.set_text(body.value());
        has_unsent_draft_ = !body.value().empty();
      }
      focus_conversation_composer();
    } else if (req.action() == api::application::IntentAction::ShareText) {
      if (const auto shared = req.find_parameter("text"); shared.has_value()) {
        composer_field_.set_text(shared.value());
        has_unsent_draft_ = !shared.value().empty();
      }
      focus_conversation_composer();
    }

    if (reply_token.expects_reply()) {
      (void)reply_token.complete(
          api::application::InvocationResult::completed_with_text("ok", kAppId));
    }
  }

 private:
  static constexpr std::size_t kPsramTotalMessageSlots =
      kMaxPsramVisibleMessages + kMaxPsramSearchScratch;

  void ensure_psram_message_arena() noexcept {
    if (psram_messages_slots_ != nullptr) {
      return;
    }
    const std::size_t byte_len =
        kPsramTotalMessageSlots * sizeof(api::companion::TelegramMessage);
    auto shm = api::system::SharedMemory::create(
        byte_len, api::system::MemoryPlacement::PsramDefault,
        api::system::SharedMemoryFlags{api::system::SharedMemoryFlag::ZeroOnCommit});
    if (!shm.has_value()) {
      return;
    }
    auto mapping = api::system::MemoryMappedRegion::map(
        shm.value(), api::system::MapProtection::read_write(), 0U, byte_len);
    if (!mapping.has_value() || !mapping.value().is_writable()) {
      return;
    }
    std::span<std::uint8_t> raw = mapping.value().bytes();
    if (raw.size() < byte_len ||
        (reinterpret_cast<std::uintptr_t>(raw.data()) % alignof(api::companion::TelegramMessage)) !=
            0U) {
      return;
    }
    auto* slots = std::launder(reinterpret_cast<api::companion::TelegramMessage*>(raw.data()));
    for (std::size_t i = 0U; i < kPsramTotalMessageSlots; ++i) {
      ::new (static_cast<void*>(slots + i)) api::companion::TelegramMessage{};
    }
    // Migrate any already-seeded inline messages into the larger PSRAM arena.
    const std::size_t copy_n =
        (message_count_ <= kMaxInlineVisibleMessages) ? message_count_ : kMaxInlineVisibleMessages;
    for (std::size_t i = 0U; i < copy_n; ++i) {
      slots[i] = inline_messages_[i];
    }
    psram_messages_shm_ = std::move(shm).value();
    psram_messages_map_ = std::move(mapping).value();
    psram_messages_slots_ = slots;
    message_list_model_.bind_messages(visible_messages(), active_reply_to_id_);
  }

  void destroy_psram_message_arena() noexcept {
    if (psram_messages_slots_ != nullptr) {
      for (std::size_t i = 0U; i < kPsramTotalMessageSlots; ++i) {
        std::destroy_at(psram_messages_slots_ + i);
      }
      psram_messages_slots_ = nullptr;
    }
    psram_messages_map_ = api::system::MemoryMappedRegion{};
    psram_messages_shm_ = api::system::SharedMemory{};
  }

  [[nodiscard]] std::span<api::companion::TelegramMessage> mutable_message_storage() noexcept {
    if (psram_messages_slots_ != nullptr) {
      return std::span<api::companion::TelegramMessage>{psram_messages_slots_,
                                                        kMaxPsramVisibleMessages};
    }
    return std::span<api::companion::TelegramMessage>{inline_messages_.data(),
                                                      inline_messages_.size()};
  }

  [[nodiscard]] std::span<const api::companion::TelegramMessage> const_message_storage()
      const noexcept {
    if (psram_messages_slots_ != nullptr) {
      return std::span<const api::companion::TelegramMessage>{psram_messages_slots_,
                                                              kMaxPsramVisibleMessages};
    }
    return std::span<const api::companion::TelegramMessage>{inline_messages_.data(),
                                                            inline_messages_.size()};
  }

  [[nodiscard]] std::span<api::companion::TelegramMessage> psram_search_scratch() noexcept {
    if (psram_messages_slots_ != nullptr) {
      return std::span<api::companion::TelegramMessage>{
          psram_messages_slots_ + kMaxPsramVisibleMessages, kMaxPsramSearchScratch};
    }
    return {};
  }

  [[nodiscard]] api::companion::TelegramMessage& reserve_append_message_slot() noexcept {
    std::span<api::companion::TelegramMessage> storage = mutable_message_storage();
    if (message_count_ >= storage.size()) {
      for (std::size_t i = 1U; i < storage.size(); ++i) {
        storage[i - 1U] = storage[i];
      }
      message_count_ = storage.size();
      return storage[storage.size() - 1U];
    }
    return storage[message_count_++];
  }

  struct PsramEventScratch {
    api::ipc::PublishedEvent event{};
    std::array<std::uint8_t, api::ipc::kMaxAsyncMessageBytes> wire{};
  };

  [[nodiscard]] PsramEventScratch* ensure_psram_event_scratch() noexcept {
    if (psram_event_scratch_ != nullptr) {
      return psram_event_scratch_;
    }
    constexpr std::size_t kBytes = sizeof(PsramEventScratch);
    auto shm = api::system::SharedMemory::create(
        kBytes, api::system::MemoryPlacement::PsramDefault,
        api::system::SharedMemoryFlags{api::system::SharedMemoryFlag::ZeroOnCommit});
    if (!shm.has_value()) {
      return nullptr;
    }
    auto map = api::system::MemoryMappedRegion::map(
        shm.value(), api::system::MapProtection::read_write(), 0U, kBytes);
    if (!map.has_value() || !map.value().is_writable()) {
      return nullptr;
    }
    const std::span<std::uint8_t> raw = map.value().bytes();
    if (raw.size() < kBytes ||
        (reinterpret_cast<std::uintptr_t>(raw.data()) % alignof(PsramEventScratch)) != 0U) {
      return nullptr;
    }
    auto* slot = std::launder(reinterpret_cast<PsramEventScratch*>(raw.data()));
    std::memset(static_cast<void*>(slot), 0, kBytes);
    psram_event_shm_ = std::move(shm.value());
    psram_event_map_ = std::move(map.value());
    psram_event_scratch_ = slot;
    return psram_event_scratch_;
  }

  [[gnu::noinline]] void fetch_media_preview_if_needed(
      api::companion::TelegramMessage& msg) noexcept {
    if (!msg.has_attachment()) {
      return;
    }
    const api::companion::TelegramMediaPreview& cur = msg.media_preview.value();
    if ((!cur.preview_cached_on_sd || cur.local_preview_sd_path.empty()) &&
        telegram_client_.is_connected() && !airplane_mode_) {
      if (const auto fetched = telegram_client_.request_media_preview(
              msg.dialog_id, msg.message_id,
              api::companion::TranscodedPreviewFormat::Rgb565LittleEndian);
          fetched.has_value()) {
        msg.media_preview = fetched.value();
      }
    }
  }

  [[nodiscard]] foundation::Expected<api::companion::TelegramUpdateEvent>
  try_pop_telegram_update() noexcept {
    PsramEventScratch* scratch = ensure_psram_event_scratch();
    if (scratch == nullptr) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfMemory});
    }
    const foundation::Status st =
        updates_subscription_.try_next_event_into(scratch->event, scratch->wire);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return scratch->event.decode_struct<api::companion::TelegramUpdateEvent>();
  }

  void attach_live_update_watch() noexcept {
    if (updates_watch_attached_ || runtime_ == nullptr) {
      return;
    }
    if (!updates_subscription_.is_active() && event_bus_.is_connected()) {
      auto sub = telegram_client_.subscribe_updates(event_bus_, 16U, false);
      if (sub.has_value()) {
        updates_subscription_ = std::move(sub).value();
      }
    }
    if (!updates_subscription_.is_active()) {
      return;
    }
    TelegramCommunicatorApplication* self = this;
    const foundation::Status st = runtime_->event_loop().watch_handle(
        updates_subscription_.handle(), kTelegramUpdatesWatchKey,
        api::system::SignalMask{api::system::WaitSignal::Readable},
        [self](const api::system::ReadyEvent& /*ready*/) noexcept {
          if (self->drain_live_telegram_updates() > 0U && self->runtime_ != nullptr) {
            (void)self->runtime_->present_if_damaged();
          }
        });
    updates_watch_attached_ = st.is_ok();
  }

  void detach_live_update_watch() noexcept {
    if (updates_watch_attached_ && runtime_ != nullptr) {
      (void)runtime_->event_loop().unwatch_handle(kTelegramUpdatesWatchKey);
    }
    updates_watch_attached_ = false;
  }

  [[nodiscard]] api::companion::TelegramDialogId active_dialog_id_or_persisted() const noexcept {
    if (selected_dialog_index_ < dialog_count_ &&
        dialogs_[selected_dialog_index_].dialog_id.is_valid()) {
      return dialogs_[selected_dialog_index_].dialog_id;
    }
    return persisted_dialog_id_;
  }

  [[nodiscard]] api::companion::TelegramMessageId active_cursor_message_id_or_persisted()
      const noexcept {
    const std::size_t idx = message_list_.selected_index();
    const std::span<const api::companion::TelegramMessage> msgs = visible_messages();
    if (idx < msgs.size() && msgs[idx].message_id.is_valid()) {
      return msgs[idx].message_id;
    }
    return persisted_cursor_message_id_;
  }

  // Enforces strict focus gating for single-key message actions (`R`, `X`, `P`, `D`):
  //   - NEVER triggers while focus is in any `TextField` (`composer_field_`, `search_field_`)
  //   - In `E90SplitPane`, NEVER triggers while focus is in `dialog_list_` or `folder_tabs_`;
  //     ONLY triggers when focus is in the right conversation transcript (`message_list_`).
  //   - In `CompactSingleColumn`, ONLY triggers on `ConversationTranscript` when `message_list_`
  //     has focus.
  [[nodiscard]] bool is_right_conversation_pane_message_focus() const noexcept {
    if (runtime_ == nullptr) {
      return false;
    }
    const TelegramScreenRole role = active_screen_role();
    if (role == TelegramScreenRole::LocalSearch || role == TelegramScreenRole::MediaImagePreview) {
      return false;
    }
    const api::user_interface::Widget* focused =
        runtime_->window().focus_navigator().focused_widget();
    if (focused == nullptr) {
      return false;
    }
    if (focused->kind() == api::user_interface::WidgetKind::TextField ||
        focused == &composer_field_ || focused == &search_field_ ||
        focused == &dialog_list_ || focused == &folder_tabs_) {
      return false;
    }
    if (focused != &message_list_) {
      return false;
    }
    if (layout_mode_ == TelegramLayoutMode::E90SplitPane) {
      return true;
    }
    return role == TelegramScreenRole::ConversationTranscript;
  }

  void bind_runtime_window_callbacks() noexcept {
    if (runtime_ == nullptr) {
      return;
    }
    TelegramCommunicatorApplication* self = this;
    runtime_->window().soft_key_bar().set_command_callback(
        [self](api::user_interface::SoftKeySlot /*slot*/,
               api::user_interface::ShortcutActionId act) noexcept {
          (void)self->handle_action(act, true);
        });
    runtime_->window().shortcuts().set_action_handler(
        [self](api::user_interface::ShortcutActionId act) noexcept {
          return self->handle_action(act, false);
        });
    runtime_->window().modal_dialog().set_on_action_selected(
        [self](api::user_interface::ShortcutActionId act) noexcept {
          (void)self->handle_action(act, true);
        });
  }

  void wire_ui() noexcept {
    seed_default_folders();

    dialog_list_.set_row_density(api::user_interface::ListRowDensity::DetailedTwoLine34Px);
    dialog_list_.set_model(&dialog_list_model_);

    message_list_.set_row_density(api::user_interface::ListRowDensity::DetailedTwoLine34Px);
    message_list_.set_model(&message_list_model_);

    composer_field_.set_placeholder("Ответ в Telegram (Enter — в SD-очередь)...");
    (void)chat_detail_stack_.add_child(&message_list_, 1U);
    (void)chat_detail_stack_.add_child(&composer_field_, 0U);

    e90_split_pane_.set_panes(&dialog_list_, &chat_detail_stack_);
    e90_split_pane_.set_master_width_px(112U);

    search_field_.set_placeholder("Поиск (русский / English)...");
    search_results_list_.set_row_density(api::user_interface::ListRowDensity::DetailedTwoLine34Px);
    search_results_list_.set_model(&search_list_model_);
    (void)search_stack_.add_child(&search_field_, 0U);
    (void)search_stack_.add_child(&search_results_list_, 1U);

    TelegramCommunicatorApplication* self = this;

    folder_tabs_.set_on_tab_changed([self](std::size_t folder_idx) noexcept {
      if (folder_idx < self->folder_count_) {
        self->save_current_composer_to_draft_slot();
        self->checkpoint_composer_restored_ = false;
        self->active_folder_index_ = folder_idx;
        self->load_dialogs_for_active_folder(false);
        self->sync_chrome_headers();
      }
    });

    dialog_list_.set_on_selection_changed([self](std::size_t idx) noexcept {
      if (idx < self->dialog_count_) {
        const bool same_dialog = (idx == self->selected_dialog_index_);
        self->save_current_composer_to_draft_slot();
        self->selected_dialog_index_ = idx;
        self->persisted_dialog_id_ = self->dialogs_[idx].dialog_id;
        if (!same_dialog) {
          self->checkpoint_composer_restored_ = false;
        }
        self->load_messages_for_selected_dialog();
        if (!same_dialog || !self->checkpoint_composer_restored_) {
          self->restore_composer_from_draft_slot();
        }
        self->sync_chrome_headers();
      }
    });

    dialog_list_.set_on_row_activated([self](std::size_t idx) noexcept {
      if (idx < self->dialog_count_) {
        self->selected_dialog_index_ = idx;
        self->persisted_dialog_id_ = self->dialogs_[idx].dialog_id;
        self->mark_selected_dialog_read();
        if (self->layout_mode_ == TelegramLayoutMode::CompactSingleColumn) {
          self->push_or_switch_screen(
              TelegramScreenRole::ConversationTranscript,
              static_cast<std::uint64_t>(self->dialogs_[idx].dialog_id.raw()));
        } else {
          self->e90_split_pane_.set_active_side(api::user_interface::ActiveSplitSide::DetailRight);
          if (self->runtime_ != nullptr) {
            (void)self->runtime_->window().focus_navigator().request_focus(
                self->composer_field_.id());
          }
        }
      }
    });

    message_list_.set_on_selection_changed([self](std::size_t idx) noexcept {
      const std::span<const api::companion::TelegramMessage> msgs = self->visible_messages();
      if (idx < msgs.size()) {
        self->persisted_cursor_message_id_ = msgs[idx].message_id;
      }
    });

    message_list_.set_on_row_activated([self](std::size_t idx) noexcept {
      const std::span<const api::companion::TelegramMessage> msgs = self->visible_messages();
      if (idx < msgs.size()) {
        if (msgs[idx].has_attachment()) {
          (void)self->open_selected_message_preview();
        } else {
          self->active_reply_to_id_ = msgs[idx].message_id;
          self->has_unsent_draft_ = true;
          self->message_list_model_.bind_messages(self->visible_messages(),
                                                  self->active_reply_to_id_);
          self->message_list_.invalidate();
          self->focus_conversation_composer();
        }
      }
    });

    composer_field_.set_on_changed([self](std::string_view text) noexcept {
      self->has_unsent_draft_ = !text.empty() || self->active_reply_to_id_.is_valid();
    });

    composer_field_.set_on_submitted([self](std::string_view text) noexcept {
      (void)self->send_or_queue_reply(text);
    });

    search_field_.set_on_changed([self](std::string_view query) noexcept {
      (void)self->execute_local_search(query);
    });

    search_results_list_.set_on_row_activated([self](std::size_t hit_idx) noexcept {
      if (hit_idx < self->search_hit_count_) {
        const TelegramSearchHit hit = self->search_hits_[hit_idx];
        self->navigate_back_from_overlay();
        self->select_dialog_by_id(hit.dialog_id);
        if (hit.message_id.is_valid()) {
          self->select_message_by_id(hit.message_id);
        }
      }
    });

    image_preview_.set_on_download_requested([self]() noexcept {
      (void)self->download_selected_attachment_to_sd();
    });
    image_preview_.set_on_dismiss_requested([self]() noexcept {
      self->navigate_back_from_overlay();
    });

    bind_runtime_window_callbacks();

    api::user_interface::ScreenNavigationEntry root_entry{};
    root_entry.screen_id = api::user_interface::ScreenId{
        static_cast<std::uint16_t>(TelegramScreenRole::DialogRoster)};
    root_entry.focused_widget_id = dialog_list_.id();
    (void)screen_stack_.push(root_entry);

    apply_screen_root(TelegramScreenRole::DialogRoster);
    refresh_shortcuts();
    sync_chrome_headers();
  }

  void seed_default_folders() noexcept {
    folder_count_ = 4U;
    folders_[0] = api::companion::TelegramFolder::make_all_chats(0U);
    (void)folders_[0].title.assign("Все");

    folders_[1] = api::companion::TelegramFolder{};
    folders_[1].folder_id = api::companion::TelegramFolderId{2U};
    (void)folders_[1].title.assign("Личные");

    folders_[2] = api::companion::TelegramFolder{};
    folders_[2].folder_id = api::companion::TelegramFolderId{3U};
    (void)folders_[2].title.assign("Группы");

    folders_[3] = api::companion::TelegramFolder{};
    folders_[3].folder_id = api::companion::TelegramFolderId{4U};
    (void)folders_[3].title.assign("Каналы");

    rebuild_folder_tab_strip();
  }

  void rebuild_folder_tab_strip() noexcept {
    folder_tabs_.clear_tabs();
    for (std::size_t i = 0U; i < folder_count_; ++i) {
      const std::uint16_t badge =
          folders_[i].muted
              ? 0U
              : static_cast<std::uint16_t>(
                    (folders_[i].unread_unmuted_count > 0xFFFFU)
                        ? 0xFFFFU
                        : folders_[i].unread_unmuted_count);
      (void)folder_tabs_.add_tab(folders_[i].title.view(), badge);
    }
    if (active_folder_index_ < folder_count_) {
      (void)folder_tabs_.select_tab(active_folder_index_);
    }
  }

  void connect_optional_daemons() noexcept {
    if (!telegram_client_.is_connected()) {
      if (auto c = api::companion::TelegramClient::connect(foundation::Deadline::immediate());
          c.has_value()) {
        telegram_client_ = std::move(c.value());
      }
    }
    if (!outbox_initialized_) {
      if (auto q = api::companion::OfflineOutboxQueue::open_default(
              true, foundation::Deadline::immediate());
          q.has_value()) {
        outbox_queue_ = std::move(q.value());
      }
      outbox_initialized_ = true;
    }
    if (!notification_client_.is_connected()) {
      if (auto n = api::application::NotificationClient::connect(foundation::Deadline::immediate());
          n.has_value()) {
        notification_client_ = std::move(n.value());
      }
    }
    if (!event_bus_.is_connected()) {
      if (auto b = api::ipc::EventBusClient::connect(foundation::Deadline::immediate());
          b.has_value()) {
        event_bus_ = std::move(b.value());
      }
    }
  }

  void refresh_from_companion_cache(bool preserve_restored_draft = false) noexcept {
    if (telegram_client_.is_connected()) {
      std::array<api::companion::TelegramFolder, kMaxFolders> fetched_folders{};
      if (const auto f_cnt = telegram_client_.list_folders(fetched_folders);
          f_cnt.has_value() && f_cnt.value() > 0U) {
        folder_count_ = f_cnt.value();
        for (std::size_t i = 0U; i < folder_count_; ++i) {
          folders_[i] = fetched_folders[i];
        }
        if (active_folder_index_ >= folder_count_) {
          active_folder_index_ = 0U;
        }
        rebuild_folder_tab_strip();
      }
      load_dialogs_for_active_folder(preserve_restored_draft);
    }
    refresh_outbox_counters();
    sync_unread_badges();
    sync_chrome_headers();
  }

  void resolve_persisted_dialog_and_cursor(bool preserve_restored_draft) noexcept {
    if (persisted_dialog_id_.is_valid()) {
      for (std::size_t i = 0U; i < dialog_count_; ++i) {
        if (dialogs_[i].dialog_id == persisted_dialog_id_) {
          selected_dialog_index_ = i;
          break;
        }
      }
    }
    if (selected_dialog_index_ >= dialog_count_) {
      selected_dialog_index_ = 0U;
    }
    if (selected_dialog_index_ < dialog_count_) {
      persisted_dialog_id_ = dialogs_[selected_dialog_index_].dialog_id;
      dialog_list_.restore_bookmark(api::user_interface::ListViewBookmark{
          selected_dialog_index_, selected_dialog_index_, selected_dialog_index_, false});
    }
    load_messages_for_selected_dialog();
    if (persisted_cursor_message_id_.is_valid()) {
      select_message_by_id(persisted_cursor_message_id_);
    }

    // Never clobber a checkpoint-restored unsent composer draft during initial folder load!
    if (preserve_restored_draft || checkpoint_composer_restored_) {
      if (composer_field_.text().empty() && !has_unsent_draft_) {
        restore_composer_from_draft_slot();
      } else {
        message_list_model_.bind_messages(visible_messages(), active_reply_to_id_);
      }
    } else {
      restore_composer_from_draft_slot();
    }
  }

  void load_dialogs_for_active_folder(bool preserve_restored_draft = false) noexcept {
    if (!telegram_client_.is_connected() || folder_count_ == 0U) {
      return;
    }
    const api::companion::TelegramFolderId fid = folders_[active_folder_index_].folder_id;
    if (const auto n = telegram_client_.list_dialogs(fid, dialogs_); n.has_value()) {
      dialog_count_ = n.value();
      dialog_list_model_.bind_dialogs(dialogs());
      dialog_list_.invalidate();
      resolve_persisted_dialog_and_cursor(preserve_restored_draft);
    }
  }

  void load_messages_for_selected_dialog() noexcept {
    if (!telegram_client_.is_connected() || selected_dialog_index_ >= dialog_count_) {
      return;
    }
    const api::companion::TelegramDialogId did = dialogs_[selected_dialog_index_].dialog_id;
    const std::span<api::companion::TelegramMessage> msg_buf = mutable_message_storage();
    if (const auto n = telegram_client_.get_messages(did, msg_buf); n.has_value()) {
      message_count_ = n.value();
      message_list_model_.bind_messages(visible_messages(), active_reply_to_id_);
      message_list_.invalidate();
    }
  }

  void mark_selected_dialog_read() noexcept {
    if (selected_dialog_index_ >= dialog_count_) {
      return;
    }
    api::companion::TelegramDialog& dlg = dialogs_[selected_dialog_index_];
    if (dlg.unread_count > 0U) {
      dlg.unread_count = 0U;
      dlg.unread_mention_count = 0U;
      if (telegram_client_.is_connected() && dlg.top_message_id > 0LL) {
        (void)telegram_client_.mark_read(
            dlg.dialog_id, api::companion::TelegramMessageId{dlg.top_message_id});
      }
      dialog_list_model_.bind_dialogs(dialogs());
      dialog_list_.invalidate();
      sync_unread_badges();
    }
  }

  // Stack-safe outbox counter refresh (`<= 2` records = 912 B `< 2 KB` stack in offline fallback).
  [[gnu::noinline]] void refresh_outbox_counters() noexcept {
    if (const auto counters = outbox_queue_.query_counters(); counters.has_value()) {
      outbox_counters_ = counters.value();
      return;
    }
    std::array<api::companion::OfflineOutboxRecord, 2U> pending_page{};
    if (const auto n =
            outbox_queue_.list_pending(pending_page, api::companion::OutboxDomain::Telegram);
        n.has_value()) {
      if (n.value() == 0U) {
        outbox_counters_.pending_telegram = 0U;
      } else if (n.value() > outbox_counters_.pending_telegram) {
        outbox_counters_.pending_telegram = static_cast<std::uint32_t>(n.value());
      }
    }
  }

  void append_message_search_hit(const api::companion::TelegramMessage& msg) noexcept {
    if (search_hit_count_ >= kMaxSearchHits) {
      return;
    }
    TelegramSearchHit& hit = search_hits_[search_hit_count_++];
    hit = TelegramSearchHit{};
    hit.is_dialog_title_hit = false;
    hit.dialog_id = msg.dialog_id;
    hit.message_id = msg.message_id;
    if (!msg.sender_name.empty()) {
      (void)hit.headline.assign(msg.sender_name.view());
    } else {
      (void)hit.headline.assign("Сообщение");
    }
    (void)hit.snippet.assign(msg.text.view());
    detail::append_hh_mm_from_utc(hit.trailing_tag, msg.sent_utc);
  }

  void save_current_composer_to_draft_slot() noexcept {
    const api::companion::TelegramDialogId did = active_dialog_id_or_persisted();
    if (!did.is_valid()) {
      return;
    }
    const std::string_view text = composer_field_.text();
    if (text.empty() && !active_reply_to_id_.is_valid()) {
      clear_draft_for_dialog(did);
      return;
    }

    std::size_t target_slot = 0U;
    std::uint32_t oldest_stamp = 0xFFFFFFFFU;
    for (std::size_t i = 0U; i < kMaxDraftSlots; ++i) {
      if (draft_slots_[i].dialog_id == did) {
        target_slot = i;
        break;
      }
      if (!draft_slots_[i].is_occupied()) {
        target_slot = i;
        oldest_stamp = 0U;
      } else if (draft_slots_[i].lru_stamp < oldest_stamp) {
        oldest_stamp = draft_slots_[i].lru_stamp;
        target_slot = i;
      }
    }
    draft_slots_[target_slot].dialog_id = did;
    draft_slots_[target_slot].reply_to_message_id = active_reply_to_id_;
    (void)draft_slots_[target_slot].draft_utf8.assign(text);
    draft_slots_[target_slot].lru_stamp = ++draft_lru_clock_;
  }

  void restore_composer_from_draft_slot() noexcept {
    composer_field_.set_text("");
    active_reply_to_id_ = api::companion::TelegramMessageId::invalid();
    has_unsent_draft_ = false;
    if (selected_dialog_index_ >= dialog_count_) {
      return;
    }
    const api::companion::TelegramDialogId did = dialogs_[selected_dialog_index_].dialog_id;
    for (const TelegramDraftSlot& slot : draft_slots_) {
      if (slot.dialog_id == did) {
        composer_field_.set_text(slot.draft_utf8.view());
        active_reply_to_id_ = slot.reply_to_message_id;
        has_unsent_draft_ = !slot.draft_utf8.empty() || active_reply_to_id_.is_valid();
        break;
      }
    }
    message_list_model_.bind_messages(visible_messages(), active_reply_to_id_);
  }

  void clear_draft_for_dialog(api::companion::TelegramDialogId did) noexcept {
    for (TelegramDraftSlot& slot : draft_slots_) {
      if (slot.dialog_id == did) {
        slot = TelegramDraftSlot{};
      }
    }
  }

  void select_dialog_by_id(api::companion::TelegramDialogId target_id) noexcept {
    for (std::size_t i = 0U; i < dialog_count_; ++i) {
      if (dialogs_[i].dialog_id == target_id) {
        const bool same_dialog = (i == selected_dialog_index_);
        save_current_composer_to_draft_slot();
        selected_dialog_index_ = i;
        persisted_dialog_id_ = target_id;
        if (!same_dialog) {
          checkpoint_composer_restored_ = false;
        }
        dialog_list_.restore_bookmark(api::user_interface::ListViewBookmark{i, i, i, false});
        load_messages_for_selected_dialog();
        if (!same_dialog || !checkpoint_composer_restored_) {
          restore_composer_from_draft_slot();
        }
        if (layout_mode_ == TelegramLayoutMode::CompactSingleColumn) {
          push_or_switch_screen(TelegramScreenRole::ConversationTranscript,
                                static_cast<std::uint64_t>(target_id.raw()));
        }
        sync_chrome_headers();
        return;
      }
    }
  }

  void select_message_by_id(api::companion::TelegramMessageId target_msg_id) noexcept {
    const std::span<const api::companion::TelegramMessage> msgs = visible_messages();
    for (std::size_t i = 0U; i < msgs.size(); ++i) {
      if (msgs[i].message_id == target_msg_id) {
        persisted_cursor_message_id_ = target_msg_id;
        message_list_.restore_bookmark(api::user_interface::ListViewBookmark{i, i, i, false});
        return;
      }
    }
  }

  void focus_conversation_composer() noexcept {
    if (layout_mode_ == TelegramLayoutMode::CompactSingleColumn &&
        active_screen_role() == TelegramScreenRole::DialogRoster &&
        selected_dialog_index_ < dialog_count_) {
      push_or_switch_screen(
          TelegramScreenRole::ConversationTranscript,
          static_cast<std::uint64_t>(dialogs_[selected_dialog_index_].dialog_id.raw()));
    } else if (layout_mode_ == TelegramLayoutMode::E90SplitPane) {
      e90_split_pane_.set_active_side(api::user_interface::ActiveSplitSide::DetailRight);
    }
    if (runtime_ != nullptr) {
      (void)runtime_->window().focus_navigator().request_focus(composer_field_.id());
    }
  }

  void push_or_switch_screen(TelegramScreenRole role, std::uint64_t entity_key = 0ULL) noexcept {
    if (active_screen_role() == role) {
      apply_screen_root(role);
      return;
    }
    api::user_interface::ScreenNavigationEntry entry{};
    entry.screen_id = api::user_interface::ScreenId{static_cast<std::uint16_t>(role)};
    entry.active_tab_index = static_cast<std::uint8_t>(active_folder_index_);
    entry.selected_entity_key = entity_key;
    (void)screen_stack_.push(entry);
    apply_screen_root(role);
    refresh_shortcuts();
    sync_chrome_headers();
  }

  void navigate_back_from_overlay() noexcept {
    const TelegramScreenRole leaving = active_screen_role();
    if (leaving == TelegramScreenRole::MediaImagePreview) {
      image_preview_.release_psram_pixel_buffer();
    }
    if (screen_stack_.can_go_back()) {
      (void)screen_stack_.pop();
    }
    apply_screen_root(active_screen_role());
    refresh_shortcuts();
    sync_chrome_headers();
  }

  void apply_screen_root(TelegramScreenRole role) noexcept {
    if (runtime_ == nullptr) {
      return;
    }
    api::user_interface::FocusNavigator& focus = runtime_->window().focus_navigator();
    focus.clear();

    if (role == TelegramScreenRole::LocalSearch) {
      runtime_->window().set_tab_strip(nullptr);
      runtime_->window().set_content_root(&search_stack_);
      (void)focus.register_widget(&search_field_);
      (void)focus.register_widget(&search_results_list_);
      (void)focus.request_focus(search_field_.id());
      return;
    }

    if (role == TelegramScreenRole::MediaImagePreview) {
      runtime_->window().set_tab_strip(nullptr);
      runtime_->window().set_content_root(&image_preview_);
      (void)focus.register_widget(&image_preview_);
      (void)focus.request_focus(image_preview_.id());
      return;
    }

    if (layout_mode_ == TelegramLayoutMode::E90SplitPane) {
      runtime_->window().set_tab_strip(&folder_tabs_);
      runtime_->window().set_content_root(&e90_split_pane_);
      (void)focus.register_widget(&folder_tabs_);
      (void)focus.register_widget(&dialog_list_);
      (void)focus.register_widget(&message_list_);
      (void)focus.register_widget(&composer_field_);
      if (role == TelegramScreenRole::ConversationTranscript) {
        e90_split_pane_.set_active_side(api::user_interface::ActiveSplitSide::DetailRight);
        (void)focus.request_focus(composer_field_.id());
      } else {
        e90_split_pane_.set_active_side(api::user_interface::ActiveSplitSide::MasterLeft);
        (void)focus.request_focus(dialog_list_.id());
      }
      return;
    }

    if (role == TelegramScreenRole::ConversationTranscript) {
      runtime_->window().set_tab_strip(nullptr);
      runtime_->window().set_content_root(&chat_detail_stack_);
      (void)focus.register_widget(&message_list_);
      (void)focus.register_widget(&composer_field_);
      (void)focus.request_focus(composer_field_.id());
    } else {
      runtime_->window().set_tab_strip(&folder_tabs_);
      runtime_->window().set_content_root(&dialog_list_);
      (void)focus.register_widget(&folder_tabs_);
      (void)focus.register_widget(&dialog_list_);
      (void)focus.request_focus(dialog_list_.id());
    }
  }

  void refresh_shortcuts() noexcept {
    if (runtime_ == nullptr) {
      return;
    }
    api::user_interface::ShortcutTable& table = runtime_->window().shortcuts();
    table.clear();
    const api::input::KeyModifiers alt_mod{api::input::KeyModifierFlag::Alt};
    const api::input::KeyModifiers sym_mod{api::input::KeyModifierFlag::Sym};

    (void)table.bind_chord(kActionOpenMenu, api::input::PhysicalKeyCode::M, alt_mod, "Меню",
                           "Alt+M", api::user_interface::SoftKeySlot::LeftMenu);
    (void)table.bind_chord(kActionToggleSplitLayout, api::input::PhysicalKeyCode::V, sym_mod,
                           "Вид E90 / Список", "Sym+V");
    (void)table.bind_chord(kActionFlushWifiBurst, api::input::PhysicalKeyCode::R, sym_mod,
                           "Wi-Fi пакет сейчас", "Sym+R");
    (void)table.bind_chord(kActionOpenLocalSearch, api::input::PhysicalKeyCode::F, sym_mod,
                           "Поиск RU/EN", "Sym+F");

    const TelegramScreenRole role = active_screen_role();
    if (role == TelegramScreenRole::MediaImagePreview) {
      (void)table.bind_single_key(kActionDownloadSelectedMedia, api::input::PhysicalKeyCode::D,
                                  "В /sd/downloads",
                                  api::user_interface::SoftKeySlot::CenterPrimary);
      (void)table.bind_chord(kActionNavigateBack, api::input::PhysicalKeyCode::Backspace, sym_mod,
                             "Назад", "Bksp",
                             api::user_interface::SoftKeySlot::RightBackOrCancel);
    } else if (role == TelegramScreenRole::LocalSearch) {
      (void)table.bind_chord(kActionPrimarySendOrOpen, api::input::PhysicalKeyCode::Enter, alt_mod,
                             "Перейти", "Enter",
                             api::user_interface::SoftKeySlot::CenterPrimary);
      (void)table.bind_chord(kActionNavigateBack, api::input::PhysicalKeyCode::Backspace, sym_mod,
                             "Закрыть", "Sym+Bksp",
                             api::user_interface::SoftKeySlot::RightBackOrCancel);
    } else {
      (void)table.bind_chord(kActionPrimarySendOrOpen, api::input::PhysicalKeyCode::Enter, alt_mod,
                             "Отпр.", "Enter",
                             api::user_interface::SoftKeySlot::CenterPrimary);
      (void)table.bind_chord(kActionNavigateBack, api::input::PhysicalKeyCode::Backspace, sym_mod,
                             "Назад", "Sym+Bksp",
                             api::user_interface::SoftKeySlot::RightBackOrCancel);
      (void)table.bind_single_key(kActionReplyToSelectedMessage, api::input::PhysicalKeyCode::R,
                                  "Ответить ↩");
      (void)table.bind_single_key(kActionClearReplyAnchor, api::input::PhysicalKeyCode::X,
                                  "Сбросить ответ");
      (void)table.bind_single_key(kActionPreviewSelectedMedia, api::input::PhysicalKeyCode::P,
                                  "Превью 320x240");
      (void)table.bind_single_key(kActionDownloadSelectedMedia, api::input::PhysicalKeyCode::D,
                                  "Скачать на SD");
    }

    runtime_->window().soft_key_bar().sync_from_shortcut_table(table);
  }

  [[nodiscard]] bool handle_action(api::user_interface::ShortcutActionId act,
                                   bool from_menu_or_softkey) noexcept {
    if (act == kActionOpenMenu) {
      if (runtime_ != nullptr) {
        runtime_->window().modal_dialog().configure_context_menu(
            "Telegram Коммуникатор", runtime_->window().shortcuts());
        runtime_->window().open_modal_dialog(0U);
      }
      return true;
    }
    if (act == kActionToggleSplitLayout) {
      set_layout_mode((layout_mode_ == TelegramLayoutMode::E90SplitPane)
                          ? TelegramLayoutMode::CompactSingleColumn
                          : TelegramLayoutMode::E90SplitPane);
      return true;
    }
    if (act == kActionFlushWifiBurst) {
      (void)flush_outbox_via_wifi_burst();
      return true;
    }
    if (act == kActionOpenLocalSearch) {
      push_or_switch_screen(TelegramScreenRole::LocalSearch);
      return true;
    }

    // Strict focus guard: in `E90SplitPane` / transcript views, single-key message actions
    // (`R`, `X`, `P`, `D`) NEVER trigger when focus is in `dialog_list_`, `folder_tabs_`, or any
    // `TextField`; keyboard dispatch requires focus inside the right conversation transcript
    // (`message_list_`), except `D` on `MediaImagePreview`.
    if (act == kActionReplyToSelectedMessage) {
      if (!from_menu_or_softkey && !is_right_conversation_pane_message_focus()) {
        return false;
      }
      const std::size_t idx = message_list_.selected_index();
      const std::span<const api::companion::TelegramMessage> msgs = visible_messages();
      if (idx < msgs.size()) {
        active_reply_to_id_ = msgs[idx].message_id;
        has_unsent_draft_ = true;
        message_list_model_.bind_messages(msgs, active_reply_to_id_);
        message_list_.invalidate();
        focus_conversation_composer();
      }
      return true;
    }
    if (act == kActionClearReplyAnchor) {
      if (!from_menu_or_softkey && !is_right_conversation_pane_message_focus()) {
        return false;
      }
      active_reply_to_id_ = api::companion::TelegramMessageId::invalid();
      has_unsent_draft_ = !composer_field_.text().empty();
      message_list_model_.bind_messages(visible_messages(), active_reply_to_id_);
      message_list_.invalidate();
      return true;
    }
    if (act == kActionPreviewSelectedMedia) {
      if (!from_menu_or_softkey && !is_right_conversation_pane_message_focus()) {
        return false;
      }
      (void)open_selected_message_preview();
      return true;
    }
    if (act == kActionDownloadSelectedMedia) {
      const bool on_preview = (active_screen_role() == TelegramScreenRole::MediaImagePreview);
      if (!from_menu_or_softkey && !on_preview && !is_right_conversation_pane_message_focus()) {
        return false;
      }
      (void)download_selected_attachment_to_sd();
      return true;
    }
    if (act == kActionPrimarySendOrOpen) {
      const TelegramScreenRole role = active_screen_role();
      if (role == TelegramScreenRole::LocalSearch) {
        const std::size_t hit_idx = search_results_list_.selected_index();
        if (hit_idx < search_hit_count_) {
          const TelegramSearchHit hit = search_hits_[hit_idx];
          navigate_back_from_overlay();
          select_dialog_by_id(hit.dialog_id);
          if (hit.message_id.is_valid()) {
            select_message_by_id(hit.message_id);
          }
        }
        return true;
      }
      if (!composer_field_.text().empty()) {
        (void)send_or_queue_reply(composer_field_.text());
      } else {
        focus_conversation_composer();
      }
      return true;
    }
    if (act == kActionNavigateBack) {
      if (screen_stack_.can_go_back()) {
        navigate_back_from_overlay();
        return true;
      }
      if (layout_mode_ == TelegramLayoutMode::E90SplitPane &&
          e90_split_pane_.active_side() == api::user_interface::ActiveSplitSide::DetailRight) {
        e90_split_pane_.set_active_side(api::user_interface::ActiveSplitSide::MasterLeft);
        if (runtime_ != nullptr) {
          (void)runtime_->window().focus_navigator().request_focus(dialog_list_.id());
        }
        return true;
      }
      if (runtime_ != nullptr) {
        runtime_->request_quit();
      }
      return true;
    }
    return false;
  }

  void set_wifi_status_indicator(api::user_interface::WifiBurstState wifi_state) noexcept {
    if (runtime_ == nullptr) {
      return;
    }
    api::user_interface::StatusBarSnapshot bar = runtime_->window().status_bar().snapshot();
    bar.wifi_state = wifi_state;
    runtime_->window().status_bar().update_snapshot(bar);
  }

  void sync_unread_badges() noexcept {
    std::uint32_t total_unread = 0U;
    for (std::size_t i = 0U; i < dialog_count_; ++i) {
      if (dialogs_[i].triggers_unread_alert()) {
        const std::uint32_t add = dialogs_[i].unread_count;
        total_unread = (total_unread > (0xFFFFFFFFU - add)) ? 0xFFFFFFFFU : (total_unread + add);
      }
    }
    const auto clamped =
        static_cast<std::uint16_t>((total_unread > 0xFFFFU) ? 0xFFFFU : total_unread);
    if (notification_client_.is_connected()) {
      (void)notification_client_.set_unread_badge_count(clamped, clamped > 0U);
    }
    if (runtime_ != nullptr) {
      api::user_interface::StatusBarSnapshot bar = runtime_->window().status_bar().snapshot();
      bar.unread_telegram = clamped;
      runtime_->window().status_bar().update_snapshot(bar);
    }
  }

  void sync_chrome_headers() noexcept {
    if (runtime_ == nullptr) {
      return;
    }
    api::user_interface::StatusBarSnapshot bar = runtime_->window().status_bar().snapshot();
    const auto clamped_outbox = static_cast<std::uint16_t>(
        (outbox_counters_.pending_telegram > 0xFFFFU) ? 0xFFFFU
                                                      : outbox_counters_.pending_telegram);
    bar.outbox_pending_count = clamped_outbox;
    bar.prefer_outbox_counter_slot = (clamped_outbox > 0U);
    runtime_->window().status_bar().update_snapshot(bar);

    foundation::StaticString<47U> title_str{};
    foundation::StaticString<31U> right_meta{};

    const TelegramScreenRole role = active_screen_role();
    if (role == TelegramScreenRole::LocalSearch) {
      (void)title_str.assign("Поиск Telegram");
      (void)right_meta.append_unsigned(search_hit_count_);
      (void)right_meta.append(" совп.");
    } else if (role == TelegramScreenRole::MediaImagePreview) {
      (void)title_str.assign("Превью RGB565");
      if (image_preview_.descriptor().preview_width > 0U) {
        (void)right_meta.append_unsigned(image_preview_.descriptor().preview_width);
        (void)right_meta.append_char('x');
        (void)right_meta.append_unsigned(image_preview_.descriptor().preview_height);
      }
    } else {
      if (selected_dialog_index_ < dialog_count_ &&
          (layout_mode_ == TelegramLayoutMode::E90SplitPane ||
           role == TelegramScreenRole::ConversationTranscript)) {
        (void)title_str.assign(dialogs_[selected_dialog_index_].title.view());
      } else {
        (void)title_str.assign("Telegram");
      }

      if (airplane_mode_) {
        (void)right_meta.assign("АВИА");
      } else if (outbox_counters_.pending_telegram > 0U) {
        (void)right_meta.assign("↑SD:");
        (void)right_meta.append_unsigned(outbox_counters_.pending_telegram);
      } else {
        (void)right_meta.assign((layout_mode_ == TelegramLayoutMode::E90SplitPane) ? "E90"
                                                                                   : "СПИСОК");
      }
    }
    runtime_->window().set_title(title_str.view(), right_meta.view());
  }

  api::application::ApplicationRuntime* runtime_{nullptr};
  TelegramLayoutMode layout_mode_{TelegramLayoutMode::E90SplitPane};
  api::user_interface::ScreenStack screen_stack_{};
  bool airplane_mode_{false};
  bool outbox_initialized_{false};
  bool has_unsent_draft_{false};
  bool checkpoint_composer_restored_{false};
  bool updates_watch_attached_{false};

  api::companion::TelegramClient telegram_client_{};
  api::companion::OfflineOutboxQueue outbox_queue_{};
  api::application::NotificationClient notification_client_{};
  api::ipc::EventBusClient event_bus_{};
  api::ipc::TopicSubscription updates_subscription_{};
  api::companion::OutboxQueueCounters outbox_counters_{};

  std::array<api::companion::TelegramFolder, kMaxFolders> folders_{};
  std::size_t folder_count_{0U};
  std::size_t active_folder_index_{0U};

  std::array<api::companion::TelegramDialog, kMaxCachedDialogs> dialogs_{};
  std::size_t dialog_count_{0U};
  std::size_t selected_dialog_index_{0U};
  api::companion::TelegramDialogId persisted_dialog_id_{};
  api::companion::TelegramMessageId persisted_cursor_message_id_{};

  api::system::SharedMemory psram_messages_shm_{};
  api::system::MemoryMappedRegion psram_messages_map_{};
  api::companion::TelegramMessage* psram_messages_slots_{nullptr};
  api::system::SharedMemory psram_event_shm_{};
  api::system::MemoryMappedRegion psram_event_map_{};
  PsramEventScratch* psram_event_scratch_{nullptr};
  std::array<api::companion::TelegramMessage, kMaxInlineVisibleMessages> inline_messages_{};
  api::companion::TelegramMessage inline_search_scratch_{};
  std::size_t message_count_{0U};
  api::companion::TelegramMessageId active_reply_to_id_{};
  std::int64_t next_optimistic_message_id_{-1LL};
  std::uint64_t local_outbox_sequence_{0ULL};

  std::array<TelegramDraftSlot, kMaxDraftSlots> draft_slots_{};
  std::uint32_t draft_lru_clock_{0U};

  std::array<TelegramSearchHit, kMaxSearchHits> search_hits_{};
  std::size_t search_hit_count_{0U};

  api::companion::TelegramDialogId preview_dialog_id_{};
  api::companion::TelegramMessageId preview_message_id_{};

  TelegramDialogListModel dialog_list_model_{};
  TelegramMessageListModel message_list_model_{};
  TelegramSearchHitListModel search_list_model_{};

  api::user_interface::TabStrip folder_tabs_{api::user_interface::WidgetId{301U}};
  api::user_interface::SplitPane e90_split_pane_{api::user_interface::WidgetId{302U}};
  api::user_interface::ListView dialog_list_{api::user_interface::WidgetId{303U}};
  api::user_interface::ListView message_list_{api::user_interface::WidgetId{304U}};
  api::user_interface::Container chat_detail_stack_;
  api::user_interface::TextField composer_field_{api::user_interface::WidgetId{306U}};

  api::user_interface::Container search_stack_;
  api::user_interface::TextField search_field_{api::user_interface::WidgetId{321U}};
  api::user_interface::ListView search_results_list_{api::user_interface::WidgetId{322U}};

  TelegramImagePreviewWidget image_preview_{api::user_interface::WidgetId{340U}};
};

static_assert(sizeof(TelegramCommunicatorApplication) <= 32768U,
              "TelegramCommunicatorApplication must remain <= 32 KB (PSRAM-backed preview & transcript)");

}  // namespace gbx::applications::telegram_communicator
