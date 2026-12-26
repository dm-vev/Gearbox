/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiApplication
 * File:   InvocationClient.hpp
 *
 * Layer 2 application lifecycle, manifest, settings, and runtime API header for invocation client.
 * Primary types: InvocationRequestIdTag, InvocationOutcome, InvocationResult, InvocationTargetCandidate.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Application/Intent.hpp"
#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::application {

struct InvocationRequestIdTag {};
using InvocationRequestId = foundation::StrongId<InvocationRequestIdTag, std::uint64_t>;

inline constexpr std::string_view kInvocationServiceName = "gbx.app.invocation";
inline constexpr ipc::ProtocolId kInvocationProtocol =
    ipc::protocol_id_from_name(kInvocationServiceName);

enum class InvocationOutcome : std::uint8_t {
  Completed = 0U,
  CanceledByUser = 1U,
  RejectedByTarget = 2U,
  NoMatchingHandler = 3U,
};

// Move-only return payload from modal cross-app invocations (`async_invoke_for_result`),
// such as a modal file picker returning a chosen `storage::Path` AND/OR an attenuated read-only
// `storage::File` handle without requiring broad SD directory permissions in the caller!
class InvocationResult {
 public:
  static constexpr std::size_t kMaxResponderAppIdBytes = 31U;
  static constexpr std::size_t kMaxResultPayloadTextBytes = 255U;

  InvocationResult() noexcept = default;
  explicit InvocationResult(InvocationOutcome outcome_status) noexcept
      : outcome_(outcome_status) {}

  InvocationResult(const InvocationResult&) = delete;
  InvocationResult& operator=(const InvocationResult&) = delete;
  InvocationResult(InvocationResult&&) noexcept = default;
  InvocationResult& operator=(InvocationResult&&) noexcept = default;
  ~InvocationResult() noexcept = default;

  [[nodiscard]] static InvocationResult canceled(std::string_view responder_id = {}) noexcept {
    InvocationResult res{InvocationOutcome::CanceledByUser};
    (void)res.responder_app_id_.assign(responder_id);
    return res;
  }

  [[nodiscard]] static InvocationResult completed_with_path(
      const storage::Path& chosen_path,
      foundation::Optional<storage::File> read_only_file = foundation::kNullOpt,
      std::string_view responder_id = {}) noexcept {
    InvocationResult res{InvocationOutcome::Completed};
    (void)res.responder_app_id_.assign(responder_id);
    res.selected_path_.emplace(chosen_path);
    if (read_only_file.has_value()) {
      res.transferred_file_ = std::move(read_only_file).value();
    }
    return res;
  }

  [[nodiscard]] static InvocationResult completed_with_text(
      std::string_view result_utf8, std::string_view responder_id = {}) noexcept {
    InvocationResult res{InvocationOutcome::Completed};
    (void)res.responder_app_id_.assign(responder_id);
    (void)res.result_text_.assign(result_utf8);
    return res;
  }

  [[nodiscard]] InvocationOutcome outcome() const noexcept { return outcome_; }
  [[nodiscard]] bool is_completed() const noexcept {
    return outcome_ == InvocationOutcome::Completed;
  }
  [[nodiscard]] bool is_canceled() const noexcept {
    return outcome_ == InvocationOutcome::CanceledByUser;
  }

  [[nodiscard]] std::string_view responder_app_id() const noexcept {
    return responder_app_id_.view();
  }
  [[nodiscard]] const foundation::Optional<storage::Path>& selected_path() const noexcept {
    return selected_path_;
  }
  [[nodiscard]] std::string_view result_text() const noexcept { return result_text_.view(); }

  [[nodiscard]] bool has_transferred_file() const noexcept { return transferred_file_.is_open(); }
  [[nodiscard]] storage::File take_transferred_file() noexcept {
    return std::move(transferred_file_);
  }

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_u8(static_cast<std::uint8_t>(outcome_));
    (void)writer.write_string(responder_app_id_.view());
    (void)writer.write_bool(selected_path_.has_value());
    if (selected_path_.has_value()) {
      (void)writer.write_string(selected_path_.value().view());
    }
    (void)writer.write_string(result_text_.view());
    const bool has_file = transferred_file_.is_open();
    const foundation::Status flag_st = writer.write_bool(has_file);
    if (!flag_st.is_ok()) {
      return flag_st;
    }
    if (has_file) {
      const auto slot = writer.attach_handle_duplicate(
          transferred_file_.handle(), Intent::read_only_transfer_rights(),
          system::ObjectKind::OpenFile);
      if (!slot.has_value()) {
        return slot.error();
      }
      return writer.write_u16(slot.value());
    }
    return writer.status();
  }

  [[nodiscard]] static foundation::Expected<InvocationResult> decode(
      ipc::MessageReader& reader) noexcept {
    const auto raw_out = reader.read_u8();
    const auto resp_sv = reader.read_string(kMaxResponderAppIdBytes);
    const auto has_p = reader.read_bool();
    if (!raw_out.has_value() || !resp_sv.has_value() || !has_p.has_value() ||
        raw_out.value() > static_cast<std::uint8_t>(InvocationOutcome::NoMatchingHandler)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    InvocationResult out{static_cast<InvocationOutcome>(raw_out.value())};
    (void)out.responder_app_id_.assign(resp_sv.value());
    if (has_p.value()) {
      const auto path_sv = reader.read_string(storage::Path::kMaxPathBytes);
      if (!path_sv.has_value()) {
        return foundation::unexpected(path_sv.error());
      }
      const auto parsed = storage::Path::parse_normalized(path_sv.value());
      if (!parsed.has_value()) {
        return foundation::unexpected(parsed.error());
      }
      out.selected_path_.emplace(parsed.value());
    }

    const auto txt_sv = reader.read_string(kMaxResultPayloadTextBytes);
    const auto has_f = reader.read_bool();
    if (!txt_sv.has_value() || !has_f.has_value()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    (void)out.result_text_.assign(txt_sv.value());
    if (has_f.value()) {
      const auto slot = reader.read_u16();
      if (!slot.has_value()) {
        return foundation::unexpected(slot.error());
      }
      auto taken = reader.take_handle(slot.value(), system::ObjectKind::OpenFile,
                                      system::HandleRights{system::HandleRight::Read});
      if (!taken.has_value()) {
        return foundation::unexpected(taken.error());
      }
      out.transferred_file_ = storage::File::adopt(std::move(taken.value()));
    }
    return out;
  }

 private:
  InvocationOutcome outcome_{InvocationOutcome::CanceledByUser};
  foundation::StaticString<kMaxResponderAppIdBytes> responder_app_id_{};
  foundation::Optional<storage::Path> selected_path_{};
  foundation::StaticString<kMaxResultPayloadTextBytes> result_text_{};
  storage::File transferred_file_{};
};

// Candidate handler discovered during `IntentFilter` resolution (for "Open With..." dialogs).
struct InvocationTargetCandidate {
  foundation::StaticString<31U> app_id{};
  foundation::StaticString<39U> display_title_en{};
  foundation::StaticString<63U> display_title_ru{};
  std::uint16_t specificity_score{0U};

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    (void)writer.write_string(app_id.view());
    (void)writer.write_string(display_title_en.view());
    (void)writer.write_string(display_title_ru.view());
    return writer.write_u16(specificity_score);
  }

  [[nodiscard]] static foundation::Expected<InvocationTargetCandidate> decode(
      ipc::MessageReader& reader) noexcept {
    const auto id_sv = reader.read_string(31U);
    const auto en_sv = reader.read_string(39U);
    const auto ru_sv = reader.read_string(63U);
    const auto score = reader.read_u16();
    if (!id_sv.has_value() || !en_sv.has_value() || !ru_sv.has_value() || !score.has_value()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    InvocationTargetCandidate out{};
    (void)out.app_id.assign(id_sv.value());
    (void)out.display_title_en.assign(en_sv.value());
    (void)out.display_title_ru.assign(ru_sv.value());
    out.specificity_score = score.value();
    return out;
  }
};

// Move-only RAII client to the BlackBerry / Symbian cross-application Invocation Broker.
// All `async_*` methods suspend non-blockingly on `WaitSet` / `EventLoop` via `ipc::RpcClient`.
// Requires `ServiceCapability::IntentDispatch`.
class InvocationClient {
 public:
  static constexpr ipc::MethodOrdinal kMethodInvoke = 1U;
  static constexpr ipc::MethodOrdinal kMethodInvokeForResult = 2U;
  static constexpr ipc::MethodOrdinal kMethodQueryMatchingTargets = 3U;
  static constexpr std::size_t kMaxCandidatesPerRpcPage = 8U;

  InvocationClient() noexcept = default;
  explicit InvocationClient(system::DescriptorHandle broker_endpoint) noexcept
      : rpc_(std::move(broker_endpoint), kInvocationProtocol) {}
  explicit InvocationClient(ipc::RpcClient rpc_client) noexcept : rpc_(std::move(rpc_client)) {}

  InvocationClient(const InvocationClient&) = delete;
  InvocationClient& operator=(const InvocationClient&) = delete;
  InvocationClient(InvocationClient&&) noexcept = default;
  InvocationClient& operator=(InvocationClient&&) noexcept = default;
  ~InvocationClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<InvocationClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<InvocationClient>> async_connect(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto dir = ipc::ServiceDirectory::connect(foundation::Deadline::immediate());
    if (!dir.has_value()) {
      co_return foundation::unexpected(dir.error());
    }
    auto endpoint_res = co_await dir.value().async_connect_service(
        kInvocationServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!endpoint_res.has_value()) {
      co_return foundation::unexpected(endpoint_res.error());
    }
    co_return InvocationClient{std::move(endpoint_res).value()};
  }

  [[nodiscard]] static InvocationClient adopt(system::DescriptorHandle broker_endpoint) noexcept {
    return InvocationClient{std::move(broker_endpoint)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  // Dispatches a fire-and-switch `Intent` (launching or waking the highest-scoring target app).
  [[nodiscard]] foundation::Expected<InvocationRequestId> invoke(
      const Intent& request_intent,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<InvocationRequestId>> async_invoke(
      Intent request_intent, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    ipc::InlineMessageWriter<2048U> req{};
    const foundation::Status enc_st = request_intent.encode(req);
    if (!enc_st.is_ok()) {
      co_return foundation::unexpected(enc_st);
    }

    ipc::InlineMessageReceiveBuffer<64U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status call_st =
        co_await rpc_.async_call(kMethodInvoke, req, rep, deadline, executor);
    if (!call_st.is_ok()) {
      co_return foundation::unexpected(call_st);
    }
    const auto raw_id = rep.read_u64();
    if (!raw_id.has_value()) {
      co_return foundation::unexpected(raw_id.error());
    }
    co_return InvocationRequestId{raw_id.value()};
  }

  // Modal request-response invocation (e.g. `Intent::pick_file`) suspending the calling coroutine
  // non-blockingly on `WaitSet` while the user interacts with the target picker app and resuming
  // with `InvocationResult` (including any attenuated read-only `storage::File` handle).
  [[nodiscard]] foundation::Expected<InvocationResult> invoke_for_result(
      const Intent& modal_intent,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<InvocationResult>> async_invoke_for_result(
      Intent modal_intent, coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    ipc::InlineMessageWriter<2048U> req{};
    const foundation::Status enc_st = modal_intent.encode(req);
    if (!enc_st.is_ok()) {
      co_return foundation::unexpected(enc_st);
    }

    ipc::InlineMessageReceiveBuffer<1024U> rep_buf{};
    ipc::MessageReader rep = rep_buf.prepare_reader();
    const foundation::Status call_st =
        co_await rpc_.async_call(kMethodInvokeForResult, req, rep, deadline, executor);
    if (!call_st.is_ok()) {
      co_return foundation::unexpected(call_st);
    }
    co_return InvocationResult::decode(rep);
  }

  // Queries all installed `.gbx` applications whose `IntentFilter`s match `query_intent`.
  [[nodiscard]] foundation::Expected<std::size_t> query_matching_targets(
      const Intent& query_intent,
      std::span<InvocationTargetCandidate> out_candidates) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_query_matching_targets(
      Intent query_intent, std::span<InvocationTargetCandidate> out_candidates,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (out_candidates.empty()) {
      co_return std::size_t{0U};
    }

    std::size_t total_written = 0U;
    std::uint16_t start_offset = 0U;
    const Intent metadata_intent = query_intent.clone_metadata_only();

    while (total_written < out_candidates.size()) {
      const std::size_t remaining = out_candidates.size() - total_written;
      const auto page_limit = static_cast<std::uint16_t>(
          (remaining < kMaxCandidatesPerRpcPage) ? remaining : kMaxCandidatesPerRpcPage);

      ipc::InlineMessageWriter<2048U> req{};
      (void)req.write_u16(start_offset);
      (void)req.write_u16(page_limit);
      const foundation::Status enc_st = metadata_intent.encode(req);
      if (!enc_st.is_ok()) {
        co_return foundation::unexpected(enc_st);
      }

      ipc::InlineMessageReceiveBuffer<1536U> rep_buf{};
      ipc::MessageReader rep = rep_buf.prepare_reader();
      const foundation::Status call_st =
          co_await rpc_.async_call(kMethodQueryMatchingTargets, req, rep, deadline, executor);
      if (!call_st.is_ok()) {
        co_return foundation::unexpected(call_st);
      }

      const auto page_count = rep.read_u16();
      const auto has_more = rep.read_bool();
      if (!page_count.has_value() || !has_more.has_value() || page_count.value() > page_limit) {
        co_return foundation::unexpected(
            foundation::Status{foundation::StatusCode::MalformedPayload});
      }
      for (std::uint16_t idx = 0U; idx < page_count.value(); ++idx) {
        auto cand = InvocationTargetCandidate::decode(rep);
        if (!cand.has_value()) {
          co_return foundation::unexpected(cand.error());
        }
        out_candidates[total_written++] = cand.value();
      }
      if (!has_more.value() || page_count.value() == 0U) {
        break;
      }
      start_offset = static_cast<std::uint16_t>(start_offset + page_count.value());
    }
    co_return total_written;
  }

 private:
  ipc::RpcClient rpc_{};
};

}  // namespace gbx::api::application
