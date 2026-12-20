#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Application/ApplicationRuntime.hpp"
#include "gbx/Api/Application/Intent.hpp"
#include "gbx/Api/Application/IntentFilter.hpp"
#include "gbx/Api/Application/InvocationHandler.hpp"
#include "gbx/Api/Application/LocaleCatalog.hpp"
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
#include "gbx/Api/HardwareIo/ExpansionGpioClient.hpp"
#include "gbx/Api/HardwareIo/GpioPinConfig.hpp"
#include "gbx/Api/HardwareIo/HardwareDiagnosticsClient.hpp"
#include "gbx/Api/HardwareIo/I2cAddress.hpp"
#include "gbx/Api/HardwareIo/I2cProbeClient.hpp"
#include "gbx/Api/HardwareIo/SerialLineConfig.hpp"
#include "gbx/Api/HardwareIo/SerialMonitorSession.hpp"
#include "gbx/Api/HardwareIo/SerialPort.hpp"
#include "gbx/Api/HardwareIo/UsbModeClient.hpp"
#include "gbx/Api/HardwareIo/UsbOperatingMode.hpp"
#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Api/Input/KeyboardEvent.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Input/TrackballEvent.hpp"
#include "gbx/Api/MeshRadio/MeshProtocol.hpp"
#include "gbx/Api/MeshRadio/ProtocolSwitcher.hpp"
#include "gbx/Api/Networking/DnsResolver.hpp"
#include "gbx/Api/Networking/HttpClient.hpp"
#include "gbx/Api/Networking/HttpRequest.hpp"
#include "gbx/Api/Networking/IcmpPingClient.hpp"
#include "gbx/Api/Networking/IpAddress.hpp"
#include "gbx/Api/Networking/NetworkingError.hpp"
#include "gbx/Api/Networking/NtpClient.hpp"
#include "gbx/Api/Networking/SocketEndpoint.hpp"
#include "gbx/Api/Networking/SshClientSession.hpp"
#include "gbx/Api/Networking/TcpStream.hpp"
#include "gbx/Api/Networking/WifiBurstLease.hpp"
#include "gbx/Api/Networking/WifiManagerClient.hpp"
#include "gbx/Api/Networking/WifiProfile.hpp"
#include "gbx/Api/Power/CommunicationProfile.hpp"
#include "gbx/Api/Power/ProfileClient.hpp"
#include "gbx/Api/Security/HashDigest.hpp"
#include "gbx/Api/Security/KeyStoreClient.hpp"
#include "gbx/Api/Security/SshAgentClient.hpp"
#include "gbx/Api/Storage/Directory.hpp"
#include "gbx/Api/Storage/DirectoryEntry.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/Storage/SystemDirectories.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/MemoryMappedRegion.hpp"
#include "gbx/Api/System/SharedMemory.hpp"
#include "gbx/Api/System/SystemDiagnostics.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Api/UserInterface/Container.hpp"
#include "gbx/Api/UserInterface/LayoutConstraints.hpp"
#include "gbx/Api/UserInterface/ModalDialog.hpp"
#include "gbx/Api/UserInterface/ShortcutTable.hpp"
#include "gbx/Api/UserInterface/SoftKeyBar.hpp"
#include "gbx/Api/UserInterface/StatusBarModel.hpp"
#include "gbx/Api/UserInterface/TabStrip.hpp"
#include "gbx/Api/UserInterface/TextField.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Api/UserInterface/ToastOverlay.hpp"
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
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::applications::terminal {

enum class TerminalConsoleTab : std::uint8_t {
  LocalShell = 0U,             // Local Gearbox6 diagnostic & VFS shell
  OpenSshSession = 1U,         // Remote OpenSSHv2 session (`SshClientSession` + `SshAgentClient`)
  HardwareSerialMonitor = 2U,  // External UART field debugger (`SerialMonitorSession`)
};

enum class TerminalAnsiColor : std::uint8_t {
  DefaultText = 0U,
  ErrorRed = 1U,
  ReadyGreen = 2U,
  PendingAmber = 3U,
  LinkBlue = 4U,
  AccentMagenta = 5U,
  InfoCyan = 6U,
  MutedGray = 7U,
};

enum class OpenSshConnectionState : std::uint8_t {
  Disconnected = 0U,
  WakingWifiBurst = 1U,
  ResolvingHost = 2U,
  HandshakingTransport = 3U,
  AuthenticatingViaAgent = 4U,
  InteractiveShellReady = 5U,
};

struct ParsedSshTarget {
  foundation::StaticString<31U> username{};
  foundation::StaticString<95U> host{};
  std::uint16_t port{22U};
};

namespace detail {

template <std::size_t Cap>
constexpr void append_signed_i32(foundation::StaticString<Cap>& dst, std::int32_t val) noexcept {
  std::int64_t mag = val;
  if (mag < 0) {
    (void)dst.append_char('-');
    mag = -mag;
  }
  (void)dst.append_unsigned(static_cast<std::uint64_t>(mag));
}

template <std::size_t Cap>
constexpr void append_signed_i64(foundation::StaticString<Cap>& dst, std::int64_t val) noexcept {
  if (val < 0LL) {
    (void)dst.append_char('-');
    const std::uint64_t mag = static_cast<std::uint64_t>(-(val + 1LL)) + 1ULL;
    (void)dst.append_unsigned(mag);
    return;
  }
  (void)dst.append_unsigned(static_cast<std::uint64_t>(val));
}

[[nodiscard]] constexpr std::string_view trim_ascii(std::string_view sv) noexcept {
  while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' ||
                         sv.front() == '\n')) {
    sv.remove_prefix(1U);
  }
  while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' ||
                         sv.back() == '\n')) {
    sv.remove_suffix(1U);
  }
  return sv;
}

[[nodiscard]] constexpr std::pair<std::string_view, std::string_view> split_first_token(
    std::string_view command_line) noexcept {
  const std::string_view cleaned = trim_ascii(command_line);
  if (cleaned.empty()) {
    return {{}, {}};
  }
  std::size_t sep = 0U;
  while (sep < cleaned.size() && cleaned[sep] != ' ' && cleaned[sep] != '\t') {
    ++sep;
  }
  const std::string_view head = cleaned.substr(0U, sep);
  const std::string_view rest =
      (sep < cleaned.size()) ? trim_ascii(cleaned.substr(sep + 1U)) : std::string_view{};
  return {head, rest};
}

[[nodiscard]] constexpr bool parse_u32_decimal(std::string_view token,
                                               std::uint32_t& out_val) noexcept {
  if (token.empty()) {
    return false;
  }
  std::uint64_t acc = 0ULL;
  for (const char ch : token) {
    if (ch < '0' || ch > '9') {
      return false;
    }
    acc = (acc * 10ULL) + static_cast<std::uint64_t>(ch - '0');
    if (acc > 0xFFFFFFFFULL) {
      return false;
    }
  }
  out_val = static_cast<std::uint32_t>(acc);
  return true;
}

[[nodiscard]] constexpr bool parse_u8_hex_or_dec(std::string_view token,
                                                 std::uint8_t& out_val) noexcept {
  if (token.empty()) {
    return false;
  }
  std::uint32_t acc = 0U;
  if (token.size() > 2U && token[0] == '0' && (token[1] == 'x' || token[1] == 'X')) {
    const std::string_view digits = token.substr(2U);
    if (digits.empty() || digits.size() > 2U) {
      return false;
    }
    for (const char ch : digits) {
      std::uint32_t nibble = 0U;
      if (ch >= '0' && ch <= '9') {
        nibble = static_cast<std::uint32_t>(ch - '0');
      } else if (ch >= 'a' && ch <= 'f') {
        nibble = 10U + static_cast<std::uint32_t>(ch - 'a');
      } else if (ch >= 'A' && ch <= 'F') {
        nibble = 10U + static_cast<std::uint32_t>(ch - 'A');
      } else {
        return false;
      }
      acc = (acc << 4U) | nibble;
    }
    out_val = static_cast<std::uint8_t>(acc);
    return true;
  }
  if (!parse_u32_decimal(token, acc) || acc > 0xFFU) {
    return false;
  }
  out_val = static_cast<std::uint8_t>(acc);
  return true;
}

// Parses `[ssh://][user@]host[:port]` without dynamic allocation.
[[nodiscard]] inline foundation::Expected<ParsedSshTarget> parse_ssh_target(
    std::string_view raw_target) noexcept {
  std::string_view sv = trim_ascii(raw_target);
  if (sv.starts_with("ssh://")) {
    sv.remove_prefix(6U);
  } else if (sv.starts_with("ssh:")) {
    sv.remove_prefix(4U);
  }
  while (!sv.empty() && sv.back() == '/') {
    sv.remove_suffix(1U);
  }
  if (sv.empty()) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
  }

  ParsedSshTarget parsed{};
  (void)parsed.username.assign("gbx");

  if (const std::size_t at_pos = sv.find('@'); at_pos != std::string_view::npos) {
    const std::string_view user_part = sv.substr(0U, at_pos);
    if (user_part.empty() || !parsed.username.assign(user_part)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    sv = sv.substr(at_pos + 1U);
  }

  std::string_view host_part = sv;
  if (!sv.empty() && sv.front() == '[') {
    const std::size_t rb = sv.find(']');
    if (rb == std::string_view::npos) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    host_part = sv.substr(0U, rb + 1U);
    if (rb + 1U < sv.size()) {
      if (sv[rb + 1U] != ':') {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
      }
      std::uint32_t p32 = 0U;
      if (!parse_u32_decimal(sv.substr(rb + 2U), p32) || p32 == 0U || p32 > 65'535U) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
      }
      parsed.port = static_cast<std::uint16_t>(p32);
    }
  } else if (const std::size_t colon = sv.rfind(':'); colon != std::string_view::npos) {
    host_part = sv.substr(0U, colon);
    std::uint32_t p32 = 0U;
    if (!parse_u32_decimal(sv.substr(colon + 1U), p32) || p32 == 0U || p32 > 65'535U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    parsed.port = static_cast<std::uint16_t>(p32);
  }

  if (host_part.empty() || !parsed.host.assign(host_part)) {
    return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
  }
  return parsed;
}

[[nodiscard]] constexpr api::graphics::ColorRgb565 resolve_ansi_rgb565(
    TerminalAnsiColor color, const api::user_interface::ThemeTokens& theme) noexcept {
  switch (color) {
    case TerminalAnsiColor::DefaultText:
      return theme.colors.text_primary;
    case TerminalAnsiColor::ErrorRed:
      return theme.colors.error_accent;
    case TerminalAnsiColor::ReadyGreen:
      return theme.colors.status_ready;
    case TerminalAnsiColor::PendingAmber:
      return theme.colors.status_accent;
    case TerminalAnsiColor::LinkBlue:
    case TerminalAnsiColor::InfoCyan:
      return theme.colors.accent_link;
    case TerminalAnsiColor::AccentMagenta:
      return (theme.variant == api::user_interface::ThemeVariant::NightObsidianAmber)
                 ? api::graphics::ColorRgb565::from_hex(0xE89CFFU)
                 : api::graphics::ColorRgb565::from_hex(0x6B1D8CU);
    case TerminalAnsiColor::MutedGray:
      return theme.colors.text_muted;
  }
  return theme.colors.text_primary;
}

}  // namespace detail

// Zero-heap fixed-grid VT100/ANSI monospace terminal screen & circular scrollback widget sized for
// T-Deck Plus 320x240 (`Mono11` font, 46 columns, XOR-inverted cursor via `invert_rect`).
// Packs each cell into 4 bytes (21-bit Unicode codepoint + 3-bit ANSI color + 1-bit bold) with
// 32 inline rows (5.8 KB) and optional PSRAM `SharedMemory` expansion up to 128 scrollback rows.
class TerminalViewportWidget final : public api::user_interface::Widget {
 public:
  static constexpr std::size_t kMaxColumns = 46U;
  static constexpr std::size_t kInlineScrollbackRows = 32U;
  static constexpr std::size_t kPsramScrollbackRows = 96U;

  struct Cell {
    static constexpr std::uint32_t kGlyphMask = 0x001F'FFFFU;
    static constexpr std::uint32_t kFgShift = 21U;
    static constexpr std::uint32_t kFgMask = 0x07U;
    static constexpr std::uint32_t kBoldBit = (1U << 24U);

    std::uint32_t packed{static_cast<std::uint32_t>(U' ')};

    constexpr Cell() noexcept = default;
    constexpr Cell(char32_t codepoint, TerminalAnsiColor color, bool is_bold) noexcept
        : packed((static_cast<std::uint32_t>(codepoint) & kGlyphMask) |
                 ((static_cast<std::uint32_t>(color) & kFgMask) << kFgShift) |
                 (is_bold ? kBoldBit : 0U)) {}

    [[nodiscard]] constexpr char32_t glyph() const noexcept {
      return static_cast<char32_t>(packed & kGlyphMask);
    }
    [[nodiscard]] constexpr TerminalAnsiColor fg() const noexcept {
      return static_cast<TerminalAnsiColor>((packed >> kFgShift) & kFgMask);
    }
    [[nodiscard]] constexpr bool bold() const noexcept { return (packed & kBoldBit) != 0U; }
  };

  static_assert(sizeof(Cell) == 4U, "TerminalViewportWidget::Cell must stay tightly packed (4 B)");

  explicit TerminalViewportWidget(
      api::user_interface::WidgetId widget_id = api::user_interface::WidgetId{410U}) noexcept
      : Widget(widget_id, api::user_interface::WidgetKind::Custom,
               api::user_interface::WidgetStateFlag::Visible |
                   api::user_interface::WidgetStateFlag::Enabled |
                   api::user_interface::WidgetStateFlag::Focusable) {
    clear_screen();
  }

  // Optionally upgrades scrollback storage to an external PSRAM `SharedMemory` region while
  // preserving the most recent inline lines. Safe no-op if kernel VMO allocation is unavailable.
  [[nodiscard]] bool upgrade_to_psram_scrollback(
      std::size_t rows = kPsramScrollbackRows) noexcept {
    if (rows <= kInlineScrollbackRows || rows > 256U) {
      return false;
    }
    const std::size_t cell_count = rows * kMaxColumns;
    const std::size_t byte_len = cell_count * sizeof(Cell);
    auto vmo = api::system::SharedMemory::create(
        byte_len, api::system::MemoryPlacement::PsramDefault,
        api::system::SharedMemoryFlags{api::system::SharedMemoryFlag::ZeroOnCommit});
    if (!vmo.has_value()) {
      return false;
    }
    auto map = api::system::MemoryMappedRegion::map(
        vmo.value(), api::system::MapProtection::read_write(), 0U, byte_len);
    if (!map.has_value()) {
      return false;
    }
    auto dst_span = map.value().as_span<Cell>(0U);
    if (!dst_span.has_value() || dst_span.value().size() < cell_count) {
      return false;
    }
    for (Cell& c : dst_span.value().subspan(0U, cell_count)) {
      c = Cell{};
    }

    const std::size_t old_rows = active_row_capacity();
    const std::size_t existing =
        (total_committed_lines_ < old_rows) ? total_committed_lines_ : old_rows;
    const std::size_t keep = (existing < rows) ? existing : rows;
    for (std::size_t idx = 0U; idx < keep; ++idx) {
      const std::size_t back = keep - 1U - idx;
      const std::size_t old_slot = (head_row_ + old_rows - back) % old_rows;
      const std::span<const Cell> src_row = row_span_const(old_slot);
      std::memcpy(dst_span.value().data() + (idx * kMaxColumns), src_row.data(),
                  kMaxColumns * sizeof(Cell));
    }
    psram_vmo_ = std::move(vmo.value());
    psram_map_ = std::move(map.value());
    external_cells_ = dst_span.value().subspan(0U, cell_count);
    external_rows_ = rows;
    head_row_ = (keep > 0U) ? (keep - 1U) : 0U;
    invalidate();
    return true;
  }

  void clear_screen() noexcept {
    const std::size_t cap = active_row_capacity();
    for (std::size_t r = 0U; r < cap; ++r) {
      clear_row(row_span_mut(r));
    }
    head_row_ = 0U;
    total_committed_lines_ = 1U;
    cursor_col_ = 0U;
    scroll_up_rows_ = 0U;
    current_fg_ = TerminalAnsiColor::DefaultText;
    current_bold_ = false;
    esc_state_ = EscapeState::Ground;
    csi_len_ = 0U;
    invalidate();
  }

  [[nodiscard]] std::size_t active_row_capacity() const noexcept {
    return (!external_cells_.empty() && external_rows_ > 0U) ? external_rows_
                                                             : kInlineScrollbackRows;
  }
  [[nodiscard]] std::size_t total_lines() const noexcept { return total_committed_lines_; }
  [[nodiscard]] std::size_t scroll_up_offset() const noexcept { return scroll_up_rows_; }
  [[nodiscard]] std::size_t cursor_column() const noexcept { return cursor_col_; }

  // Feeds arbitrary UTF-8 + VT100/ANSI CSI escape stream (`\x1b[...m`, `\x1b[2J`, `\x1b[K`, `\x1b[H`).
  void write_utf8(std::string_view text) noexcept {
    std::size_t pos = 0U;
    while (pos < text.size()) {
      const char ch = text[pos];
      if (esc_state_ == EscapeState::SawEsc) {
        ++pos;
        if (ch == '[') {
          esc_state_ = EscapeState::InCsi;
          csi_len_ = 0U;
        } else {
          esc_state_ = EscapeState::Ground;
        }
        continue;
      }
      if (esc_state_ == EscapeState::InCsi) {
        ++pos;
        if (ch >= 0x40 && ch <= 0x7E) {
          apply_csi_sequence(ch, std::string_view{csi_buf_.data(), csi_len_});
          esc_state_ = EscapeState::Ground;
          csi_len_ = 0U;
        } else if (csi_len_ < csi_buf_.size()) {
          csi_buf_[csi_len_++] = ch;
        }
        continue;
      }

      if (ch == '\x1b') {
        esc_state_ = EscapeState::SawEsc;
        ++pos;
        continue;
      }
      if (ch == '\r') {
        cursor_col_ = 0U;
        ++pos;
        continue;
      }
      if (ch == '\n') {
        advance_newline();
        ++pos;
        continue;
      }
      if (ch == '\b') {
        if (cursor_col_ > 0U) {
          --cursor_col_;
          row_span_mut(head_row_)[cursor_col_] = Cell{U' ', current_fg_, false};
        }
        ++pos;
        continue;
      }
      if (ch == '\t') {
        const std::size_t next_stop = ((cursor_col_ / 4U) + 1U) * 4U;
        std::span<Cell> cur_row = row_span_mut(head_row_);
        while (cursor_col_ < next_stop && cursor_col_ < kMaxColumns) {
          cur_row[cursor_col_++] = Cell{U' ', current_fg_, false};
        }
        if (cursor_col_ >= kMaxColumns) {
          advance_newline();
        }
        ++pos;
        continue;
      }

      const auto dec = foundation::utf8::decode_one(text.substr(pos));
      pos += (dec.byte_length == 0U) ? 1U : dec.byte_length;
      if (dec.codepoint < 0x20U) {
        continue;
      }
      if (cursor_col_ >= kMaxColumns) {
        advance_newline();
      }
      row_span_mut(head_row_)[cursor_col_++] = Cell{dec.codepoint, current_fg_, current_bold_};
    }
    scroll_up_rows_ = 0U;
    invalidate();
  }

  void write_line(std::string_view line_utf8,
                  TerminalAnsiColor color = TerminalAnsiColor::DefaultText) noexcept {
    const TerminalAnsiColor prev_color = current_fg_;
    current_fg_ = color;
    write_utf8(line_utf8);
    write_utf8("\n");
    current_fg_ = prev_color;
  }

  // Formats one scrollback row back into UTF-8 for clipboard export or host test assertions.
  [[nodiscard]] foundation::StaticString<kMaxColumns * 4U> read_recent_line(
      std::size_t lines_back_from_head = 0U) const noexcept {
    foundation::StaticString<kMaxColumns * 4U> out{};
    const std::size_t cap = active_row_capacity();
    if (lines_back_from_head >= total_committed_lines_ || lines_back_from_head >= cap) {
      return out;
    }
    const std::size_t slot = (head_row_ + cap - lines_back_from_head) % cap;
    const std::span<const Cell> row = row_span_const(slot);
    std::size_t trimmed_end = kMaxColumns;
    while (trimmed_end > 0U && row[trimmed_end - 1U].glyph() == U' ') {
      --trimmed_end;
    }
    for (std::size_t c = 0U; c < trimmed_end; ++c) {
      char enc[4]{};
      const std::uint8_t n = foundation::utf8::encode_one(row[c].glyph(), enc);
      (void)out.append(std::string_view{enc, n});
    }
    return out;
  }

  void scroll_by_lines(std::int32_t delta_up) noexcept {
    const std::size_t cap = active_row_capacity();
    const std::size_t max_back =
        (total_committed_lines_ > 1U)
            ? ((total_committed_lines_ - 1U < (cap - 1U)) ? (total_committed_lines_ - 1U)
                                                          : (cap - 1U))
            : 0U;
    std::int64_t next = static_cast<std::int64_t>(scroll_up_rows_) + delta_up;
    if (next < 0) {
      next = 0;
    } else if (static_cast<std::size_t>(next) > max_back) {
      next = static_cast<std::int64_t>(max_back);
    }
    if (static_cast<std::size_t>(next) != scroll_up_rows_) {
      scroll_up_rows_ = static_cast<std::size_t>(next);
      invalidate();
    }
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

    const api::graphics::BitmapFont& font = theme.typography.mono;
    const std::uint16_t line_h = (font.line_height() >= 10U) ? font.line_height() : 12U;
    const std::uint16_t cell_w =
        (font.lookup_glyph(U'M').descriptor.advance_px > 0U)
            ? font.lookup_glyph(U'M').descriptor.advance_px
            : 6U;

    const std::uint16_t inner_h =
        (box.height > 4U) ? static_cast<std::uint16_t>(box.height - 4U) : box.height;
    const std::size_t visible_rows = (inner_h / line_h > 0U) ? (inner_h / line_h) : 1U;
    const std::size_t cap = active_row_capacity();
    const std::size_t available_history =
        (total_committed_lines_ <= cap) ? total_committed_lines_ : cap;
    const std::size_t effective_lines =
        (available_history > scroll_up_rows_) ? (available_history - scroll_up_rows_) : 1U;
    const std::size_t rows_to_draw =
        (effective_lines < visible_rows) ? effective_lines : visible_rows;

    const std::int16_t base_x = static_cast<std::int16_t>(box.x + 4);
    const std::int16_t base_y = static_cast<std::int16_t>(box.y + 2);

    for (std::size_t vis_idx = 0U; vis_idx < rows_to_draw; ++vis_idx) {
      const std::size_t back_from_bottom = (rows_to_draw - 1U - vis_idx) + scroll_up_rows_;
      const std::size_t ring_idx = (head_row_ + cap - back_from_bottom) % cap;
      const std::span<const Cell> row_cells = row_span_const(ring_idx);
      const std::int16_t row_y =
          static_cast<std::int16_t>(base_y + static_cast<std::int16_t>(vis_idx * line_h));

      std::int16_t pen_x = base_x;
      for (std::size_t col = 0U; col < kMaxColumns; ++col) {
        if (pen_x + cell_w > box.right() - 4) {
          break;
        }
        const Cell cell = row_cells[col];
        if (cell.glyph() != U' ') {
          char utf8_ch[5]{};
          const std::uint8_t n = foundation::utf8::encode_one(cell.glyph(), utf8_ch);
          const api::graphics::ColorRgb565 fg_rgb = detail::resolve_ansi_rgb565(cell.fg(), theme);
          const api::graphics::BitmapFont& use_font =
              cell.bold() ? theme.typography.bold : theme.typography.mono;
          (void)painter.draw_text(api::graphics::Point{pen_x, row_y}, use_font,
                                  std::string_view{utf8_ch, n}, fg_rgb);
        }
        pen_x = static_cast<std::int16_t>(pen_x + static_cast<std::int16_t>(cell_w));
      }

      if (back_from_bottom == 0U) {
        const std::size_t clamped_col =
            (cursor_col_ < kMaxColumns) ? cursor_col_ : (kMaxColumns - 1U);
        const std::int16_t cur_x = static_cast<std::int16_t>(
            base_x + static_cast<std::int16_t>(clamped_col * cell_w));
        if (cur_x + cell_w <= box.right() - 2) {
          painter.invert_rect(api::graphics::Rectangle{cur_x, row_y, cell_w, line_h});
        }
      }
    }

    if (available_history > visible_rows) {
      const std::uint16_t sb_w = theme.geometry.scrollbar_width_px;
      const api::graphics::Rectangle track_rect{
          static_cast<std::int16_t>(box.right() - static_cast<std::int32_t>(sb_w)),
          box.y,
          sb_w,
          box.height,
      };
      painter.fill_rect(track_rect, theme.colors.surface_elevated);
      std::uint16_t thumb_h = static_cast<std::uint16_t>(
          (static_cast<std::uint32_t>(box.height) * visible_rows) / available_history);
      if (thumb_h < theme.geometry.scrollbar_min_thumb_height_px) {
        thumb_h = theme.geometry.scrollbar_min_thumb_height_px;
      }
      const std::size_t max_scroll = available_history - visible_rows;
      const std::size_t clamped_scroll =
          (scroll_up_rows_ <= max_scroll) ? scroll_up_rows_ : max_scroll;
      const std::uint16_t travel =
          (box.height > thumb_h) ? static_cast<std::uint16_t>(box.height - thumb_h) : 0U;
      const std::uint16_t thumb_off =
          (max_scroll > 0U)
              ? static_cast<std::uint16_t>(
                    (static_cast<std::uint32_t>(travel) * (max_scroll - clamped_scroll)) /
                    max_scroll)
              : travel;
      painter.fill_rect(
          api::graphics::Rectangle{track_rect.x,
                                   static_cast<std::int16_t>(track_rect.y + thumb_off), sb_w,
                                   thumb_h},
          is_focused() ? theme.colors.accent_link : theme.colors.text_muted);
    }
  }

  [[nodiscard]] api::user_interface::EventOutcome on_key_event(
      const api::input::KeyboardEvent& event) noexcept override {
    if (!event.is_press_or_repeat()) {
      return api::user_interface::EventOutcome::Ignored;
    }
    if (event.physical_key == api::input::PhysicalKeyCode::TrackballUp) {
      scroll_by_lines(1);
      return api::user_interface::EventOutcome::HandledNeedsRepaint;
    }
    if (event.physical_key == api::input::PhysicalKeyCode::TrackballDown) {
      scroll_by_lines(-1);
      return api::user_interface::EventOutcome::HandledNeedsRepaint;
    }
    return api::user_interface::EventOutcome::Ignored;
  }

  [[nodiscard]] api::user_interface::EventOutcome on_trackball_event(
      const api::input::TrackballEvent& event) noexcept override {
    if (event.delta_y != 0) {
      scroll_by_lines(-static_cast<std::int32_t>(event.accelerated_steps_y != 0
                                                      ? event.accelerated_steps_y
                                                      : event.delta_y));
      return api::user_interface::EventOutcome::HandledNeedsRepaint;
    }
    return api::user_interface::EventOutcome::Ignored;
  }

 private:
  enum class EscapeState : std::uint8_t {
    Ground = 0U,
    SawEsc = 1U,
    InCsi = 2U,
  };

  [[nodiscard]] std::span<Cell> row_span_mut(std::size_t row_idx) noexcept {
    if (!external_cells_.empty() && row_idx < external_rows_) {
      return external_cells_.subspan(row_idx * kMaxColumns, kMaxColumns);
    }
    return std::span<Cell>{inline_ring_[row_idx % kInlineScrollbackRows].data(), kMaxColumns};
  }

  [[nodiscard]] std::span<const Cell> row_span_const(std::size_t row_idx) const noexcept {
    if (!external_cells_.empty() && row_idx < external_rows_) {
      return external_cells_.subspan(row_idx * kMaxColumns, kMaxColumns);
    }
    return std::span<const Cell>{inline_ring_[row_idx % kInlineScrollbackRows].data(), kMaxColumns};
  }

  static void clear_row(std::span<Cell> row) noexcept {
    for (Cell& c : row) {
      c = Cell{};
    }
  }

  void advance_newline() noexcept {
    cursor_col_ = 0U;
    head_row_ = (head_row_ + 1U) % active_row_capacity();
    clear_row(row_span_mut(head_row_));
    ++total_committed_lines_;
  }

  void apply_csi_sequence(char final_byte, std::string_view params) noexcept {
    if (final_byte == 'J') {
      if (params == "2") {
        clear_screen();
      }
      return;
    }
    if (final_byte == 'K') {
      std::span<Cell> cur = row_span_mut(head_row_);
      for (std::size_t c = cursor_col_; c < kMaxColumns; ++c) {
        cur[c] = Cell{};
      }
      return;
    }
    if (final_byte == 'H' || final_byte == 'f') {
      cursor_col_ = 0U;
      return;
    }
    if (final_byte != 'm') {
      return;
    }
    if (params.empty()) {
      current_fg_ = TerminalAnsiColor::DefaultText;
      current_bold_ = false;
      return;
    }
    std::size_t cursor = 0U;
    while (cursor <= params.size()) {
      const std::size_t semi = params.find(';', cursor);
      const std::string_view tok =
          (semi == std::string_view::npos) ? params.substr(cursor)
                                           : params.substr(cursor, semi - cursor);
      std::uint32_t code = 0U;
      if (tok.empty() || detail::parse_u32_decimal(tok, code)) {
        apply_sgr_code(code);
      }
      if (semi == std::string_view::npos) {
        break;
      }
      cursor = semi + 1U;
    }
  }

  void apply_sgr_code(std::uint32_t sgr) noexcept {
    switch (sgr) {
      case 0U:
        current_fg_ = TerminalAnsiColor::DefaultText;
        current_bold_ = false;
        break;
      case 1U:
        current_bold_ = true;
        break;
      case 22U:
        current_bold_ = false;
        break;
      case 30U:
      case 90U:
        current_fg_ = TerminalAnsiColor::MutedGray;
        break;
      case 31U:
      case 91U:
        current_fg_ = TerminalAnsiColor::ErrorRed;
        break;
      case 32U:
      case 92U:
        current_fg_ = TerminalAnsiColor::ReadyGreen;
        break;
      case 33U:
      case 93U:
        current_fg_ = TerminalAnsiColor::PendingAmber;
        break;
      case 34U:
      case 94U:
        current_fg_ = TerminalAnsiColor::LinkBlue;
        break;
      case 35U:
      case 95U:
        current_fg_ = TerminalAnsiColor::AccentMagenta;
        break;
      case 36U:
      case 96U:
        current_fg_ = TerminalAnsiColor::InfoCyan;
        break;
      case 37U:
      case 39U:
      case 97U:
        current_fg_ = TerminalAnsiColor::DefaultText;
        break;
      default:
        break;
    }
  }

  std::array<std::array<Cell, kMaxColumns>, kInlineScrollbackRows> inline_ring_{};
  api::system::SharedMemory psram_vmo_{};
  api::system::MemoryMappedRegion psram_map_{};
  std::span<Cell> external_cells_{};
  std::size_t external_rows_{0U};
  std::size_t head_row_{0U};
  std::size_t total_committed_lines_{1U};
  std::size_t cursor_col_{0U};
  std::size_t scroll_up_rows_{0U};
  TerminalAnsiColor current_fg_{TerminalAnsiColor::DefaultText};
  bool current_bold_{false};
  EscapeState esc_state_{EscapeState::Ground};
  std::array<char, 24U> csi_buf_{};
  std::size_t csi_len_{0U};
};

// Encrypted RFC 4253/4252/4254 OpenSSH session controller backed by `networking::SshClientSession`:
//   1. Radio Power Invariant: acquires a move-only RAII `WifiBurstLease` (`InteractiveAiOrSsh`)
//      when connecting and drops it immediately upon `disconnect()` (`0 mA` Wi-Fi draw!).
//   2. Key Isolation Invariant: private Ed25519 / NIST P-256 keys NEVER enter Terminal memory;
//      `SshClientSession::connect_with_agent` delegates signing out-of-process to `SshAgentClient`.
//   3. Host Key Verification: enforces `known_hosts` (TOFU / Strict) or pinned SHA-256 host key
//      verification BEFORE any `ssh-userauth` packet leaves the device.
class OpenSshSessionController {
 public:
  OpenSshSessionController() noexcept = default;
  OpenSshSessionController(const OpenSshSessionController&) = delete;
  OpenSshSessionController& operator=(const OpenSshSessionController&) = delete;
  ~OpenSshSessionController() noexcept { disconnect(); }

  void bind_clients(api::networking::WifiManagerClient&& wifi_client,
                    api::networking::DnsResolver&& dns_resolver,
                    api::security::SshAgentClient&& ssh_agent) noexcept {
    wifi_client_ = std::move(wifi_client);
    dns_resolver_ = std::move(dns_resolver);
    ssh_agent_ = std::move(ssh_agent);
  }

  void set_wifi_client(api::networking::WifiManagerClient&& wifi_client) noexcept {
    wifi_client_ = std::move(wifi_client);
  }
  void set_dns_resolver(api::networking::DnsResolver&& dns_resolver) noexcept {
    dns_resolver_ = std::move(dns_resolver);
  }
  void set_ssh_agent(api::security::SshAgentClient&& ssh_agent) noexcept {
    ssh_agent_ = std::move(ssh_agent);
  }

  void set_host_key_policy(api::networking::SshHostKeyPolicy policy) noexcept {
    host_key_policy_ = policy;
  }
  void set_known_hosts_path(const api::storage::Path& path) noexcept { known_hosts_path_ = path; }
  void set_pinned_host_key_sha256(const api::security::Sha256DigestValue& digest) noexcept {
    pinned_host_key_sha256_ = digest;
    host_key_policy_ = api::networking::SshHostKeyPolicy::StrictPinnedSha256;
  }

  [[nodiscard]] api::networking::WifiManagerClient& wifi_client() noexcept { return wifi_client_; }
  [[nodiscard]] const api::networking::WifiManagerClient& wifi_client() const noexcept {
    return wifi_client_;
  }
  [[nodiscard]] api::networking::DnsResolver& dns_resolver() noexcept { return dns_resolver_; }
  [[nodiscard]] const api::networking::DnsResolver& dns_resolver() const noexcept {
    return dns_resolver_;
  }
  [[nodiscard]] api::security::SshAgentClient& ssh_agent() noexcept { return ssh_agent_; }
  [[nodiscard]] const api::security::SshAgentClient& ssh_agent() const noexcept {
    return ssh_agent_;
  }

  [[nodiscard]] OpenSshConnectionState state() const noexcept { return state_; }
  [[nodiscard]] bool is_connected() const noexcept {
    return state_ == OpenSshConnectionState::InteractiveShellReady && ssh_session_.is_open();
  }
  [[nodiscard]] bool holds_wifi_burst_lease() const noexcept { return burst_lease_.is_active(); }
  [[nodiscard]] const ParsedSshTarget& active_target() const noexcept { return target_; }
  [[nodiscard]] const api::networking::SshClientSession& session() const noexcept {
    return ssh_session_;
  }
  [[nodiscard]] api::system::BorrowedHandle wait_handle() const noexcept {
    return ssh_session_.wait_handle();
  }
  [[nodiscard]] api::networking::SshIoReadinessInterest readiness_interest() const noexcept {
    return io_interest_;
  }
  [[nodiscard]] std::string_view active_key_fingerprint() const noexcept {
    return active_fingerprint_.view();
  }
  [[nodiscard]] std::string_view server_host_key_fingerprint() const noexcept {
    return ssh_session_.server_host_key().formatted_fingerprint.view();
  }

  // Connects over encrypted RFC 4253 SSHv2 (`curve25519-sha256` + AEAD) with `known_hosts` host-key
  // verification and out-of-process `SshAgentClient` authentication, then opens either an
  // interactive 46x14 PTY shell (`remote_exec_command.empty()`) or a one-shot `"exec"` channel.
  [[nodiscard]] foundation::Status connect_to_host(
      std::string_view target_spec, bool airplane_blocked, TerminalViewportWidget& console,
      std::string_view remote_exec_command = {}) noexcept {
    if (airplane_blocked) {
      console.write_line("ssh: отказ — активен профиль «В самолёте» (0 мА радио)",
                         TerminalAnsiColor::ErrorRed);
      return foundation::StatusCode::AccessDenied;
    }
    const auto parsed = detail::parse_ssh_target(target_spec);
    if (!parsed.has_value()) {
      console.write_line("ssh: синтаксис: ssh [user@]host[:port] [команда]",
                         TerminalAnsiColor::PendingAmber);
      return parsed.error();
    }

    disconnect();
    target_ = parsed.value();

    // Step 1: Acquire on-demand RAII `WifiBurstLease` (`InteractiveAiOrSsh`).
    state_ = OpenSshConnectionState::WakingWifiBurst;
    if (wifi_client_.is_connected()) {
      auto lease_res = wifi_client_.acquire_burst_lease(
          api::networking::BurstPurpose::InteractiveAiOrSsh, "terminal_ssh",
          foundation::Deadline::immediate());
      if (!lease_res.has_value()) {
        state_ = OpenSshConnectionState::Disconnected;
        console.write_line("ssh: не удалось поднять Wi-Fi пакет (проверьте профиль Wi-Fi)",
                           TerminalAnsiColor::ErrorRed);
        return lease_res.error();
      }
      burst_lease_ = std::move(lease_res.value());
    }

    // Step 2: Resolve IP literal or DNS / `.local` mDNS hostname.
    state_ = OpenSshConnectionState::ResolvingHost;
    foundation::Optional<api::networking::IpAddress> resolved_ip{};
    if (const auto lit = api::networking::DnsResolver::try_resolve_ip_literal(target_.host.view());
        lit.has_value()) {
      resolved_ip = lit.value().primary_address();
    } else if (dns_resolver_.is_connected()) {
      if (const auto dns =
              dns_resolver_.resolve_host(target_.host.view(), foundation::Deadline::immediate());
          dns.has_value()) {
        resolved_ip = dns.value().primary_address();
      }
    }
    if (!resolved_ip.has_value()) {
      disconnect();
      console.write_line("ssh: не удалось разрешить имя узла через DNS/mDNS",
                         TerminalAnsiColor::ErrorRed);
      return foundation::StatusCode::NotFound;
    }

    // Step 3: Select preferred public SSH identity from isolated `SshAgentClient` (`KeyStore`).
    state_ = OpenSshConnectionState::AuthenticatingViaAgent;
    if (!ssh_agent_.is_connected()) {
      disconnect();
      console.write_line("ssh: изолированный SshAgentClient недоступен (ключи заблокированы)",
                         TerminalAnsiColor::ErrorRed);
      return foundation::StatusCode::InvalidHandle;
    }
    api::networking::SshSessionConfiguration ssh_cfg{};
    (void)ssh_cfg.username.assign(target_.username.view());
    (void)ssh_cfg.remote_hostname.assign(target_.host.view());
    ssh_cfg.remote_port = target_.port;
    ssh_cfg.host_key_policy = host_key_policy_;
    ssh_cfg.known_hosts_path = known_hosts_path_;
    ssh_cfg.pinned_host_key_sha256 = pinned_host_key_sha256_;
    ssh_cfg.preferred_cipher = api::networking::SshPacketCipher::ChaCha20Poly1305OpenSsh;

    {
      std::array<api::security::SshAgentIdentity, 2U> identities{};
      if (const auto cnt =
              ssh_agent_.list_identities(identities, foundation::Deadline::immediate());
          cnt.has_value() && cnt.value() > 0U) {
        ssh_cfg.preferred_agent_key_slot = identities[0].slot_id;
        (void)active_fingerprint_.assign(identities[0].sha256_fingerprint.view());
      }
    }

    // Step 4: Connect TCP transport and run full encrypted SSHv2 KEX + host-key + agent userauth.
    state_ = OpenSshConnectionState::HandshakingTransport;
    const api::networking::SocketEndpoint remote_ep{resolved_ip.value(), target_.port};
    auto tcp_res =
        api::networking::TcpStream::connect(remote_ep, {}, foundation::Deadline::immediate());
    if (!tcp_res.has_value()) {
      disconnect();
      foundation::StaticString<95U> err_msg{};
      (void)err_msg.assign("ssh: TCP-соединение с ");
      (void)remote_ep.format_into(err_msg);
      (void)err_msg.append(" отклонено");
      console.write_line(err_msg.view(), TerminalAnsiColor::ErrorRed);
      return tcp_res.error();
    }

    auto ssh_res = api::networking::SshClientSession::connect_with_agent(
        std::move(tcp_res.value()), ssh_cfg, ssh_agent_, foundation::Deadline::immediate());
    if (!ssh_res.has_value()) {
      const foundation::Status err = ssh_res.error();
      disconnect();
      api::networking::NetworkingError net_err{};
      if (api::networking::try_extract_networking_error(err, net_err)) {
        if (net_err == api::networking::NetworkingError::SshHostKeyMismatch) {
          console.write_line("ssh: ОПАСНОСТЬ — ключ узла не совпадает с known_hosts!",
                             TerminalAnsiColor::ErrorRed);
        } else if (net_err == api::networking::NetworkingError::SshUserAuthRejected) {
          console.write_line("ssh: сервер отклонил ключ из SshAgentClient",
                             TerminalAnsiColor::ErrorRed);
        } else {
          foundation::StaticString<95U> detail_msg{};
          (void)detail_msg.assign("ssh: ошибка протокола: ");
          (void)detail_msg.append(api::networking::networking_error_name(net_err));
          console.write_line(detail_msg.view(), TerminalAnsiColor::ErrorRed);
        }
      } else {
        console.write_line("ssh: ошибка шифрованного рукопожатия SSHv2",
                           TerminalAnsiColor::ErrorRed);
      }
      return err;
    }
    ssh_session_ = std::move(ssh_res.value());

    // Step 5: Open encrypted RFC 4254 PTY shell or one-shot `exec` channel.
    api::networking::SshPtyDimensions pty{};
    pty.columns = static_cast<std::uint16_t>(TerminalViewportWidget::kMaxColumns);
    pty.rows = 14U;
    pty.pixel_width = 320U;
    pty.pixel_height = 196U;
    const foundation::Status chan_st =
        remote_exec_command.empty()
            ? ssh_session_.open_interactive_pty_shell(pty, foundation::Deadline::immediate())
            : ssh_session_.exec_command(remote_exec_command, false, pty,
                                        foundation::Deadline::immediate());
    if (!chan_st.is_ok()) {
      disconnect();
      console.write_line("ssh: сервер отклонил открытие шифрованного канала PTY/exec",
                         TerminalAnsiColor::ErrorRed);
      return chan_st;
    }

    state_ = OpenSshConnectionState::InteractiveShellReady;
    io_interest_ = api::networking::SshIoReadinessInterest::WantRead;

    foundation::StaticString<127U> ok_line{};
    (void)ok_line.assign("SSHv2 AEAD -> ");
    (void)ok_line.append(target_.username.view());
    (void)ok_line.append_char('@');
    (void)ok_line.append(target_.host.view());
    (void)ok_line.append(" [");
    (void)ok_line.append(api::networking::ssh_packet_cipher_name(
        ssh_session_.handshake_metadata().negotiated_cipher));
    (void)ok_line.append_char(']');
    console.write_line(ok_line.view(), TerminalAnsiColor::ReadyGreen);

    if (!ssh_session_.server_host_key().formatted_fingerprint.empty()) {
      foundation::StaticString<111U> host_fp{};
      (void)host_fp.assign(ssh_session_.server_host_key().newly_recorded_via_tofu
                               ? "known_hosts TOFU: "
                               : "HostKey OK: ");
      (void)host_fp.append(ssh_session_.server_host_key().formatted_fingerprint.view());
      console.write_line(host_fp.view(), TerminalAnsiColor::InfoCyan);
    }

    drain_available_rx(console);
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status send_remote_line(std::string_view line_utf8,
                                                    TerminalViewportWidget& console) noexcept {
    if (!is_connected()) {
      return foundation::StatusCode::InvalidState;
    }
    if (burst_lease_.is_active()) {
      (void)burst_lease_.renew();
    }
    const foundation::Status wr = ssh_session_.write_stdin_all(
        std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(line_utf8.data()),
                                      line_utf8.size()},
        foundation::Deadline::immediate());
    if (!wr.is_ok()) {
      disconnect();
      console.write_line("ssh: обрыв шифрованного канала (Wi-Fi пакет освобождён -> 0 мА)",
                         TerminalAnsiColor::PendingAmber);
      return wr;
    }
    const std::uint8_t nl = static_cast<std::uint8_t>('\n');
    const foundation::Status nl_st = ssh_session_.write_stdin_all(
        std::span<const std::uint8_t>{&nl, 1U}, foundation::Deadline::immediate());
    if (!nl_st.is_ok()) {
      disconnect();
      console.write_line("ssh: обрыв канала при передаче перевода строки",
                         TerminalAnsiColor::PendingAmber);
      return nl_st;
    }
    drain_available_rx(console);
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status send_remote_signal(std::string_view sig_name) noexcept {
    if (!is_connected()) {
      return foundation::StatusCode::InvalidState;
    }
    return ssh_session_.send_signal(sig_name, foundation::Deadline::immediate());
  }

  // Non-blocking drain of decrypted RFC 4254 stdout/stderr frames; updates `io_interest_` for
  // `EventLoop::watch_handle` readiness multiplexing. Returns true if any output or state changed.
  bool drain_available_rx(TerminalViewportWidget& console) noexcept {
    if (!ssh_session_.is_open()) {
      return false;
    }
    bool progressed = false;
    std::array<std::uint8_t, 256U> rx_buf{};
    for (std::size_t iter = 0U; iter < 8U; ++iter) {
      api::networking::SshIoReadinessInterest next_interest =
          api::networking::SshIoReadinessInterest::WantRead;
      const auto res = ssh_session_.try_read_channel(rx_buf, &next_interest);
      if (!res.has_value()) {
        if (res.error().code() == foundation::StatusCode::WouldBlock) {
          io_interest_ = (next_interest == api::networking::SshIoReadinessInterest::None)
                             ? api::networking::SshIoReadinessInterest::WantRead
                             : next_interest;
          break;
        }
        disconnect();
        console.write_line("[SSH транспорт прерван — Wi-Fi пакет освобождён -> 0 мА]",
                           TerminalAnsiColor::PendingAmber);
        progressed = true;
        break;
      }

      const api::networking::SshChannelReadResult& ev = res.value();
      if (ev.stream_kind == api::networking::SshChannelStreamKind::StdoutData &&
          ev.bytes_read > 0U) {
        const std::size_t bounded = (ev.bytes_read <= rx_buf.size()) ? ev.bytes_read : rx_buf.size();
        console.write_utf8(
            std::string_view{reinterpret_cast<const char*>(rx_buf.data()), bounded});
        progressed = true;
      } else if (ev.stream_kind == api::networking::SshChannelStreamKind::StderrExtendedData &&
                 ev.bytes_read > 0U) {
        const std::size_t bounded = (ev.bytes_read <= rx_buf.size()) ? ev.bytes_read : rx_buf.size();
        console.write_line(
            std::string_view{reinterpret_cast<const char*>(rx_buf.data()), bounded},
            TerminalAnsiColor::ErrorRed);
        progressed = true;
      } else if (ev.is_eof_or_closed()) {
        foundation::StaticString<95U> closed_msg{};
        (void)closed_msg.assign("[SSH канал закрыт (код=");
        (void)closed_msg.append_unsigned(ev.exit_status_code);
        (void)closed_msg.append(") — Wi-Fi -> 0 мА]");
        disconnect();
        console.write_line(closed_msg.view(), TerminalAnsiColor::MutedGray);
        progressed = true;
        break;
      }
    }
    return progressed;
  }

  void disconnect() noexcept {
    if (ssh_session_.is_open()) {
      (void)ssh_session_.disconnect_gracefully(foundation::Deadline::immediate());
    }
    (void)burst_lease_.release();  // Immediately drops Wi-Fi lease refcount toward 0 mA!
    active_fingerprint_.clear();
    io_interest_ = api::networking::SshIoReadinessInterest::None;
    state_ = OpenSshConnectionState::Disconnected;
  }

 private:
  api::networking::WifiManagerClient wifi_client_{};
  api::networking::DnsResolver dns_resolver_{};
  api::security::SshAgentClient ssh_agent_{};
  api::networking::WifiBurstLease burst_lease_{};
  api::networking::SshClientSession ssh_session_{};
  api::networking::SshHostKeyPolicy host_key_policy_{
      api::networking::SshHostKeyPolicy::TrustOnFirstUseKnownHosts};
  api::storage::Path known_hosts_path_{};
  api::security::Sha256DigestValue pinned_host_key_sha256_{};
  ParsedSshTarget target_{};
  foundation::StaticString<55U> active_fingerprint_{};
  api::networking::SshIoReadinessInterest io_interest_{
      api::networking::SshIoReadinessInterest::None};
  OpenSshConnectionState state_{OpenSshConnectionState::Disconnected};
};

// Starter World1 Engineering Console `.gbx` application (`gbx.terminal`):
//   - Tab 1 (`Alt+1` Shell): Local Gearbox6 diagnostic, networking, VFS, hardware, and `.gsh` shell
//     (`sysinfo`, `spi`, `ps`, `pkg`, `pwd`, `cd`, `ls`, `cat`, `mkdir`, `rm`, `cp`, `mv`, `ping`,
//      `dns`, `http`, `ntp`, `i2c`, `gpio`, `usb`, `sh <file.gsh>`, `profile`, `mesh`, `wifi`,
//      `ssh-keys`, `ssh-keygen`, `ssh`, `serial`)
//   - Tab 2 (`Alt+2` SSH): Encrypted OpenSSHv2 client (`SshClientSession` + `SshAgentClient` +
//     `known_hosts` + RAII `WifiBurstLease` + live `EventLoop` readiness watch)
//   - Tab 3 (`Alt+3` UART): Hardware Expansion UART Serial Monitor (`SerialMonitorSession` at
//     `9600`/`115200`/`921600` `8N1`, 42-col HEX+ASCII view, BREAK, SD logging, `EventLoop` watch)
class TerminalApplication final : public api::application::IApplicationDelegate {
 public:
  static constexpr std::string_view kAppId = "gbx.terminal";
  static constexpr std::uint16_t kCheckpointSchemaVersion = 1U;
  static constexpr std::size_t kHistoryCapacity = 16U;
  static constexpr std::uint8_t kMaxGshScriptDepth = 4U;

  static constexpr std::uint64_t kSshIoWatchKey = 0x5445524D'53534831ULL;     // "TERMSSH1"
  static constexpr std::uint64_t kSerialRxWatchKey = 0x5445524D'55415254ULL;  // "TERMUART"

  static constexpr api::user_interface::ShortcutActionId kActionOpenMenu{1U};
  static constexpr api::user_interface::ShortcutActionId kActionExecuteInput{2U};
  static constexpr api::user_interface::ShortcutActionId kActionBackOrDisconnect{3U};
  static constexpr api::user_interface::ShortcutActionId kActionHistoryPrevious{4U};
  static constexpr api::user_interface::ShortcutActionId kActionHistoryNext{5U};
  static constexpr api::user_interface::ShortcutActionId kActionClearActiveViewport{6U};
  static constexpr api::user_interface::ShortcutActionId kActionCycleSerialBaudRate{7U};
  static constexpr api::user_interface::ShortcutActionId kActionToggleSerialHexMode{8U};
  static constexpr api::user_interface::ShortcutActionId kActionToggleSerialSdLog{9U};
  static constexpr api::user_interface::ShortcutActionId kActionSendSerialBreak{10U};

  explicit TerminalApplication(api::application::ApplicationRuntime* runtime = nullptr) noexcept
      : runtime_(runtime),
        root_stack_(api::user_interface::Container::vertical_stack(
            api::user_interface::WidgetId{402U}, 2U)) {
    if (const auto sd = api::storage::Path::parse_normalized("/sd"); sd.has_value()) {
      cwd_ = sd.value();
    }
    init_static_ui();
    if (runtime_ != nullptr) {
      attach_runtime(*runtime_);
    }
  }

  TerminalApplication(const TerminalApplication&) = delete;
  TerminalApplication& operator=(const TerminalApplication&) = delete;
  ~TerminalApplication() noexcept override {
    detach_io_watches();
    ssh_controller_.disconnect();
    (void)interactive_wifi_lease_.release();
    (void)active_gpio_lease_.release();
    (void)serial_session_.stop_sd_log();
  }

  [[nodiscard]] static api::application::ApplicationRuntimeConfig make_runtime_config() noexcept {
    api::application::ApplicationRuntimeConfig cfg{kAppId, "Терминал"};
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
        ServiceCapabilityMask{ServiceCapability::NetworkClient} |
        ServiceCapabilityMask{ServiceCapability::WifiControl} |
        ServiceCapabilityMask{ServiceCapability::SshSign} |
        ServiceCapabilityMask{ServiceCapability::SerialHardware} |
        ServiceCapabilityMask{ServiceCapability::UsbModeControl} |
        ServiceCapabilityMask{ServiceCapability::ExpansionBusHardware} |
        ServiceCapabilityMask{ServiceCapability::PackageAdmin} |
        ServiceCapabilityMask{ServiceCapability::ProfileControl} |
        ServiceCapabilityMask{ServiceCapability::MeshRadioAdmin};

    api::application::PackageManifestInPlaceUpdater updater{out};
    updater.with_app_id(kAppId)
        .with_titles("Terminal", "Терминал")
        .with_version(1U, 0U, 0U)
        .with_kind(api::application::PackageKind::InteractiveApplication)
        .with_category(api::application::ApplicationCategory::DeveloperTools)
        .with_launcher_shortcut(api::input::PhysicalKeyCode::S)
        .with_psram_quota_bytes(512U * 1024U)
        .with_checkpoint_support(true)
        .with_prefer_flash_xip(true)
        .with_capabilities(caps)
        .add_directory_scope(api::storage::StandardDirectory::SdRoot,
                             api::application::StorageScopeAccess::ReadWrite)
        .add_directory_scope(api::storage::StandardDirectory::Downloads,
                             api::application::StorageScopeAccess::ReadWrite)
        .add_service_scope(api::networking::kNetworkManagerServiceName)
        .add_service_scope(api::security::kSecurityVaultServiceName)
        .add_service_scope(api::hardware_io::HardwareDiagnosticsClient::kServiceName)
        .add_service_scope(api::application::kTaskDirectoryServiceName)
        .add_service_scope(api::application::kPackageRegistryServiceName)
        .add_service_scope(api::power::kProfileServiceName)
        .add_service_scope(api::mesh_radio::kMeshRadioServiceName)
        .add_service_scope(api::hardware_io::UsbModeClient::kServiceName);

    out.intent_filters[0].add_action(api::application::IntentAction::RunTerminalCommand);
    out.intent_filters[1].add_action(api::application::IntentAction::OpenUrl);
    (void)out.intent_filters[1].add_uri_scheme("ssh");
    out.intent_filter_count = 2U;
    return updater.finish();
  }

  void attach_runtime(api::application::ApplicationRuntime& runtime) noexcept {
    if (runtime_ == &runtime && runtime_wired_) {
      return;
    }
    detach_io_watches();
    runtime_ = &runtime;
    wire_runtime_window();
    runtime_wired_ = true;
    reconcile_ssh_io_watch();
    reconcile_serial_rx_watch();
  }

  [[nodiscard]] api::application::ApplicationRuntime* runtime() noexcept { return runtime_; }
  [[nodiscard]] const api::application::ApplicationRuntime* runtime() const noexcept {
    return runtime_;
  }
  [[nodiscard]] TerminalConsoleTab active_tab() const noexcept { return active_tab_; }
  [[nodiscard]] const api::storage::Path& current_working_directory() const noexcept {
    return cwd_;
  }
  [[nodiscard]] OpenSshSessionController& ssh_session() noexcept { return ssh_controller_; }
  [[nodiscard]] const OpenSshSessionController& ssh_session() const noexcept {
    return ssh_controller_;
  }
  [[nodiscard]] api::hardware_io::SerialMonitorSession& serial_monitor() noexcept {
    return serial_session_;
  }
  [[nodiscard]] const api::hardware_io::SerialLineConfig& serial_line_config() const noexcept {
    return serial_config_;
  }
  [[nodiscard]] TerminalViewportWidget& active_viewport() noexcept {
    return viewports_[static_cast<std::size_t>(active_tab_)];
  }
  [[nodiscard]] const TerminalViewportWidget& viewport_for(
      TerminalConsoleTab tab) const noexcept {
    return viewports_[static_cast<std::size_t>(tab)];
  }
  [[nodiscard]] bool is_watching_ssh_io() const noexcept { return ssh_watch_active_; }
  [[nodiscard]] bool is_watching_serial_rx() const noexcept { return serial_watch_active_; }

  // Dependency injection hook for deterministic Linux Host ASan/UBSan testing.
  void bind_clients(api::networking::WifiManagerClient&& wifi_client,
                    api::networking::DnsResolver&& dns_resolver,
                    api::security::SshAgentClient&& ssh_agent,
                    api::hardware_io::SerialMonitorSession&& serial_session = {},
                    api::hardware_io::HardwareDiagnosticsClient&& hw_diag = {},
                    api::application::TaskDirectoryClient&& task_dir = {},
                    api::application::PackageRegistryClient&& pkg_registry = {},
                    api::power::ProfileClient&& profile_client = {},
                    api::mesh_radio::ProtocolSwitcher&& mesh_switcher = {}) noexcept {
    ssh_controller_.bind_clients(std::move(wifi_client), std::move(dns_resolver),
                                 std::move(ssh_agent));
    serial_session_ = std::move(serial_session);
    hw_diag_client_ = std::move(hw_diag);
    task_dir_client_ = std::move(task_dir);
    pkg_registry_client_ = std::move(pkg_registry);
    profile_client_ = std::move(profile_client);
    mesh_switcher_ = std::move(mesh_switcher);
    reconcile_serial_rx_watch();
  }

  void bind_network_hardware_clients(api::networking::IcmpPingClient&& ping_client,
                                     api::networking::NtpClient&& ntp_client,
                                     api::networking::HttpClient&& http_client = {},
                                     api::hardware_io::I2cProbeClient&& i2c_probe = {},
                                     api::hardware_io::ExpansionGpioClient&& gpio_client = {},
                                     api::hardware_io::UsbModeClient&& usb_client = {}) noexcept {
    icmp_ping_client_ = std::move(ping_client);
    ntp_client_ = std::move(ntp_client);
    http_client_ = std::move(http_client);
    i2c_probe_client_ = std::move(i2c_probe);
    gpio_client_ = std::move(gpio_client);
    usb_mode_client_ = std::move(usb_client);
  }

  void select_tab(TerminalConsoleTab next_tab) noexcept {
    active_tab_ = next_tab;
    (void)console_tabs_.select_tab(static_cast<std::size_t>(next_tab));
    rebuild_root_stack_for_active_tab();
    update_command_placeholder();
    refresh_shortcuts();
    sync_chrome_headers();
  }

  // Feeds an inbound `TimestampedSerialChunk` from `/dev/uart_ext0` (or host UART mock) into the
  // Serial Monitor viewport, automatically formatting 8-byte 42-col hex+ASCII rows when enabled.
  void ingest_serial_rx_chunk(const api::hardware_io::TimestampedSerialChunk& chunk) noexcept {
    TerminalViewportWidget& uart_vp =
        viewports_[static_cast<std::size_t>(TerminalConsoleTab::HardwareSerialMonitor)];
    const std::span<const std::uint8_t> bytes = chunk.bytes();
    if (bytes.empty()) {
      return;
    }
    if (serial_inspector_mode_ == api::hardware_io::SerialInspectorMode::CompactHexAscii8Byte) {
      std::size_t offset = 0U;
      while (offset < bytes.size()) {
        const std::size_t take =
            (bytes.size() - offset < api::hardware_io::SerialHexAsciiFormatter::kBytesPerRow)
                ? (bytes.size() - offset)
                : api::hardware_io::SerialHexAsciiFormatter::kBytesPerRow;
        const auto row = api::hardware_io::SerialHexAsciiFormatter::format_row(
            serial_hex_byte_offset_, bytes.subspan(offset, take));
        uart_vp.write_line(row.view(), TerminalAnsiColor::InfoCyan);
        serial_hex_byte_offset_ += static_cast<std::uint32_t>(take);
        offset += take;
      }
      return;
    }
    if (serial_inspector_mode_ == api::hardware_io::SerialInspectorMode::RawHexStream) {
      foundation::StaticString<127U> hex_line{};
      for (std::size_t i = 0U; i < bytes.size(); ++i) {
        if (hex_line.size() + 3U >= hex_line.capacity()) {
          uart_vp.write_line(hex_line.view(), TerminalAnsiColor::InfoCyan);
          hex_line.clear();
        }
        (void)hex_line.append_hex(bytes[i], 2U);
        (void)hex_line.append_char(' ');
      }
      if (!hex_line.empty()) {
        uart_vp.write_line(hex_line.view(), TerminalAnsiColor::InfoCyan);
      }
      return;
    }
    uart_vp.write_utf8(
        std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()});
  }

  // Executes a single command line inside the Local Gearbox Shell (`Alt+1`).
  void execute_local_shell_command(std::string_view raw_line,
                                   bool record_in_history = true) noexcept {
    const std::string_view trimmed = detail::trim_ascii(raw_line);
    TerminalViewportWidget& sh =
        viewports_[static_cast<std::size_t>(TerminalConsoleTab::LocalShell)];

    foundation::StaticString<159U> prompt_echo{};
    (void)prompt_echo.assign(cwd_.view());
    (void)prompt_echo.append(" $ ");
    (void)prompt_echo.append(trimmed);
    sh.write_line(prompt_echo.view(), TerminalAnsiColor::PendingAmber);

    if (trimmed.empty() || trimmed.front() == '#') {
      return;
    }
    if (record_in_history) {
      record_command_history(trimmed);
    }

    const auto [verb, args] = detail::split_first_token(trimmed);
    if (verb == "help" || verb == "?") {
      sh.write_line("Встроенные команды Gearbox6 Shell:", TerminalAnsiColor::InfoCyan);
      sh.write_line("  sysinfo | spi | ps | pkg | profile [имя]");
      sh.write_line("  pwd | cd | ls | cat | mkdir | rm | cp | mv");
      sh.write_line("  ping | dns | http | ntp | mesh | wifi");
      sh.write_line("  i2c | gpio | usb | serial | sh <script.gsh>");
      sh.write_line("  ssh-keys | ssh-keygen | ssh <user@host> [cmd]");
      sh.write_line("  clear | exit");
      return;
    }

    if (verb == "clear") {
      sh.clear_screen();
      return;
    }
    if (verb == "exit" || verb == "quit") {
      if (runtime_ != nullptr) {
        runtime_->request_quit();
      }
      return;
    }
    if (verb == "pwd") {
      sh.write_line(cwd_.view(), TerminalAnsiColor::DefaultText);
      return;
    }
    if (verb == "cd") {
      run_builtin_cd(args, sh);
      return;
    }
    if (verb == "ls") {
      run_builtin_ls(args, sh);
      return;
    }
    if (verb == "cat") {
      run_builtin_cat(args, sh);
      return;
    }
    if (verb == "mkdir") {
      run_builtin_mkdir(args, sh);
      return;
    }
    if (verb == "rm") {
      run_builtin_rm(args, sh);
      return;
    }
    if (verb == "cp") {
      run_builtin_cp(args, sh);
      return;
    }
    if (verb == "mv") {
      run_builtin_mv(args, sh);
      return;
    }
    if (verb == "ping") {
      run_builtin_ping(args, sh);
      return;
    }
    if (verb == "dns") {
      run_builtin_dns(args, sh);
      return;
    }
    if (verb == "http") {
      run_builtin_http(args, sh);
      return;
    }
    if (verb == "ntp") {
      run_builtin_ntp(args, sh);
      return;
    }
    if (verb == "i2c") {
      run_builtin_i2c(args, sh);
      return;
    }
    if (verb == "gpio") {
      run_builtin_gpio(args, sh);
      return;
    }
    if (verb == "usb") {
      run_builtin_usb(args, sh);
      return;
    }
    if (verb == "sh" || verb == "source" || verb == "run") {
      run_builtin_gsh_script(args, sh);
      return;
    }
    if (verb.ends_with(".gsh")) {
      run_builtin_gsh_script(verb, sh);
      return;
    }
    if (verb == "uname" || verb == "sysinfo") {
      run_builtin_sysinfo(sh);
      return;
    }
    if (verb == "spi" || verb == "diag") {
      run_builtin_spi_diagnostics(sh);
      return;
    }
    if (verb == "ps") {
      run_builtin_ps(sh);
      return;
    }
    if (verb == "pkg") {
      run_builtin_pkg(sh);
      return;
    }
    if (verb == "profile") {
      run_builtin_profile(args, sh);
      return;
    }
    if (verb == "mesh") {
      run_builtin_mesh(args, sh);
      return;
    }
    if (verb == "wifi") {
      run_builtin_wifi(args, sh);
      return;
    }
    if (verb == "ssh-keys") {
      run_builtin_ssh_keys(sh);
      return;
    }
    if (verb == "ssh-keygen") {
      run_builtin_ssh_keygen(args, sh);
      return;
    }
    if (verb == "ssh") {
      const auto [target_tok, remote_cmd] = detail::split_first_token(args);
      select_tab(TerminalConsoleTab::OpenSshSession);
      (void)last_ssh_target_.assign(target_tok);
      (void)ssh_controller_.connect_to_host(
          target_tok, airplane_mode_,
          viewports_[static_cast<std::size_t>(TerminalConsoleTab::OpenSshSession)], remote_cmd);
      reconcile_ssh_io_watch();
      update_command_placeholder();
      sync_chrome_headers();
      return;
    }
    if (verb == "serial") {
      run_builtin_serial(args);
      return;
    }

    foundation::StaticString<95U> err{};
    (void)err.assign("gbx-sh: неизвестная команда «");
    (void)err.append(verb);
    (void)err.append("» (введите help)");
    sh.write_line(err.view(), TerminalAnsiColor::ErrorRed);
  }

  // Submits the active bottom `TextField` line according to the selected tab (`Shell`/`SSH`/`UART`).
  void submit_active_input_line(std::string_view text) noexcept {
    command_field_.set_text("");
    if (active_tab_ == TerminalConsoleTab::LocalShell) {
      execute_local_shell_command(text);
      return;
    }

    if (active_tab_ == TerminalConsoleTab::OpenSshSession) {
      TerminalViewportWidget& ssh_vp =
          viewports_[static_cast<std::size_t>(TerminalConsoleTab::OpenSshSession)];
      if (!ssh_controller_.is_connected()) {
        if (!text.empty()) {
          record_command_history(text);
          const auto [target_tok, remote_cmd] = detail::split_first_token(text);
          (void)last_ssh_target_.assign(target_tok);
          (void)ssh_controller_.connect_to_host(target_tok, airplane_mode_, ssh_vp, remote_cmd);
          reconcile_ssh_io_watch();
          update_command_placeholder();
          sync_chrome_headers();
        }
        return;
      }
      if (detail::trim_ascii(text) == "~.") {
        disconnect_ssh_with_watch_cleanup();
        ssh_vp.write_line("[Отключено пользователем — Wi-Fi пакет освобождён -> 0 мА]",
                          TerminalAnsiColor::PendingAmber);
        update_command_placeholder();
        sync_chrome_headers();
        return;
      }
      record_command_history(text);
      ssh_vp.write_line(text, TerminalAnsiColor::PendingAmber);
      (void)ssh_controller_.send_remote_line(text, ssh_vp);
      reconcile_ssh_io_watch();
      sync_chrome_headers();
      return;
    }

    // Hardware UART Serial Monitor TX (`Alt+3`).
    TerminalViewportWidget& uart_vp =
        viewports_[static_cast<std::size_t>(TerminalConsoleTab::HardwareSerialMonitor)];
    if (!serial_session_.is_active()) {
      (void)open_or_reconfigure_serial_port();
    }
    record_command_history(text);
    foundation::StaticString<127U> tx_echo{};
    (void)tx_echo.assign("[TX] ");
    (void)tx_echo.append(text);
    uart_vp.write_line(tx_echo.view(), TerminalAnsiColor::PendingAmber);
    if (serial_session_.is_active()) {
      const foundation::Status st = serial_session_.send_text(text);
      if (!st.is_ok()) {
        uart_vp.write_line("uart: ошибка передачи по /dev/uart_ext0",
                           TerminalAnsiColor::ErrorRed);
      }
    }
  }

  // --- IApplicationDelegate overrides ---

  [[nodiscard]] foundation::Status on_initialize(
      api::application::ApplicationRuntime& rt,
      bool /*restored_from_checkpoint*/) noexcept override {
    attach_runtime(rt);
    connect_optional_daemons();
    for (auto& vp : viewports_) {
      (void)vp.upgrade_to_psram_scrollback();
    }
    reconcile_ssh_io_watch();
    reconcile_serial_rx_watch();
    sync_chrome_headers();
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status on_restore_checkpoint(
      api::application::ApplicationRuntime& /*rt*/,
      api::application::CheckpointReader& reader) noexcept override {
    if (auto sec_opt = reader.find_section(api::application::checkpoint_tags::kApplicationModel);
        sec_opt.has_value()) {
      auto& sec = sec_opt.value();
      const auto raw_tab = sec.read_u8();
      const auto saved_cwd = sec.read_string();
      const auto saved_baud = sec.read_u32();
      const auto saved_hex_mode = sec.read_u8();
      const auto saved_ssh_target = sec.read_string();
      const auto hist_cnt = sec.read_u8();

      if (saved_cwd.has_value()) {
        if (const auto p = api::storage::Path::parse_normalized(saved_cwd.value());
            p.has_value()) {
          cwd_ = p.value();
        }
      }
      if (saved_baud.has_value() && saved_baud.value() >= 1'200U) {
        serial_config_.set_baud_rate(saved_baud.value());
      }
      if (saved_hex_mode.has_value() && saved_hex_mode.value() <= 2U) {
        serial_inspector_mode_ =
            static_cast<api::hardware_io::SerialInspectorMode>(saved_hex_mode.value());
        serial_session_.set_inspector_mode(serial_inspector_mode_);
      }
      if (saved_ssh_target.has_value()) {
        (void)last_ssh_target_.assign(saved_ssh_target.value());
      }
      if (hist_cnt.has_value()) {
        history_count_ = 0U;
        const std::size_t limit =
            (hist_cnt.value() <= kHistoryCapacity) ? hist_cnt.value() : kHistoryCapacity;
        for (std::size_t i = 0U; i < limit; ++i) {
          if (const auto h = sec.read_string(); h.has_value() && !h.value().empty()) {
            (void)history_[history_count_++].assign(h.value());
          }
        }
        history_cursor_ = history_count_;
      }
      if (raw_tab.has_value() &&
          raw_tab.value() <= static_cast<std::uint8_t>(TerminalConsoleTab::HardwareSerialMonitor)) {
        select_tab(static_cast<TerminalConsoleTab>(raw_tab.value()));
      }
    }

    if (auto draft_opt = reader.find_section(api::application::checkpoint_tags::kDraftTextEditor);
        draft_opt.has_value()) {
      if (const auto cmd_draft = draft_opt.value().read_string(); cmd_draft.has_value()) {
        command_field_.set_text(cmd_draft.value());
      }
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status on_save_checkpoint(
      api::application::ApplicationRuntime& /*rt*/,
      api::application::CheckpointWriter& writer) noexcept override {
    const foundation::Status st =
        writer.begin_section(api::application::checkpoint_tags::kApplicationModel);
    if (!st.is_ok()) {
      return st;
    }
    (void)writer.write_u8(static_cast<std::uint8_t>(active_tab_));
    (void)writer.write_string(cwd_.view());
    (void)writer.write_u32(serial_config_.baud_rate());
    (void)writer.write_u8(static_cast<std::uint8_t>(serial_inspector_mode_));
    (void)writer.write_string(last_ssh_target_.view());
    (void)writer.write_u8(static_cast<std::uint8_t>(history_count_));
    for (std::size_t i = 0U; i < history_count_; ++i) {
      (void)writer.write_string(history_[i].view());
    }
    const foundation::Status end_st = writer.end_section();
    if (!end_st.is_ok()) {
      return end_st;
    }

    const foundation::Status draft_st =
        writer.begin_section(api::application::checkpoint_tags::kDraftTextEditor);
    if (!draft_st.is_ok()) {
      return draft_st;
    }
    (void)writer.write_string(command_field_.text());
    return writer.end_section();
  }

  void on_moved_to_background(api::application::ApplicationRuntime& /*rt*/,
                              bool display_entering_sleep) noexcept override {
    if (display_entering_sleep && interactive_wifi_lease_.is_active()) {
      (void)interactive_wifi_lease_.release();
    }
  }

  void on_communication_profile_changed(
      api::application::ApplicationRuntime& /*rt*/,
      api::power::CommunicationProfile /*previous_profile*/,
      api::power::CommunicationProfile active_profile) noexcept override {
    airplane_mode_ = (active_profile == api::power::CommunicationProfile::Airplane);
    if (airplane_mode_) {
      if (ssh_controller_.is_connected() || ssh_controller_.holds_wifi_burst_lease()) {
        disconnect_ssh_with_watch_cleanup();
        viewports_[static_cast<std::size_t>(TerminalConsoleTab::OpenSshSession)].write_line(
            "[Профиль «В самолёте»: SSH закрыт, Wi-Fi обесточен -> 0 мА]",
            TerminalAnsiColor::PendingAmber);
      }
      (void)interactive_wifi_lease_.release();
    }
    sync_chrome_headers();
  }

  void on_invocation_received(
      api::application::ApplicationRuntime& /*rt*/,
      api::application::IncomingInvocation&& invocation,
      api::application::InvocationReplyToken&& reply_token) noexcept override {
    const api::application::Intent& req = invocation.request_intent;
    if (req.action() == api::application::IntentAction::RunTerminalCommand) {
      select_tab(TerminalConsoleTab::LocalShell);
      if (const auto cmd = req.find_parameter("command"); cmd.has_value()) {
        execute_local_shell_command(cmd.value());
      }
    } else if (req.action() == api::application::IntentAction::OpenUrl &&
               req.uri().starts_with("ssh")) {
      select_tab(TerminalConsoleTab::OpenSshSession);
      (void)last_ssh_target_.assign(req.uri());
      (void)ssh_controller_.connect_to_host(
          req.uri(), airplane_mode_,
          viewports_[static_cast<std::size_t>(TerminalConsoleTab::OpenSshSession)]);
      reconcile_ssh_io_watch();
      sync_chrome_headers();
    }

    if (reply_token.expects_reply()) {
      (void)reply_token.complete(
          api::application::InvocationResult::completed_with_text("ok", kAppId));
    }
  }

  void on_graceful_quit(api::application::ApplicationRuntime& /*rt*/) noexcept override {
    detach_io_watches();
    ssh_controller_.disconnect();
    (void)interactive_wifi_lease_.release();
    (void)active_gpio_lease_.release();
    (void)serial_session_.stop_sd_log();
  }

 private:
  void init_static_ui() noexcept {
    serial_config_ = api::hardware_io::SerialLineConfig::standard_115200_8n1();
    serial_config_.set_line_ending_mode(api::hardware_io::LineEndingMode::TxLfToCrLf);

    (void)console_tabs_.add_tab("Shell", 0U);
    (void)console_tabs_.add_tab("SSH", 0U);
    (void)console_tabs_.add_tab("UART", 0U);

    viewports_[0].write_line("Gearbox6 OS Hybrid Microkernel Shell (C++20)",
                             TerminalAnsiColor::ReadyGreen);
    viewports_[0].write_line("Введите help для списка команд диагностики и VFS.",
                             TerminalAnsiColor::MutedGray);

    viewports_[1].write_line("OpenSSHv2 AEAD (ключи изолированы в SshAgentClient)",
                             TerminalAnsiColor::InfoCyan);
    viewports_[1].write_line("Введите user@host[:port] внизу. Выход: ~.",
                             TerminalAnsiColor::MutedGray);

    viewports_[2].write_line("UART Монитор /dev/uart_ext0 (115200 8N1)",
                             TerminalAnsiColor::InfoCyan);
    viewports_[2].write_line("Sym+B: Бод | Sym+H: Hex/ASCII 42к | Sym+L: Лог на SD",
                             TerminalAnsiColor::MutedGray);

    TerminalApplication* self = this;
    console_tabs_.set_on_tab_changed([self](std::size_t tab_idx) noexcept {
      if (tab_idx <= static_cast<std::size_t>(TerminalConsoleTab::HardwareSerialMonitor)) {
        self->active_tab_ = static_cast<TerminalConsoleTab>(tab_idx);
        self->rebuild_root_stack_for_active_tab();
        self->update_command_placeholder();
        self->refresh_shortcuts();
        self->sync_chrome_headers();
      }
    });
    command_field_.set_on_submitted([self](std::string_view line) noexcept {
      self->submit_active_input_line(line);
    });

    select_tab(TerminalConsoleTab::LocalShell);
  }

  void wire_runtime_window() noexcept {
    if (runtime_ == nullptr) {
      return;
    }
    TerminalApplication* self = this;
    runtime_->window().set_tab_strip(&console_tabs_);
    runtime_->window().soft_key_bar().set_command_callback(
        [self](api::user_interface::SoftKeySlot /*slot*/,
               api::user_interface::ShortcutActionId act) noexcept {
          (void)self->handle_action(act);
        });
    runtime_->window().shortcuts().set_action_handler(
        [self](api::user_interface::ShortcutActionId act) noexcept {
          return self->handle_action(act);
        });
    runtime_->window().modal_dialog().set_on_action_selected(
        [self](api::user_interface::ShortcutActionId act) noexcept {
          (void)self->handle_action(act);
        });
    rebuild_root_stack_for_active_tab();
    refresh_shortcuts();
    sync_chrome_headers();
  }

  void rebuild_root_stack_for_active_tab() noexcept {
    root_stack_.clear_children();
    TerminalViewportWidget& vp = viewports_[static_cast<std::size_t>(active_tab_)];
    (void)root_stack_.add_child(&vp, 1U);
    (void)root_stack_.add_child(&command_field_, 0U);
    if (runtime_ == nullptr) {
      return;
    }
    runtime_->window().set_content_root(&root_stack_);

    api::user_interface::FocusNavigator& focus = runtime_->window().focus_navigator();
    focus.clear();
    (void)focus.register_widget(&console_tabs_);
    (void)focus.register_widget(&vp);
    (void)focus.register_widget(&command_field_);
    (void)focus.request_focus(command_field_.id());
  }

  void update_command_placeholder() noexcept {
    if (active_tab_ == TerminalConsoleTab::LocalShell) {
      command_field_.set_placeholder("gbx$ команда (help, ping, i2c, ls, ssh)...");
    } else if (active_tab_ == TerminalConsoleTab::OpenSshSession) {
      if (ssh_controller_.is_connected()) {
        command_field_.set_placeholder("ssh$ удалённая команда (~. отключить)...");
      } else {
        command_field_.set_placeholder("user@host[:22] (Enter — Wi-Fi + SSHv2)...");
      }
    } else {
      command_field_.set_placeholder("UART TX строка (Enter — отправить)...");
    }
  }

  // --- Non-blocking `EventLoop` / `WaitSet` readiness watches for SSH & Serial RX ---

  void reconcile_ssh_io_watch() noexcept {
    if (runtime_ == nullptr || !runtime_->event_loop().is_initialized()) {
      return;
    }
    if (!ssh_controller_.is_connected() || !ssh_controller_.wait_handle().is_valid()) {
      if (ssh_watch_active_) {
        (void)runtime_->event_loop().unwatch_handle(kSshIoWatchKey);
        ssh_watch_active_ = false;
      }
      return;
    }
    TerminalApplication* self = this;
    const api::system::SignalMask mask =
        api::networking::ssh_interest_to_signal_mask(ssh_controller_.readiness_interest());
    if (runtime_->event_loop()
            .watch_handle(ssh_controller_.wait_handle(), kSshIoWatchKey, mask,
                          [self](const api::system::ReadyEvent&) noexcept {
                            self->on_ssh_io_ready();
                          })
            .is_ok()) {
      ssh_watch_active_ = true;
    }
  }

  void on_ssh_io_ready() noexcept {
    TerminalViewportWidget& ssh_vp =
        viewports_[static_cast<std::size_t>(TerminalConsoleTab::OpenSshSession)];
    const bool progressed = ssh_controller_.drain_available_rx(ssh_vp);
    reconcile_ssh_io_watch();
    if (progressed) {
      update_command_placeholder();
      sync_chrome_headers();
      if (runtime_ != nullptr) {
        (void)runtime_->present_if_damaged();
      }
    }
  }

  void disconnect_ssh_with_watch_cleanup() noexcept {
    if (ssh_watch_active_ && runtime_ != nullptr) {
      (void)runtime_->event_loop().unwatch_handle(kSshIoWatchKey);
      ssh_watch_active_ = false;
    }
    ssh_controller_.disconnect();
  }

  void reconcile_serial_rx_watch() noexcept {
    if (runtime_ == nullptr || !runtime_->event_loop().is_initialized()) {
      return;
    }
    if (!serial_session_.is_active() || !serial_session_.port().handle().is_valid()) {
      if (serial_watch_active_) {
        (void)runtime_->event_loop().unwatch_handle(kSerialRxWatchKey);
        serial_watch_active_ = false;
      }
      return;
    }
    TerminalApplication* self = this;
    if (runtime_->event_loop()
            .watch_handle(serial_session_.port().handle(), kSerialRxWatchKey,
                          api::system::SignalMask::channel_readable_or_closed(),
                          [self](const api::system::ReadyEvent&) noexcept {
                            self->on_serial_rx_ready();
                          })
            .is_ok()) {
      serial_watch_active_ = true;
    }
  }

  void on_serial_rx_ready() noexcept {
    if (!serial_session_.is_active()) {
      reconcile_serial_rx_watch();
      return;
    }
    bool received_any = false;
    api::hardware_io::TimestampedSerialChunk chunk{};
    for (std::size_t iter = 0U; iter < 4U; ++iter) {
      const auto n = serial_session_.port().read(chunk.data);
      if (!n.has_value() || n.value() == 0U) {
        break;
      }
      chunk.monotonic_time = api::system::SystemClock::now_monotonic();
      chunk.direction = api::hardware_io::SerialStreamDirection::RxTargetToHost;
      chunk.byte_count = static_cast<std::uint16_t>(n.value());
      ingest_serial_rx_chunk(chunk);
      received_any = true;
    }
    if (received_any && runtime_ != nullptr) {
      (void)runtime_->present_if_damaged();
    }
  }

  void detach_io_watches() noexcept {
    if (runtime_ == nullptr) {
      ssh_watch_active_ = false;
      serial_watch_active_ = false;
      return;
    }
    if (ssh_watch_active_) {
      (void)runtime_->event_loop().unwatch_handle(kSshIoWatchKey);
      ssh_watch_active_ = false;
    }
    if (serial_watch_active_) {
      (void)runtime_->event_loop().unwatch_handle(kSerialRxWatchKey);
      serial_watch_active_ = false;
    }
  }

  // Connects each optional service independently — NEVER overwrites pre-bound or already-connected
  // clients with disconnected temporaries!
  void connect_optional_daemons() noexcept {
    if (!ssh_controller_.wifi_client().is_connected()) {
      if (auto w = api::networking::WifiManagerClient::connect(foundation::Deadline::immediate());
          w.has_value()) {
        ssh_controller_.set_wifi_client(std::move(w.value()));
      }
    }
    if (!ssh_controller_.dns_resolver().is_connected()) {
      if (auto d = api::networking::DnsResolver::connect(foundation::Deadline::immediate());
          d.has_value()) {
        ssh_controller_.set_dns_resolver(std::move(d.value()));
      }
    }
    if (!ssh_controller_.ssh_agent().is_connected()) {
      if (auto a = api::security::SshAgentClient::connect(foundation::Deadline::immediate());
          a.has_value()) {
        ssh_controller_.set_ssh_agent(std::move(a.value()));
      }
    }
    if (!icmp_ping_client_.is_connected()) {
      if (auto p = api::networking::IcmpPingClient::connect(foundation::Deadline::immediate());
          p.has_value()) {
        icmp_ping_client_ = std::move(p.value());
      }
    }
    if (!ntp_client_.is_connected()) {
      if (auto n = api::networking::NtpClient::connect(foundation::Deadline::immediate());
          n.has_value()) {
        ntp_client_ = std::move(n.value());
      }
    }
    if (!http_client_.is_valid()) {
      if (auto h = api::networking::HttpClient::create(); h.has_value()) {
        http_client_ = std::move(h.value());
      }
    }
    if (!i2c_probe_client_.is_connected()) {
      if (auto i2c = api::hardware_io::I2cProbeClient::connect(foundation::Deadline::immediate());
          i2c.has_value()) {
        i2c_probe_client_ = std::move(i2c.value());
      }
    }
    if (!gpio_client_.is_connected()) {
      if (auto g =
              api::hardware_io::ExpansionGpioClient::connect(foundation::Deadline::immediate());
          g.has_value()) {
        gpio_client_ = std::move(g.value());
      }
    }
    if (!usb_mode_client_.is_connected()) {
      if (auto u = api::hardware_io::UsbModeClient::connect(foundation::Deadline::immediate());
          u.has_value()) {
        usb_mode_client_ = std::move(u.value());
      }
    }
    if (!hw_diag_client_.is_connected()) {
      if (auto h = api::hardware_io::HardwareDiagnosticsClient::connect(
              foundation::Deadline::immediate());
          h.has_value()) {
        hw_diag_client_ = std::move(h.value());
      }
    }
    if (!task_dir_client_.is_connected()) {
      if (auto t = api::application::TaskDirectoryClient::connect(foundation::Deadline::immediate());
          t.has_value()) {
        task_dir_client_ = std::move(t.value());
      }
    }
    if (!pkg_registry_client_.is_connected()) {
      if (auto p =
              api::application::PackageRegistryClient::connect(foundation::Deadline::immediate());
          p.has_value()) {
        pkg_registry_client_ = std::move(p.value());
      }
    }
    if (!profile_client_.is_connected()) {
      if (auto pr = api::power::ProfileClient::connect(foundation::Deadline::immediate());
          pr.has_value()) {
        profile_client_ = std::move(pr.value());
      }
    }
    if (!mesh_switcher_.is_connected()) {
      if (auto ms = api::mesh_radio::ProtocolSwitcher::connect(foundation::Deadline::immediate());
          ms.has_value()) {
        mesh_switcher_ = std::move(ms.value());
      }
    }
  }

  void record_command_history(std::string_view cmd) noexcept {
    if (cmd.empty()) {
      return;
    }
    if (history_count_ > 0U && history_[history_count_ - 1U].view() == cmd) {
      history_cursor_ = history_count_;
      return;
    }
    if (history_count_ >= kHistoryCapacity) {
      for (std::size_t i = 1U; i < kHistoryCapacity; ++i) {
        history_[i - 1U] = history_[i];
      }
      (void)history_[kHistoryCapacity - 1U].assign(cmd);
    } else {
      (void)history_[history_count_++].assign(cmd);
    }
    history_cursor_ = history_count_;
  }

  void recall_history(std::int32_t direction) noexcept {
    if (history_count_ == 0U) {
      return;
    }
    if (direction < 0 && history_cursor_ > 0U) {
      --history_cursor_;
      command_field_.set_text(history_[history_cursor_].view());
    } else if (direction > 0) {
      if (history_cursor_ + 1U < history_count_) {
        ++history_cursor_;
        command_field_.set_text(history_[history_cursor_].view());
      } else {
        history_cursor_ = history_count_;
        command_field_.set_text("");
      }
    }
  }

  // --- Built-in Gearbox6 Shell Commands ---

  [[nodiscard]] foundation::Expected<api::storage::Path> resolve_shell_path(
      std::string_view arg) const noexcept {
    if (arg.empty() || arg == ".") {
      return cwd_;
    }
    if (arg == "..") {
      const api::storage::Path par = cwd_.parent();
      return par.empty() ? api::storage::Path::root() : par;
    }
    if (arg.front() == '/') {
      return api::storage::Path::parse_normalized(arg);
    }
    return cwd_.join(arg);
  }

  void run_builtin_cd(std::string_view arg, TerminalViewportWidget& sh) noexcept {
    const std::string_view target = arg.empty() ? "/sd" : arg;
    const auto resolved = resolve_shell_path(target);
    if (!resolved.has_value()) {
      sh.write_line("cd: некорректный путь", TerminalAnsiColor::ErrorRed);
      return;
    }
    cwd_ = resolved.value();
    sync_chrome_headers();
  }

  void run_builtin_ls(std::string_view arg, TerminalViewportWidget& sh) noexcept {
    const auto target = resolve_shell_path(arg);
    if (!target.has_value()) {
      sh.write_line("ls: некорректный путь", TerminalAnsiColor::ErrorRed);
      return;
    }
    auto dir = api::storage::Directory::open(target.value());
    if (!dir.has_value()) {
      foundation::StaticString<95U> msg{};
      (void)msg.assign("ls: каталог недоступен: ");
      (void)msg.append(target.value().view());
      sh.write_line(msg.view(), TerminalAnsiColor::PendingAmber);
      return;
    }
    std::size_t count = 0U;
    for (const api::storage::DirectoryEntry& entry : dir.value()) {
      foundation::StaticString<95U> line{};
      if (entry.is_directory()) {
        (void)line.assign("[DIR]  ");
        (void)line.append(entry.name());
        (void)line.append_char('/');
        sh.write_line(line.view(), TerminalAnsiColor::InfoCyan);
      } else {
        (void)line.assign("       ");
        (void)line.append(entry.name());
        (void)line.append("  (");
        (void)line.append_unsigned(entry.size_bytes());
        (void)line.append(" Б)");
        sh.write_line(line.view(), TerminalAnsiColor::DefaultText);
      }
      ++count;
    }
    if (count == 0U) {
      sh.write_line("(пусто)", TerminalAnsiColor::MutedGray);
    }
  }

  void run_builtin_cat(std::string_view arg, TerminalViewportWidget& sh) noexcept {
    if (arg.empty()) {
      sh.write_line("cat: укажите путь к файлу", TerminalAnsiColor::PendingAmber);
      return;
    }
    const auto target = resolve_shell_path(arg);
    if (!target.has_value()) {
      sh.write_line("cat: некорректный путь", TerminalAnsiColor::ErrorRed);
      return;
    }
    auto file = api::storage::File::open(target.value(), api::storage::OpenOptions::read_only());
    if (!file.has_value()) {
      sh.write_line("cat: файл не найден или нет прав доступа", TerminalAnsiColor::ErrorRed);
      return;
    }
    std::array<std::uint8_t, 512U> chunk{};
    const auto n = file.value().read(chunk);
    if (n.has_value() && n.value() > 0U) {
      sh.write_utf8(std::string_view{reinterpret_cast<const char*>(chunk.data()), n.value()});
      if (chunk[n.value() - 1U] != '\n') {
        sh.write_utf8("\n");
      }
    }
  }

  void run_builtin_mkdir(std::string_view arg, TerminalViewportWidget& sh) noexcept {
    if (arg.empty()) {
      sh.write_line("mkdir: укажите путь каталога", TerminalAnsiColor::PendingAmber);
      return;
    }
    const auto target = resolve_shell_path(arg);
    if (!target.has_value()) {
      sh.write_line("mkdir: некорректный путь", TerminalAnsiColor::ErrorRed);
      return;
    }
    const foundation::Status st =
        api::storage::Directory::create_directories_recursive(target.value());
    if (!st.is_ok()) {
      sh.write_line("mkdir: не удалось создать каталог", TerminalAnsiColor::ErrorRed);
      return;
    }
    sh.write_line("mkdir: OK", TerminalAnsiColor::ReadyGreen);
  }

  void run_builtin_rm(std::string_view arg, TerminalViewportWidget& sh) noexcept {
    if (arg.empty()) {
      sh.write_line("rm: укажите файл или пустой каталог", TerminalAnsiColor::PendingAmber);
      return;
    }
    const auto target = resolve_shell_path(arg);
    if (!target.has_value()) {
      sh.write_line("rm: некорректный путь", TerminalAnsiColor::ErrorRed);
      return;
    }
    foundation::Status st = api::storage::Directory::remove_file(target.value());
    if (!st.is_ok()) {
      st = api::storage::Directory::remove_empty_directory(target.value());
    }
    if (!st.is_ok()) {
      sh.write_line("rm: ошибка удаления (не найден или не пуст)", TerminalAnsiColor::ErrorRed);
      return;
    }
    sh.write_line("rm: удалено", TerminalAnsiColor::ReadyGreen);
  }

  void run_builtin_cp(std::string_view args, TerminalViewportWidget& sh) noexcept {
    const auto [src_tok, dst_tok] = detail::split_first_token(args);
    if (src_tok.empty() || dst_tok.empty()) {
      sh.write_line("cp: синтаксис: cp <источник> <приёмник>", TerminalAnsiColor::PendingAmber);
      return;
    }
    const auto src_path = resolve_shell_path(src_tok);
    const auto dst_path = resolve_shell_path(dst_tok);
    if (!src_path.has_value() || !dst_path.has_value()) {
      sh.write_line("cp: некорректный путь", TerminalAnsiColor::ErrorRed);
      return;
    }
    auto src = api::storage::File::open(src_path.value(), api::storage::OpenOptions::read_only());
    if (!src.has_value()) {
      sh.write_line("cp: не удалось открыть источник", TerminalAnsiColor::ErrorRed);
      return;
    }
    auto dst = api::storage::File::open(dst_path.value(),
                                        api::storage::OpenOptions::write_create_truncate());
    if (!dst.has_value()) {
      sh.write_line("cp: не удалось открыть приёмник", TerminalAnsiColor::ErrorRed);
      return;
    }
    std::array<std::uint8_t, 512U> buf{};
    std::uint64_t copied = 0ULL;
    for (;;) {
      const auto n = src.value().read(buf);
      if (!n.has_value()) {
        sh.write_line("cp: ошибка чтения источника", TerminalAnsiColor::ErrorRed);
        return;
      }
      if (n.value() == 0U) {
        break;
      }
      const foundation::Status wst =
          dst.value().write_all(std::span<const std::uint8_t>{buf.data(), n.value()});
      if (!wst.is_ok()) {
        sh.write_line("cp: ошибка записи приёмника", TerminalAnsiColor::ErrorRed);
        return;
      }
      copied += n.value();
    }
    foundation::StaticString<63U> ok{};
    (void)ok.assign("cp: скопировано ");
    (void)ok.append_unsigned(copied);
    (void)ok.append(" Б");
    sh.write_line(ok.view(), TerminalAnsiColor::ReadyGreen);
  }

  void run_builtin_mv(std::string_view args, TerminalViewportWidget& sh) noexcept {
    const auto [src_tok, dst_tok] = detail::split_first_token(args);
    if (src_tok.empty() || dst_tok.empty()) {
      sh.write_line("mv: синтаксис: mv <откуда> <куда>", TerminalAnsiColor::PendingAmber);
      return;
    }
    const auto src_path = resolve_shell_path(src_tok);
    const auto dst_path = resolve_shell_path(dst_tok);
    if (!src_path.has_value() || !dst_path.has_value()) {
      sh.write_line("mv: некорректный путь", TerminalAnsiColor::ErrorRed);
      return;
    }
    const foundation::Status st = api::storage::Directory::rename(src_path.value(), dst_path.value());
    if (!st.is_ok()) {
      sh.write_line("mv: ошибка переименования/перемещения", TerminalAnsiColor::ErrorRed);
      return;
    }
    sh.write_line("mv: OK", TerminalAnsiColor::ReadyGreen);
  }

  void run_builtin_ping(std::string_view args, TerminalViewportWidget& sh) noexcept {
    if (airplane_mode_) {
      sh.write_line("ping: заблокировано профилем «В самолёте»", TerminalAnsiColor::ErrorRed);
      return;
    }
    const auto [host_tok, count_tok] = detail::split_first_token(args);
    if (host_tok.empty()) {
      sh.write_line("ping: синтаксис: ping <host|ip> [число]", TerminalAnsiColor::PendingAmber);
      return;
    }
    if (!icmp_ping_client_.is_connected()) {
      sh.write_line("ping: клиент IcmpPingClient (NetworkManager) не подключён",
                    TerminalAnsiColor::MutedGray);
      return;
    }
    std::uint32_t probe_count = 3U;
    if (!count_tok.empty() &&
        (!detail::parse_u32_decimal(count_tok, probe_count) || probe_count == 0U ||
         probe_count > 8U)) {
      probe_count = 3U;
    }

    api::networking::IcmpPingOptions opts{};
    opts.probe_count = static_cast<std::uint16_t>(probe_count);
    api::networking::IcmpPingStatistics stats{};

    for (std::uint16_t seq = 1U; seq <= opts.probe_count; ++seq) {
      const auto res =
          icmp_ping_client_.ping_host_once(host_tok, seq, opts, foundation::Deadline::immediate());
      if (!res.has_value()) {
        sh.write_line("ping: ошибка отправки ICMP Echo", TerminalAnsiColor::ErrorRed);
        return;
      }
      stats.record_sample(res.value());
      foundation::StaticString<95U> row{};
      (void)row.assign("seq=");
      (void)row.append_unsigned(res.value().sequence_number);
      if (res.value().is_reply()) {
        (void)row.append(" ttl=");
        (void)row.append_unsigned(res.value().reply_ttl_or_hop_limit);
        (void)row.append(" rtt=");
        (void)row.append_unsigned(
            static_cast<std::uint64_t>(res.value().round_trip_time.milliseconds()));
        (void)row.append(" мс");
        sh.write_line(row.view(), TerminalAnsiColor::ReadyGreen);
      } else {
        (void)row.append(" ");
        (void)row.append(api::networking::icmp_echo_outcome_name(res.value().outcome));
        sh.write_line(row.view(), TerminalAnsiColor::PendingAmber);
      }
    }

    foundation::StaticString<95U> summary{};
    (void)summary.assign("Итог: ");
    (void)summary.append_unsigned(stats.replies_received);
    (void)summary.append_char('/');
    (void)summary.append_unsigned(stats.probes_transmitted);
    (void)summary.append(" потерь ");
    (void)summary.append_unsigned(stats.packet_loss_permille() / 10U);
    (void)summary.append("% avg=");
    (void)summary.append_unsigned(static_cast<std::uint64_t>(stats.average_rtt().milliseconds()));
    (void)summary.append("мс");
    sh.write_line(summary.view(), TerminalAnsiColor::InfoCyan);
  }

  void run_builtin_dns(std::string_view arg, TerminalViewportWidget& sh) noexcept {
    if (arg.empty()) {
      sh.write_line("dns: синтаксис: dns <имя_узла>", TerminalAnsiColor::PendingAmber);
      return;
    }
    if (const auto lit = api::networking::DnsResolver::try_resolve_ip_literal(arg);
        lit.has_value() && lit.value().primary_address().has_value()) {
      foundation::StaticString<95U> line{};
      (void)line.assign("IP литерал: ");
      (void)lit.value().primary_address().value().format_into(line);
      sh.write_line(line.view(), TerminalAnsiColor::ReadyGreen);
      return;
    }
    if (airplane_mode_) {
      sh.write_line("dns: заблокировано профилем «В самолёте»", TerminalAnsiColor::ErrorRed);
      return;
    }
    if (!ssh_controller_.dns_resolver().is_connected()) {
      sh.write_line("dns: DnsResolver не подключён", TerminalAnsiColor::MutedGray);
      return;
    }
    const auto res =
        ssh_controller_.dns_resolver().resolve_host(arg, foundation::Deadline::immediate());
    if (!res.has_value()) {
      sh.write_line("dns: запись не найдена (NXDOMAIN / таймаут)", TerminalAnsiColor::ErrorRed);
      return;
    }
    for (const auto& rec : res.value().resolved_records()) {
      foundation::StaticString<95U> row{};
      (void)rec.address.format_into(row);
      (void)row.append(" ttl=");
      const std::int64_t ttl_sec = rec.remaining_ttl.milliseconds() / 1000LL;
      (void)row.append_unsigned(ttl_sec > 0LL ? static_cast<std::uint64_t>(ttl_sec) : 0ULL);
      (void)row.append(rec.served_from_cache ? "с [кэш]" : "с");
      sh.write_line(row.view(), TerminalAnsiColor::InfoCyan);
    }
  }

  // Zero-bloat HTTP/HTTPS fetch using `HttpClient::download_to_file` (< 1.5 KB stack, never
  // instantiating 18.9 KB `HttpRequest` / 17.7 KB `HttpResponse` on the 16 KB thread stack!).
  void run_builtin_http(std::string_view args, TerminalViewportWidget& sh) noexcept {
    if (airplane_mode_) {
      sh.write_line("http: заблокировано профилем «В самолёте»", TerminalAnsiColor::ErrorRed);
      return;
    }
    const auto [url_tok, save_tok] = detail::split_first_token(args);
    if (url_tok.empty()) {
      sh.write_line("http: синтаксис: http <https://url> [файл_на_sd]",
                    TerminalAnsiColor::PendingAmber);
      return;
    }
    if (!http_client_.is_valid()) {
      sh.write_line("http: HttpClient не инициализирован", TerminalAnsiColor::MutedGray);
      return;
    }
    const bool use_temp_preview = save_tok.empty();
    const auto dest_path =
        use_temp_preview ? api::storage::Path::parse_normalized("/sd/downloads/.http_tmp.out")
                         : resolve_shell_path(save_tok);
    if (!dest_path.has_value()) {
      sh.write_line("http: некорректный путь сохранения", TerminalAnsiColor::ErrorRed);
      return;
    }
    auto out_file = api::storage::File::open(
        dest_path.value(), api::storage::OpenOptions::write_create_truncate());
    if (!out_file.has_value()) {
      sh.write_line("http: не удалось создать файл приёмника", TerminalAnsiColor::ErrorRed);
      return;
    }

    const std::uint64_t max_bytes = use_temp_preview ? 4'096ULL : (16ULL * 1024ULL * 1024ULL);
    const auto outcome = http_client_.download_to_file(
        url_tok, out_file.value(), foundation::Deadline::immediate(), max_bytes);
    if (!outcome.has_value()) {
      (void)out_file.value().close();
      if (use_temp_preview) {
        (void)api::storage::Directory::remove_file(dest_path.value());
      }
      sh.write_line("http: ошибка запроса HTTP/HTTPS", TerminalAnsiColor::ErrorRed);
      return;
    }

    foundation::StaticString<95U> hdr{};
    (void)hdr.assign("HTTP ");
    (void)hdr.append_unsigned(outcome.value().status_code);
    (void)hdr.append(" | ");
    (void)hdr.append_unsigned(outcome.value().bytes_written_to_file);
    (void)hdr.append(" Б");
    sh.write_line(hdr.view(), (outcome.value().status_code >= 200U &&
                               outcome.value().status_code < 300U)
                                  ? TerminalAnsiColor::ReadyGreen
                                  : TerminalAnsiColor::PendingAmber);

    if (use_temp_preview) {
      (void)out_file.value().close();
      if (auto rd =
              api::storage::File::open(dest_path.value(), api::storage::OpenOptions::read_only());
          rd.has_value()) {
        std::array<std::uint8_t, 256U> preview{};
        if (const auto n = rd.value().read(preview); n.has_value() && n.value() > 0U) {
          sh.write_utf8(
              std::string_view{reinterpret_cast<const char*>(preview.data()), n.value()});
          if (preview[n.value() - 1U] != '\n') {
            sh.write_utf8("\n");
          }
        }
      }
      (void)api::storage::Directory::remove_file(dest_path.value());
    }
  }

  void run_builtin_ntp(std::string_view arg, TerminalViewportWidget& sh) noexcept {
    if (airplane_mode_) {
      sh.write_line("ntp: заблокировано профилем «В самолёте»", TerminalAnsiColor::ErrorRed);
      return;
    }
    if (!ntp_client_.is_connected()) {
      sh.write_line("ntp: клиент NtpClient (NetworkManager) не подключён",
                    TerminalAnsiColor::MutedGray);
      return;
    }
    api::networking::NtpSyncConfiguration cfg{};
    bool commit_clock = true;
    const auto [tok1, tok2] = detail::split_first_token(arg);
    if (tok1 == "query") {
      commit_clock = false;
      if (!tok2.empty()) {
        cfg.server_count = 1U;
        (void)cfg.servers[0].assign(tok2);
      }
    } else if (!tok1.empty() && tok1 != "sync") {
      cfg.server_count = 1U;
      (void)cfg.servers[0].assign(tok1);
    }

    const auto sample = commit_clock
                            ? ntp_client_.sync_system_clock(cfg, foundation::Deadline::immediate())
                            : ntp_client_.query_time(cfg, foundation::Deadline::immediate());
    if (!sample.has_value()) {
      sh.write_line("ntp: синхронизация SNTPv4 не удалась", TerminalAnsiColor::ErrorRed);
      return;
    }
    foundation::StaticString<111U> line{};
    (void)line.assign(sample.value().applied_to_system_clock ? "NTP OK (применено) " : "NTP ");
    (void)line.append("stratum=");
    (void)line.append_unsigned(sample.value().stratum);
    (void)line.append(" off=");
    detail::append_signed_i64(line, sample.value().clock_offset.milliseconds());
    (void)line.append("мс rtt=");
    (void)line.append_unsigned(
        static_cast<std::uint64_t>(sample.value().round_trip_delay.milliseconds()));
    (void)line.append("мс");
    sh.write_line(line.view(), TerminalAnsiColor::ReadyGreen);
  }

  void run_builtin_i2c(std::string_view args, TerminalViewportWidget& sh) noexcept {
    if (!i2c_probe_client_.is_connected()) {
      sh.write_line("i2c: демон gbx.hardware_io.i2c_probe не подключён",
                    TerminalAnsiColor::MutedGray);
      return;
    }
    const auto [sub, rest] = detail::split_first_token(args);
    if (sub.empty() || sub == "scan") {
      const auto rep = i2c_probe_client_.scan_bus(
          api::hardware_io::I2cBusClockSpeed::Standard100kHz, foundation::Deadline::immediate());
      if (!rep.has_value()) {
        sh.write_line("i2c: ошибка сканирования шины Grove I2C", TerminalAnsiColor::ErrorRed);
        return;
      }
      foundation::StaticString<95U> hdr{};
      (void)hdr.assign("I2C scan: найдено устройств: ");
      (void)hdr.append_unsigned(rep.value().detected_count(false));
      sh.write_line(hdr.view(), TerminalAnsiColor::InfoCyan);
      for (std::uint8_t a = api::hardware_io::I2cAddress::kMinValid7Bit;
           a <= api::hardware_io::I2cAddress::kMaxValid7Bit; ++a) {
        const auto addr = api::hardware_io::I2cAddress::from_7bit_unchecked(a);
        if (rep.value().responded(addr)) {
          foundation::StaticString<79U> row{};
          (void)row.assign("  0x");
          (void)row.append_hex(a, 2U);
          (void)row.append("  ");
          (void)row.append(addr.known_device_hint());
          sh.write_line(row.view(), addr.is_protected_onboard_controller()
                                        ? TerminalAnsiColor::MutedGray
                                        : TerminalAnsiColor::ReadyGreen);
        }
      }
      return;
    }

    if (sub == "get" || sub == "set") {
      const auto [addr_tok, rem1] = detail::split_first_token(rest);
      const auto [reg_tok, val_tok] = detail::split_first_token(rem1);
      std::uint8_t raw_addr = 0U;
      std::uint8_t reg_addr = 0U;
      if (!detail::parse_u8_hex_or_dec(addr_tok, raw_addr) ||
          !detail::parse_u8_hex_or_dec(reg_tok, reg_addr)) {
        sh.write_line("i2c: синтаксис: i2c get|set <0xAddr> <0xReg> [0xVal]",
                      TerminalAnsiColor::PendingAmber);
        return;
      }
      const auto addr_res = api::hardware_io::I2cAddress::from_7bit(raw_addr);
      if (!addr_res.has_value()) {
        sh.write_line("i2c: адрес вне диапазона 0x08..0x77", TerminalAnsiColor::ErrorRed);
        return;
      }
      if (sub == "get") {
        const auto v = i2c_probe_client_.read_register_u8(addr_res.value(), reg_addr,
                                                          foundation::Deadline::immediate());
        if (!v.has_value()) {
          sh.write_line("i2c get: NACK или ошибка чтения", TerminalAnsiColor::ErrorRed);
          return;
        }
        foundation::StaticString<63U> out{};
        (void)out.assign("i2c[0x");
        (void)out.append_hex(raw_addr, 2U);
        (void)out.append(":0x");
        (void)out.append_hex(reg_addr, 2U);
        (void)out.append("] = 0x");
        (void)out.append_hex(v.value(), 2U);
        sh.write_line(out.view(), TerminalAnsiColor::ReadyGreen);
        return;
      }
      std::uint8_t wr_val = 0U;
      if (!detail::parse_u8_hex_or_dec(val_tok, wr_val)) {
        sh.write_line("i2c set: укажите байт значения (0x00..0xFF)",
                      TerminalAnsiColor::PendingAmber);
        return;
      }
      const foundation::Status wst = i2c_probe_client_.write_register_u8(
          addr_res.value(), reg_addr, wr_val, foundation::Deadline::immediate());
      if (!wst.is_ok()) {
        sh.write_line("i2c set: отказ (системный адрес защищён или NACK)",
                      TerminalAnsiColor::ErrorRed);
        return;
      }
      sh.write_line("i2c set: OK", TerminalAnsiColor::ReadyGreen);
      return;
    }

    sh.write_line("i2c: команды: scan | get <addr> <reg> | set <addr> <reg> <val>",
                  TerminalAnsiColor::PendingAmber);
  }

  void run_builtin_gpio(std::string_view args, TerminalViewportWidget& sh) noexcept {
    if (!gpio_client_.is_connected()) {
      sh.write_line("gpio: демон gbx.hardware_io.expansion_gpio не подключён",
                    TerminalAnsiColor::MutedGray);
      return;
    }
    const auto [sub, rest] = detail::split_first_token(args);
    if (sub.empty() || sub == "list") {
      std::array<api::hardware_io::ExpansionPin, 8U> pins{};
      const auto cnt =
          gpio_client_.list_available_pins(pins, foundation::Deadline::immediate());
      if (!cnt.has_value()) {
        sh.write_line("gpio: ошибка списка пинов", TerminalAnsiColor::ErrorRed);
        return;
      }
      foundation::StaticString<95U> line{};
      (void)line.assign("Свободные GPIO: ");
      for (std::size_t i = 0U; i < cnt.value(); ++i) {
        if (i > 0U) {
          (void)line.append(", ");
        }
        (void)line.append_unsigned(pins[i].raw());
      }
      sh.write_line(line.view(), TerminalAnsiColor::InfoCyan);
      return;
    }
    if (sub == "release") {
      (void)active_gpio_lease_.release();
      sh.write_line("gpio: аренда пина освобождена (High-Z)", TerminalAnsiColor::ReadyGreen);
      return;
    }
    const auto [pin_tok, val_tok] = detail::split_first_token(rest);
    std::uint32_t pin_num = 0U;
    if (!detail::parse_u32_decimal(pin_tok, pin_num) ||
        pin_num > api::hardware_io::GpioPinConfig::kMaxEsp32S3GpioNumber) {
      sh.write_line("gpio: синтаксис: gpio list|read <pin>|write <pin> <0|1>|release",
                    TerminalAnsiColor::PendingAmber);
      return;
    }
    const api::hardware_io::ExpansionPin target_pin{static_cast<std::uint8_t>(pin_num)};

    if (sub == "read") {
      api::hardware_io::GpioPinConfig cfg{target_pin,
                                          api::hardware_io::GpioElectricalMode::InputPullUp};
      if (!active_gpio_lease_.is_valid() || active_gpio_lease_.pin() != target_pin) {
        (void)active_gpio_lease_.release();
        auto lease = gpio_client_.acquire_pin(cfg, foundation::Deadline::immediate());
        if (!lease.has_value()) {
          sh.write_line("gpio read: пин зарезервирован системой или занят",
                        TerminalAnsiColor::ErrorRed);
          return;
        }
        active_gpio_lease_ = std::move(lease.value());
      }
      const auto lvl = active_gpio_lease_.read_level(foundation::Deadline::immediate());
      if (!lvl.has_value()) {
        sh.write_line("gpio read: ошибка чтения уровня", TerminalAnsiColor::ErrorRed);
        return;
      }
      foundation::StaticString<47U> out{};
      (void)out.assign("GPIO");
      (void)out.append_unsigned(pin_num);
      (void)out.append(lvl.value() ? " = HIGH (1)" : " = LOW (0)");
      sh.write_line(out.view(), TerminalAnsiColor::ReadyGreen);
      return;
    }
    if (sub == "write") {
      const bool level_high = (val_tok == "1" || val_tok == "high" || val_tok == "on");
      api::hardware_io::GpioPinConfig cfg{target_pin,
                                          api::hardware_io::GpioElectricalMode::OutputPushPull};
      cfg.set_initial_output_high(level_high);
      if (!active_gpio_lease_.is_valid() || active_gpio_lease_.pin() != target_pin) {
        (void)active_gpio_lease_.release();
        auto lease = gpio_client_.acquire_pin(cfg, foundation::Deadline::immediate());
        if (!lease.has_value()) {
          sh.write_line("gpio write: пин защищён системой или занят",
                        TerminalAnsiColor::ErrorRed);
          return;
        }
        active_gpio_lease_ = std::move(lease.value());
      } else {
        (void)active_gpio_lease_.reconfigure(cfg, foundation::Deadline::immediate());
      }
      const foundation::Status wst =
          active_gpio_lease_.write_level(level_high, foundation::Deadline::immediate());
      if (!wst.is_ok()) {
        sh.write_line("gpio write: ошибка записи", TerminalAnsiColor::ErrorRed);
        return;
      }
      sh.write_line(level_high ? "gpio write: HIGH (1)" : "gpio write: LOW (0)",
                    TerminalAnsiColor::ReadyGreen);
      return;
    }
    sh.write_line("gpio: укажите list | read <pin> | write <pin> <0|1> | release",
                  TerminalAnsiColor::PendingAmber);
  }

  void run_builtin_usb(std::string_view arg, TerminalViewportWidget& sh) noexcept {
    if (!usb_mode_client_.is_connected()) {
      sh.write_line("usb: демон gbx.hardware_io.usb_controller не подключён",
                    TerminalAnsiColor::MutedGray);
      return;
    }
    if (arg.empty() || arg == "status") {
      const auto st = usb_mode_client_.query_status(foundation::Deadline::immediate());
      if (!st.has_value()) {
        sh.write_line("usb: ошибка запроса состояния USB-C", TerminalAnsiColor::ErrorRed);
        return;
      }
      foundation::StaticString<95U> line{};
      (void)line.assign("USB-C: ");
      (void)line.append(api::hardware_io::usb_mode_name(st.value().active_mode));
      (void)line.append(st.value().vbus_present ? " | VBUS 5V" : " | без кабеля");
      sh.write_line(line.view(), TerminalAnsiColor::InfoCyan);
      return;
    }
    api::hardware_io::UsbCMode target = api::hardware_io::UsbCMode::ChargingOnly;
    if (arg == "charge" || arg == "charging" || arg == "off") {
      target = api::hardware_io::UsbCMode::ChargingOnly;
    } else if (arg == "serial" || arg == "cdc") {
      target = api::hardware_io::UsbCMode::SerialDebugConsole;
    } else if (arg == "msc" || arg == "storage") {
      target = api::hardware_io::UsbCMode::SdCardMassStorage;
    } else if (arg == "jtag") {
      target = api::hardware_io::UsbCMode::CompositeConsoleJtag;
    } else {
      sh.write_line("usb: укажите status | charge | serial | msc | jtag",
                    TerminalAnsiColor::PendingAmber);
      return;
    }
    const foundation::Status st =
        usb_mode_client_.switch_mode(target, false, foundation::Deadline::immediate());
    if (!st.is_ok()) {
      sh.write_line("usb: переключение режима отклонено политикой безопасности",
                    TerminalAnsiColor::ErrorRed);
      return;
    }
    foundation::StaticString<79U> ok{};
    (void)ok.assign("USB-C переключён: ");
    (void)ok.append(api::hardware_io::usb_mode_name(target));
    sh.write_line(ok.view(), TerminalAnsiColor::ReadyGreen);
  }

  // Executes a `.gsh` batch command script line-by-line with bounded stack (`< 512 B`) and
  // strict recursion guard (`kMaxGshScriptDepth == 4`) so nested scripts never exhaust the 16 KB stack.
  void run_builtin_gsh_script(std::string_view arg, TerminalViewportWidget& sh) noexcept {
    if (arg.empty()) {
      sh.write_line("sh: укажите путь к скрипту .gsh", TerminalAnsiColor::PendingAmber);
      return;
    }
    if (gsh_script_depth_ >= kMaxGshScriptDepth) {
      sh.write_line("sh: превышена глубина вложенности .gsh скриптов",
                    TerminalAnsiColor::ErrorRed);
      return;
    }
    const auto script_path = resolve_shell_path(arg);
    if (!script_path.has_value()) {
      sh.write_line("sh: некорректный путь к скрипту", TerminalAnsiColor::ErrorRed);
      return;
    }
    auto file =
        api::storage::File::open(script_path.value(), api::storage::OpenOptions::read_only());
    if (!file.has_value()) {
      sh.write_line("sh: скрипт .gsh не найден", TerminalAnsiColor::ErrorRed);
      return;
    }

    ++gsh_script_depth_;
    std::array<std::uint8_t, 256U> chunk{};
    foundation::StaticString<127U> line_buf{};
    std::size_t executed_lines = 0U;
    constexpr std::size_t kMaxScriptCommands = 64U;

    for (;;) {
      const auto n = file.value().read(chunk);
      if (!n.has_value() || n.value() == 0U) {
        break;
      }
      for (std::size_t i = 0U; i < n.value() && executed_lines < kMaxScriptCommands; ++i) {
        const char ch = static_cast<char>(chunk[i]);
        if (ch == '\r') {
          continue;
        }
        if (ch == '\n') {
          const std::string_view cmd = detail::trim_ascii(line_buf.view());
          if (!cmd.empty() && cmd.front() != '#') {
            execute_local_shell_command(cmd, false);
            ++executed_lines;
          }
          line_buf.clear();
        } else {
          (void)line_buf.append_char(ch);
        }
      }
      if (executed_lines >= kMaxScriptCommands) {
        break;
      }
    }
    if (executed_lines < kMaxScriptCommands) {
      const std::string_view tail = detail::trim_ascii(line_buf.view());
      if (!tail.empty() && tail.front() != '#') {
        execute_local_shell_command(tail, false);
      }
    }
    --gsh_script_depth_;
  }

  void run_builtin_sysinfo(TerminalViewportWidget& sh) noexcept {
    if (const auto hw = api::system::SystemDiagnostics::hardware_summary(); hw.has_value()) {
      foundation::StaticString<95U> hdr{};
      (void)hdr.assign("Плата: ");
      (void)hdr.append(hw.value().board_name.empty() ? "LilyGO T-Deck Plus (ESP32-S3)"
                                                     : hw.value().board_name.view());
      (void)hdr.append(" @ ");
      (void)hdr.append_unsigned(hw.value().cpu_frequency_mhz);
      (void)hdr.append(" МГц");
      sh.write_line(hdr.view(), TerminalAnsiColor::ReadyGreen);
    } else {
      sh.write_line("Плата: Gearbox6 Host/ESP32-S3 Microkernel ABI v1.0",
                    TerminalAnsiColor::ReadyGreen);
    }

    if (const auto mem = api::system::SystemDiagnostics::memory_telemetry(); mem.has_value()) {
      foundation::StaticString<95U> mline{};
      (void)mline.assign("SRAM своб: ");
      (void)mline.append_unsigned(mem.value().sram_free_bytes / 1024U);
      (void)mline.append(" КБ | PSRAM 64K: ");
      (void)mline.append_unsigned(mem.value().psram_free_frames);
      (void)mline.append_char('/');
      (void)mline.append_unsigned(mem.value().psram_total_frames);
      (void)mline.append(" | XIP hit: ");
      (void)mline.append_unsigned(mem.value().flash_xip_hit_rate_permille() / 10U);
      (void)mline.append_char('%');
      sh.write_line(mline.view(), TerminalAnsiColor::InfoCyan);
    }

    if (const auto boot = api::system::SystemDiagnostics::boot_slot_health(); boot.has_value()) {
      foundation::StaticString<79U> bline{};
      (void)bline.assign("OTA слот: ");
      (void)bline.append(boot.value().running_slot == api::system::BootSlotId::SlotA
                             ? "Slot-A"
                             : (boot.value().running_slot == api::system::BootSlotId::SlotB
                                    ? "Slot-B"
                                    : "Recovery"));
      (void)bline.append(boot.value().is_healthy_confirmed() ? " [CONFIRMED]" : " [PENDING]");
      sh.write_line(bline.view(), TerminalAnsiColor::DefaultText);
    }
  }

  void run_builtin_spi_diagnostics(TerminalViewportWidget& sh) noexcept {
    if (!hw_diag_client_.is_connected()) {
      sh.write_line("spi: демон gbx.hardware_io.diagnostics не подключён",
                    TerminalAnsiColor::MutedGray);
      return;
    }
    const auto snap = hw_diag_client_.query_snapshot(foundation::Deadline::immediate());
    if (!snap.has_value()) {
      sh.write_line("spi: ошибка чтения телеметрии арбитра SPI", TerminalAnsiColor::ErrorRed);
      return;
    }
    foundation::StaticString<95U> top{};
    (void)top.assign("Арбитр SPI занят: ");
    (void)top.append_unsigned(snap.value().spi_bus.overall_bus_busy_permille / 10U);
    (void)top.append("% | Кристалл: ");
    detail::append_signed_i32(top, snap.value().silicon_thermal.whole_celsius());
    (void)top.append(" C");
    sh.write_line(top.view(), TerminalAnsiColor::InfoCyan);

    for (const auto& dev : snap.value().spi_bus.devices) {
      foundation::StaticString<95U> row{};
      (void)row.assign("  ");
      (void)row.append(api::hardware_io::shared_spi_device_name(dev.device));
      (void)row.append(": tx=");
      (void)row.append_unsigned(dev.completed_transactions);
      (void)row.append(" lora_irq=");
      (void)row.append_unsigned(dev.lora_irq_preemptions);
      sh.write_line(row.view(), TerminalAnsiColor::DefaultText);
    }
  }

  // Bounded `< 1.6 KB` stack listing (`8 * 192 B = 1536 B`).
  void run_builtin_ps(TerminalViewportWidget& sh) noexcept {
    if (!task_dir_client_.is_connected()) {
      sh.write_line("PID 1  [FG]     gbx.terminal (512 КБ PSRAM)",
                    TerminalAnsiColor::ReadyGreen);
      return;
    }
    std::array<api::application::TaskDirectoryEntry, 8U> tasks{};
    const auto cnt = task_dir_client_.list_tasks(tasks, true);
    if (!cnt.has_value()) {
      sh.write_line("ps: ошибка опроса TaskDirectory", TerminalAnsiColor::ErrorRed);
      return;
    }
    for (std::size_t i = 0U; i < cnt.value(); ++i) {
      foundation::StaticString<95U> line{};
      const char* tag = "[PSRAM] ";
      if (tasks[i].residency == api::application::TaskResidency::ForegroundActive) {
        tag = "[FG]    ";
      } else if (tasks[i].residency == api::application::TaskResidency::CheckpointedOnSdCard) {
        tag = "[SD.CHK]";
      } else if (tasks[i].residency == api::application::TaskResidency::BackgroundSystemDaemon) {
        tag = "[DAEMON]";
      }
      (void)line.assign(tag);
      (void)line.append_char(' ');
      (void)line.append(tasks[i].app_id.view());
      (void)line.append(" (");
      (void)line.append_unsigned(tasks[i].psram_footprint_bytes / 1024U);
      (void)line.append(" КБ)");
      sh.write_line(line.view(), TerminalAnsiColor::DefaultText);
    }
  }

  // Paginated compact `PackageCatalogSummary` enumeration (`4 * <= 208 B == <= 832 B` stack,
  // eliminating the 83.8 KB stack allocation from `InstalledPackageInfo`).
  void run_builtin_pkg(TerminalViewportWidget& sh) noexcept {
    if (!pkg_registry_client_.is_connected()) {
      sh.write_line("pkg: реестр пакетов /sd/apps/*.gbx недоступен",
                    TerminalAnsiColor::MutedGray);
      return;
    }
    api::application::PackageCatalogCursor cursor =
        api::application::PackageCatalogCursor::from_start();
    std::array<api::application::PackageCatalogSummary, 4U> page{};
    std::size_t total_listed = 0U;
    constexpr std::size_t kMaxPages = 16U;

    for (std::size_t pg = 0U; pg < kMaxPages && cursor.has_more(); ++pg) {
      const auto cnt = pkg_registry_client_.enumerate_catalog_summaries(
          page, cursor, foundation::Deadline::immediate());
      if (!cnt.has_value()) {
        sh.write_line("pkg: ошибка чтения реестра", TerminalAnsiColor::ErrorRed);
        return;
      }
      if (cnt.value() == 0U) {
        break;
      }
      for (std::size_t i = 0U; i < cnt.value(); ++i) {
        foundation::StaticString<95U> row{};
        (void)row.assign(page[i].app_id.view());
        (void)row.append(
            page[i].xip_residency == api::application::FlashXipResidency::PinnedInFlashXip
                ? " [XIP-PIN]"
                : " [SD/PSRAM]");
        if (page[i].is_quarantined) {
          (void)row.append(" [КАРАНТИН]");
        }
        sh.write_line(row.view(), page[i].is_quarantined ? TerminalAnsiColor::ErrorRed
                                                         : TerminalAnsiColor::DefaultText);
        ++total_listed;
      }
    }
    if (total_listed == 0U) {
      sh.write_line("(нет установленных .gbx пакетов)", TerminalAnsiColor::MutedGray);
    }
  }

  void run_builtin_profile(std::string_view arg, TerminalViewportWidget& sh) noexcept {
    if (arg.empty()) {
      sh.write_line(airplane_mode_ ? "Активный профиль: В самолёте"
                                   : "Профили: normal | silent | outdoor | eco | airplane",
                    TerminalAnsiColor::InfoCyan);
      return;
    }
    api::power::CommunicationProfile target = api::power::CommunicationProfile::Normal;
    if (arg == "normal") {
      target = api::power::CommunicationProfile::Normal;
    } else if (arg == "silent") {
      target = api::power::CommunicationProfile::Silent;
    } else if (arg == "outdoor") {
      target = api::power::CommunicationProfile::Outdoor;
    } else if (arg == "eco") {
      target = api::power::CommunicationProfile::Eco;
    } else if (arg == "airplane") {
      target = api::power::CommunicationProfile::Airplane;
    } else {
      sh.write_line("profile: укажите normal|silent|outdoor|eco|airplane",
                    TerminalAnsiColor::PendingAmber);
      return;
    }
    if (profile_client_.is_connected()) {
      (void)profile_client_.switch_profile(target);
    }
    airplane_mode_ = (target == api::power::CommunicationProfile::Airplane);
    sync_chrome_headers();
    sh.write_line("Системный профиль коммуникатора обновлён (<50 мс)",
                  TerminalAnsiColor::ReadyGreen);
  }

  void run_builtin_mesh(std::string_view arg, TerminalViewportWidget& sh) noexcept {
    if (!mesh_switcher_.is_connected()) {
      sh.write_line("mesh: демон SX1262 LoRa не подключён", TerminalAnsiColor::MutedGray);
      return;
    }
    if (arg == "switch") {
      if (const auto s = mesh_switcher_.radio_state_summary(); s.has_value()) {
        const auto next_proto =
            api::mesh_radio::opposite_mesh_protocol(s.value().active_protocol);
        const auto reg = (s.value().region != api::mesh_radio::RadioRegionCode::Unset)
                             ? s.value().region
                             : api::mesh_radio::RadioRegionCode::Eu868;
        const auto preset = (next_proto == api::mesh_radio::MeshProtocolKind::MeshCore)
                                ? api::mesh_radio::ModemPresetKind::MeshCoreStandard
                                : api::mesh_radio::ModemPresetKind::LongFast;
        if (const auto rep = mesh_switcher_.switch_protocol(next_proto, reg, preset);
            rep.has_value()) {
          foundation::StaticString<95U> msg{};
          (void)msg.assign("SX1262 переключён на ");
          (void)msg.append(api::mesh_radio::protocol_descriptor_for(next_proto).display_name);
          (void)msg.append(" за ");
          (void)msg.append_unsigned(rep.value().switch_duration_ms);
          (void)msg.append(" мс");
          sh.write_line(msg.view(), TerminalAnsiColor::ReadyGreen);
          return;
        }
      }
      sh.write_line("mesh: переключение отклонено", TerminalAnsiColor::ErrorRed);
      return;
    }
    if (const auto s = mesh_switcher_.radio_state_summary(); s.has_value()) {
      foundation::StaticString<95U> info{};
      (void)info.assign("LoRa активен: ");
      (void)info.append(
          api::mesh_radio::protocol_descriptor_for(s.value().active_protocol).display_name);
      (void)info.append(" | RSSI ");
      detail::append_signed_i32(info, s.value().last_rssi_dbm);
      (void)info.append(" дБм");
      sh.write_line(info.view(), TerminalAnsiColor::InfoCyan);
    }
  }

  void run_builtin_wifi(std::string_view arg, TerminalViewportWidget& sh) noexcept {
    api::networking::WifiManagerClient& wf = ssh_controller_.wifi_client();
    if (arg == "off" || arg == "release") {
      (void)interactive_wifi_lease_.release();
      sh.write_line("Wi-Fi пакет освобождён (переход в 0 мА при отсутствии аренд)",
                    TerminalAnsiColor::ReadyGreen);
      sync_chrome_headers();
      return;
    }
    if (arg == "burst") {
      if (airplane_mode_) {
        sh.write_line("wifi: заблокировано профилем «В самолёте»", TerminalAnsiColor::ErrorRed);
        return;
      }
      if (wf.is_connected()) {
        if (auto lease = wf.acquire_burst_lease(api::networking::BurstPurpose::InteractiveAiOrSsh,
                                                "shell_wifi", foundation::Deadline::immediate());
            lease.has_value()) {
          interactive_wifi_lease_ = std::move(lease.value());
          sh.write_line("Аренда WifiBurstLease активна (InteractiveAiOrSsh)",
                        TerminalAnsiColor::ReadyGreen);
          sync_chrome_headers();
          return;
        }
      }
      sh.write_line("wifi: демон WifiManager не подключён", TerminalAnsiColor::PendingAmber);
      return;
    }
    if (arg == "scan" && wf.is_connected()) {
      std::array<api::networking::WifiScanEntry, 8U> entries{};
      if (const auto n = wf.scan_networks(entries, true, foundation::Deadline::immediate());
          n.has_value()) {
        for (std::size_t i = 0U; i < n.value(); ++i) {
          foundation::StaticString<95U> row{};
          (void)row.assign("  ");
          (void)row.append(entries[i].ssid.empty() ? "<скрытая>" : entries[i].ssid.view());
          (void)row.append(" ch");
          (void)row.append_unsigned(entries[i].channel);
          (void)row.append(" ");
          detail::append_signed_i32(row, entries[i].rssi_dbm);
          (void)row.append("dBm");
          sh.write_line(row.view(), TerminalAnsiColor::DefaultText);
        }
        return;
      }
    }
    if (wf.is_connected()) {
      if (const auto st = wf.query_status(foundation::Deadline::immediate()); st.has_value()) {
        foundation::StaticString<95U> line{};
        (void)line.assign(st.value().is_powered_off() ? "Wi-Fi: ВЫКЛ (0 мА)" : "Wi-Fi: АКТИВЕН ");
        if (!st.value().connected_ssid.empty()) {
          (void)line.append(st.value().connected_ssid.view());
        }
        (void)line.append(" | аренд: ");
        (void)line.append_unsigned(st.value().active_burst_leases);
        sh.write_line(line.view(), TerminalAnsiColor::InfoCyan);
        return;
      }
    }
    sh.write_line(interactive_wifi_lease_.is_active() ? "Wi-Fi: активна локальная аренда"
                                                      : "Wi-Fi: спит (0 мА)",
                  TerminalAnsiColor::MutedGray);
  }

  void run_builtin_ssh_keys(TerminalViewportWidget& sh) noexcept {
    api::security::SshAgentClient& agent = ssh_controller_.ssh_agent();
    if (!agent.is_connected()) {
      sh.write_line("ssh-keys: изолированный SshAgentClient не подключён",
                    TerminalAnsiColor::MutedGray);
      return;
    }
    std::array<api::security::SshAgentIdentity, 4U> keys{};
    const auto cnt = agent.list_identities(keys, foundation::Deadline::immediate());
    if (!cnt.has_value() || cnt.value() == 0U) {
      sh.write_line("Ключи SSH не найдены (создайте: ssh-keygen ed25519)",
                    TerminalAnsiColor::PendingAmber);
      return;
    }
    for (std::size_t i = 0U; i < cnt.value(); ++i) {
      foundation::StaticString<119U> row{};
      (void)row.assign(keys[i].algorithm_identifier());
      (void)row.append_char(' ');
      (void)row.append(keys[i].sha256_fingerprint.view());
      if (!keys[i].comment.empty()) {
        (void)row.append(" (");
        (void)row.append(keys[i].comment.view());
        (void)row.append_char(')');
      }
      sh.write_line(row.view(), TerminalAnsiColor::ReadyGreen);

      foundation::StaticString<255U> auth_line{};
      if (api::security::SshAgentClient::format_authorized_keys_line(keys[i], auth_line).is_ok()) {
        sh.write_line(auth_line.view(), TerminalAnsiColor::MutedGray);
      }
    }
  }

  void run_builtin_ssh_keygen(std::string_view args, TerminalViewportWidget& sh) noexcept {
    api::security::SshAgentClient& agent = ssh_controller_.ssh_agent();
    if (!agent.is_connected()) {
      sh.write_line("ssh-keygen: демон KeyStore / SshAgent недоступен",
                    TerminalAnsiColor::ErrorRed);
      return;
    }
    const auto [alg_tok, comment_tok] = detail::split_first_token(args);
    const api::security::SshKeyType ktype =
        (alg_tok == "p256" || alg_tok == "ecdsa")
            ? api::security::SshKeyType::EcdsaSha2Nistp256
            : api::security::SshKeyType::SshEd25519;
    const std::string_view comment = comment_tok.empty() ? "gbx-tdeck" : comment_tok;
    const auto created =
        agent.generate_identity(ktype, comment, false, foundation::Deadline::immediate());
    if (!created.has_value()) {
      sh.write_line("ssh-keygen: ошибка генерации ключа в KeyStore", TerminalAnsiColor::ErrorRed);
      return;
    }
    foundation::StaticString<119U> ok{};
    (void)ok.assign("Создан аппаратно-изолированный ключ: ");
    (void)ok.append(created.value().sha256_fingerprint.view());
    sh.write_line(ok.view(), TerminalAnsiColor::ReadyGreen);
  }

  void run_builtin_serial(std::string_view args) noexcept {
    select_tab(TerminalConsoleTab::HardwareSerialMonitor);
    TerminalViewportWidget& uart_vp =
        viewports_[static_cast<std::size_t>(TerminalConsoleTab::HardwareSerialMonitor)];
    const auto [sub, rest] = detail::split_first_token(args);

    if (sub.empty() || sub == "open") {
      std::uint32_t baud = serial_config_.baud_rate();
      if (!rest.empty() && !detail::parse_u32_decimal(rest, baud)) {
        uart_vp.write_line("serial: некорректная скорость бод", TerminalAnsiColor::ErrorRed);
        return;
      }
      serial_config_.set_baud_rate(baud);
      (void)open_or_reconfigure_serial_port();
      sync_chrome_headers();
      return;
    }
    if (sub == "hex") {
      serial_inspector_mode_ = api::hardware_io::SerialInspectorMode::CompactHexAscii8Byte;
      serial_session_.set_inspector_mode(serial_inspector_mode_);
      uart_vp.write_line("Режим инспектора: 8-байт HEX + ASCII (42 колонки)",
                         TerminalAnsiColor::InfoCyan);
      sync_chrome_headers();
      return;
    }
    if (sub == "utf8") {
      serial_inspector_mode_ = api::hardware_io::SerialInspectorMode::TerminalUtf8;
      serial_session_.set_inspector_mode(serial_inspector_mode_);
      uart_vp.write_line("Режим инспектора: UTF-8 консоль", TerminalAnsiColor::InfoCyan);
      sync_chrome_headers();
      return;
    }
    if (sub == "break") {
      (void)send_serial_break_pulse();
      return;
    }
    if (sub == "log") {
      (void)toggle_serial_sd_logging(rest.empty() ? "field" : rest);
      return;
    }
    if (sub == "stop") {
      (void)serial_session_.stop_sd_log();
      uart_vp.write_line("Запись лога UART на microSD остановлена",
                         TerminalAnsiColor::PendingAmber);
      sync_chrome_headers();
      return;
    }
    if (sub == "close") {
      if (serial_watch_active_ && runtime_ != nullptr) {
        (void)runtime_->event_loop().unwatch_handle(kSerialRxWatchKey);
        serial_watch_active_ = false;
      }
      (void)serial_session_.stop_sd_log();
      (void)serial_session_.port().close();
      uart_vp.write_line("Порт /dev/uart_ext0 освобождён", TerminalAnsiColor::MutedGray);
      sync_chrome_headers();
      return;
    }
    if (sub == "stat" && serial_session_.is_active()) {
      if (const auto c = serial_session_.port().query_counters(); c.has_value()) {
        foundation::StaticString<95U> line{};
        (void)line.assign("UART RX=");
        (void)line.append_unsigned(c.value().rx_bytes_received);
        (void)line.append(" TX=");
        (void)line.append_unsigned(c.value().tx_bytes_sent);
        (void)line.append(" ERR=");
        (void)line.append_unsigned(c.value().total_line_errors());
        uart_vp.write_line(line.view(), TerminalAnsiColor::InfoCyan);
      }
    }
  }

  [[nodiscard]] foundation::Status open_or_reconfigure_serial_port() noexcept {
    TerminalViewportWidget& uart_vp =
        viewports_[static_cast<std::size_t>(TerminalConsoleTab::HardwareSerialMonitor)];
    if (serial_session_.is_active()) {
      const foundation::Status st = serial_session_.reconfigure(serial_config_);
      if (st.is_ok()) {
        announce_serial_config(uart_vp);
        reconcile_serial_rx_watch();
      }
      return st;
    }
    const foundation::Status open_st = api::hardware_io::SerialMonitorSession::open_into(
        serial_session_, serial_config_, api::hardware_io::SerialPortIndex{1U});
    if (!open_st.is_ok()) {
      announce_serial_config(uart_vp);
      return open_st;
    }
    serial_session_.set_inspector_mode(serial_inspector_mode_);
    announce_serial_config(uart_vp);
    reconcile_serial_rx_watch();
    return foundation::Status::ok();
  }

  void announce_serial_config(TerminalViewportWidget& uart_vp) noexcept {
    foundation::StaticString<95U> msg{};
    (void)msg.assign("UART /dev/uart_ext0: ");
    (void)msg.append_unsigned(serial_config_.baud_rate());
    (void)msg.append_char(' ');
    (void)msg.append(serial_config_.framing_code().view());
    (void)msg.append(serial_session_.is_active() ? " [ОТКРЫТ]" : " [ГОТОВ]");
    uart_vp.write_line(msg.view(), TerminalAnsiColor::ReadyGreen);
  }

  void cycle_serial_baud_rate() noexcept {
    const std::uint32_t cur = serial_config_.baud_rate();
    const std::uint32_t next =
        (cur == 9'600U) ? 115'200U : ((cur == 115'200U) ? 921'600U : 9'600U);
    serial_config_.set_baud_rate(next);
    (void)open_or_reconfigure_serial_port();
    sync_chrome_headers();
  }

  void toggle_serial_hex_inspector() noexcept {
    serial_inspector_mode_ =
        (serial_inspector_mode_ == api::hardware_io::SerialInspectorMode::TerminalUtf8)
            ? api::hardware_io::SerialInspectorMode::CompactHexAscii8Byte
            : api::hardware_io::SerialInspectorMode::TerminalUtf8;
    serial_session_.set_inspector_mode(serial_inspector_mode_);
    viewports_[static_cast<std::size_t>(TerminalConsoleTab::HardwareSerialMonitor)].write_line(
        (serial_inspector_mode_ == api::hardware_io::SerialInspectorMode::CompactHexAscii8Byte)
            ? "Включён 42-колоночный HEX+ASCII инспектор"
            : "Включён текстовый режим UTF-8",
        TerminalAnsiColor::InfoCyan);
    sync_chrome_headers();
  }

  [[nodiscard]] foundation::Status toggle_serial_sd_logging(
      std::string_view tag = "capture") noexcept {
    TerminalViewportWidget& uart_vp =
        viewports_[static_cast<std::size_t>(TerminalConsoleTab::HardwareSerialMonitor)];
    if (serial_session_.is_logging_to_sd()) {
      const foundation::Status st = serial_session_.stop_sd_log();
      uart_vp.write_line("Лог UART сохранён и закрыт", TerminalAnsiColor::PendingAmber);
      sync_chrome_headers();
      return st;
    }
    const auto path_res = serial_session_.start_sd_log(tag);
    if (!path_res.has_value()) {
      uart_vp.write_line("uart: не удалось открыть файл лога в /sd/downloads",
                         TerminalAnsiColor::ErrorRed);
      return path_res.error();
    }
    foundation::StaticString<119U> msg{};
    (void)msg.assign("Запись UART -> ");
    (void)msg.append(path_res.value().view());
    uart_vp.write_line(msg.view(), TerminalAnsiColor::ReadyGreen);
    sync_chrome_headers();
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status send_serial_break_pulse() noexcept {
    TerminalViewportWidget& uart_vp =
        viewports_[static_cast<std::size_t>(TerminalConsoleTab::HardwareSerialMonitor)];
    uart_vp.write_line("[TX] UART BREAK (250 мс)", TerminalAnsiColor::PendingAmber);
    if (!serial_session_.is_active()) {
      return foundation::StatusCode::InvalidState;
    }
    return serial_session_.port().send_break(foundation::Duration::from_milliseconds(250));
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
    (void)table.bind_chord(kActionExecuteInput, api::input::PhysicalKeyCode::Enter, alt_mod,
                           "Ввод", "Enter", api::user_interface::SoftKeySlot::CenterPrimary);
    (void)table.bind_chord(kActionHistoryPrevious, api::input::PhysicalKeyCode::P, sym_mod,
                           "Пред. команда", "Sym+P");
    (void)table.bind_chord(kActionHistoryNext, api::input::PhysicalKeyCode::N, sym_mod,
                           "След. команда", "Sym+N");
    (void)table.bind_chord(kActionClearActiveViewport, api::input::PhysicalKeyCode::K, sym_mod,
                           "Очистить экран", "Sym+K");

    if (active_tab_ == TerminalConsoleTab::OpenSshSession && ssh_controller_.is_connected()) {
      (void)table.bind_chord(kActionBackOrDisconnect, api::input::PhysicalKeyCode::Backspace,
                             sym_mod, "Откл.SSH", "Sym+Bksp",
                             api::user_interface::SoftKeySlot::RightBackOrCancel);
    } else {
      (void)table.bind_chord(kActionBackOrDisconnect, api::input::PhysicalKeyCode::Backspace,
                             sym_mod, "Выход", "Sym+Bksp",
                             api::user_interface::SoftKeySlot::RightBackOrCancel);
    }

    if (active_tab_ == TerminalConsoleTab::HardwareSerialMonitor) {
      (void)table.bind_chord(kActionCycleSerialBaudRate, api::input::PhysicalKeyCode::B, sym_mod,
                             "9600/115k/921k", "Sym+B");
      (void)table.bind_chord(kActionToggleSerialHexMode, api::input::PhysicalKeyCode::H, sym_mod,
                             "HEX/ASCII 42к", "Sym+H");
      (void)table.bind_chord(kActionToggleSerialSdLog, api::input::PhysicalKeyCode::L, sym_mod,
                             "Лог в /sd", "Sym+L");
      (void)table.bind_chord(kActionSendSerialBreak, api::input::PhysicalKeyCode::X, sym_mod,
                             "UART BREAK", "Sym+X");
    }

    runtime_->window().soft_key_bar().sync_from_shortcut_table(table);
  }

  [[nodiscard]] bool handle_action(api::user_interface::ShortcutActionId act) noexcept {
    if (act == kActionOpenMenu) {
      if (runtime_ != nullptr) {
        runtime_->window().modal_dialog().configure_context_menu(
            "Инженерный Терминал", runtime_->window().shortcuts());
        runtime_->window().open_modal_dialog(0U);
      }
      return true;
    }
    if (act == kActionExecuteInput) {
      submit_active_input_line(command_field_.text());
      return true;
    }
    if (act == kActionHistoryPrevious) {
      recall_history(-1);
      return true;
    }
    if (act == kActionHistoryNext) {
      recall_history(1);
      return true;
    }
    if (act == kActionClearActiveViewport) {
      active_viewport().clear_screen();
      return true;
    }
    if (act == kActionCycleSerialBaudRate) {
      cycle_serial_baud_rate();
      return true;
    }
    if (act == kActionToggleSerialHexMode) {
      toggle_serial_hex_inspector();
      return true;
    }
    if (act == kActionToggleSerialSdLog) {
      (void)toggle_serial_sd_logging("field");
      return true;
    }
    if (act == kActionSendSerialBreak) {
      (void)send_serial_break_pulse();
      return true;
    }
    if (act == kActionBackOrDisconnect) {
      if (active_tab_ == TerminalConsoleTab::OpenSshSession && ssh_controller_.is_connected()) {
        disconnect_ssh_with_watch_cleanup();
        viewports_[static_cast<std::size_t>(TerminalConsoleTab::OpenSshSession)].write_line(
            "[SSH отключён — Wi-Fi пакет освобождён -> 0 мА]",
            TerminalAnsiColor::PendingAmber);
        update_command_placeholder();
        sync_chrome_headers();
        return true;
      }
      if (runtime_ != nullptr) {
        runtime_->request_quit();
      }
      return true;
    }
    return false;
  }

  void sync_chrome_headers() noexcept {
    if (runtime_ == nullptr) {
      return;
    }
    const bool wifi_active =
        ssh_controller_.holds_wifi_burst_lease() || interactive_wifi_lease_.is_active();
    api::user_interface::StatusBarSnapshot bar = runtime_->window().status_bar().snapshot();
    bar.wifi_state = wifi_active ? api::user_interface::WifiBurstState::Connected
                                 : api::user_interface::WifiBurstState::Sleeping;
    runtime_->window().status_bar().update_snapshot(bar);

    foundation::StaticString<47U> title{};
    foundation::StaticString<31U> right_meta{};
    if (active_tab_ == TerminalConsoleTab::LocalShell) {
      (void)title.assign("Shell ");
      (void)title.append(cwd_.view());
      (void)right_meta.assign(wifi_active ? "WF:ON" : "0mA");
    } else if (active_tab_ == TerminalConsoleTab::OpenSshSession) {
      if (ssh_controller_.is_connected()) {
        (void)title.assign("SSH ");
        (void)title.append(ssh_controller_.active_target().host.view());
        (void)right_meta.assign("AEAD");
      } else {
        (void)title.assign("OpenSSHv2 Клиент");
        (void)right_meta.assign(airplane_mode_ ? "АВИА" : "OFF");
      }
    } else {
      (void)title.assign("UART Монитор");
      (void)right_meta.append_unsigned(serial_config_.baud_rate());
      if (serial_inspector_mode_ ==
          api::hardware_io::SerialInspectorMode::CompactHexAscii8Byte) {
        (void)right_meta.append(" HEX");
      } else if (serial_session_.is_logging_to_sd()) {
        (void)right_meta.append(" LOG");
      } else {
        (void)right_meta.append_char(' ');
        (void)right_meta.append(serial_config_.framing_code().view());
      }
    }
    runtime_->window().set_title(title.view(), right_meta.view());
  }

  api::application::ApplicationRuntime* runtime_{nullptr};
  bool runtime_wired_{false};
  bool ssh_watch_active_{false};
  bool serial_watch_active_{false};
  std::uint8_t gsh_script_depth_{0U};

  TerminalConsoleTab active_tab_{TerminalConsoleTab::LocalShell};
  bool airplane_mode_{false};
  api::storage::Path cwd_{};

  OpenSshSessionController ssh_controller_{};
  api::networking::WifiBurstLease interactive_wifi_lease_{};
  foundation::StaticString<127U> last_ssh_target_{};

  api::networking::IcmpPingClient icmp_ping_client_{};
  api::networking::NtpClient ntp_client_{};
  api::networking::HttpClient http_client_{};
  api::hardware_io::I2cProbeClient i2c_probe_client_{};
  api::hardware_io::ExpansionGpioClient gpio_client_{};
  api::hardware_io::ExpansionPinLease active_gpio_lease_{};
  api::hardware_io::UsbModeClient usb_mode_client_{};

  api::hardware_io::SerialMonitorSession serial_session_{};
  api::hardware_io::SerialLineConfig serial_config_{};
  api::hardware_io::SerialInspectorMode serial_inspector_mode_{
      api::hardware_io::SerialInspectorMode::TerminalUtf8};
  std::uint32_t serial_hex_byte_offset_{0U};

  api::hardware_io::HardwareDiagnosticsClient hw_diag_client_{};
  api::application::TaskDirectoryClient task_dir_client_{};
  api::application::PackageRegistryClient pkg_registry_client_{};
  api::power::ProfileClient profile_client_{};
  api::mesh_radio::ProtocolSwitcher mesh_switcher_{};

  std::array<foundation::StaticString<127U>, kHistoryCapacity> history_{};
  std::size_t history_count_{0U};
  std::size_t history_cursor_{0U};

  api::user_interface::TabStrip console_tabs_{api::user_interface::WidgetId{401U}};
  api::user_interface::Container root_stack_;
  std::array<TerminalViewportWidget, 3U> viewports_{
      TerminalViewportWidget{api::user_interface::WidgetId{410U}},
      TerminalViewportWidget{api::user_interface::WidgetId{411U}},
      TerminalViewportWidget{api::user_interface::WidgetId{412U}},
  };
  api::user_interface::TextField command_field_{api::user_interface::WidgetId{420U}};
};

static_assert(sizeof(TerminalApplication) <= 32768U,
              "TerminalApplication must remain <= 32 KB for ESP32-S3 stack/arena safety");

}  // namespace gbx::applications::terminal
