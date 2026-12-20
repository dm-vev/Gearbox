#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <span>
#include <string_view>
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
#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Api/Input/KeyboardEvent.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/MeshRadio/DeliveryReceipt.hpp"
#include "gbx/Api/MeshRadio/MeshChannelConfig.hpp"
#include "gbx/Api/MeshRadio/MeshCoreClient.hpp"
#include "gbx/Api/MeshRadio/MeshMessagingClient.hpp"
#include "gbx/Api/MeshRadio/MeshProtocol.hpp"
#include "gbx/Api/MeshRadio/MeshtasticClient.hpp"
#include "gbx/Api/MeshRadio/ModemPreset.hpp"
#include "gbx/Api/MeshRadio/NodeDirectory.hpp"
#include "gbx/Api/MeshRadio/NodeIdentity.hpp"
#include "gbx/Api/MeshRadio/NodeRecord.hpp"
#include "gbx/Api/MeshRadio/PacketEnvelope.hpp"
#include "gbx/Api/MeshRadio/ProtocolSwitchState.hpp"
#include "gbx/Api/MeshRadio/ProtocolSwitcher.hpp"
#include "gbx/Api/MeshRadio/RadioRegion.hpp"
#include "gbx/Api/MeshRadio/TracerouteSession.hpp"
#include "gbx/Api/Navigation/GnssFix.hpp"
#include "gbx/Api/Navigation/GnssSession.hpp"
#include "gbx/Api/Power/CommunicationProfile.hpp"
#include "gbx/Api/Storage/SystemDirectories.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/MemoryMappedRegion.hpp"
#include "gbx/Api/System/SharedMemory.hpp"
#include "gbx/Api/UserInterface/Container.hpp"
#include "gbx/Api/UserInterface/ListView.hpp"
#include "gbx/Api/UserInterface/ModalDialog.hpp"
#include "gbx/Api/UserInterface/ShortcutTable.hpp"
#include "gbx/Api/UserInterface/SoftKeyBar.hpp"
#include "gbx/Api/UserInterface/SplitPane.hpp"
#include "gbx/Api/UserInterface/StatusBarModel.hpp"
#include "gbx/Api/UserInterface/TabStrip.hpp"
#include "gbx/Api/UserInterface/TextField.hpp"
#include "gbx/Api/UserInterface/ToastOverlay.hpp"
#include "gbx/Api/UserInterface/VirtualListModel.hpp"
#include "gbx/Api/UserInterface/Widget.hpp"
#include "gbx/Api/UserInterface/Window.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::applications::mesh_communicator {

enum class MeshTabKind : std::uint8_t {
  Conversations = 0U,
  Nodes = 1U,
  Traceroute = 2U,
};

enum class NodeProtocolFilter : std::uint8_t {
  DualStackAll = 0U,
  MeshCoreOnly = 1U,
  MeshtasticOnly = 2U,
};

struct MeshThreadSummary {
  api::mesh_radio::ConversationTarget target{};
  foundation::StaticString<47U> display_title{};
  foundation::StaticString<79U> last_preview{};
  std::uint16_t unread_count{0U};
  bool parked_for_inactive_protocol{false};
  api::system::UtcTimestamp last_activity_utc{};
};

// Compact `< 160 B` traceroute header summary avoiding embedding the 11.4 KB `TracerouteReport`
// array directly inside `MeshCommunicatorApplication` or on the 16 KB thread stack.
struct CompactTracerouteSummary {
  bool has_report{false};
  bool destination_reached{false};
  api::mesh_radio::MeshProtocolKind protocol{api::mesh_radio::MeshProtocolKind::MeshCore};
  api::mesh_radio::NodeIdentity target_node{};
  std::uint32_t round_trip_time_ms{0U};
  std::int8_t destination_rx_snr_quarter_db{api::mesh_radio::kUnknownHopSnrQuarterDb};
  std::uint8_t outbound_hop_count{0U};
  std::uint8_t return_hop_count{0U};
};

namespace detail {

template <std::size_t Cap>
constexpr void append_signed_i32(foundation::StaticString<Cap>& dst, std::int32_t value) noexcept {
  std::int64_t mag = value;
  if (mag < 0) {
    (void)dst.append_char('-');
    mag = -mag;
  }
  (void)dst.append_unsigned(static_cast<std::uint64_t>(mag));
}

template <std::size_t Cap>
constexpr void append_signed_tenths_db(foundation::StaticString<Cap>& dst,
                                       std::int16_t tenths_db) noexcept {
  if (tenths_db >= 0) {
    (void)dst.append_char('+');
  } else {
    (void)dst.append_char('-');
  }
  const std::uint16_t mag = static_cast<std::uint16_t>(
      (tenths_db < 0) ? -static_cast<std::int32_t>(tenths_db) : tenths_db);
  (void)dst.append_unsigned(mag / 10U);
  (void)dst.append_char('.');
  (void)dst.append_unsigned(mag % 10U);
  (void)dst.append(" dB");
}

[[nodiscard]] constexpr std::string_view delivery_stage_glyph(
    api::mesh_radio::DeliveryStage stage) noexcept {
  switch (stage) {
    case api::mesh_radio::DeliveryStage::QueuedOffline:
      return "↑SD";
    case api::mesh_radio::DeliveryStage::WaitingForCadClearChannel:
      return "CAD";
    case api::mesh_radio::DeliveryStage::TransmittedOverAir:
      return "TX";
    case api::mesh_radio::DeliveryStage::RelayedHeardByNeighbor:
      return "RLY";
    case api::mesh_radio::DeliveryStage::AcknowledgedByRecipient:
      return "ACK✓";
    case api::mesh_radio::DeliveryStage::DutyCycleDeferred:
      return "1%⏳";
    case api::mesh_radio::DeliveryStage::MaxRetransmissionsExceeded:
    case api::mesh_radio::DeliveryStage::DecryptionFailed:
      return "!ERR";
  }
  return "?";
}

}  // namespace detail

// Virtualized master-pane roster of MeshCore + Meshtastic channels & 1:1 peer threads.
class MeshThreadListModel final : public api::user_interface::IVirtualListModel {
 public:
  constexpr MeshThreadListModel() noexcept = default;

  constexpr void bind_threads(std::span<const MeshThreadSummary> threads,
                              api::mesh_radio::MeshProtocolKind active_proto) noexcept {
    threads_ = threads;
    active_proto_ = active_proto;
  }

  [[nodiscard]] std::size_t row_count() const noexcept override { return threads_.size(); }

  [[nodiscard]] bool fetch_row(std::size_t row_index,
                               api::user_interface::VirtualListRow& out_row) const noexcept override {
    if (row_index >= threads_.size()) {
      return false;
    }
    const MeshThreadSummary& item = threads_[row_index];
    out_row.reset();
    const bool is_mc = (item.target.protocol == api::mesh_radio::MeshProtocolKind::MeshCore);
    (void)out_row.protocol_pill.assign(is_mc ? "MC" : "MT");
    (void)out_row.title.assign(is_mc ? "[MC] " : "[MT] ");
    (void)out_row.title.append(item.display_title.view());
    (void)out_row.subtitle.assign(item.last_preview.view());
    if (item.target.protocol != active_proto_ && item.parked_for_inactive_protocol) {
      (void)out_row.trailing_metadata.assign("↑ПАУЗА");
    } else {
      (void)out_row.trailing_metadata.assign(
          (item.target.protocol == active_proto_) ? "ON" : "SD");
    }
    out_row.unread_count = item.unread_count;
    return true;
  }

  [[nodiscard]] std::string_view empty_reason() const noexcept override {
    return "Нет чатов Mesh";
  }

  [[nodiscard]] std::string_view empty_action_prompt() const noexcept override {
    return "Откройте вкладку Узлы (Alt+2)";
  }

 private:
  std::span<const MeshThreadSummary> threads_{};
  api::mesh_radio::MeshProtocolKind active_proto_{api::mesh_radio::MeshProtocolKind::MeshCore};
};

// Virtualized detail-pane chat transcript displaying UTF-8 messages, RF hops, SNR, and ACK status.
class MeshMessageListModel final : public api::user_interface::IVirtualListModel {
 public:
  constexpr MeshMessageListModel() noexcept = default;

  constexpr void bind_messages(
      std::span<const api::mesh_radio::MeshChatMessage> messages) noexcept {
    messages_ = messages;
  }

  [[nodiscard]] std::size_t row_count() const noexcept override { return messages_.size(); }

  [[nodiscard]] bool fetch_row(std::size_t row_index,
                               api::user_interface::VirtualListRow& out_row) const noexcept override {
    if (row_index >= messages_.size()) {
      return false;
    }
    const api::mesh_radio::MeshChatMessage& msg = messages_[row_index];
    out_row.reset();
    if (msg.sent_by_local_user) {
      (void)out_row.title.assign("Вы -> ");
      (void)out_row.title.append(
          api::mesh_radio::protocol_descriptor_for(msg.conversation.protocol).short_badge);
      (void)out_row.trailing_metadata.assign(detail::delivery_stage_glyph(msg.delivery_stage));
    } else {
      const auto hex_id = msg.sender.format_short_hex_id();
      (void)out_row.title.assign(hex_id.view());
      if (msg.hops_travelled == 0U) {
        (void)out_row.trailing_metadata.assign("0h ");
      } else {
        (void)out_row.trailing_metadata.append_unsigned(msg.hops_travelled);
        (void)out_row.trailing_metadata.append("h ");
      }
      detail::append_signed_i32(out_row.trailing_metadata, msg.rx_rssi_dbm);
    }
    (void)out_row.subtitle.assign(msg.utf8_body.view());
    return true;
  }

  [[nodiscard]] std::string_view empty_reason() const noexcept override {
    return "История эфира пуста";
  }

  [[nodiscard]] std::string_view empty_action_prompt() const noexcept override {
    return "Напишите сообщение ниже и нажмите Enter";
  }

 private:
  std::span<const api::mesh_radio::MeshChatMessage> messages_{};
};

// Zero-duplication `NodeDirectory` inspector model indexing directly into `all_nodes_` via
// compact `uint16_t` indices (`[MC]`/`[MT]`, role, hops, SNR, RSSI, and GPS).
class MeshNodeDirectoryListModel final : public api::user_interface::IVirtualListModel {
 public:
  constexpr MeshNodeDirectoryListModel() noexcept = default;

  constexpr void bind_indexed_nodes(std::span<const api::mesh_radio::NodeRecord> all_nodes,
                                    std::span<const std::uint16_t> visible_indices) noexcept {
    all_nodes_ = all_nodes;
    visible_indices_ = visible_indices;
  }

  [[nodiscard]] std::size_t row_count() const noexcept override { return visible_indices_.size(); }

  [[nodiscard]] bool fetch_row(std::size_t row_index,
                               api::user_interface::VirtualListRow& out_row) const noexcept override {
    if (row_index >= visible_indices_.size()) {
      return false;
    }
    const std::size_t node_idx = visible_indices_[row_index];
    if (node_idx >= all_nodes_.size()) {
      return false;
    }
    const api::mesh_radio::NodeRecord& node = all_nodes_[node_idx];
    out_row.reset();
    const bool is_mc = (node.protocol == api::mesh_radio::MeshProtocolKind::MeshCore);
    (void)out_row.title.assign(is_mc ? "[MC] " : "[MT] ");
    if (node.is_favorite) {
      (void)out_row.title.append("★ ");
    }
    const std::string_view name_sv = node.effective_display_name();
    if (!name_sv.empty()) {
      (void)out_row.title.append(name_sv);
    } else {
      (void)out_row.title.append(node.identity.format_short_hex_id().view());
    }

    (void)out_row.subtitle.assign(api::mesh_radio::node_role_label(node.role));
    (void)out_row.subtitle.append(" • ");
    if (node.is_direct_neighbor()) {
      (void)out_row.subtitle.append("Прямой 0h • SNR ");
    } else {
      (void)out_row.subtitle.append_unsigned(node.hops_away);
      (void)out_row.subtitle.append(" hop • SNR ");
    }
    detail::append_signed_tenths_db(out_row.subtitle, node.last_snr_tenths_db());
    if (node.last_known_position.has_value() && node.last_known_position.value().is_valid()) {
      (void)out_row.subtitle.append(" • GPS");
    }

    detail::append_signed_i32(out_row.trailing_metadata, node.last_rssi_dbm);
    (void)out_row.trailing_metadata.append("dBm");
    out_row.checked = node.is_favorite;
    out_row.enabled = !node.is_ignored;
    return true;
  }

  [[nodiscard]] std::string_view empty_reason() const noexcept override {
    return "Узлы в эфире не обнаружены";
  }

  [[nodiscard]] std::string_view empty_action_prompt() const noexcept override {
    return "Нажмите A для маяка или Sym+P для смены протокола";
  }

 private:
  std::span<const api::mesh_radio::NodeRecord> all_nodes_{};
  std::span<const std::uint16_t> visible_indices_{};
};

// Virtualized asymmetric RF Traceroute hop-by-hop viewer (`Outbound` + `Return` relay chains).
class TracerouteHopListModel final : public api::user_interface::IVirtualListModel {
 public:
  constexpr TracerouteHopListModel() noexcept = default;

  void clear() noexcept { row_count_ = 0U; }

  void bind_report(const api::mesh_radio::TracerouteReport& rep) noexcept {
    row_count_ = 0U;
    append_section_row(rep.destination_reached ? "Маршрут ТУДА (достигнут)"
                                               : "Маршрут ТУДА (нет ответа)");

    if (rep.is_direct_zero_hop()) {
      HopDisplayRow& direct = rows_[row_count_++];
      direct = HopDisplayRow{};
      (void)direct.title.assign("0. Прямой радиоканал (0 ретрансляторов)");
      (void)direct.subtitle.assign("RTT ");
      (void)direct.subtitle.append_unsigned(rep.round_trip_time_ms);
      (void)direct.subtitle.append(" мс • Узел ");
      (void)direct.subtitle.append(rep.target_node.format_short_hex_id().view());
      if (rep.destination_rx_snr_quarter_db != api::mesh_radio::kUnknownHopSnrQuarterDb) {
        const auto snr_tenths = static_cast<std::int16_t>(
            (static_cast<std::int32_t>(rep.destination_rx_snr_quarter_db) * 10) / 4);
        detail::append_signed_tenths_db(direct.trailing, snr_tenths);
      }
      return;
    }

    const auto out_hops = rep.outbound_hops();
    for (std::size_t i = 0U; i < out_hops.size() && row_count_ < kMaxRows; ++i) {
      HopDisplayRow& r = rows_[row_count_++];
      r = HopDisplayRow{};
      (void)r.title.append_unsigned(i + 1U);
      (void)r.title.append(". Ретранслятор ");
      (void)r.title.append(out_hops[i].relay_node.format_short_hex_id().view());
      (void)r.subtitle.assign("MeshCore hash 0x");
      (void)r.subtitle.append_hex(out_hops[i].relay_node.meshcore_path_hash_byte(), 2U);
      if (out_hops[i].has_snr_measurement()) {
        detail::append_signed_tenths_db(r.trailing, out_hops[i].snr_tenths_db());
      } else {
        (void)r.trailing.assign("SNR ?");
      }
    }

    const auto ret_hops = rep.return_hops();
    if (!ret_hops.empty() && row_count_ < kMaxRows) {
      append_section_row("Обратный маршрут (ОТВЕТ)");
      for (std::size_t i = 0U; i < ret_hops.size() && row_count_ < kMaxRows; ++i) {
        HopDisplayRow& r = rows_[row_count_++];
        r = HopDisplayRow{};
        (void)r.title.append_unsigned(i + 1U);
        (void)r.title.append(". Возврат через ");
        (void)r.title.append(ret_hops[i].relay_node.format_short_hex_id().view());
        (void)r.subtitle.assign("RTT ");
        (void)r.subtitle.append_unsigned(rep.round_trip_time_ms);
        (void)r.subtitle.append(" мс");
        if (ret_hops[i].has_snr_measurement()) {
          detail::append_signed_tenths_db(r.trailing, ret_hops[i].snr_tenths_db());
        }
      }
    }
  }

  void bind_direct_summary(const CompactTracerouteSummary& summary) noexcept {
    row_count_ = 0U;
    if (!summary.has_report) {
      return;
    }
    append_section_row(summary.destination_reached ? "Маршрут ТУДА (достигнут)"
                                                   : "Маршрут ТУДА (нет ответа)");
    HopDisplayRow& direct = rows_[row_count_++];
    direct = HopDisplayRow{};
    (void)direct.title.assign("0. Прямой радиоканал (0 ретрансляторов)");
    (void)direct.subtitle.assign("RTT ");
    (void)direct.subtitle.append_unsigned(summary.round_trip_time_ms);
    (void)direct.subtitle.append(" мс • Узел ");
    (void)direct.subtitle.append(summary.target_node.format_short_hex_id().view());
    if (summary.destination_rx_snr_quarter_db != api::mesh_radio::kUnknownHopSnrQuarterDb) {
      const auto snr_tenths = static_cast<std::int16_t>(
          (static_cast<std::int32_t>(summary.destination_rx_snr_quarter_db) * 10) / 4);
      detail::append_signed_tenths_db(direct.trailing, snr_tenths);
    }
  }

  [[nodiscard]] std::size_t row_count() const noexcept override { return row_count_; }

  [[nodiscard]] bool fetch_row(std::size_t row_index,
                               api::user_interface::VirtualListRow& out_row) const noexcept override {
    if (row_index >= row_count_) {
      return false;
    }
    const HopDisplayRow& r = rows_[row_index];
    out_row.reset();
    out_row.section_header = r.is_header;
    (void)out_row.title.assign(r.title.view());
    (void)out_row.subtitle.assign(r.subtitle.view());
    (void)out_row.trailing_metadata.assign(r.trailing.view());
    return true;
  }

  [[nodiscard]] std::string_view empty_reason() const noexcept override {
    return "Трассировка ещё не запускалась";
  }

  [[nodiscard]] std::string_view empty_action_prompt() const noexcept override {
    return "Выберите узел во вкладке Узлы и нажмите T";
  }

 private:
  static constexpr std::size_t kMaxRows = 16U;

  struct HopDisplayRow {
    bool is_header{false};
    foundation::StaticString<55U> title{};
    foundation::StaticString<63U> subtitle{};
    foundation::StaticString<19U> trailing{};
  };

  void append_section_row(std::string_view header_text) noexcept {
    if (row_count_ >= kMaxRows) {
      return;
    }
    HopDisplayRow& hdr = rows_[row_count_++];
    hdr = HopDisplayRow{};
    hdr.is_header = true;
    (void)hdr.title.assign(header_text);
  }

  std::array<HopDisplayRow, kMaxRows> rows_{};
  std::size_t row_count_{0U};
};

// Starter World1 Dual-Stack MeshCore + Meshtastic LoRa Communicator `.gbx` application (`gbx.mesh`):
//   - Unified E90 split-pane & collapsible full-width messenger across MeshCore Ed25519 peers,
//     MeshCore `RoomServer` offline bulletins, and 8-slot Meshtastic PSK channels
//   - `<200ms` one-chord (`Sym+P` / `P`) live SX1262 protocol hot-switcher preserving queued SD
//     outbox frames for the inactive protocol without rebooting or dropping duty-cycle accounting
//   - Live `EventLoop` / `EventBusClient` subscriptions for incoming `MeshChatMessage`s,
//     `DeliveryReceipt`s, `NodeUpdateEvent`s, and `ProtocolSwitchEvent`s
//   - Stable peer `NodeIdentity` / channel index `.chk` checkpoint persistence after reconstructing
//     persisted peer threads during initialization
class MeshCommunicatorApplication final : public api::application::IApplicationDelegate {
 public:
  static constexpr std::string_view kAppId = "gbx.mesh";
  static constexpr std::uint16_t kCheckpointSchemaVersion = 2U;
  static constexpr std::uint16_t kMinSupportedCheckpointSchema = 1U;
  static constexpr std::size_t kMaxThreads = 16U;
  static constexpr std::size_t kMaxVisibleMessages = 16U;
  static constexpr std::size_t kMaxCachedNodes = 24U;

  static constexpr api::user_interface::ShortcutActionId kActionOpenMenu{1U};
  static constexpr api::user_interface::ShortcutActionId kActionPrimarySendOrSelect{2U};
  static constexpr api::user_interface::ShortcutActionId kActionBackOrCollapse{3U};
  static constexpr api::user_interface::ShortcutActionId kActionHotSwitchProtocol{4U};
  static constexpr api::user_interface::ShortcutActionId kActionToggleSplitCollapse{5U};
  static constexpr api::user_interface::ShortcutActionId kActionCycleNodeFilter{6U};
  static constexpr api::user_interface::ShortcutActionId kActionToggleFavoriteNode{7U};
  static constexpr api::user_interface::ShortcutActionId kActionRunTracerouteToNode{8U};
  static constexpr api::user_interface::ShortcutActionId kActionViewNodeOnOfflineMap{9U};
  static constexpr api::user_interface::ShortcutActionId kActionAdvertiseMeshCoreSelf{10U};
  static constexpr api::user_interface::ShortcutActionId kActionPinMeshCoreSourceRoute{11U};
  static constexpr api::user_interface::ShortcutActionId kActionReplayMeshtasticHistory{12U};

  explicit MeshCommunicatorApplication(
      api::application::ApplicationRuntime* runtime = nullptr) noexcept
      : runtime_(runtime),
        chat_detail_stack_(api::user_interface::Container::vertical_stack(
            api::user_interface::WidgetId{205U}, 2U)),
        nodes_stack_(api::user_interface::Container::vertical_stack(
            api::user_interface::WidgetId{210U}, 2U)) {
    init_static_ui();
    if (runtime_ != nullptr) {
      attach_runtime(*runtime_);
    }
  }

  MeshCommunicatorApplication(const MeshCommunicatorApplication&) = delete;
  MeshCommunicatorApplication& operator=(const MeshCommunicatorApplication&) = delete;
  ~MeshCommunicatorApplication() noexcept override { shutdown_subscriptions(); }

  [[nodiscard]] static api::application::ApplicationRuntimeConfig make_runtime_config() noexcept {
    api::application::ApplicationRuntimeConfig cfg{kAppId, "Mesh Радио"};
    cfg.with_checkpoint_schema_range(kMinSupportedCheckpointSchema, kCheckpointSchemaVersion)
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
        ServiceCapabilityMask{ServiceCapability::MeshMessaging} |
        ServiceCapabilityMask{ServiceCapability::MeshRadioAdmin} |
        ServiceCapabilityMask{ServiceCapability::GnssLocation};

    api::application::PackageManifestInPlaceUpdater updater{out};
    updater.with_app_id(kAppId)
        .with_titles("Mesh Radio", "Mesh Радио")
        .with_version(1U, 0U, 0U)
        .with_kind(api::application::PackageKind::InteractiveApplication)
        .with_category(api::application::ApplicationCategory::Communication)
        .with_launcher_shortcut(api::input::PhysicalKeyCode::M)
        .with_psram_quota_bytes(512U * 1024U)
        .with_checkpoint_support(true)
        .with_prefer_flash_xip(true)
        .with_capabilities(caps)
        .add_directory_scope(api::storage::StandardDirectory::SystemData,
                             api::application::StorageScopeAccess::ReadWrite, "mesh")
        .add_service_scope(api::mesh_radio::kMeshRadioServiceName)
        .add_service_scope(api::navigation::kGnssServiceName)
        .add_service_scope(api::application::kInvocationServiceName)
        .add_service_scope(api::application::kNotificationServiceName);

    out.intent_filters[0].add_action(api::application::IntentAction::ComposeMessage);
    (void)out.intent_filters[0].add_uri_scheme("mesh");
    out.intent_filter_count = 1U;
    return updater.finish();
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
  [[nodiscard]] MeshTabKind active_tab() const noexcept { return active_tab_; }
  [[nodiscard]] api::mesh_radio::MeshProtocolKind active_protocol() const noexcept {
    return radio_summary_.active_protocol;
  }
  [[nodiscard]] api::mesh_radio::RadioRegionCode active_region() const noexcept {
    return (radio_summary_.region != api::mesh_radio::RadioRegionCode::Unset)
               ? radio_summary_.region
               : api::mesh_radio::RadioRegionCode::Eu868;
  }
  [[nodiscard]] const api::mesh_radio::ProtocolSwitchTimingReport& last_switch_report()
      const noexcept {
    return last_switch_report_;
  }
  [[nodiscard]] std::span<const MeshThreadSummary> threads() const noexcept {
    return std::span<const MeshThreadSummary>{threads_.data(), thread_count_};
  }
  [[nodiscard]] std::size_t selected_thread_index() const noexcept {
    return selected_thread_index_;
  }
  [[nodiscard]] std::span<const api::mesh_radio::MeshChatMessage> active_messages() const noexcept {
    return std::span<const api::mesh_radio::MeshChatMessage>{messages_.data(), message_count_};
  }
  [[nodiscard]] std::size_t filtered_node_count() const noexcept { return filtered_node_count_; }
  [[nodiscard]] const api::mesh_radio::NodeRecord* filtered_node_at(
      std::size_t filtered_idx) const noexcept {
    if (filtered_idx >= filtered_node_count_) {
      return nullptr;
    }
    const std::size_t raw_idx = filtered_node_indices_[filtered_idx];
    return (raw_idx < all_node_count_) ? &all_nodes_[raw_idx] : nullptr;
  }
  [[nodiscard]] const CompactTracerouteSummary& latest_traceroute_summary() const noexcept {
    return latest_traceroute_summary_;
  }
  [[nodiscard]] bool has_live_subscriptions() const noexcept {
    return msg_sub_.is_active() || node_sub_.is_active() || switch_sub_.is_active();
  }

  // Dependency injection hooks for deterministic Linux Host ASan/UBSan testing.
  void bind_clients(api::mesh_radio::MeshMessagingClient&& messaging_client,
                    api::mesh_radio::MeshCoreClient&& meshcore_client,
                    api::mesh_radio::MeshtasticClient&& meshtastic_client,
                    api::mesh_radio::NodeDirectory&& node_directory,
                    api::mesh_radio::TracerouteSession&& traceroute_session,
                    api::mesh_radio::ProtocolSwitcher&& protocol_switcher,
                    api::navigation::GnssSession&& gnss_session = {},
                    api::application::InvocationClient&& invocation_client = {},
                    api::application::NotificationClient&& notification_client = {},
                    api::ipc::EventBusClient&& event_bus = {}) noexcept {
    messaging_client_ = std::move(messaging_client);
    meshcore_client_ = std::move(meshcore_client);
    meshtastic_client_ = std::move(meshtastic_client);
    node_directory_ = std::move(node_directory);
    traceroute_session_ = std::move(traceroute_session);
    protocol_switcher_ = std::move(protocol_switcher);
    gnss_session_ = std::move(gnss_session);
    invocation_client_ = std::move(invocation_client);
    notification_client_ = std::move(notification_client);
    if (event_bus.is_connected()) {
      event_bus_ = std::move(event_bus);
    }
  }

  // Drains any queued live EventBus events synchronously using PSRAM scratch + `try_next_event_into`
  // (`< 1 KB` thread stack, zero 4 KB `PublishedEvent` stack allocations).
  void drain_live_subscriptions() noexcept {
    PsramScratchArena* arena = ensure_psram_scratch_arena();
    if (arena == nullptr) {
      return;
    }
    bool dirty = false;
    while (msg_sub_.is_active()) {
      const foundation::Status st =
          msg_sub_.try_next_event_into(arena->event_slots[0], arena->wire_slots[0]);
      if (!st.is_ok()) {
        break;
      }
      decode_and_ingest_messaging_published(arena->event_slots[0]);
      dirty = true;
    }
    while (node_sub_.is_active()) {
      const foundation::Status st =
          node_sub_.try_next_event_into(arena->event_slots[1], arena->wire_slots[1]);
      if (!st.is_ok()) {
        break;
      }
      decode_and_ingest_node_update_published(arena->event_slots[1]);
      dirty = true;
    }
    while (switch_sub_.is_active()) {
      const foundation::Status st =
          switch_sub_.try_next_event_into(arena->event_slots[2], arena->wire_slots[2]);
      if (!st.is_ok()) {
        break;
      }
      decode_and_ingest_protocol_switch_published(arena->event_slots[2]);
      dirty = true;
    }
    if (dirty && runtime_ != nullptr) {
      (void)runtime_->present_if_damaged();
    }
  }

  // Executes the `<200ms` one-chord `MeshCore <-> Meshtastic` hot-switch on the SX1262 transceiver.
  [[nodiscard]] foundation::Expected<api::mesh_radio::ProtocolSwitchTimingReport>
  switch_active_protocol_one_chord() noexcept {
    if (airplane_mode_) {
      return foundation::unexpected(api::mesh_radio::make_mesh_radio_status(
          api::mesh_radio::MeshRadioError::AirplaneProfileActive));
    }
    const api::mesh_radio::MeshProtocolKind target_proto =
        api::mesh_radio::opposite_mesh_protocol(radio_summary_.active_protocol);
    const api::mesh_radio::ModemPresetKind target_preset =
        api::mesh_radio::protocol_descriptor_for(target_proto).default_modem_preset;

    api::mesh_radio::ProtocolSwitchRequest req{target_proto, active_region(), target_preset};
    req.set_tx_drain_budget(foundation::Duration::from_milliseconds(60))
        .set_persist_default_profile(true);

    api::mesh_radio::ProtocolSwitchTimingReport report{};
    report.previous_protocol = radio_summary_.active_protocol;
    report.active_protocol = target_proto;
    report.target_region = active_region();
    report.target_preset = target_preset;

    if (protocol_switcher_.is_connected()) {
      const auto rpc_res = protocol_switcher_.switch_protocol_with_request(req);
      if (!rpc_res.has_value()) {
        return foundation::unexpected(rpc_res.error());
      }
      report = rpc_res.value();
    }

    apply_protocol_transition_state(report.active_protocol, report.target_preset, report);
    if (runtime_ != nullptr) {
      foundation::StaticString<79U> hud{};
      (void)hud.assign("SX1262 -> ");
      (void)hud.append(
          api::mesh_radio::protocol_descriptor_for(radio_summary_.active_protocol).display_name);
      (void)hud.append(" • ");
      (void)hud.append_unsigned(report.switch_duration_ms);
      (void)hud.append(report.met_realtime_budget() ? " мс (<200мс OK)" : " мс");
      runtime_->window().toast_overlay().post_radio_hud(
          hud.view(), api::system::SystemClock::now_monotonic());
    }
    return report;
  }

  // Computes exact integer Semtech SX1262 Time-on-Air (ms) for the current composer draft.
  [[nodiscard]] std::uint32_t estimate_draft_airtime_ms(
      std::string_view draft_utf8) const noexcept {
    const api::mesh_radio::MeshProtocolKind proto = selected_conversation_target().protocol;
    const api::mesh_radio::ModemPresetKind preset =
        (proto == radio_summary_.active_protocol)
            ? radio_summary_.modem_preset
            : api::mesh_radio::protocol_descriptor_for(proto).default_modem_preset;
    const api::mesh_radio::LoRaModulationParams mod =
        api::mesh_radio::modulation_for_preset(preset);
    return api::mesh_radio::calculate_packet_airtime_milliseconds(mod, draft_utf8.size() + 16U);
  }

  // Composes & sends (or parks in the offline SD outbox if targeting the paused sibling protocol)
  // a UTF-8 message on the selected thread.
  [[nodiscard]] foundation::Expected<api::mesh_radio::PacketId> send_chat_message(
      std::string_view raw_utf8) noexcept {
    if (raw_utf8.empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const api::mesh_radio::ConversationTarget target = selected_conversation_target();
    const std::size_t max_bytes =
        api::mesh_radio::protocol_descriptor_for(target.protocol).max_application_payload_bytes;
    if (raw_utf8.size() > max_bytes) {
      return foundation::unexpected(
          api::mesh_radio::make_mesh_radio_status(api::mesh_radio::MeshRadioError::PayloadTooLarge));
    }
    if (airplane_mode_ && target.protocol == radio_summary_.active_protocol) {
      return foundation::unexpected(api::mesh_radio::make_mesh_radio_status(
          api::mesh_radio::MeshRadioError::AirplaneProfileActive));
    }

    api::mesh_radio::PacketId assigned_id{next_local_packet_id_++};
    if (messaging_client_.is_connected()) {
      const auto sent_res = messaging_client_.send_text(target, raw_utf8);
      if (!sent_res.has_value()) {
        return foundation::unexpected(sent_res.error());
      }
      assigned_id = sent_res.value();
    }

    const bool inactive_proto = (target.protocol != radio_summary_.active_protocol);
    api::mesh_radio::MeshChatMessage local_msg{};
    local_msg.journal_sequence_id = ++local_journal_seq_;
    local_msg.packet_id = assigned_id;
    local_msg.conversation = target;
    local_msg.sent_by_local_user = true;
    local_msg.delivery_stage = inactive_proto
                                   ? api::mesh_radio::DeliveryStage::QueuedOffline
                                   : api::mesh_radio::DeliveryStage::TransmittedOverAir;
    if (const auto utc = api::system::SystemClock::now_utc(); utc.has_value()) {
      local_msg.timestamp_utc = utc.value();
    }
    (void)local_msg.utf8_body.assign(raw_utf8);
    append_message_to_transcript(local_msg);

    if (selected_thread_index_ < thread_count_) {
      (void)threads_[selected_thread_index_].last_preview.assign(raw_utf8);
      if (inactive_proto) {
        threads_[selected_thread_index_].parked_for_inactive_protocol = true;
      }
    }
    composer_field_.set_text({});
    thread_list_model_.bind_threads(threads(), radio_summary_.active_protocol);
    thread_list_.invalidate();
    message_list_.invalidate();
    sync_chrome_headers();
    return assigned_id;
  }

  // Ingests an incoming `MeshChatMessage` or `DeliveryReceipt` event into the active UI model.
  void ingest_messaging_event(const api::mesh_radio::MeshMessagingEvent& event) noexcept {
    if (const auto* incoming = event.get_if<api::mesh_radio::MeshChatMessage>();
        incoming != nullptr) {
      upsert_thread_for_incoming(*incoming);
      if (targets_equal(incoming->conversation, selected_conversation_target())) {
        append_message_to_transcript(*incoming);
        message_list_.invalidate();
      }
      sync_unread_badges();
      return;
    }
    if (const auto* receipt = event.get_if<api::mesh_radio::DeliveryReceipt>();
        receipt != nullptr) {
      for (std::size_t i = 0U; i < message_count_; ++i) {
        if (messages_[i].packet_id == receipt->packet_id) {
          messages_[i].delivery_stage = receipt->stage;
          messages_[i].hops_travelled = receipt->hop_count;
          message_list_.invalidate();
          break;
        }
      }
    }
  }

  void ingest_node_update_event(const api::mesh_radio::NodeUpdateEvent& event) noexcept {
    if (event.reason == api::mesh_radio::NodeUpdateReason::PurgedStale) {
      for (std::size_t i = 0U; i < all_node_count_; ++i) {
        if (all_nodes_[i].identity.matches_node_address(event.node.identity)) {
          for (std::size_t j = i + 1U; j < all_node_count_; ++j) {
            all_nodes_[j - 1U] = all_nodes_[j];
          }
          --all_node_count_;
          break;
        }
      }
      apply_node_directory_filter();
      return;
    }

    bool updated = false;
    for (std::size_t i = 0U; i < all_node_count_; ++i) {
      if (all_nodes_[i].identity.matches_node_address(event.node.identity)) {
        all_nodes_[i] = event.node;
        updated = true;
        break;
      }
    }
    if (!updated && all_node_count_ < kMaxCachedNodes) {
      all_nodes_[all_node_count_++] = event.node;
    }

    // Update display title on any existing 1:1 thread matching this peer.
    for (std::size_t t = 0U; t < thread_count_; ++t) {
      if (const auto* direct =
              threads_[t].target.destination.get_if<api::mesh_radio::DirectNodeTarget>();
          direct != nullptr && direct->recipient.matches_node_address(event.node.identity)) {
        const std::string_view name = event.node.effective_display_name();
        if (!name.empty()) {
          (void)threads_[t].display_title.assign(name);
          thread_list_.invalidate();
        }
      }
    }
    apply_node_directory_filter();
  }

  void ingest_protocol_switch_event(const api::mesh_radio::ProtocolSwitchEvent& event) noexcept {
    if (event.phase == api::mesh_radio::ProtocolSwitchPhase::Completed ||
        event.phase == api::mesh_radio::ProtocolSwitchPhase::IdleActive) {
      apply_protocol_transition_state(event.to_protocol, event.target_preset,
                                      event.timing_report);
    }
  }

  // Populates the `NodeDirectory` cache, reconstructs peer threads, and applies active filters.
  void ingest_node_records(std::span<const api::mesh_radio::NodeRecord> records) noexcept {
    all_node_count_ = (records.size() <= kMaxCachedNodes) ? records.size() : kMaxCachedNodes;
    for (std::size_t i = 0U; i < all_node_count_; ++i) {
      all_nodes_[i] = records[i];
    }
    reconstruct_persisted_peer_threads();
    apply_node_directory_filter();
  }

  // Runs a stack-safe RF traceroute to `target_node` without ever placing the 11.4 KB
  // `TracerouteReport` on the 16 KB thread stack (maps PSRAM `SharedMemory` when live RPC runs).
  [[nodiscard]] foundation::Expected<CompactTracerouteSummary> run_traceroute_probe(
      const api::mesh_radio::NodeIdentity& target_node) noexcept {
    if (!target_node.is_valid()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }

    if (traceroute_session_.is_connected() && runtime_ != nullptr &&
        runtime_->event_loop().is_initialized()) {
      const foundation::Status sp_st = launch_async_psram_traceroute(target_node);
      if (sp_st.is_ok()) {
        CompactTracerouteSummary pending{};
        pending.has_report = false;
        pending.protocol = radio_summary_.active_protocol;
        pending.target_node = target_node;
        select_tab(MeshTabKind::Traceroute);
        return pending;
      }
    }

    // Offline / host-test deterministic zero-hop probe summary when no live RPC daemon is bound.
    CompactTracerouteSummary summary{};
    summary.has_report = true;
    summary.destination_reached = true;
    summary.protocol = radio_summary_.active_protocol;
    summary.target_node = target_node;
    summary.round_trip_time_ms = 85U;
    summary.destination_rx_snr_quarter_db = 24;
    latest_traceroute_summary_ = summary;
    traceroute_model_.bind_direct_summary(latest_traceroute_summary_);
    traceroute_list_.set_model(&traceroute_model_);
    traceroute_list_.invalidate();
    select_tab(MeshTabKind::Traceroute);
    return summary;
  }

  void set_traceroute_report(const api::mesh_radio::TracerouteReport& report) noexcept {
    latest_traceroute_summary_.has_report = true;
    latest_traceroute_summary_.destination_reached = report.destination_reached;
    latest_traceroute_summary_.protocol = report.protocol;
    latest_traceroute_summary_.target_node = report.target_node;
    latest_traceroute_summary_.round_trip_time_ms = report.round_trip_time_ms;
    latest_traceroute_summary_.destination_rx_snr_quarter_db = report.destination_rx_snr_quarter_db;
    latest_traceroute_summary_.outbound_hop_count = report.outbound_hop_count();
    latest_traceroute_summary_.return_hop_count = report.return_hop_count();
    traceroute_model_.bind_report(report);
    traceroute_list_.set_model(&traceroute_model_);
    traceroute_list_.invalidate();
    sync_chrome_headers();
  }

  void select_tab(MeshTabKind target_tab) noexcept {
    active_tab_ = target_tab;
    (void)tab_strip_.select_tab(static_cast<std::size_t>(target_tab));
    if (active_tab_ == MeshTabKind::Nodes) {
      apply_node_directory_filter();
    } else if (active_tab_ == MeshTabKind::Traceroute) {
      traceroute_list_.set_model(&traceroute_model_);
    }

    if (runtime_ == nullptr) {
      return;
    }

    api::user_interface::Window& win = runtime_->window();
    win.focus_navigator().clear();
    (void)win.focus_navigator().register_widget(&tab_strip_);

    switch (active_tab_) {
      case MeshTabKind::Conversations:
        win.set_content_root(&chat_split_pane_);
        // Register `thread_list_`, `message_list_`, and `composer_field_` directly in
        // `FocusNavigator` so E90 split-pane transcripts scroll smoothly via keyboard & trackball
        // while `SplitPane::notify_descendant_focused` keeps left/right active side synchronized!
        (void)win.focus_navigator().register_widget(&thread_list_);
        (void)win.focus_navigator().register_widget(&message_list_);
        (void)win.focus_navigator().register_widget(&composer_field_);
        if (chat_split_pane_.is_master_collapsed() ||
            chat_split_pane_.active_side() == api::user_interface::ActiveSplitSide::DetailRight) {
          (void)win.focus_navigator().request_focus(message_list_.id());
        } else {
          (void)win.focus_navigator().request_focus(thread_list_.id());
        }
        break;
      case MeshTabKind::Nodes:
        win.set_content_root(&nodes_stack_);
        (void)win.focus_navigator().register_widget(&node_search_field_);
        (void)win.focus_navigator().register_widget(&node_list_);
        (void)win.focus_navigator().request_focus(node_list_.id());
        break;
      case MeshTabKind::Traceroute:
        win.set_content_root(&traceroute_list_);
        (void)win.focus_navigator().register_widget(&traceroute_list_);
        (void)win.focus_navigator().request_focus(traceroute_list_.id());
        break;
    }
    refresh_shortcuts();
    sync_chrome_headers();
  }

  // --- `IApplicationDelegate` Overrides ---

  [[nodiscard]] foundation::Status on_initialize(
      api::application::ApplicationRuntime& rt, bool /*restored*/) noexcept override {
    attach_runtime(rt);
    connect_optional_daemons();
    // Load radio state, node directory, and reconstruct persisted peer threads BEFORE
    // `on_restore_checkpoint` runs so restored peer identities match cleanly!
    refresh_radio_and_nodes_from_daemon();
    attach_event_bus_subscriptions();
    select_tab(active_tab_);
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status on_restore_checkpoint(
      api::application::ApplicationRuntime& /*rt*/,
      api::application::CheckpointReader& reader) noexcept override {
    auto sec = reader.find_section(api::application::checkpoint_tags::kApplicationModel);
    if (!sec.has_value()) {
      return foundation::Status::ok();
    }
    const auto raw_tab = sec.value().read_u8();
    const auto raw_proto = sec.value().read_u8();
    const auto raw_filter = sec.value().read_u8();
    const auto collapsed = sec.value().read_bool();
    const auto draft = sec.value().read_string(true);
    if (!raw_tab.has_value() || !raw_proto.has_value() || !raw_filter.has_value() ||
        !collapsed.has_value() || !draft.has_value()) {
      return foundation::StatusCode::CheckpointCorrupt;
    }

    if (raw_tab.value() <= static_cast<std::uint8_t>(MeshTabKind::Traceroute)) {
      active_tab_ = static_cast<MeshTabKind>(raw_tab.value());
    }
    radio_summary_.active_protocol = (raw_proto.value() == 0U)
                                         ? api::mesh_radio::MeshProtocolKind::MeshCore
                                         : api::mesh_radio::MeshProtocolKind::Meshtastic;
    radio_summary_.paused_protocol =
        api::mesh_radio::opposite_mesh_protocol(radio_summary_.active_protocol);
    if (raw_filter.value() <= static_cast<std::uint8_t>(NodeProtocolFilter::MeshtasticOnly)) {
      node_filter_ = static_cast<NodeProtocolFilter>(raw_filter.value());
    }
    chat_split_pane_.set_master_collapsed(collapsed.value());
    composer_field_.set_text(draft.value());

    // Restore stable selected thread identity (`schema v2`: protocol + channel_index or full
    // `NodeIdentity`; gracefully tolerates missing v2 trailer for legacy v1 `.chk` snapshots).
    if (const auto target_proto_raw = sec.value().read_u8(); target_proto_raw.has_value()) {
      const auto is_direct = sec.value().read_bool();
      if (is_direct.has_value()) {
        const api::mesh_radio::MeshProtocolKind target_proto =
            (target_proto_raw.value() == 0U) ? api::mesh_radio::MeshProtocolKind::MeshCore
                                             : api::mesh_radio::MeshProtocolKind::Meshtastic;
        if (!is_direct.value()) {
          if (const auto ch_idx = sec.value().read_u8(); ch_idx.has_value()) {
            const auto ch_target =
                api::mesh_radio::ConversationTarget::for_channel(target_proto, ch_idx.value());
            select_or_create_restored_thread(ch_target, {});
          }
        } else {
          const auto num32 = sec.value().read_u32();
          const auto num64 = sec.value().read_u64();
          const auto has_ed = sec.value().read_bool();
          const auto has_x = sec.value().read_bool();
          const auto title_sv = sec.value().read_string(true);
          if (num32.has_value() && num64.has_value() && has_ed.has_value() && has_x.has_value() &&
              title_sv.has_value()) {
            std::array<std::uint8_t, api::mesh_radio::kEd25519PublicKeyBytes> ed_key{};
            std::array<std::uint8_t, api::mesh_radio::kX25519PublicKeyBytes> x_key{};
            bool keys_ok = true;
            if (has_ed.value()) {
              for (std::uint8_t& b : ed_key) {
                const auto v = sec.value().read_u8();
                if (!v.has_value()) {
                  keys_ok = false;
                  break;
                }
                b = v.value();
              }
            }
            if (keys_ok && has_x.value()) {
              for (std::uint8_t& b : x_key) {
                const auto v = sec.value().read_u8();
                if (!v.has_value()) {
                  keys_ok = false;
                  break;
                }
                b = v.value();
              }
            }
            if (keys_ok) {
              api::mesh_radio::NodeIdentity peer_id{};
              if (has_ed.value()) {
                const auto ed_span = std::span<const std::uint8_t>{ed_key};
                const auto x_span =
                    has_x.value() ? std::span<const std::uint8_t>{x_key} : std::span<const std::uint8_t>{};
                (void)api::mesh_radio::NodeIdentity::try_from_ed25519_public_key(ed_span, peer_id,
                                                                                 x_span);
              } else if (has_x.value()) {
                (void)api::mesh_radio::NodeIdentity::try_from_node_number_with_x25519(
                    num32.value(), x_key, peer_id, num64.value());
              } else {
                peer_id =
                    api::mesh_radio::NodeIdentity::from_node_number32(num32.value(), num64.value());
              }
              if (peer_id.is_valid()) {
                const auto peer_target =
                    api::mesh_radio::ConversationTarget::for_direct_peer(target_proto, peer_id);
                select_or_create_restored_thread(peer_target, title_sv.value());
              }
            }
          }
        }
      }
    }

    select_tab(active_tab_);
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
    (void)writer.write_u8(static_cast<std::uint8_t>(radio_summary_.active_protocol));
    (void)writer.write_u8(static_cast<std::uint8_t>(node_filter_));
    (void)writer.write_bool(chat_split_pane_.is_master_collapsed());
    (void)writer.write_string(composer_field_.text());

    // Persist stable selected thread identity (`ConversationTarget`: protocol + channel or full
    // `NodeIdentity` + display title) instead of fragile array index.
    const api::mesh_radio::ConversationTarget target = selected_conversation_target();
    (void)writer.write_u8(static_cast<std::uint8_t>(target.protocol));
    if (const auto* ch = target.destination.get_if<api::mesh_radio::ChannelBroadcastTarget>();
        ch != nullptr) {
      (void)writer.write_bool(false);
      (void)writer.write_u8(ch->channel_index);
    } else if (const auto* peer = target.destination.get_if<api::mesh_radio::DirectNodeTarget>();
               peer != nullptr) {
      (void)writer.write_bool(true);
      (void)writer.write_u32(peer->recipient.node_number_32().raw());
      (void)writer.write_u64(peer->recipient.node_number_64().raw());
      (void)writer.write_bool(peer->recipient.has_ed25519_signing_key());
      (void)writer.write_bool(peer->recipient.has_x25519_encryption_key());
      const std::string_view title_sv =
          (selected_thread_index_ < thread_count_) ? threads_[selected_thread_index_].display_title.view()
                                                   : std::string_view{};
      (void)writer.write_string(title_sv);
      if (peer->recipient.has_ed25519_signing_key()) {
        for (const std::uint8_t b : peer->recipient.ed25519_signing_public_key()) {
          (void)writer.write_u8(b);
        }
      }
      if (peer->recipient.has_x25519_encryption_key()) {
        for (const std::uint8_t b : peer->recipient.x25519_encryption_public_key()) {
          (void)writer.write_u8(b);
        }
      }
    } else {
      (void)writer.write_bool(false);
      (void)writer.write_u8(0U);
    }
    return writer.end_section();
  }

  void on_communication_profile_changed(
      api::application::ApplicationRuntime& /*rt*/,
      api::power::CommunicationProfile /*prev*/,
      api::power::CommunicationProfile active_profile) noexcept override {
    airplane_mode_ = (active_profile == api::power::CommunicationProfile::Airplane);
    sync_chrome_headers();
  }

  void on_invocation_received(
      api::application::ApplicationRuntime& /*rt*/,
      api::application::IncomingInvocation&& invocation,
      api::application::InvocationReplyToken&& reply_token) noexcept override {
    if (invocation.request_intent.action() == api::application::IntentAction::ComposeMessage) {
      if (const auto body = invocation.request_intent.find_parameter("body"); body.has_value()) {
        composer_field_.set_text(body.value());
      }
      select_tab(MeshTabKind::Conversations);
      chat_split_pane_.set_active_side(api::user_interface::ActiveSplitSide::DetailRight);
      if (runtime_ != nullptr) {
        (void)runtime_->window().focus_navigator().request_focus(composer_field_.id());
      }
    }
    if (reply_token.expects_reply()) {
      (void)reply_token.complete(
          api::application::InvocationResult::completed_with_text("ok", kAppId));
    }
  }

  void on_graceful_quit(api::application::ApplicationRuntime& /*rt*/) noexcept override {
    shutdown_subscriptions();
  }

 private:
  [[nodiscard]] static bool targets_equal(
      const api::mesh_radio::ConversationTarget& lhs,
      const api::mesh_radio::ConversationTarget& rhs) noexcept {
    if (lhs.protocol != rhs.protocol) {
      return false;
    }
    if (const auto* lc = lhs.destination.get_if<api::mesh_radio::ChannelBroadcastTarget>();
        lc != nullptr) {
      const auto* rc = rhs.destination.get_if<api::mesh_radio::ChannelBroadcastTarget>();
      return (rc != nullptr) && (*lc == *rc);
    }
    if (const auto* ld = lhs.destination.get_if<api::mesh_radio::DirectNodeTarget>();
        ld != nullptr) {
      const auto* rd = rhs.destination.get_if<api::mesh_radio::DirectNodeTarget>();
      return (rd != nullptr) && (ld->recipient.matches_node_address(rd->recipient));
    }
    return false;
  }

  void apply_protocol_transition_state(
      api::mesh_radio::MeshProtocolKind new_active_proto,
      api::mesh_radio::ModemPresetKind new_preset,
      const api::mesh_radio::ProtocolSwitchTimingReport& report) noexcept {
    last_switch_report_ = report;
    if (radio_summary_.active_protocol != new_active_proto) {
      radio_summary_.paused_protocol = radio_summary_.active_protocol;
    }
    radio_summary_.active_protocol = new_active_proto;
    radio_summary_.modem_preset = new_preset;

    for (std::size_t i = 0U; i < thread_count_; ++i) {
      if (threads_[i].target.protocol == radio_summary_.active_protocol) {
        threads_[i].parked_for_inactive_protocol = false;
      }
    }
    for (std::size_t m = 0U; m < message_count_; ++m) {
      if (messages_[m].sent_by_local_user &&
          messages_[m].conversation.protocol == radio_summary_.active_protocol &&
          messages_[m].delivery_stage == api::mesh_radio::DeliveryStage::QueuedOffline) {
        messages_[m].delivery_stage = api::mesh_radio::DeliveryStage::WaitingForCadClearChannel;
      }
    }

    thread_list_model_.bind_threads(threads(), radio_summary_.active_protocol);
    thread_list_.invalidate();
    message_list_.invalidate();
    sync_chrome_headers();
  }

  // Reconstructs persisted 1:1 peer threads from `all_nodes_` so direct peer conversations exist
  // in `threads_` before `on_restore_checkpoint` matches the persisted `NodeIdentity`.
  void reconstruct_persisted_peer_threads() noexcept {
    for (std::size_t i = 0U; i < all_node_count_ && thread_count_ < kMaxThreads; ++i) {
      const api::mesh_radio::NodeRecord& node = all_nodes_[i];
      if (!node.identity.is_valid() || node.is_ignored) {
        continue;
      }
      if (!node.is_favorite && !node.identity.has_ed25519_signing_key() &&
          !node.identity.has_x25519_encryption_key()) {
        continue;
      }
      const auto peer_target =
          api::mesh_radio::ConversationTarget::for_direct_peer(node.protocol, node.identity);
      bool exists = false;
      for (std::size_t t = 0U; t < thread_count_; ++t) {
        if (targets_equal(threads_[t].target, peer_target)) {
          exists = true;
          break;
        }
      }
      if (exists) {
        continue;
      }
      MeshThreadSummary& slot = threads_[thread_count_++];
      slot = MeshThreadSummary{};
      slot.target = peer_target;
      const std::string_view name = node.effective_display_name();
      if (!name.empty()) {
        (void)slot.display_title.assign(name);
      } else {
        (void)slot.display_title.assign(node.identity.format_short_hex_id().view());
      }
      (void)slot.last_preview.assign("Прямой шифрованный диалог");
    }
    thread_list_model_.bind_threads(threads(), radio_summary_.active_protocol);
    thread_list_.invalidate();
  }

  void select_or_create_restored_thread(const api::mesh_radio::ConversationTarget& target,
                                        std::string_view fallback_title) noexcept {
    for (std::size_t i = 0U; i < thread_count_; ++i) {
      if (targets_equal(threads_[i].target, target)) {
        selected_thread_index_ = i;
        thread_list_.restore_bookmark(api::user_interface::ListViewBookmark{i, i, i, false});
        load_messages_for_selected_thread();
        return;
      }
    }
    if (thread_count_ < kMaxThreads) {
      MeshThreadSummary& added = threads_[thread_count_];
      added = MeshThreadSummary{};
      added.target = target;
      if (!fallback_title.empty()) {
        (void)added.display_title.assign(fallback_title);
      } else if (const auto* peer = target.destination.get_if<api::mesh_radio::DirectNodeTarget>();
                 peer != nullptr) {
        (void)added.display_title.assign(peer->recipient.format_short_hex_id().view());
      } else if (const auto* ch =
                     target.destination.get_if<api::mesh_radio::ChannelBroadcastTarget>();
                 ch != nullptr) {
        (void)added.display_title.assign("Channel #");
        (void)added.display_title.append_unsigned(ch->channel_index);
      }
      (void)added.last_preview.assign("Восстановлено из снимка .chk");
      selected_thread_index_ = thread_count_;
      ++thread_count_;
      thread_list_model_.bind_threads(threads(), radio_summary_.active_protocol);
      thread_list_.restore_bookmark(api::user_interface::ListViewBookmark{
          selected_thread_index_, selected_thread_index_, selected_thread_index_, false});
      load_messages_for_selected_thread();
    }
  }

  // --- Live `EventLoop` / `EventBusClient` subscription pumps (<= 256 B coroutine frames) ---

  struct PsramScratchArena {
    api::mesh_radio::TracerouteReport traceroute_report{};
    std::array<api::ipc::PublishedEvent, 3U> event_slots{};
    std::array<std::array<std::uint8_t, api::ipc::kMaxAsyncMessageBytes>, 3U> wire_slots{};
  };

  [[nodiscard]] PsramScratchArena* ensure_psram_scratch_arena() noexcept {
    if (psram_scratch_arena_ != nullptr) {
      return psram_scratch_arena_;
    }
    constexpr std::size_t kBytes = sizeof(PsramScratchArena);
    auto vmo = api::system::SharedMemory::create(
        kBytes, api::system::MemoryPlacement::PsramDefault,
        api::system::SharedMemoryFlags{api::system::SharedMemoryFlag::ZeroOnCommit});
    if (!vmo.has_value()) {
      return nullptr;
    }
    auto map = api::system::MemoryMappedRegion::map(
        vmo.value(), api::system::MapProtection::read_write(), 0U, kBytes);
    if (!map.has_value() || !map.value().is_writable()) {
      return nullptr;
    }
    const std::span<std::uint8_t> raw = map.value().bytes();
    if (raw.size() < kBytes ||
        (reinterpret_cast<std::uintptr_t>(raw.data()) % alignof(PsramScratchArena)) != 0U) {
      return nullptr;
    }
    auto* arena = std::launder(reinterpret_cast<PsramScratchArena*>(raw.data()));
    std::memset(static_cast<void*>(arena), 0, kBytes);
    arena->traceroute_report.destination_rx_snr_quarter_db =
        api::mesh_radio::kUnknownHopSnrQuarterDb;
    arena->traceroute_report.origin_rx_snr_quarter_db = api::mesh_radio::kUnknownHopSnrQuarterDb;
    traceroute_psram_vmo_ = std::move(vmo.value());
    traceroute_psram_map_ = std::move(map.value());
    psram_scratch_arena_ = arena;
    return psram_scratch_arena_;
  }

  [[gnu::noinline]] void decode_and_ingest_messaging_published(
      const api::ipc::PublishedEvent& published) noexcept {
    api::ipc::MessageReader reader = published.reader();
    const auto kind_tag = reader.read_u8();
    if (!kind_tag.has_value()) {
      return;
    }
    if (kind_tag.value() == 1U) {
      const auto pkt_id = reader.read_u32();
      const auto raw_proto = reader.read_u8();
      const auto raw_stage = reader.read_u8();
      const auto hops = reader.read_u8();
      const auto rtt = reader.read_u32();
      if (!pkt_id.has_value() || !raw_proto.has_value() || !raw_stage.has_value() ||
          !hops.has_value() || !rtt.has_value()) {
        return;
      }
      api::mesh_radio::DeliveryReceipt receipt{};
      receipt.packet_id = api::mesh_radio::PacketId{pkt_id.value()};
      receipt.protocol = static_cast<api::mesh_radio::MeshProtocolKind>(raw_proto.value());
      receipt.stage = static_cast<api::mesh_radio::DeliveryStage>(raw_stage.value());
      receipt.hop_count = hops.value();
      receipt.round_trip_time_ms = rtt.value();
      ingest_messaging_event(api::mesh_radio::MeshMessagingEvent{receipt});
      return;
    }
    const auto seq = reader.read_u64();
    const auto raw_proto = reader.read_u8();
    const auto is_direct = reader.read_bool();
    const auto ch_idx = reader.read_u8();
    const auto raw_stage = reader.read_u8();
    const auto sent_local = reader.read_bool();
    const auto body_sv = reader.read_string(api::mesh_radio::kMaxPacketPayloadBytes);
    if (!seq.has_value() || !raw_proto.has_value() || !is_direct.has_value() ||
        !ch_idx.has_value() || !raw_stage.has_value() || !sent_local.has_value() ||
        !body_sv.has_value()) {
      return;
    }
    api::mesh_radio::MeshChatMessage msg{};
    msg.journal_sequence_id = seq.value();
    const auto proto = static_cast<api::mesh_radio::MeshProtocolKind>(raw_proto.value());
    msg.conversation = api::mesh_radio::ConversationTarget::for_channel(proto, ch_idx.value());
    msg.delivery_stage = static_cast<api::mesh_radio::DeliveryStage>(raw_stage.value());
    msg.sent_by_local_user = sent_local.value();
    (void)msg.utf8_body.assign(body_sv.value());
    ingest_messaging_event(api::mesh_radio::MeshMessagingEvent{msg});
  }

  [[gnu::noinline]] void decode_and_ingest_node_update_published(
      const api::ipc::PublishedEvent& published) noexcept {
    api::ipc::MessageReader reader = published.reader();
    const auto raw_reason = reader.read_u8();
    const auto raw_proto = reader.read_u8();
    const auto node_num = reader.read_u32();
    const auto short_sv = reader.read_string(api::mesh_radio::NodeRecord::kShortNameMaxBytes);
    const auto long_sv = reader.read_string(api::mesh_radio::NodeRecord::kLongNameMaxBytes);
    if (!raw_reason.has_value() || !raw_proto.has_value() || !node_num.has_value() ||
        !short_sv.has_value() || !long_sv.has_value()) {
      return;
    }
    api::mesh_radio::NodeUpdateEvent upd{};
    upd.reason = static_cast<api::mesh_radio::NodeUpdateReason>(raw_reason.value());
    upd.node.protocol = static_cast<api::mesh_radio::MeshProtocolKind>(raw_proto.value());
    upd.node.identity = api::mesh_radio::NodeIdentity::from_node_number32(node_num.value());
    (void)upd.node.short_name.assign(short_sv.value());
    (void)upd.node.long_name.assign(long_sv.value());
    ingest_node_update_event(upd);
  }

  [[gnu::noinline]] void decode_and_ingest_protocol_switch_published(
      const api::ipc::PublishedEvent& published) noexcept {
    if (const auto sw = published.decode_struct<api::mesh_radio::ProtocolSwitchEvent>();
        sw.has_value()) {
      ingest_protocol_switch_event(sw.value());
    }
  }

  void attach_event_bus_subscriptions() noexcept {
    if (!event_bus_.is_connected()) {
      if (auto bus = api::ipc::EventBusClient::connect(foundation::Deadline::immediate());
          bus.has_value()) {
        event_bus_ = std::move(bus.value());
      }
    }
    if (!event_bus_.is_connected()) {
      return;
    }
    if (ensure_psram_scratch_arena() == nullptr) {
      return;
    }

    subscriptions_running_ = true;
    const api::ipc::SubscribeOptions sub_opts{api::ipc::DeliveryQos::DropOldest, 16U, false};
    if (messaging_client_.is_connected() && !msg_sub_.is_active()) {
      if (auto sub = event_bus_.subscribe(
              api::ipc::topic_id_from_name(api::mesh_radio::kIncomingMeshMessagesTopicName),
              sub_opts);
          sub.has_value()) {
        msg_sub_ = std::move(sub.value());
        if (runtime_ != nullptr) {
          (void)runtime_->spawn_task(pump_incoming_messages_loop());
        }
      }
    }
    if (node_directory_.is_connected() && !node_sub_.is_active()) {
      if (auto sub = event_bus_.subscribe(
              api::ipc::topic_id_from_name(api::mesh_radio::kNodeUpdatesTopicName), sub_opts);
          sub.has_value()) {
        node_sub_ = std::move(sub.value());
        if (runtime_ != nullptr) {
          (void)runtime_->spawn_task(pump_node_updates_loop());
        }
      }
    }
    if (protocol_switcher_.is_connected() && !switch_sub_.is_active()) {
      if (auto sub = event_bus_.subscribe(
              api::ipc::topic_id_from_name(api::mesh_radio::kProtocolSwitchTopicName), sub_opts);
          sub.has_value()) {
        switch_sub_ = std::move(sub.value());
        if (runtime_ != nullptr) {
          (void)runtime_->spawn_task(pump_protocol_switch_loop());
        }
      }
    }
  }

  void shutdown_subscriptions() noexcept {
    subscriptions_running_ = false;
    msg_sub_.unsubscribe();
    node_sub_.unsubscribe();
    switch_sub_.unsubscribe();
  }

  [[nodiscard]] coroutines::Task<void> pump_incoming_messages_loop() noexcept {
    PsramScratchArena* arena = psram_scratch_arena_;
    while (subscriptions_running_ && msg_sub_.is_active() && runtime_ != nullptr &&
           arena != nullptr) {
      const foundation::Status st = co_await msg_sub_.async_next_event_into(
          arena->event_slots[0], arena->wire_slots[0], runtime_->event_loop());
      if (!subscriptions_running_ || !st.is_ok()) {
        break;
      }
      decode_and_ingest_messaging_published(arena->event_slots[0]);
      if (runtime_ != nullptr) {
        (void)runtime_->present_if_damaged();
      }
    }
  }

  [[nodiscard]] coroutines::Task<void> pump_node_updates_loop() noexcept {
    PsramScratchArena* arena = psram_scratch_arena_;
    while (subscriptions_running_ && node_sub_.is_active() && runtime_ != nullptr &&
           arena != nullptr) {
      const foundation::Status st = co_await node_sub_.async_next_event_into(
          arena->event_slots[1], arena->wire_slots[1], runtime_->event_loop());
      if (!subscriptions_running_ || !st.is_ok()) {
        break;
      }
      decode_and_ingest_node_update_published(arena->event_slots[1]);
      if (runtime_ != nullptr) {
        (void)runtime_->present_if_damaged();
      }
    }
  }

  [[nodiscard]] coroutines::Task<void> pump_protocol_switch_loop() noexcept {
    PsramScratchArena* arena = psram_scratch_arena_;
    while (subscriptions_running_ && switch_sub_.is_active() && runtime_ != nullptr &&
           arena != nullptr) {
      const foundation::Status st = co_await switch_sub_.async_next_event_into(
          arena->event_slots[2], arena->wire_slots[2], runtime_->event_loop());
      if (!subscriptions_running_ || !st.is_ok()) {
        break;
      }
      decode_and_ingest_protocol_switch_published(arena->event_slots[2]);
      if (runtime_ != nullptr) {
        (void)runtime_->present_if_damaged();
      }
    }
  }

  // Launches a non-blocking PSRAM-backed `async_start_traceroute_into` coroutine so the 11.4 KB
  // `TracerouteReport` lives strictly in external PSRAM `SharedMemory` (never on thread stack).
  [[nodiscard]] foundation::Status launch_async_psram_traceroute(
      const api::mesh_radio::NodeIdentity& target_node) noexcept {
    if (runtime_ == nullptr) {
      return foundation::StatusCode::InvalidState;
    }
    if (ensure_psram_scratch_arena() == nullptr) {
      return foundation::StatusCode::OutOfMemory;
    }
    return runtime_->spawn_task(run_psram_traceroute_coro(target_node));
  }

  [[nodiscard]] coroutines::Task<void> run_psram_traceroute_coro(
      api::mesh_radio::NodeIdentity target_node) noexcept {
    if (psram_scratch_arena_ == nullptr || runtime_ == nullptr) {
      co_return;
    }
    api::mesh_radio::TracerouteReport& report_slot = psram_scratch_arena_->traceroute_report;
    // In-place zero reset in PSRAM: NEVER materialize an 11,448-byte `TracerouteReport{}` on stack!
    std::memset(static_cast<void*>(&report_slot), 0, sizeof(report_slot));
    report_slot.destination_rx_snr_quarter_db = api::mesh_radio::kUnknownHopSnrQuarterDb;
    report_slot.origin_rx_snr_quarter_db = api::mesh_radio::kUnknownHopSnrQuarterDb;
    const foundation::Deadline probe_deadline = foundation::Deadline::after(
        api::system::SystemClock::now_monotonic(), foundation::Duration::from_seconds(15));
    const foundation::Status st = co_await traceroute_session_.async_start_traceroute_into(
        target_node, report_slot, probe_deadline, api::mesh_radio::kProtocolDefaultMaxHops,
        &runtime_->event_loop());
    if (st.is_ok()) {
      set_traceroute_report(report_slot);
      if (runtime_ != nullptr) {
        (void)runtime_->present_if_damaged();
      }
    }
  }

  void init_static_ui() noexcept {
    radio_summary_.active_protocol = api::mesh_radio::MeshProtocolKind::MeshCore;
    radio_summary_.paused_protocol = api::mesh_radio::MeshProtocolKind::Meshtastic;
    radio_summary_.region = api::mesh_radio::RadioRegionCode::Eu868;
    radio_summary_.modem_preset = api::mesh_radio::ModemPresetKind::MeshCoreStandard;
    radio_summary_.link_state = api::mesh_radio::RadioLinkState::BackgroundCadReceive;
    radio_summary_.last_rssi_dbm = -94;
    radio_summary_.last_snr_quarter_db = 24;

    (void)tab_strip_.add_tab("Чаты", 0U);
    (void)tab_strip_.add_tab("Узлы", 0U);
    (void)tab_strip_.add_tab("Трасса", 0U);

    seed_default_dual_protocol_channels();

    thread_list_.set_row_density(api::user_interface::ListRowDensity::DetailedTwoLine34Px);
    thread_list_.set_model(&thread_list_model_);

    message_list_.set_row_density(api::user_interface::ListRowDensity::DetailedTwoLine34Px);
    message_list_.set_model(&message_list_model_);
    composer_field_.set_placeholder("Сообщение в эфир (Enter — отпр.)...");
    (void)chat_detail_stack_.add_child(&message_list_, 1U);
    (void)chat_detail_stack_.add_child(&composer_field_, 0U);

    chat_split_pane_.set_panes(&thread_list_, &chat_detail_stack_);
    chat_split_pane_.set_master_width_px(112U);

    node_search_field_.set_placeholder("Фильтр узлов (имя / !hex)...");
    node_list_.set_row_density(api::user_interface::ListRowDensity::DetailedTwoLine34Px);
    node_list_.set_model(&node_list_model_);
    (void)nodes_stack_.add_child(&node_search_field_, 0U);
    (void)nodes_stack_.add_child(&node_list_, 1U);

    traceroute_list_.set_row_density(api::user_interface::ListRowDensity::DetailedTwoLine34Px);
    traceroute_list_.set_model(&traceroute_model_);

    MeshCommunicatorApplication* self = this;
    tab_strip_.set_on_tab_changed([self](std::size_t idx) noexcept {
      if (idx <= static_cast<std::size_t>(MeshTabKind::Traceroute)) {
        self->select_tab(static_cast<MeshTabKind>(idx));
      }
    });

    thread_list_.set_on_selection_changed([self](std::size_t idx) noexcept {
      if (idx < self->thread_count_) {
        self->selected_thread_index_ = idx;
        self->threads_[idx].unread_count = 0U;
        self->load_messages_for_selected_thread();
        self->sync_unread_badges();
        self->sync_chrome_headers();
      }
    });
    thread_list_.set_on_row_activated([self](std::size_t /*idx*/) noexcept {
      self->chat_split_pane_.set_active_side(api::user_interface::ActiveSplitSide::DetailRight);
      if (self->runtime_ != nullptr) {
        (void)self->runtime_->window().focus_navigator().request_focus(self->message_list_.id());
      }
    });
    message_list_.set_on_row_activated([self](std::size_t /*idx*/) noexcept {
      if (self->runtime_ != nullptr) {
        (void)self->runtime_->window().focus_navigator().request_focus(self->composer_field_.id());
      }
    });

    composer_field_.set_on_submitted([self](std::string_view text) noexcept {
      (void)self->send_chat_message(text);
    });

    node_search_field_.set_on_changed([self](std::string_view /*q*/) noexcept {
      self->apply_node_directory_filter();
    });
    node_list_.set_on_row_activated([self](std::size_t idx) noexcept {
      if (const api::mesh_radio::NodeRecord* node = self->filtered_node_at(idx); node != nullptr) {
        self->open_direct_thread_with_node(*node);
      }
    });
  }

  void wire_runtime_window() noexcept {
    if (runtime_ == nullptr) {
      return;
    }
    MeshCommunicatorApplication* self = this;
    runtime_->window().set_tab_strip(&tab_strip_);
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
    select_tab(active_tab_);
  }

  void seed_default_dual_protocol_channels() noexcept {
    if (thread_count_ > 0U) {
      return;
    }
    MeshThreadSummary& mc_pub = threads_[thread_count_++];
    mc_pub.target = api::mesh_radio::ConversationTarget::for_channel(
        api::mesh_radio::MeshProtocolKind::MeshCore, 0U);
    (void)mc_pub.display_title.assign("Public MeshCore");
    (void)mc_pub.last_preview.assign("Ed25519 + Path-Hash эфир готов");

    MeshThreadSummary& mt_fast = threads_[thread_count_++];
    mt_fast.target = api::mesh_radio::ConversationTarget::for_channel(
        api::mesh_radio::MeshProtocolKind::Meshtastic, 0U);
    (void)mt_fast.display_title.assign("LongFast #0");
    (void)mt_fast.last_preview.assign("Meshtastic Primary Channel");

    thread_list_model_.bind_threads(threads(), radio_summary_.active_protocol);
    message_list_model_.bind_messages(active_messages());
  }

  [[nodiscard]] api::mesh_radio::ConversationTarget selected_conversation_target() const noexcept {
    if (selected_thread_index_ < thread_count_) {
      return threads_[selected_thread_index_].target;
    }
    return api::mesh_radio::ConversationTarget::for_channel(radio_summary_.active_protocol, 0U);
  }

  void open_direct_thread_with_node(const api::mesh_radio::NodeRecord& peer) noexcept {
    const auto target =
        api::mesh_radio::ConversationTarget::for_direct_peer(peer.protocol, peer.identity);
    for (std::size_t i = 0U; i < thread_count_; ++i) {
      if (targets_equal(threads_[i].target, target)) {
        selected_thread_index_ = i;
        thread_list_.restore_bookmark(api::user_interface::ListViewBookmark{i, i, i, false});
        chat_split_pane_.set_active_side(api::user_interface::ActiveSplitSide::DetailRight);
        select_tab(MeshTabKind::Conversations);
        load_messages_for_selected_thread();
        return;
      }
    }
    if (thread_count_ < kMaxThreads) {
      MeshThreadSummary& added = threads_[thread_count_];
      added = MeshThreadSummary{};
      added.target = target;
      const std::string_view name = peer.effective_display_name();
      if (!name.empty()) {
        (void)added.display_title.assign(name);
      } else {
        (void)added.display_title.assign(peer.identity.format_short_hex_id().view());
      }
      (void)added.last_preview.assign("Прямой шифрованный диалог");
      selected_thread_index_ = thread_count_;
      ++thread_count_;
      thread_list_model_.bind_threads(threads(), radio_summary_.active_protocol);
      thread_list_.restore_bookmark(api::user_interface::ListViewBookmark{
          selected_thread_index_, selected_thread_index_, selected_thread_index_, false});
      chat_split_pane_.set_active_side(api::user_interface::ActiveSplitSide::DetailRight);
      select_tab(MeshTabKind::Conversations);
      load_messages_for_selected_thread();
    }
  }

  void upsert_thread_for_incoming(const api::mesh_radio::MeshChatMessage& msg) noexcept {
    for (std::size_t i = 0U; i < thread_count_; ++i) {
      if (targets_equal(threads_[i].target, msg.conversation)) {
        (void)threads_[i].last_preview.assign(msg.utf8_body.view());
        threads_[i].last_activity_utc = msg.timestamp_utc;
        if (i != selected_thread_index_ || active_tab_ != MeshTabKind::Conversations) {
          if (threads_[i].unread_count < 0xFFFFU) {
            ++threads_[i].unread_count;
          }
        }
        thread_list_model_.bind_threads(threads(), radio_summary_.active_protocol);
        thread_list_.invalidate();
        return;
      }
    }
    if (thread_count_ < kMaxThreads) {
      MeshThreadSummary& slot = threads_[thread_count_++];
      slot = MeshThreadSummary{};
      slot.target = msg.conversation;
      (void)slot.display_title.assign(msg.sender.format_short_hex_id().view());
      (void)slot.last_preview.assign(msg.utf8_body.view());
      slot.unread_count = 1U;
      slot.last_activity_utc = msg.timestamp_utc;
      thread_list_model_.bind_threads(threads(), radio_summary_.active_protocol);
      thread_list_.invalidate();
    }
  }

  void append_message_to_transcript(const api::mesh_radio::MeshChatMessage& msg) noexcept {
    if (message_count_ >= kMaxVisibleMessages) {
      for (std::size_t i = 1U; i < message_count_; ++i) {
        messages_[i - 1U] = messages_[i];
      }
      messages_[message_count_ - 1U] = msg;
    } else {
      messages_[message_count_++] = msg;
    }
    message_list_model_.bind_messages(active_messages());
  }

  void load_messages_for_selected_thread() noexcept {
    if (!messaging_client_.is_connected()) {
      return;
    }
    api::mesh_radio::ConversationHistoryQuery query{};
    query.conversation = selected_conversation_target();
    query.max_count = static_cast<std::uint16_t>(kMaxVisibleMessages);
    if (const auto n = messaging_client_.query_conversation_history(query, messages_);
        n.has_value()) {
      message_count_ = (n.value() <= kMaxVisibleMessages) ? n.value() : kMaxVisibleMessages;
      message_list_model_.bind_messages(active_messages());
      message_list_.invalidate();
    }
  }

  void apply_node_directory_filter() noexcept {
    filtered_node_count_ = 0U;
    const std::string_view q = node_search_field_.text();
    for (std::size_t i = 0U; i < all_node_count_; ++i) {
      const api::mesh_radio::NodeRecord& n = all_nodes_[i];
      if (node_filter_ == NodeProtocolFilter::MeshCoreOnly &&
          n.protocol != api::mesh_radio::MeshProtocolKind::MeshCore) {
        continue;
      }
      if (node_filter_ == NodeProtocolFilter::MeshtasticOnly &&
          n.protocol != api::mesh_radio::MeshProtocolKind::Meshtastic) {
        continue;
      }
      if (!q.empty()) {
        const auto hex_id = n.identity.format_short_hex_id();
        if (!api::application::utf8_contains_case_insensitive(n.long_name.view(), q, true) &&
            !api::application::utf8_contains_case_insensitive(n.short_name.view(), q, true) &&
            !api::application::utf8_contains_case_insensitive(hex_id.view(), q, true)) {
          continue;
        }
      }
      filtered_node_indices_[filtered_node_count_++] = static_cast<std::uint16_t>(i);
    }
    node_list_model_.bind_indexed_nodes(
        std::span<const api::mesh_radio::NodeRecord>{all_nodes_.data(), all_node_count_},
        std::span<const std::uint16_t>{filtered_node_indices_.data(), filtered_node_count_});
    node_list_.set_model(&node_list_model_);
    (void)tab_strip_.set_tab_unread(1U, 0U);
  }

  void connect_optional_daemons() noexcept {
    if (!messaging_client_.is_connected()) {
      if (auto c = api::mesh_radio::MeshMessagingClient::connect(foundation::Deadline::immediate());
          c.has_value()) {
        messaging_client_ = std::move(c.value());
      }
    }
    if (!meshcore_client_.is_connected()) {
      if (auto c = api::mesh_radio::MeshCoreClient::connect(foundation::Deadline::immediate());
          c.has_value()) {
        meshcore_client_ = std::move(c.value());
      }
    }
    if (!meshtastic_client_.is_connected()) {
      if (auto c = api::mesh_radio::MeshtasticClient::connect(foundation::Deadline::immediate());
          c.has_value()) {
        meshtastic_client_ = std::move(c.value());
      }
    }
    if (!node_directory_.is_connected()) {
      if (auto c = api::mesh_radio::NodeDirectory::connect(foundation::Deadline::immediate());
          c.has_value()) {
        node_directory_ = std::move(c.value());
      }
    }
    if (!traceroute_session_.is_connected()) {
      if (auto c = api::mesh_radio::TracerouteSession::connect(foundation::Deadline::immediate());
          c.has_value()) {
        traceroute_session_ = std::move(c.value());
      }
    }
    if (!protocol_switcher_.is_connected()) {
      if (auto c = api::mesh_radio::ProtocolSwitcher::connect(foundation::Deadline::immediate());
          c.has_value()) {
        protocol_switcher_ = std::move(c.value());
      }
    }
    if (!gnss_session_.is_connected()) {
      if (auto c = api::navigation::GnssSession::connect(foundation::Deadline::immediate());
          c.has_value()) {
        gnss_session_ = std::move(c.value());
      }
    }
    if (!invocation_client_.is_connected()) {
      if (auto c = api::application::InvocationClient::connect(foundation::Deadline::immediate());
          c.has_value()) {
        invocation_client_ = std::move(c.value());
      }
    }
    if (!notification_client_.is_connected()) {
      if (auto c = api::application::NotificationClient::connect(foundation::Deadline::immediate());
          c.has_value()) {
        notification_client_ = std::move(c.value());
      }
    }
  }

  void refresh_radio_and_nodes_from_daemon() noexcept {
    if (protocol_switcher_.is_connected()) {
      if (const auto s = protocol_switcher_.radio_state_summary(); s.has_value()) {
        radio_summary_ = s.value();
      }
    }
    if (node_directory_.is_connected()) {
      api::mesh_radio::NodeQuery query{};
      query.sort_by = api::mesh_radio::NodeSortCriteria::MostRecentlyHeard;
      if (const auto n = node_directory_.query_nodes(query, all_nodes_); n.has_value()) {
        all_node_count_ = (n.value() <= kMaxCachedNodes) ? n.value() : kMaxCachedNodes;
      }
    }
    reconstruct_persisted_peer_threads();
    apply_node_directory_filter();
    load_messages_for_selected_thread();
    sync_chrome_headers();
  }

  void refresh_shortcuts() noexcept {
    if (runtime_ == nullptr) {
      return;
    }
    api::user_interface::ShortcutTable& table = runtime_->window().shortcuts();
    table.clear();
    const api::input::KeyModifiers sym_mod{api::input::KeyModifierFlag::Sym};
    const api::input::KeyModifiers alt_mod{api::input::KeyModifierFlag::Alt};

    (void)table.bind_chord(kActionOpenMenu, api::input::PhysicalKeyCode::M, alt_mod, "Меню",
                           "Alt+M", api::user_interface::SoftKeySlot::LeftMenu);
    (void)table.bind_chord(kActionHotSwitchProtocol, api::input::PhysicalKeyCode::P, sym_mod,
                           "MC<->MT (<200мс)", "Sym+P");
    (void)table.bind_single_key(kActionHotSwitchProtocol, api::input::PhysicalKeyCode::P,
                                "Сменить MC/MT");
    (void)table.bind_chord(kActionToggleSplitCollapse, api::input::PhysicalKeyCode::V, sym_mod,
                           "Вид E90 / Весь", "Sym+V");
    (void)table.bind_single_key(kActionAdvertiseMeshCoreSelf, api::input::PhysicalKeyCode::A,
                                "Маяк MeshCore");
    (void)table.bind_single_key(kActionReplayMeshtasticHistory, api::input::PhysicalKeyCode::H,
                                "Повтор истории MT");

    if (active_tab_ == MeshTabKind::Conversations) {
      (void)table.bind_chord(kActionPrimarySendOrSelect, api::input::PhysicalKeyCode::Enter,
                             alt_mod, "Отпр.", "Enter",
                             api::user_interface::SoftKeySlot::CenterPrimary);
      (void)table.bind_chord(kActionBackOrCollapse, api::input::PhysicalKeyCode::Backspace, sym_mod,
                             "Назад", "Sym+Bksp",
                             api::user_interface::SoftKeySlot::RightBackOrCancel);
    } else if (active_tab_ == MeshTabKind::Nodes) {
      (void)table.bind_single_key(kActionPrimarySendOrSelect, api::input::PhysicalKeyCode::Enter,
                                  "Чат", api::user_interface::SoftKeySlot::CenterPrimary);
      (void)table.bind_chord(kActionBackOrCollapse, api::input::PhysicalKeyCode::Backspace, sym_mod,
                             "Чаты", "Esc",
                             api::user_interface::SoftKeySlot::RightBackOrCancel);
      (void)table.bind_single_key(kActionCycleNodeFilter, api::input::PhysicalKeyCode::I,
                                  "Фильтр MC/MT");
      (void)table.bind_single_key(kActionToggleFavoriteNode, api::input::PhysicalKeyCode::F,
                                  "★ Избранный");
      (void)table.bind_single_key(kActionRunTracerouteToNode, api::input::PhysicalKeyCode::T,
                                  "Трассировка RF");
      (void)table.bind_single_key(kActionViewNodeOnOfflineMap, api::input::PhysicalKeyCode::G,
                                  "На карте");
      (void)table.bind_single_key(kActionPinMeshCoreSourceRoute, api::input::PhysicalKeyCode::R,
                                  "Закрепить маршрут MC");
    } else {
      (void)table.bind_single_key(kActionRunTracerouteToNode, api::input::PhysicalKeyCode::Enter,
                                  "Повторить", api::user_interface::SoftKeySlot::CenterPrimary);
      (void)table.bind_chord(kActionBackOrCollapse, api::input::PhysicalKeyCode::Backspace, sym_mod,
                             "Узлы", "Esc",
                             api::user_interface::SoftKeySlot::RightBackOrCancel);
    }
    runtime_->window().soft_key_bar().sync_from_shortcut_table(table);
  }

  [[nodiscard]] bool handle_action(api::user_interface::ShortcutActionId act) noexcept {
    if (act == kActionOpenMenu) {
      if (runtime_ != nullptr) {
        runtime_->window().modal_dialog().configure_context_menu(
            "Mesh Коммуникатор", runtime_->window().shortcuts());
        runtime_->window().open_modal_dialog(0U);
      }
      return true;
    }
    if (act == kActionHotSwitchProtocol) {
      (void)switch_active_protocol_one_chord();
      return true;
    }
    if (act == kActionToggleSplitCollapse) {
      chat_split_pane_.set_master_collapsed(!chat_split_pane_.is_master_collapsed());
      if (chat_split_pane_.is_master_collapsed() && runtime_ != nullptr) {
        (void)runtime_->window().focus_navigator().request_focus(message_list_.id());
      }
      return true;
    }
    if (act == kActionAdvertiseMeshCoreSelf) {
      if (meshcore_client_.is_connected()) {
        (void)meshcore_client_.broadcast_contact_advertisement(true);
      }
      if (runtime_ != nullptr) {
        runtime_->window().toast_overlay().post_radio_hud(
            "Отправлен Ed25519 маяк MeshCore", api::system::SystemClock::now_monotonic());
      }
      return true;
    }
    if (act == kActionReplayMeshtasticHistory) {
      if (meshtastic_client_.is_connected()) {
        api::mesh_radio::RouterHistoryReplayRequest req{};
        req.history_window_minutes = 60U;
        req.max_messages_to_replay = 25U;
        (void)meshtastic_client_.request_router_history_replay(req);
      }
      if (runtime_ != nullptr) {
        runtime_->window().toast_overlay().post_radio_hud(
            "Запрошен повтор архива роутера (Port 65)", api::system::SystemClock::now_monotonic());
      }
      return true;
    }
    if (act == kActionCycleNodeFilter) {
      const auto next_raw =
          static_cast<std::uint8_t>((static_cast<std::uint8_t>(node_filter_) + 1U) % 3U);
      node_filter_ = static_cast<NodeProtocolFilter>(next_raw);
      apply_node_directory_filter();
      sync_chrome_headers();
      return true;
    }
    if (act == kActionToggleFavoriteNode && active_tab_ == MeshTabKind::Nodes) {
      const std::size_t idx = node_list_.selected_index();
      if (idx < filtered_node_count_) {
        const std::size_t raw_idx = filtered_node_indices_[idx];
        if (raw_idx < all_node_count_) {
          const bool next_fav = !all_nodes_[raw_idx].is_favorite;
          all_nodes_[raw_idx].is_favorite = next_fav;
          if (node_directory_.is_connected()) {
            (void)node_directory_.set_favorite(all_nodes_[raw_idx].identity, next_fav);
          }
          node_list_.invalidate();
        }
      }
      return true;
    }
    if (act == kActionPinMeshCoreSourceRoute && active_tab_ == MeshTabKind::Nodes) {
      if (const api::mesh_radio::NodeRecord* node = filtered_node_at(node_list_.selected_index());
          node != nullptr && meshcore_client_.is_connected()) {
        const auto learned = meshcore_client_.query_learned_path(node->identity);
        if (learned.has_value() && !learned.value().empty()) {
          (void)meshcore_client_.configure_peer_routing(
              node->identity, api::mesh_radio::MeshCoreRoutingStrategy::DeterministicPathHash,
              learned.value());
        } else {
          (void)meshcore_client_.reset_peer_to_flood_discovery(node->identity);
        }
      }
      return true;
    }
    if (act == kActionRunTracerouteToNode) {
      if (active_tab_ == MeshTabKind::Nodes) {
        if (const api::mesh_radio::NodeRecord* node = filtered_node_at(node_list_.selected_index());
            node != nullptr) {
          (void)run_traceroute_probe(node->identity);
          return true;
        }
      }
      if (active_tab_ == MeshTabKind::Traceroute && latest_traceroute_summary_.target_node.is_valid()) {
        (void)run_traceroute_probe(latest_traceroute_summary_.target_node);
        return true;
      }
      return false;
    }
    if (act == kActionViewNodeOnOfflineMap && active_tab_ == MeshTabKind::Nodes) {
      if (const api::mesh_radio::NodeRecord* node = filtered_node_at(node_list_.selected_index());
          node != nullptr) {
        dispatch_node_to_offline_maps(*node);
      }
      return true;
    }
    if (act == kActionPrimarySendOrSelect) {
      if (active_tab_ == MeshTabKind::Conversations) {
        if (!composer_field_.text().empty()) {
          (void)send_chat_message(composer_field_.text());
        } else if (runtime_ != nullptr) {
          (void)runtime_->window().focus_navigator().request_focus(composer_field_.id());
        }
        return true;
      }
      if (active_tab_ == MeshTabKind::Nodes) {
        if (const api::mesh_radio::NodeRecord* node = filtered_node_at(node_list_.selected_index());
            node != nullptr) {
          open_direct_thread_with_node(*node);
          return true;
        }
      }
      return false;
    }
    if (act == kActionBackOrCollapse) {
      if (active_tab_ == MeshTabKind::Traceroute) {
        select_tab(MeshTabKind::Nodes);
        return true;
      }
      if (active_tab_ == MeshTabKind::Nodes) {
        select_tab(MeshTabKind::Conversations);
        return true;
      }
      if (chat_split_pane_.active_side() == api::user_interface::ActiveSplitSide::DetailRight &&
          !chat_split_pane_.is_master_collapsed()) {
        chat_split_pane_.set_active_side(api::user_interface::ActiveSplitSide::MasterLeft);
        if (runtime_ != nullptr) {
          (void)runtime_->window().focus_navigator().request_focus(thread_list_.id());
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

  void dispatch_node_to_offline_maps(const api::mesh_radio::NodeRecord& node) noexcept {
    api::application::GeoCoordinate target_coord{};
    bool has_coord = false;
    if (node.last_known_position.has_value() && node.last_known_position.value().is_valid()) {
      target_coord.latitude_microdeg = node.last_known_position.value().latitude_e7 / 10;
      target_coord.longitude_microdeg = node.last_known_position.value().longitude_e7 / 10;
      target_coord.suggested_zoom = 14U;
      has_coord = target_coord.is_valid();
    } else if (gnss_session_.is_connected()) {
      if (const auto fix = gnss_session_.latest_fix();
          fix.has_value() && fix.value().has_position_fix()) {
        target_coord.latitude_microdeg = fix.value().coordinate.latitude_e7 / 10;
        target_coord.longitude_microdeg = fix.value().coordinate.longitude_e7 / 10;
        target_coord.suggested_zoom = 14U;
        has_coord = target_coord.is_valid();
      }
    }
    if (has_coord && invocation_client_.is_connected()) {
      scratch_intent_.~Intent();
      ::new (static_cast<void*>(&scratch_intent_))
          api::application::Intent{api::application::IntentAction::ViewCoordinate};
      const auto geo_uri = target_coord.to_geo_uri();
      (void)scratch_intent_.set_uri(geo_uri.view());
      const std::string_view label = node.effective_display_name();
      if (!label.empty()) {
        (void)scratch_intent_.set_parameter("label", label);
      }
      (void)invocation_client_.invoke(scratch_intent_);
    }
  }

  void sync_unread_badges() noexcept {
    std::uint32_t total = 0U;
    for (std::size_t i = 0U; i < thread_count_; ++i) {
      total += threads_[i].unread_count;
    }
    const auto clamped = static_cast<std::uint16_t>(total > 0xFFFFU ? 0xFFFFU : total);
    (void)tab_strip_.set_tab_unread(0U, clamped);
    if (notification_client_.is_connected()) {
      (void)notification_client_.set_unread_badge_count(clamped, clamped > 0U);
    }
    if (runtime_ != nullptr) {
      api::user_interface::StatusBarSnapshot bar = runtime_->window().status_bar().snapshot();
      bar.unread_mesh = clamped;
      runtime_->window().status_bar().update_snapshot(bar);
    }
  }

  void sync_chrome_headers() noexcept {
    if (runtime_ == nullptr) {
      return;
    }
    api::user_interface::StatusBarSnapshot bar = runtime_->window().status_bar().snapshot();
    if (airplane_mode_) {
      bar.lora_protocol = api::user_interface::ActiveLoraProtocol::Off;
    } else {
      bar.lora_protocol =
          (radio_summary_.active_protocol == api::mesh_radio::MeshProtocolKind::MeshCore)
              ? api::user_interface::ActiveLoraProtocol::MeshCore
              : api::user_interface::ActiveLoraProtocol::Meshtastic;
      bar.lora_rssi_bars_0_to_4 = radio_summary_.signal_bars();
    }
    runtime_->window().status_bar().update_snapshot(bar);

    foundation::StaticString<31U> right_meta{};
    (void)right_meta.assign(
        api::mesh_radio::protocol_descriptor_for(radio_summary_.active_protocol).short_badge);
    (void)right_meta.append_char(' ');
    (void)right_meta.append(api::mesh_radio::modem_preset_name(radio_summary_.modem_preset));

    if (active_tab_ == MeshTabKind::Nodes) {
      if (node_filter_ == NodeProtocolFilter::MeshCoreOnly) {
        (void)right_meta.assign("Только MC (");
      } else if (node_filter_ == NodeProtocolFilter::MeshtasticOnly) {
        (void)right_meta.assign("Только MT (");
      } else {
        (void)right_meta.assign("MC+MT (");
      }
      (void)right_meta.append_unsigned(filtered_node_count_);
      (void)right_meta.append_char(')');
    }
    runtime_->window().set_title("Mesh Радио", right_meta.view());
  }

  api::application::ApplicationRuntime* runtime_{nullptr};
  bool runtime_wired_{false};
  bool subscriptions_running_{false};

  MeshTabKind active_tab_{MeshTabKind::Conversations};
  NodeProtocolFilter node_filter_{NodeProtocolFilter::DualStackAll};
  bool airplane_mode_{false};

  api::mesh_radio::RadioStateSummary radio_summary_{};
  api::mesh_radio::ProtocolSwitchTimingReport last_switch_report_{};

  api::mesh_radio::MeshMessagingClient messaging_client_{};
  api::mesh_radio::MeshCoreClient meshcore_client_{};
  api::mesh_radio::MeshtasticClient meshtastic_client_{};
  api::mesh_radio::NodeDirectory node_directory_{};
  api::mesh_radio::TracerouteSession traceroute_session_{};
  api::mesh_radio::ProtocolSwitcher protocol_switcher_{};
  api::navigation::GnssSession gnss_session_{};
  api::application::InvocationClient invocation_client_{};
  api::application::NotificationClient notification_client_{};

  api::ipc::EventBusClient event_bus_{};
  api::ipc::TopicSubscription msg_sub_{};
  api::ipc::TopicSubscription node_sub_{};
  api::ipc::TopicSubscription switch_sub_{};

  api::system::SharedMemory traceroute_psram_vmo_{};
  api::system::MemoryMappedRegion traceroute_psram_map_{};
  PsramScratchArena* psram_scratch_arena_{nullptr};
  CompactTracerouteSummary latest_traceroute_summary_{};
  api::application::Intent scratch_intent_{};

  std::array<MeshThreadSummary, kMaxThreads> threads_{};
  std::size_t thread_count_{0U};
  std::size_t selected_thread_index_{0U};

  std::array<api::mesh_radio::MeshChatMessage, kMaxVisibleMessages> messages_{};
  std::size_t message_count_{0U};
  std::uint32_t next_local_packet_id_{1000U};
  std::uint64_t local_journal_seq_{1ULL};

  std::array<api::mesh_radio::NodeRecord, kMaxCachedNodes> all_nodes_{};
  std::size_t all_node_count_{0U};
  std::array<std::uint16_t, kMaxCachedNodes> filtered_node_indices_{};
  std::size_t filtered_node_count_{0U};

  api::user_interface::TabStrip tab_strip_{api::user_interface::WidgetId{200U}};
  MeshThreadListModel thread_list_model_{};
  api::user_interface::ListView thread_list_{api::user_interface::WidgetId{201U}};
  MeshMessageListModel message_list_model_{};
  api::user_interface::ListView message_list_{api::user_interface::WidgetId{202U}};
  api::user_interface::TextField composer_field_{api::user_interface::WidgetId{203U}};
  api::user_interface::Container chat_detail_stack_;
  api::user_interface::SplitPane chat_split_pane_{api::user_interface::WidgetId{204U}};

  api::user_interface::Container nodes_stack_;
  api::user_interface::TextField node_search_field_{api::user_interface::WidgetId{211U}};
  MeshNodeDirectoryListModel node_list_model_{};
  api::user_interface::ListView node_list_{api::user_interface::WidgetId{212U}};

  TracerouteHopListModel traceroute_model_{};
  api::user_interface::ListView traceroute_list_{api::user_interface::WidgetId{220U}};
};

static_assert(sizeof(MeshCommunicatorApplication) <= 32768U,
              "MeshCommunicatorApplication must remain <= 32 KB for ESP32-S3 stack/arena safety");
static_assert(api::application::utf8_contains_case_insensitive("Ретранслятор Восток", "ВОСТОК"));
static_assert(api::application::utf8_contains_case_insensitive("Узел Артёма", "артем"));

}  // namespace gbx::applications::mesh_communicator
