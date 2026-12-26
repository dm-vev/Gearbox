/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   AiModelInfo.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for ai model info.
 * Primary types: AiGatewayRoute, AiModelInfo.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Companion/BridgeEndpointConfig.hpp"
#include "gbx/Api/Security/KeyStoreClient.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::companion {

enum class AiGatewayRoute : std::uint8_t {
  ViaCompanionBridge = 0,
  DirectProviderHttps = 1,
};

// Multi-provider LLM catalog entry (`"OpenAI"`, `"Anthropic"`, `"Gemini"`, `"LocalOllama"`, etc.)
// routable either through the unified `gearbox-bridge` gateway or directly over Wi-Fi HTTP/HTTPS
// (including custom `endpoint_url` overrides for LAN Ollama / vLLM / llama.cpp OpenAI-compatible
// servers with optional or keyless authentication).
struct AiModelInfo {
  static constexpr std::size_t kMaxProviderNameBytes = 31U;
  static constexpr std::size_t kMaxModelIdBytes = 63U;
  static constexpr std::size_t kMaxDisplayLabelBytes = 63U;
  static constexpr std::size_t kMaxEndpointUrlBytes = 191U;

  foundation::StaticString<kMaxProviderNameBytes> provider_name{};
  foundation::StaticString<kMaxModelIdBytes> model_id{};
  foundation::StaticString<kMaxDisplayLabelBytes> display_label{};
  foundation::StaticString<kMaxEndpointUrlBytes> endpoint_url{};
  std::uint32_t context_window_tokens{128'000U};
  std::uint32_t max_output_tokens{8'192U};
  bool supports_reasoning{false};
  bool supports_web_grounding{false};
  bool requires_api_key{true};
  AiGatewayRoute via_bridge_or_direct{AiGatewayRoute::ViaCompanionBridge};
  security::KeySlotId direct_api_key_slot{};

  // Builder for direct LAN Ollama / self-hosted OpenAI-compatible endpoints (e.g.
  // `"http://192.168.1.50:11434/v1/chat/completions"`), allowing keyless LAN inference when
  // `optional_api_key_slot` is invalid.
  [[nodiscard]] static AiModelInfo make_direct_lan_endpoint(
      std::string_view provider,
      std::string_view model_identifier,
      std::string_view custom_endpoint_url,
      std::string_view label = {},
      security::KeySlotId optional_api_key_slot = {}) noexcept {
    AiModelInfo info{};
    (void)info.provider_name.assign(provider);
    (void)info.model_id.assign(model_identifier);
    (void)info.display_label.assign(label);
    (void)info.endpoint_url.assign(custom_endpoint_url);
    info.via_bridge_or_direct = AiGatewayRoute::DirectProviderHttps;
    info.direct_api_key_slot = optional_api_key_slot;
    info.requires_api_key = optional_api_key_slot.is_valid();
    return info;
  }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (provider_name.empty() || model_id.empty() || context_window_tokens == 0U ||
        max_output_tokens == 0U) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (!endpoint_url.empty() && !endpoint_url.starts_with("https://") &&
        !endpoint_url.starts_with("http://")) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (via_bridge_or_direct == AiGatewayRoute::DirectProviderHttps) {
      if (requires_api_key && !direct_api_key_slot.is_valid()) {
        return foundation::StatusCode::KeyNotFound;
      }
      if (!requires_api_key && endpoint_url.empty()) {
        return foundation::StatusCode::InvalidArgument;
      }
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] bool is_valid() const noexcept { return validate().is_ok(); }

  [[nodiscard]] bool has_custom_endpoint_url() const noexcept { return !endpoint_url.empty(); }

  [[nodiscard]] std::string_view effective_label() const noexcept {
    return !display_label.empty() ? display_label.view() : model_id.view();
  }
};

}  // namespace gbx::api::companion
