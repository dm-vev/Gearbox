/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckBridgeControlParse.hpp
 *
 * Compact zero-heap JSON extractor for CompanionBridge `OutboxAck` Telegram
 * QR authentication responses (`tg_auth_status`, `tg_qr_start`, `tg_qr_poll`,
 * `tg_qr_2fa`, `tg_logout`) and control request builder.
 */

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/DesktopShell/DesktopShellLiveContext.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::system_image::detail
{

[[nodiscard]] inline std::string_view ExtractJsonString(std::string_view json,
                                                        std::string_view key) noexcept
{
    const std::size_t kPos = json.find(key);
    if (kPos == std::string_view::npos)
    {
        return {};
    }
    const std::size_t colon = json.find(':', kPos + key.size());
    if (colon == std::string_view::npos)
    {
        return {};
    }
    const std::size_t q0 = json.find('"', colon + 1U);
    if (q0 == std::string_view::npos)
    {
        return {};
    }
    const std::size_t q1 = json.find('"', q0 + 1U);
    if (q1 == std::string_view::npos || q1 <= q0)
    {
        return {};
    }
    return json.substr(q0 + 1U, q1 - q0 - 1U);
}

[[nodiscard]] inline std::uint64_t ExtractJsonU64(std::string_view json,
                                                  std::string_view key) noexcept
{
    const std::size_t kPos = json.find(key);
    if (kPos == std::string_view::npos)
    {
        return 0ULL;
    }
    std::size_t pos = json.find(':', kPos + key.size());
    if (pos == std::string_view::npos)
    {
        return 0ULL;
    }
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t'))
    {
        ++pos;
    }
    std::uint64_t val = 0ULL;
    while (pos < json.size() && json[pos] >= '0' && json[pos] <= '9')
    {
        val = (val * 10ULL) + static_cast<std::uint64_t>(json[pos] - '0');
        ++pos;
    }
    return val;
}

/// @brief Updates `outAuth` from a JSON `OutboxAck` payload; returns true if newly authorized.
[[nodiscard]] inline bool
ParseTelegramAuthAck(std::span<const std::uint8_t> payload,
                     apps::desktop_shell::LiveTelegramAuthStatus& outAuth,
                     bool& outMatched) noexcept
{
    using State = apps::desktop_shell::TelegramAuthState;
    outMatched = false;
    if (payload.empty() || payload[0] != '{')
    {
        return false;
    }
    const std::string_view json{reinterpret_cast<const char*>(payload.data()), payload.size()};
    const std::string_view op = ExtractJsonString(json, "\"op\"");
    if (op != "tg_auth_status" && op != "tg_qr_start" && op != "tg_qr_poll" && op != "tg_qr_2fa" &&
        op != "tg_logout")
    {
        return false;
    }
    outMatched = true;
    const State prev = outAuth.state;
    const std::string_view st = ExtractJsonString(json, "\"state\"");
    if (st == "authorized")
    {
        outAuth.state = State::Authorized;
    }
    else if (st == "qr_pending")
    {
        outAuth.state = State::QrPending;
    }
    else if (st == "2fa_required")
    {
        outAuth.state = State::TwoFaRequired;
    }
    else if (st == "unauthenticated")
    {
        outAuth.state = State::Unauthenticated;
    }
    else if (st == "error")
    {
        outAuth.state = State::Error;
    }
    const std::string_view qr = ExtractJsonString(json, "\"qr_url\"");
    if (!qr.empty())
    {
        (void)outAuth.qrUrl.assign(qr);
    }
    else if (outAuth.state != State::QrPending)
    {
        outAuth.qrUrl.clear();
    }
    const std::string_view acct = ExtractJsonString(json, "\"account\"");
    (void)outAuth.accountLabel.assign(acct);
    const std::string_view err = ExtractJsonString(json, "\"error\"");
    (void)outAuth.errorText.assign(err);
    outAuth.expiresAtSec = ExtractJsonU64(json, "\"expires_at\"");
    ++outAuth.authVersion;
    return (prev != State::Authorized && outAuth.state == State::Authorized);
}

[[nodiscard]] inline std::string_view BuildTelegramAuthRequest(std::uint8_t action,
                                                               std::string_view arg,
                                                               std::span<char> out) noexcept
{
    if (action == 0U)
        return "{\"op\":\"tg_auth_status\"}";
    if (action == 1U)
        return "{\"op\":\"tg_qr_start\"}";
    if (action == 2U)
        return "{\"op\":\"tg_qr_poll\"}";
    if (action == 4U)
        return "{\"op\":\"tg_logout\"}";
    if (action != 3U)
        return {};
    foundation::BufferWriter bw{out};
    bw.write("{\"op\":\"tg_qr_2fa\",\"password\":\"");
    for (const char ch : arg)
    {
        if (ch == '"' || ch == '\\')
        {
            bw.write_char('\\');
        }
        if (static_cast<unsigned char>(ch) >= 0x20U)
        {
            bw.write_char(ch);
        }
    }
    bw.write("\"}");
    return bw.view();
}

} // namespace gbx::system_image::detail
