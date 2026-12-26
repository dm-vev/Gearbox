/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   AiClient.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for ai client.
 * Primary types: AiClient.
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

#include "gbx/Api/Companion/AiCompletionStream.hpp"
#include "gbx/Api/Companion/AiConversation.hpp"
#include "gbx/Api/Companion/AiModelInfo.hpp"
#include "gbx/Api/Companion/OfflineOutboxRecord.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::companion {

// Multi-provider AI assistant client supporting OpenAI, Anthropic, Gemini, and self-hosted LAN
// Ollama / OpenAI-compatible models via `gearbox-bridge` or direct HTTP/HTTPS, persisting every
// thread as a plain UTF-8 Markdown file under `/sd/notes/ai_chats/*.md`, and supporting offline
// prompt queuing on `/sd/sys/outbox/`.
class AiClient {
 public:
  static constexpr std::string_view kServiceName = "gbx.companion.ai_assistant";

  AiClient() noexcept = default;
  explicit AiClient(ipc::RpcClient rpc_connection) noexcept
      : rpc_(std::move(rpc_connection)) {}

  AiClient(const AiClient&) = delete;
  AiClient& operator=(const AiClient&) = delete;
  AiClient(AiClient&&) noexcept = default;
  AiClient& operator=(AiClient&&) noexcept = default;
  ~AiClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<AiClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<AiClient>> async_connect(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<AiClient>> async_connect(
      const ipc::ServiceDirectory& directory,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto ep = co_await directory.async_connect_service(
        kServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!ep.has_value()) {
      co_return foundation::unexpected(ep.error());
    }
    co_return AiClient{
        ipc::RpcClient{std::move(ep.value()), ipc::protocol_id_from_name(kServiceName)}};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  [[nodiscard]] foundation::Expected<std::size_t> list_models(
      std::span<AiModelInfo> out_models,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Registers or updates a model catalog entry (including custom LAN Ollama / OpenAI-compatible
  // `endpoint_url` definitions) and optionally selects it as the active default model.
  [[nodiscard]] foundation::Status upsert_model(
      const AiModelInfo& model_info,
      bool make_default = false,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_upsert_model(
      AiModelInfo model_info,
      bool make_default = false,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Removes a user-configured model entry from the persistent AI model catalog.
  [[nodiscard]] foundation::Status remove_model(
      std::string_view model_id,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_remove_model(
      std::string_view model_id,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status set_default_model(
      std::string_view model_id,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<AiModelInfo> query_default_model(
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<AiConversation> create_conversation(
      std::string_view title,
      std::string_view model_id = "",
      std::string_view system_prompt = "",
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<AiConversation> get_conversation(
      AiConversationId conversation_id,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<AiConversation>> async_get_conversation(
      AiConversationId conversation_id,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> list_conversations(
      std::span<AiConversation> out_conversations,
      std::size_t offset = 0U,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Deletes a conversation entry from the index and optionally removes its `/sd/notes/ai_chats/*.md`
  // transcript file and any unsent `PendingOnSd` outbox prompt bound to `conversation_id`.
  [[nodiscard]] foundation::Status delete_conversation(
      AiConversationId conversation_id,
      bool remove_markdown_file_on_sd = true,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_delete_conversation(
      AiConversationId conversation_id,
      bool remove_markdown_file_on_sd = true,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<storage::File> open_conversation_markdown_stream(
      const AiConversation& conversation) const noexcept {
    if (!conversation.is_persisted_on_sd()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
    }
    return storage::File::open(conversation.markdown_sd_path, storage::OpenOptions::read_only());
  }

  // Starts an interactive Wi-Fi burst token-streaming completion session.
  [[nodiscard]] foundation::Expected<AiCompletionStream> start_streaming_prompt(
      AiConversationId conversation_id,
      std::string_view utf8_prompt,
      std::string_view override_model_id = "",
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<AiCompletionStream>>
  async_start_streaming_prompt(
      AiConversationId conversation_id,
      std::string_view utf8_prompt,
      std::string_view override_model_id = "",
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Appends the user's question to the Markdown chat file and queues an `OutboxDomain::AiPrompt`
  // record onto `/sd/sys/outbox/` so `gearbox-bridge` fulfills it automatically on the next Wi-Fi sync!
  [[nodiscard]] foundation::Expected<OfflineOutboxRecord> queue_offline_prompt(
      AiConversationId conversation_id,
      std::string_view utf8_prompt,
      std::string_view override_model_id = "",
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<OfflineOutboxRecord>>
  async_queue_offline_prompt(
      AiConversationId conversation_id,
      std::string_view utf8_prompt,
      std::string_view override_model_id = "",
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Exports a clean copy of the conversation thread into `/sd/notes/` (atomic file commit).
  [[nodiscard]] foundation::Status export_conversation_to_notes(
      AiConversationId conversation_id,
      const storage::Path& destination_note_md_path,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

 private:
  ipc::RpcClient rpc_{};
};

}  // namespace gbx::api::companion
