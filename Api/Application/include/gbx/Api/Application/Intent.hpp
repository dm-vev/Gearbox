/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiApplication
 * File:   Intent.hpp
 *
 * Layer 2 application lifecycle, manifest, settings, and runtime API header for intent.
 * Primary types: IntentAction, GeoCoordinate, IntentParameter, Intent.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::application {

// BlackBerry / Symbian Invocation Framework cross-application action verbs.
enum class IntentAction : std::uint8_t {
  OpenDocument = 0U,        // Open a file or transferred read-only File handle (Notes/Books/ROMs)
  ViewCoordinate = 1U,      // Center Offline Maps on a WGS84 `geo:` coordinate (e.g. Mesh node)
  ComposeMessage = 2U,      // Pre-fill a MeshCore, Meshtastic, or Telegram direct/channel draft
  ComposeMail = 3U,         // Pre-fill an offline-capable IMAP/SMTP `mailto:` draft
  OpenUrl = 4U,             // Dispatch an `https:`, `tg:`, `mesh:`, or `ssh:` URI
  PickFile = 5U,            // Modal file chooser returning a selected `storage::Path` or File
  ShareText = 6U,           // Share highlighted snippet / note / AI output into another app
  RunTerminalCommand = 7U,  // Execute or pre-fill an interactive diagnostic command in Local Shell
};

inline constexpr std::size_t kIntentActionCount = 8U;

[[nodiscard]] constexpr std::string_view intent_action_name(IntentAction action_verb) noexcept {
  switch (action_verb) {
    case IntentAction::OpenDocument:
      return "OpenDocument";
    case IntentAction::ViewCoordinate:
      return "ViewCoordinate";
    case IntentAction::ComposeMessage:
      return "ComposeMessage";
    case IntentAction::ComposeMail:
      return "ComposeMail";
    case IntentAction::OpenUrl:
      return "OpenUrl";
    case IntentAction::PickFile:
      return "PickFile";
    case IntentAction::ShareText:
      return "ShareText";
    case IntentAction::RunTerminalCommand:
      return "RunTerminalCommand";
  }
  return "Unknown";
}

// Fixed-point WGS84 geographic coordinate in integer microdegrees (`1e-6` deg, ~11 cm resolution)
// for deterministic zero-float `geo:lat,lon` intent exchange between Mesh, GNSS, and Offline Maps.
struct GeoCoordinate {
  static constexpr std::int32_t kMinLatitudeMicrodeg = -90'000'000;
  static constexpr std::int32_t kMaxLatitudeMicrodeg = 90'000'000;
  static constexpr std::int32_t kMinLongitudeMicrodeg = -180'000'000;
  static constexpr std::int32_t kMaxLongitudeMicrodeg = 180'000'000;

  std::int32_t latitude_microdeg{0};
  std::int32_t longitude_microdeg{0};
  std::uint8_t suggested_zoom{14U};

  [[nodiscard]] constexpr bool is_valid() const noexcept {
    return latitude_microdeg >= kMinLatitudeMicrodeg &&
           latitude_microdeg <= kMaxLatitudeMicrodeg &&
           longitude_microdeg >= kMinLongitudeMicrodeg &&
           longitude_microdeg <= kMaxLongitudeMicrodeg;
  }

  // Formats RFC 5870 `geo:55.755800,37.617300?z=14` without floating-point or heap allocation.
  [[nodiscard]] foundation::StaticString<63U> to_geo_uri() const noexcept {
    foundation::StaticString<63U> uri{};
    (void)uri.assign("geo:");
    append_microdeg(uri, latitude_microdeg);
    (void)uri.append_char(',');
    append_microdeg(uri, longitude_microdeg);
    if (suggested_zoom > 0U) {
      (void)uri.append("?z=");
      (void)uri.append_unsigned(suggested_zoom);
    }
    return uri;
  }

  [[nodiscard]] static constexpr foundation::Expected<GeoCoordinate> parse_geo_uri(
      std::string_view uri_text) noexcept {
    if (!uri_text.starts_with("geo:")) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    std::string_view body = uri_text.substr(4U);
    std::uint8_t zoom = 14U;
    const std::size_t query_pos = body.find('?');
    if (query_pos != std::string_view::npos) {
      std::string_view query = body.substr(query_pos + 1U);
      body = body.substr(0U, query_pos);
      if (query.starts_with("z=") && query.size() > 2U) {
        std::uint32_t parsed_z = 0U;
        for (char ch : query.substr(2U)) {
          if (ch < '0' || ch > '9') {
            break;
          }
          parsed_z = (parsed_z * 10U) + static_cast<std::uint32_t>(ch - '0');
        }
        if (parsed_z >= 1U && parsed_z <= 22U) {
          zoom = static_cast<std::uint8_t>(parsed_z);
        }
      }
    }
    const std::size_t comma_pos = body.find(',');
    if (comma_pos == std::string_view::npos) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const auto lat_res = parse_microdeg_token(body.substr(0U, comma_pos));
    const auto lon_res = parse_microdeg_token(body.substr(comma_pos + 1U));
    if (!lat_res.has_value() || !lon_res.has_value()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const GeoCoordinate coord{lat_res.value(), lon_res.value(), zoom};
    if (!coord.is_valid()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    return coord;
  }

  [[nodiscard]] constexpr bool operator==(const GeoCoordinate&) const noexcept = default;

 private:
  static void append_microdeg(foundation::StaticString<63U>& dst, std::int32_t microdeg) noexcept {
    std::uint32_t magnitude = 0U;
    if (microdeg < 0) {
      (void)dst.append_char('-');
      magnitude = static_cast<std::uint32_t>(-static_cast<std::int64_t>(microdeg));
    } else {
      magnitude = static_cast<std::uint32_t>(microdeg);
    }
    const std::uint32_t whole = magnitude / 1'000'000U;
    const std::uint32_t frac = magnitude % 1'000'000U;
    (void)dst.append_unsigned(whole);
    (void)dst.append_char('.');
    std::uint32_t divisor = 100'000U;
    for (int digit = 0; digit < 6; ++digit) {
      (void)dst.append_char(static_cast<char>('0' + ((frac / divisor) % 10U)));
      divisor /= 10U;
    }
  }

  [[nodiscard]] static constexpr foundation::Expected<std::int32_t> parse_microdeg_token(
      std::string_view token) noexcept {
    if (token.empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    bool negative = false;
    std::size_t pos = 0U;
    if (token[0] == '-') {
      negative = true;
      pos = 1U;
    } else if (token[0] == '+') {
      pos = 1U;
    }
    if (pos >= token.size()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    std::int64_t whole = 0;
    std::size_t whole_digits = 0U;
    while (pos < token.size() && token[pos] != '.') {
      if (token[pos] < '0' || token[pos] > '9') {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
      }
      whole = (whole * 10) + (token[pos] - '0');
      if (whole > 180) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
      }
      ++whole_digits;
      ++pos;
    }
    if (whole_digits == 0U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    std::int64_t frac = 0;
    std::int64_t scale = 100'000;
    if (pos < token.size() && token[pos] == '.') {
      ++pos;
      if (pos >= token.size()) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
      }
      while (pos < token.size()) {
        if (token[pos] < '0' || token[pos] > '9') {
          return foundation::unexpected(
              foundation::Status{foundation::StatusCode::InvalidArgument});
        }
        if (scale >= 1) {
          frac += static_cast<std::int64_t>(token[pos] - '0') * scale;
          scale /= 10;
        }
        ++pos;
      }
    }
    const std::int64_t combined = (whole * 1'000'000LL) + frac;
    return static_cast<std::int32_t>(negative ? -combined : combined);
  }
};

struct IntentParameter {
  static constexpr std::size_t kMaxKeyBytes = 31U;
  static constexpr std::size_t kMaxValueBytes = 127U;

  foundation::StaticString<kMaxKeyBytes> key{};
  foundation::StaticString<kMaxValueBytes> value{};
};

// Move-only cross-application invocation envelope supporting target URI, MIME type, structured
// key-value parameters, filesystem `storage::Path`, AND optional attenuated read-only
// `storage::File` capability transfer across sandboxed security domains.
class Intent {
 public:
  static constexpr std::size_t kMaxAppIdBytes = 31U;
  static constexpr std::size_t kMaxUriBytes = 255U;
  static constexpr std::size_t kMaxMimeTypeBytes = 63U;
  static constexpr std::size_t kMaxParameters = 8U;

  // Read-only capability mask applied whenever transferring an open file handle to another app.
  [[nodiscard]] static constexpr system::HandleRights read_only_transfer_rights() noexcept {
    return system::HandleRight::Duplicate | system::HandleRight::Transfer |
           system::HandleRight::Read | system::HandleRight::MapRead |
           system::HandleRight::Wait | system::HandleRight::Inspect;
  }

  Intent() noexcept = default;
  explicit Intent(IntentAction initial_action) noexcept : action_(initial_action) {}

  Intent(const Intent&) = delete;
  Intent& operator=(const Intent&) = delete;
  Intent(Intent&&) noexcept = default;
  Intent& operator=(Intent&&) noexcept = default;
  ~Intent() noexcept = default;

  // --- Idiomatic factory constructors for common communicator workflows ---

  [[nodiscard]] static foundation::Expected<Intent> open_document(
      const storage::Path& document_path, std::string_view mime_hint = {},
      foundation::Optional<storage::File> read_only_handle = foundation::kNullOpt) noexcept {
    if (document_path.empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    Intent built{IntentAction::OpenDocument};
    built.file_path_.emplace(document_path);
    if (!mime_hint.empty() && !built.set_mime_type(mime_hint)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    if (read_only_handle.has_value()) {
      const foundation::Status att_st =
          built.attach_read_only_file(std::move(read_only_handle).value());
      if (!att_st.is_ok()) {
        return foundation::unexpected(att_st);
      }
    }
    return built;
  }

  [[nodiscard]] static foundation::Expected<Intent> view_coordinate(
      GeoCoordinate coordinate, std::string_view waypoint_label = {}) noexcept {
    if (!coordinate.is_valid()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    Intent built{IntentAction::ViewCoordinate};
    const auto geo_uri = coordinate.to_geo_uri();
    (void)built.set_uri(geo_uri.view());
    if (!waypoint_label.empty()) {
      const foundation::Status st = built.set_parameter("label", waypoint_label);
      if (!st.is_ok()) {
        return foundation::unexpected(st);
      }
    }
    return built;
  }

  [[nodiscard]] static foundation::Expected<Intent> compose_message(
      std::string_view target_uri, std::string_view draft_body = {}) noexcept {
    if (target_uri.empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    Intent built{IntentAction::ComposeMessage};
    if (!built.set_uri(target_uri)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    if (!draft_body.empty()) {
      const foundation::Status st = built.set_parameter("body", draft_body);
      if (!st.is_ok()) {
        return foundation::unexpected(st);
      }
    }
    return built;
  }

  [[nodiscard]] static foundation::Expected<Intent> compose_mail(
      std::string_view recipient_address_or_mailto, std::string_view subject_line = {},
      std::string_view draft_body = {}) noexcept {
    if (recipient_address_or_mailto.empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    Intent built{IntentAction::ComposeMail};
    if (recipient_address_or_mailto.starts_with("mailto:")) {
      if (!built.set_uri(recipient_address_or_mailto)) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
      }
    } else {
      foundation::StaticString<kMaxUriBytes> mailto_uri{};
      if (!mailto_uri.assign("mailto:") || !mailto_uri.append(recipient_address_or_mailto)) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
      }
      (void)built.set_uri(mailto_uri.view());
    }
    if (!subject_line.empty()) {
      const foundation::Status st = built.set_parameter("subject", subject_line);
      if (!st.is_ok()) {
        return foundation::unexpected(st);
      }
    }
    if (!draft_body.empty()) {
      const foundation::Status st = built.set_parameter("body", draft_body);
      if (!st.is_ok()) {
        return foundation::unexpected(st);
      }
    }
    return built;
  }

  [[nodiscard]] static foundation::Expected<Intent> open_url(std::string_view target_uri) noexcept {
    if (target_uri.empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    Intent built{IntentAction::OpenUrl};
    if (!built.set_uri(target_uri)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    return built;
  }

  [[nodiscard]] static foundation::Expected<Intent> pick_file(
      std::string_view mime_filter = "*/*",
      foundation::Optional<storage::Path> initial_directory = foundation::kNullOpt) noexcept {
    Intent built{IntentAction::PickFile};
    if (!mime_filter.empty() && !built.set_mime_type(mime_filter)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    if (initial_directory.has_value()) {
      built.file_path_.emplace(initial_directory.value());
    }
    return built;
  }

  [[nodiscard]] static foundation::Expected<Intent> share_text(
      std::string_view shared_utf8, std::string_view title_hint = {}) noexcept {
    if (shared_utf8.empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    Intent built{IntentAction::ShareText};
    (void)built.set_mime_type("text/plain");
    const foundation::Status body_st = built.set_parameter("text", shared_utf8);
    if (!body_st.is_ok()) {
      return foundation::unexpected(body_st);
    }
    if (!title_hint.empty()) {
      const foundation::Status title_st = built.set_parameter("title", title_hint);
      if (!title_st.is_ok()) {
        return foundation::unexpected(title_st);
      }
    }
    return built;
  }

  [[nodiscard]] static foundation::Expected<Intent> run_terminal_command(
      std::string_view command_line) noexcept {
    if (command_line.empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    Intent built{IntentAction::RunTerminalCommand};
    const foundation::Status st = built.set_parameter("command", command_line);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return built;
  }

  // --- Accessors & Mutators ---

  [[nodiscard]] IntentAction action() const noexcept { return action_; }
  void set_action(IntentAction updated_action) noexcept { action_ = updated_action; }

  [[nodiscard]] std::string_view target_app_id() const noexcept { return target_app_id_.view(); }
  [[nodiscard]] bool set_target_app_id(std::string_view explicit_app_id) noexcept {
    return target_app_id_.assign(explicit_app_id) &&
           target_app_id_.size() == explicit_app_id.size();
  }

  [[nodiscard]] std::string_view uri() const noexcept { return uri_.view(); }
  [[nodiscard]] bool set_uri(std::string_view target_uri) noexcept {
    return uri_.assign(target_uri) && uri_.size() == target_uri.size();
  }

  // Extracts the scheme prefix before `:` (e.g. `"geo:55.7,37.6"` -> `"geo"`).
  [[nodiscard]] std::string_view uri_scheme() const noexcept {
    const std::string_view full = uri_.view();
    const std::size_t colon = full.find(':');
    if (colon == std::string_view::npos || colon == 0U) {
      return {};
    }
    return full.substr(0U, colon);
  }

  [[nodiscard]] std::string_view mime_type() const noexcept { return mime_type_.view(); }
  [[nodiscard]] bool set_mime_type(std::string_view mime) noexcept {
    return mime_type_.assign(mime) && mime_type_.size() == mime.size();
  }

  [[nodiscard]] const foundation::Optional<storage::Path>& file_path() const noexcept {
    return file_path_;
  }
  void set_file_path(const storage::Path& target_path) noexcept {
    file_path_.emplace(target_path);
  }
  void clear_file_path() noexcept { file_path_.reset(); }

  [[nodiscard]] foundation::Status set_parameter(std::string_view param_key,
                                                 std::string_view param_value) noexcept {
    if (param_key.empty() || param_key.size() > IntentParameter::kMaxKeyBytes ||
        param_value.size() > IntentParameter::kMaxValueBytes) {
      return foundation::StatusCode::BufferTooSmall;
    }
    for (std::size_t idx = 0U; idx < parameter_count_; ++idx) {
      if (parameters_[idx].key.view() == param_key) {
        if (!parameters_[idx].value.assign(param_value) ||
            parameters_[idx].value.size() != param_value.size()) {
          return foundation::StatusCode::BufferTooSmall;
        }
        return foundation::Status::ok();
      }
    }
    if (parameter_count_ >= kMaxParameters) {
      return foundation::StatusCode::OutOfRange;
    }
    IntentParameter& slot = parameters_[parameter_count_];
    if (!slot.key.assign(param_key) || slot.key.size() != param_key.size() ||
        !slot.value.assign(param_value) || slot.value.size() != param_value.size()) {
      slot.key.clear();
      slot.value.clear();
      return foundation::StatusCode::BufferTooSmall;
    }
    ++parameter_count_;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Optional<std::string_view> find_parameter(
      std::string_view param_key) const noexcept {
    for (std::size_t idx = 0U; idx < parameter_count_; ++idx) {
      if (parameters_[idx].key.view() == param_key) {
        return parameters_[idx].value.view();
      }
    }
    return foundation::kNullOpt;
  }

  [[nodiscard]] std::span<const IntentParameter> parameters() const noexcept {
    return std::span<const IntentParameter>{parameters_.data(), parameter_count_};
  }

  // Attaches an open file handle for cross-app transfer, guaranteeing write rights cannot leak.
  [[nodiscard]] foundation::Status attach_read_only_file(storage::File&& source_file) noexcept {
    if (!source_file.is_open()) {
      return foundation::StatusCode::InvalidHandle;
    }
    transferred_file_ = std::move(source_file);
    return foundation::Status::ok();
  }

  [[nodiscard]] bool has_transferred_file() const noexcept { return transferred_file_.is_open(); }
  [[nodiscard]] system::BorrowedHandle borrowed_file_handle() const noexcept {
    return transferred_file_.handle();
  }
  [[nodiscard]] storage::File take_transferred_file() noexcept {
    return std::move(transferred_file_);
  }

  // Clones metadata & parameters without duplicating kernel handles (used in retained descriptors).
  [[nodiscard]] Intent clone_metadata_only() const noexcept {
    Intent copy{action_};
    copy.target_app_id_ = target_app_id_;
    copy.uri_ = uri_;
    copy.mime_type_ = mime_type_;
    copy.file_path_ = file_path_;
    copy.parameter_count_ = parameter_count_;
    copy.parameters_ = parameters_;
    return copy;
  }

  // Encodes this Intent (plus any attenuated read-only file handle attachment) onto `writer`.
  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_u8(static_cast<std::uint8_t>(action_));
    (void)writer.write_string(target_app_id_.view());
    (void)writer.write_string(uri_.view());
    (void)writer.write_string(mime_type_.view());
    (void)writer.write_bool(file_path_.has_value());
    if (file_path_.has_value()) {
      (void)writer.write_string(file_path_.value().view());
    }
    (void)writer.write_u8(parameter_count_);
    for (std::size_t idx = 0U; idx < parameter_count_; ++idx) {
      (void)writer.write_string(parameters_[idx].key.view());
      (void)writer.write_string(parameters_[idx].value.view());
    }
    const bool has_file = transferred_file_.is_open();
    const foundation::Status flag_st = writer.write_bool(has_file);
    if (!flag_st.is_ok()) {
      return flag_st;
    }
    if (has_file) {
      const auto slot_res = writer.attach_handle_duplicate(
          transferred_file_.handle(), read_only_transfer_rights(), system::ObjectKind::OpenFile);
      if (!slot_res.has_value()) {
        return slot_res.error();
      }
      return writer.write_u16(slot_res.value());
    }
    return writer.status();
  }

  [[nodiscard]] static foundation::Expected<Intent> decode(ipc::MessageReader& reader) noexcept {
    const auto raw_act = reader.read_u8();
    const auto target_sv = reader.read_string(kMaxAppIdBytes);
    const auto uri_sv = reader.read_string(kMaxUriBytes);
    const auto mime_sv = reader.read_string(kMaxMimeTypeBytes);
    const auto has_path = reader.read_bool();
    if (!raw_act.has_value() || !target_sv.has_value() || !uri_sv.has_value() ||
        !mime_sv.has_value() || !has_path.has_value() ||
        raw_act.value() >= kIntentActionCount) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    Intent decoded{static_cast<IntentAction>(raw_act.value())};
    (void)decoded.set_target_app_id(target_sv.value());
    (void)decoded.set_uri(uri_sv.value());
    (void)decoded.set_mime_type(mime_sv.value());

    if (has_path.value()) {
      const auto path_sv = reader.read_string(storage::Path::kMaxPathBytes);
      if (!path_sv.has_value()) {
        return foundation::unexpected(path_sv.error());
      }
      const auto parsed_path = storage::Path::parse_normalized(path_sv.value());
      if (!parsed_path.has_value()) {
        return foundation::unexpected(parsed_path.error());
      }
      decoded.set_file_path(parsed_path.value());
    }

    const auto param_count = reader.read_u8();
    if (!param_count.has_value() || param_count.value() > kMaxParameters) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    for (std::uint8_t idx = 0U; idx < param_count.value(); ++idx) {
      const auto k_sv = reader.read_string(IntentParameter::kMaxKeyBytes);
      const auto v_sv = reader.read_string(IntentParameter::kMaxValueBytes);
      if (!k_sv.has_value() || !v_sv.has_value()) {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
      }
      const foundation::Status set_st = decoded.set_parameter(k_sv.value(), v_sv.value());
      if (!set_st.is_ok()) {
        return foundation::unexpected(set_st);
      }
    }

    const auto has_file = reader.read_bool();
    if (!has_file.has_value()) {
      return foundation::unexpected(has_file.error());
    }
    if (has_file.value()) {
      const auto slot_idx = reader.read_u16();
      if (!slot_idx.has_value()) {
        return foundation::unexpected(slot_idx.error());
      }
      auto taken = reader.take_handle(slot_idx.value(), system::ObjectKind::OpenFile,
                                      system::HandleRights{system::HandleRight::Read});
      if (!taken.has_value()) {
        return foundation::unexpected(taken.error());
      }
      decoded.transferred_file_ = storage::File::adopt(std::move(taken.value()));
    }
    return decoded;
  }

 private:
  IntentAction action_{IntentAction::OpenDocument};
  foundation::StaticString<kMaxAppIdBytes> target_app_id_{};
  foundation::StaticString<kMaxUriBytes> uri_{};
  foundation::StaticString<kMaxMimeTypeBytes> mime_type_{};
  foundation::Optional<storage::Path> file_path_{};
  std::uint8_t parameter_count_{0U};
  std::array<IntentParameter, kMaxParameters> parameters_{};
  storage::File transferred_file_{};
};

static_assert((GeoCoordinate{55'755'800, 37'617'300, 15U}).is_valid());
static_assert(!(GeoCoordinate{95'000'000, 37'617'300, 15U}).is_valid());
static_assert(!Intent::read_only_transfer_rights().has(system::HandleRight::Write));

}  // namespace gbx::api::application
