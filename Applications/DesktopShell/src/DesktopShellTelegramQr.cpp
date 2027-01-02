/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellTelegramQr.cpp
 *
 * Telegram QR login screen (`tg://login?token=...`) and 2FA password prompt.
 * Renders a crisp black-on-white ISO/IEC 18004 QR code on the 320x240 display
 * using `api::graphics::QrCodeEncoder` so the user can scan it directly from
 * Telegram -> Settings -> Devices -> Link Desktop Device.
 */

#include "DesktopShellTelegramState.hpp"

#include <algorithm>
#include <array>

#include "gbx/Api/Graphics/E72Renderer.hpp"
#include "gbx/Api/Graphics/QrCodeEncoder.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views::telegram_detail
{
namespace
{

using api::graphics::QrCodeEncoder;
using api::graphics::QrMatrix;
using api::graphics::Rgb565Canvas;
using namespace api::graphics::e72;
using namespace api::user_interface::tree;

QrMatrix g_qrMatrix{};
PixelViewportCallback g_qrCb{};

void DrawQrPanel(const void*, Rgb565Canvas& canvas, std::int32_t x, std::int32_t y, std::int32_t w,
                 std::int32_t h) noexcept
{
    E72Renderer::FillRect(canvas, x, y, w, h, E72Renderer::C565(0xF79EU));
    if (g_qrMatrix.Empty())
    {
        return;
    }
    const std::int32_t totalMods = static_cast<std::int32_t>(g_qrMatrix.Size()) + 6; // quiet=3
    const std::int32_t scale = std::clamp<std::int32_t>((std::min(w, h) - 8) / totalMods, 2, 5);
    const std::int32_t drawPx = totalMods * scale;
    const std::int32_t ox = x + ((w - drawPx) / 2);
    const std::int32_t oy = y + ((h - drawPx) / 2);
    QrCodeEncoder::Draw(canvas, g_qrMatrix, ox, oy, scale, 3);
}

void AddQrLabel(UiBuilder& b, NodeId p, std::int16_t h, std::string_view text, E72FontFace f,
                std::uint16_t col = 0U) noexcept
{
    const NodeId id = b.AddNode(p, UiNodeKind::Label, h, UiSizeMode::Fixed);
    if (id != kInvalidNode)
    {
        auto& n = b.Tree().Node(id);
        n.font = f;
        n.flags |= kFlagDarkBg;
        n.customColor = col;
        b.SetTexts(id, text);
    }
}

void BuildOfflineCard(const DesktopShell& sh, UiBuilder& b, NodeId paper) noexcept
{
    AddQrLabel(b, paper, 24, sh.Tr("Telegram QR Login", "Вход Telegram по QR"),
               E72FontFace::Bold14);
    AddQrLabel(b, paper, 20, sh.Tr("Bridge is offline", "CompanionBridge офлайн"),
               E72FontFace::Title16, 0xC800U);
    AddQrLabel(b, paper, 20,
               sh.Tr("Open Settings -> Wi-Fi -> Bridge", "Настройки -> Wi-Fi -> Bridge"),
               E72FontFace::Small13, 0x52AAU);
    AddQrLabel(b, paper, 20, sh.Tr("Enter: Open Wi-Fi / Bridge", "Enter: открыть Wi-Fi / Bridge"),
               E72FontFace::Bold14, 0x035EU);
}

void BuildTwoFaCard(const DesktopShell& sh, const TelegramViewState& st,
                    const LiveTelegramAuthStatus& auth, UiBuilder& b, NodeId paper) noexcept
{
    AddQrLabel(b, paper, 22, sh.Tr("Telegram 2FA Password", "Пароль 2FA Telegram"),
               E72FontFace::Bold14);
    AddQrLabel(b, paper, 18,
               auth.errorText.empty() ? sh.Tr("Enter cloud password:", "Введите облачный пароль:")
                                      : auth.errorText.view(),
               E72FontFace::Small13, auth.errorText.empty() ? 0x52AAU : 0xC800U);
    std::array<char, 40U> mask{};
    foundation::BufferWriter mw{mask};
    for (std::size_t i = 0U; i < std::min<std::size_t>(st.twoFaLen, 20U); ++i)
    {
        mw.write("*");
    }
    AddSymbianInput(b, paper, mw.view(), "Password...", true);
    AddQrLabel(b, paper, 18,
               sh.Tr("Enter: Submit · Back: Cancel", "Enter: отправить · Back: отмена"),
               E72FontFace::Small13, 0x52AAU);
}

} // namespace

void BuildTelegramQrNodes(const DesktopShell& sh, const TelegramViewState& st, UiBuilder& b,
                          NodeId body) noexcept
{
    const auto* ctx = sh.LiveContext();
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    auto& pn = b.Tree().Node(paper);
    pn.padX = 8;
    pn.padY = 8;
    pn.gap = 4;

    if (ctx == nullptr || !ctx->bridgeStatus.bridgeConnected)
    {
        BuildOfflineCard(sh, b, paper);
        return;
    }
    const auto& auth = ctx->telegramAuth;
    if (auth.state == TelegramAuthState::TwoFaRequired)
    {
        BuildTwoFaCard(sh, st, auth, b, paper);
        return;
    }
    if (auth.state == TelegramAuthState::QrPending && !auth.qrUrl.empty() &&
        QrCodeEncoder::Encode(auth.qrUrl.view(), g_qrMatrix))
    {
        g_qrCb = {&DrawQrPanel, nullptr};
        const NodeId vp = b.AddAbsolute(body, UiNodeKind::PixelViewport, 6, 30, 166, 166);
        if (vp != kInvalidNode)
        {
            b.Tree().Node(vp).flags |= kFlagAccent;
            b.Tree().Node(vp).userData = &g_qrCb;
        }
        const NodeId side = b.AddAbsolute(body, UiNodeKind::VStack, 178, 38, 138, 152);
        b.Tree().Node(side).gap = 5;
        AddQrLabel(b, side, 20, sh.Tr("Scan in Telegram", "Сканируйте QR"), E72FontFace::Bold14);
        AddQrLabel(b, side, 16, sh.Tr("Settings > Devices", "Настройки > Устр."),
                   E72FontFace::Small13, 0x52AAU);
        AddQrLabel(b, side, 16, sh.Tr("> Link Desktop", "> Подкл. устр."), E72FontFace::Small13,
                   0x52AAU);
        AddQrLabel(b, side, 16, sh.Tr("Waiting for scan...", "Жду сканирования..."),
                   E72FontFace::Small13, 0x035EU);
        AddQrLabel(b, side, 16, sh.Tr("Enter: Refresh QR", "Enter: новый QR"), E72FontFace::Small13,
                   0x52AAU);
        AddQrLabel(b, side, 16, sh.Tr("Back: Exit", "Back: выход"), E72FontFace::Small13, 0x52AAU);
        return;
    }
    AddQrLabel(b, paper, 24, sh.Tr("Telegram QR Login", "Вход Telegram по QR"),
               E72FontFace::Bold14);
    AddQrLabel(b, paper, 20,
               auth.errorText.empty() ? sh.Tr("Ready to link account", "Готово к привязке")
                                      : auth.errorText.view(),
               E72FontFace::Title16, auth.errorText.empty() ? 0x52AAU : 0xC800U);
    AddQrLabel(b, paper, 20, sh.Tr("Enter: Show QR code", "Enter: показать QR"),
               E72FontFace::Bold14, 0x035EU);
}

bool HandleTelegramQrInput(DesktopShell& sh, TelegramViewState& st, const ShellInputEvent& ev,
                           std::uint64_t nowMs) noexcept
{
    auto* ctx = sh.LiveContext();
    const auto k = ev.key;
    if (k == ShellKey::Back)
    {
        st.qrMode = false;
        st.twoFaLen = 0U;
        st.twoFaPass[0U] = '\0';
        return true;
    }
    if (ctx == nullptr || !ctx->bridgeStatus.bridgeConnected)
    {
        if (k == ShellKey::Enter)
        {
            sh.OpenApp(ActiveAppId::Profiles, nowMs);
            sh.SetActiveSubTab(4U);
        }
        return true;
    }
    if (ctx->telegramAuth.state == TelegramAuthState::TwoFaRequired)
    {
        if (!EditLineInput(st.twoFaPass.data(), st.twoFaPass.size(), st.twoFaLen, ev) &&
            k == ShellKey::Enter && st.twoFaLen > 0U && ctx->telegramAuthAction != nullptr)
        {
            (void)ctx->telegramAuthAction(ctx->hostCtx, 3U, {st.twoFaPass.data(), st.twoFaLen});
            st.twoFaLen = 0U;
            st.twoFaPass[0U] = '\0';
        }
        return true;
    }
    if (k == ShellKey::Enter && ctx->telegramAuthAction != nullptr)
    {
        (void)ctx->telegramAuthAction(ctx->hostCtx, 1U, {});
    }
    return true;
}

} // namespace gbx::apps::desktop_shell::views::telegram_detail
