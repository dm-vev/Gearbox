/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellTelegramState.hpp
 *
 * Internal state and shared helpers for DesktopShell's Telegram messenger view.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/TelegramCommunicator/TelegramChatController.hpp"

namespace gbx::apps::desktop_shell::views::telegram_detail
{

namespace tg = telegram_communicator;

inline constexpr std::size_t kPageRows = 4U;

inline constexpr std::array<std::string_view, 7U> kTgOptions{
    "Reply", "QR Login", "Voice note", "Attach from SD", "Mute chat", "Contact info", "Delete chat",
};

struct TelegramViewState
{
    tg::TelegramChatController ctrl{};
    std::uint8_t tab{0U};
    std::uint8_t searchTab{0U};
    bool inThread{false};
    bool searchMode{false};
    bool optionsOpen{false};
    bool qrMode{false};
    std::size_t optionsCursor{0U};
    std::size_t inputLen{0U};
    std::size_t searchLen{0U};
    std::size_t twoFaLen{0U};
    std::size_t threadScroll{0U};
    std::array<char, 96U> input{};
    std::array<char, 40U> searchQuery{};
    std::array<char, 40U> twoFaPass{};
};

void BuildTelegramQrNodes(const DesktopShell& sh, const TelegramViewState& st, UiBuilder& b,
                          NodeId body) noexcept;
bool HandleTelegramQrInput(DesktopShell& sh, TelegramViewState& st, const ShellInputEvent& ev,
                           std::uint64_t nowMs) noexcept;

[[nodiscard]] inline std::size_t CollectDialogs(const tg::TelegramChatController& c,
                                                std::span<const tg::TelegramDialog*> out) noexcept
{
    const std::uint16_t folder = c.ActiveFolderId();
    std::size_t count = 0U;
    for (int pass = 0; pass < 2; ++pass)
    {
        for (std::size_t i = 0U; i < c.DialogCount() && count < out.size(); ++i)
        {
            if (const auto* d = c.DialogAt(i);
                d != nullptr && d->pinned == (pass == 0) && (folder == 0U || d->folderId == folder))
            {
                out[count++] = d;
            }
        }
    }
    return count;
}

[[nodiscard]] inline std::size_t
CollectThreadMessages(const tg::TelegramChatController& c, std::int64_t dialogId,
                      std::span<const tg::TelegramMessage*> out) noexcept
{
    std::size_t count = 0U;
    for (std::size_t i = 0U; i < c.MessageCount() && count < out.size(); ++i)
    {
        if (const auto* m = c.MessageAt(i); m != nullptr && m->dialogId == dialogId)
        {
            out[count++] = m;
        }
    }
    return count;
}

} // namespace gbx::apps::desktop_shell::views::telegram_detail
