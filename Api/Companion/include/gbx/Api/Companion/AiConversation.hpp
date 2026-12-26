/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   AiConversation.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for ai conversation.
 * Primary types: AiConversationIdTag, MessageRole, AiConversation.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Companion/AiModelInfo.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/StrongId.hpp"

namespace gbx::api::companion {

struct AiConversationIdTag {};
using AiConversationId = foundation::StrongId<AiConversationIdTag, std::uint64_t>;

enum class MessageRole : std::uint8_t {
  System = 0,
  User = 1,
  Assistant = 2,
};

[[nodiscard]] constexpr std::string_view ai_message_role_heading(MessageRole role) noexcept {
  switch (role) {
    case MessageRole::System:
      return "## System";
    case MessageRole::User:
      return "## User";
    case MessageRole::Assistant:
      return "## Assistant";
  }
  return "## Turn";
}

// Summary of an SD-persisted Markdown AI chat thread (`/sd/notes/ai_chats/*.md`), stored in open
// human-readable UTF-8 Markdown so threads remain accessible offline in the Notes app & File Manager.
struct AiConversation {
  static constexpr std::string_view kDefaultChatsDirectory = "/sd/notes/ai_chats";
  static constexpr std::size_t kMaxTitleBytes = 95U;
  static constexpr std::size_t kMaxSystemPromptBytes = 255U;

  AiConversationId conversation_id{};
  foundation::StaticString<kMaxTitleBytes> title{};
  foundation::StaticString<AiModelInfo::kMaxModelIdBytes> active_model_id{};
  foundation::StaticString<kMaxSystemPromptBytes> system_prompt{};
  storage::Path markdown_sd_path{};
  system::UtcTimestamp created_utc{};
  system::UtcTimestamp last_updated_utc{};
  std::uint32_t turn_count{0U};
  std::uint64_t total_tokens_used{0ULL};
  bool has_queued_offline_prompt{false};

  [[nodiscard]] bool is_persisted_on_sd() const noexcept { return !markdown_sd_path.empty(); }
};

}  // namespace gbx::api::companion
