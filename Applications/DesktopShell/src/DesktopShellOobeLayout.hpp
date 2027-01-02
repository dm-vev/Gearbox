// Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
// Layer 4 — World1 Applications / GbxApplications (DesktopShell)
// DesktopShellOobeLayout.hpp — Layout & dialog chrome for Setup Wizard.
#pragma once

#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace gbx::apps::desktop_shell::oobe_ui
{

using R = api::graphics::e72::E72Renderer;
using F = api::graphics::e72::E72FontFace;
using I = api::graphics::e72::E72IconId;
using sv = std::string_view;

inline constexpr std::array<int, 6> kRows{2, 4, 3, 2, 4, 6};
inline constexpr int kMaxVis = 4;
inline constexpr auto kInk = R::C565(0x1906U);
inline constexpr auto kBlue = R::C565(0x0359U);
inline constexpr auto kSilver = R::C565(0x8C51U);
inline constexpr auto kWhite = R::C565(0xFFFFU);
inline constexpr auto kGreen = R::C565(0x2C65U);

struct Layout
{
    int step{};
    int cur{};
    int nets{};
    int total{kRows[step] + nets};
    int vis{std::min(total, kMaxVis)};
    int scroll{(total > kMaxVis) ? std::clamp(cur - (kMaxVis - 1), 0, total - kMaxVis) : 0};
    int h{(vis <= 2) ? 38 : ((vis == 3) ? 34 : 30)};
    int top{67 + (140 - vis * h) / 2};
    bool hasBar{total > kMaxVis};
    int rowW{hasBar ? 278 : 288};
};

inline void DrawDialog(api::graphics::Rgb565Canvas& c, const DesktopShell& s, int step,
                       sv notice) noexcept
{
    constexpr I icons[]{I::Profiles, I::Internet, I::ControlPanel, I::Security, I::Mesh, I::Clock};
    static constexpr sv text[][4]{
        {"Language", "Язык", "Choose your language", "Выберите язык"},
        {"WLAN setup", "Настройка WLAN", "Connect or stay offline", "Выберите сеть"},
        {"Bridge server", "Сервер Bridge", "Pair your device", "Сопряжение устройства"},
        {"Device PIN", "PIN устройства", "Enter 4-8 digits", "Введите 4-8 цифр"},
        {"LoRa region", "Регион LoRa", "Select frequency band", "Выберите диапазон"},
        {"Time zone", "Часовой пояс", "Set local time", "Местное время"}};
    R::FillRoundRect(c, 6, 30, 308, 182, 8, kInk, 120);
    api::user_interface::tree::detail::DrawBevelBox(c, 6, 28, 308, 182, 8, kWhite, R::C565(0xDEFCU),
                                                    kInk);
    R::FillRoundGradV(c, 8, 30, 304, 38, 6, R::C565(0xF79EU), R::C565(0xCE59U));
    R::FillRoundRect(c, 8, 67, 304, 141, 6, R::C565(0xF7BEU));
    R::FillRect(c, 8, 67, 304, 12, R::C565(0xF7BEU));
    R::DrawLine(c, 8, 67, 311, 67, kSilver);
    R::DrawIcon(c, icons[step], api::graphics::e72::E72IconSize::S32, 14, 32);
    R::DrawTextVertCentered(c, 53, 30, 18, text[step][s.IsRussian()], kInk, F::Title16, 158);
    R::DrawTextVertCentered(c, 53, 48, 16, text[step][2 + s.IsRussian()], kInk, F::Small13, 248);
    for (int i = 0; i < 6; ++i)
    {
        const int x = 220 + 15 * i;
        R::FillRoundRect(c, x, 37, 9, 9, 4, (i < step) ? kGreen : ((i == step) ? kBlue : kSilver));
        R::StrokeRoundRect(c, x - 1, 36, 11, 11, 5, kWhite);
    }
    if (!notice.empty())
    {
        R::DrawTextVertCentered(c, 160, 190, 16, notice, R::C565(0xA000U), F::Small13, 288,
                                api::graphics::e72::E72TextAlign::Center);
    }
}

inline void DrawScrollbar(api::graphics::Rgb565Canvas& c, const Layout& p) noexcept
{
    if (!p.hasBar)
    {
        return;
    }
    constexpr int tx = 299;
    constexpr int ty = 75;
    constexpr int tw = 5;
    constexpr int th = 124;
    R::FillRoundRect(c, tx, ty, tw, th, 2, R::C565(0xCE59U));
    const int thumbH = std::max(18, (th * p.vis) / p.total);
    const int thumbY = ty + ((th - thumbH) * p.scroll) / std::max(1, p.total - p.vis);
    R::FillRoundRect(c, tx, thumbY, tw, thumbH, 2, kBlue);
}

} // namespace gbx::apps::desktop_shell::oobe_ui
