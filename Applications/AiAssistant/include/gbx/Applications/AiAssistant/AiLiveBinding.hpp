/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: AiAssistant
 * File:   AiLiveBinding.hpp
 *
 * Live Companion AI gateway dispatch, `/sd/cache/ai.ckpt`, and `/sd/outbox/`
 * prompt queue persistence binding for `AiSessionModel`, plus conversation
 * turn scrolling navigation.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Zero static mutable `.bss`/`.data`; caller supplies checkpoint spans.
 *
 * Concurrency:
 *   - Single-threaded app-loop ownership.
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/AiAssistant/AiSessionModel.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::ai_assistant
{

/// @brief Portable AI completion proxy + SD cache/outbox port.
class IAiLivePort
{
public:
    virtual ~IAiLivePort() noexcept = default;

    [[nodiscard]] virtual foundation::Status
    DispatchPrompt(std::uint32_t promptId, AiModelPreset preset,
                   std::string_view promptText) noexcept = 0;

    [[nodiscard]] virtual foundation::Status QueueOfflinePrompt(std::uint32_t promptId,
                                                                std::string_view text) noexcept = 0;

    [[nodiscard]] virtual foundation::Status
    WriteCache(std::string_view path, std::span<const std::uint8_t> data) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ReadCache(std::string_view path, std::span<std::uint8_t> outData) noexcept = 0;
};

/// @brief Connects `AiSessionModel` to live gateway dispatch, SD cache/outbox, and scrolling.
class AiLiveBinding
{
public:
    static constexpr std::string_view kCachePath = "/sd/cache/ai.ckpt";

    AiLiveBinding(AiSessionModel& model, IAiLivePort& port) noexcept
        : m_model(model)
        , m_port(port)
    {
    }

    /// @brief Submits a prompt online or persists it to `/sd/outbox/` when offline.
    [[nodiscard]] foundation::Expected<PromptSubmitResult>
    SubmitPrompt(std::string_view prompt, std::uint64_t nowMs) noexcept
    {
        if (m_model.AwaitingReply() || m_model.QueuedPromptCount())
            return foundation::unexpected(foundation::Status{foundation::StatusCode::Busy});
        auto res = m_model.PreviewPrompt(prompt);
        if (!res.has_value())
        {
            return res;
        }
        const auto st = res->queuedOffline
                            ? m_port.QueueOfflinePrompt(res->id, prompt)
                            : m_port.DispatchPrompt(res->id, m_model.GetModelPreset(), prompt);
        if (!st.is_ok())
        {
            return foundation::unexpected(st);
        }
        m_model.SetAwaitingReply(true);
        return m_model.SubmitUserPrompt(prompt, nowMs);
    }

    [[nodiscard]] foundation::Status SaveState(std::span<std::uint8_t> envScratch) noexcept
    {
        const auto n = m_model.SaveCheckpoint(envScratch);
        if (!n.has_value())
        {
            return n.error();
        }
        return m_port.WriteCache(kCachePath,
                                 envScratch.subspan(0U, std::min(n.value(), envScratch.size())));
    }

    [[nodiscard]] foundation::Status LoadState(std::span<std::uint8_t> envScratch) noexcept
    {
        const auto n = m_port.ReadCache(kCachePath, envScratch);
        if (!n.has_value())
        {
            return n.error();
        }
        return m_model.RestoreCheckpoint(
            envScratch.subspan(0U, std::min(n.value(), envScratch.size())));
    }

    void ScrollTurns(std::int32_t delta) noexcept
    {
        const std::size_t n = m_model.TurnCount();
        m_turnCursor = (n == 0U) ? 0U
                                 : static_cast<std::size_t>(std::clamp<std::int64_t>(
                                       static_cast<std::int64_t>(m_turnCursor) + delta, 0,
                                       static_cast<std::int64_t>(n - 1U)));
    }

    [[nodiscard]] AiSessionModel& Model() noexcept { return m_model; }
    [[nodiscard]] const AiSessionModel& Model() const noexcept { return m_model; }
    [[nodiscard]] std::size_t TurnCursor() const noexcept { return m_turnCursor; }

private:
    AiSessionModel& m_model;
    IAiLivePort& m_port;
    std::size_t m_turnCursor{0U};
};

} // namespace gbx::apps::ai_assistant
