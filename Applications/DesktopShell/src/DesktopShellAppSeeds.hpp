/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellAppSeeds.hpp
 * Read-only static metadata and seed tables for DesktopShell app views.
 */

#pragma once

#include <array>
#include <cstdint>
#include <string_view>
#include <utility>

#include "gbx/Api/Graphics/E72IconsData.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/DesktopShell/ShellTypes.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views::app_seeds
{

using api::graphics::e72::E72IconId;
using SV = std::string_view;

struct VaultMetaEntry
{
    SV service, username, notes, secretB32;
    E72IconId icon;
};

inline constexpr std::array<VaultMetaEntry, 4U> kVaultMeta{{
    {"GitHub", "ops@gearbox.local", "SSH key on SD", "JBSWY3DPEHPK3PXP", E72IconId::Terminal},
    {"Proton Mail", "ops@proton.me", "PGP hardware key", "KRSXG5CTMVRXEZLU", E72IconId::Email},
    {"Gearbox Bridge", "bridge@local", "TLS client cert", "MFRGGZDFMZTWQ2LK", E72IconId::Internet},
    {"Cloudflare", "dns@gearbox.local", "Zero Trust API", "NB2W45DFOIZA443U", E72IconId::Security},
}};
inline constexpr SV kDefaultPass{"gearbox"};
inline constexpr std::array<SV, 3U> kAutoLockOpts{"1 minute", "2 minutes", "5 minutes"};
inline constexpr std::array<SV, 3U> kClipOpts{"15 seconds", "30 seconds", "60 seconds"};
inline constexpr std::array<SV, 3U> kWipeOpts{"5 tries", "10 tries", "Off"};

inline constexpr std::array<SV, 5U> kRssFeedNames{
    "Gearbox6 OS", "Hackaday", "Embedded FM", "ESP32 News", "Linux Weekly",
};
inline constexpr std::array<std::uint8_t, 5U> kRssFeedExtra{2U, 7U, 1U, 3U, 1U};
inline constexpr std::array<SV, 7U> kRssOpts{
    "Read article", "Save offline",  "Open link", "Mark all read",
    "Add feed",     "Refresh feeds", "Remove",
};

struct RssArtSeed
{
    std::uint8_t feedIdx, flags;
    SV title, age, body;
};

inline constexpr std::array<RssArtSeed, 8U> kRssArts{{
    {0U, 0U, "Offline maps for the T-Deck", "2h ago",
     "The last cell tower is two miles\nbehind us. At the fork in the trail,\nthe T-Deck still "
     "shows both paths.\n\nBefore we left, we copied the map\ntiles to a microSD card. Now a "
     "turn\nof the trackball brings the next\nstretch of trail into view."},
    {1U, 0U, "A pocket radio from scrap", "3h ago", "SX1262 + 18650 relay:\n4.2 km LOS at 1.8 mA."},
    {2U, 0U, "Inside a tiny flight recorder", "4h ago", "SRAM ring logs 1 kHz\nIMU frames to SD."},
    {3U, 0U, "Deep sleep on the ESP32-S3", "6h ago", "PSRAM gating trims draw\nto 1.8 mA standby."},
    {1U, 3U, "Building a solar weather station", "25 Dec", "5W solar + LiFePO4\nLoRa node."},
    {0U, 3U, "Getting started with packet radio", "23 Dec", "EU868 presets for\nurban relays."},
    {4U, 3U, "A closer look at the Linux kernel", "20 Dec", "Capability IPC &\nstatic pools."},
    {3U, 3U, "Measuring current in sleep mode", "18 Dec", "Shunt probes catch\nSPI spikes."},
}};

inline constexpr std::array<std::pair<E72IconId, SV>, 6U> kAiPrompts{{
    {E72IconId::Messaging, "Summarize email"},
    {E72IconId::Notes, "Draft reply"},
    {E72IconId::Mesh, "Explain LoRa log"},
    {E72IconId::Internet, "Translate message"},
    {E72IconId::ControlPanel, "Check C++ diff"},
    {E72IconId::Clock, "Morning brief"},
}};

inline constexpr std::array<std::uint16_t, 4U> kDmgPal{0xD772U, 0x9DEAU, 0x4BC8U, 0x1165U};
inline constexpr std::array<std::uint16_t, 6U> kBrickTop{
    0xFB8BU, 0xFDA8U, 0xFFADU, 0xB7A9U, 0x577FU, 0xBC9FU,
};
inline constexpr std::array<std::uint16_t, 6U> kBrickBot{
    0xC084U, 0xE280U, 0xE4C0U, 0x24C3U, 0x03B9U, 0x59BAU,
};
inline constexpr std::array<std::uint8_t, 8U> kTorchCoords{3U, 0U, 17U, 5U, 8U, 7U, 22U, 7U};
inline constexpr std::array<std::int8_t, 4U> kEmuDx{0, 0, -1, 1};
inline constexpr std::array<std::int8_t, 4U> kEmuDy{-1, 1, 0, 0};
inline constexpr std::array<std::uint8_t, 4U> kHubCores{1U, 2U, 0U, 3U};
inline constexpr std::array<std::uint8_t, 4U> kChip8Arrows{2U, 8U, 4U, 6U};

inline constexpr std::array<char, 16U> kCalcPadKeys{
    '7', '8', '9', '/', '4', '5', '6', '*', '1', '2', '3', '-', '0', '.', 'n', '+',
};

inline constexpr std::array<SV, 5U> kPlayStates{"READY", "RUN", "PAUSED", "OVER", "WIN"};
inline constexpr std::array<SV, 5U> kCardLabels{
    "Telegram", "LoRa Mesh", "Email", "Mobile", "Group",
};
inline constexpr std::array<E72IconId, 5U> kCardIcons{
    E72IconId::Telegram, E72IconId::Mesh, E72IconId::Email, E72IconId::Log, E72IconId::Contacts,
};
inline constexpr std::array<SV, 6U> kEditLabels{
    "Name", "Telegram", "LoRa Mesh", "Email", "Mobile", "Group",
};
inline constexpr std::array<SV, 7U> kEventLabels{
    "Subject", "Start", "End", "Location", "Alarm", "Repeat", "Notes",
};
inline constexpr std::array<SV, 4U> kMemButtons{"MC", "MR", "M+", "M-"};
inline constexpr std::array<SV, 7U> kContactOpts{
    "Send Telegram", "Send LoRa Mesh", "Send Email", "Call",
    "Edit contact",  "Share vCard",    "Delete",
};

[[nodiscard]] inline std::uint8_t CoreForRomName(SV fn, std::uint8_t sysKind) noexcept
{
    auto end = [fn](SV ext) noexcept
    { return fn.size() >= ext.size() && fn.substr(fn.size() - ext.size()) == ext; };
    if (end(".ch8") || end(".CH8") || sysKind == 3U)
    {
        return 0U;
    }
    if (end(".nes") || end(".NES") || sysKind == 2U)
    {
        return 2U;
    }
    if (end(".z3") || end(".Z3") || end(".z5") || sysKind == 4U)
    {
        return 3U;
    }
    return 1U;
}

inline void
AddVaultLabel(UiBuilder& b, NodeId parent, std::int16_t h, SV txt,
              api::graphics::e72::E72FontFace font, std::uint8_t flags = 0U, std::uint16_t col = 0U,
              api::graphics::e72::E72TextAlign align = api::graphics::e72::E72TextAlign::Start,
              std::int16_t fixedW = 0) noexcept
{
    auto& n = b.Tree().Node(b.AddNode(parent, UiNodeKind::Label, h, UiSizeMode::Fixed));
    n.font = font, n.flags |= flags, n.customColor = col, n.align = align;
    n.wMode = (fixedW > 0) ? UiSizeMode::Fixed : UiSizeMode::Fill, n.fixedW = fixedW;
    b.SetTexts(static_cast<NodeId>(&n - &b.Tree().Node(0U)), txt);
}

inline void BuildVaultLockedModal(UiBuilder& b, NodeId body, bool wrongPass,
                                  std::uint8_t passLen) noexcept
{
    using namespace api::graphics::e72;
    using namespace api::user_interface::tree;
    auto& tr = b.Tree();
    const NodeId dim = b.AddNode(body, UiNodeKind::Panel, 0, UiSizeMode::Fill);
    tr.Node(dim).flags |= kFlagDarkBg, tr.Node(dim).alpha = 110U;
    (void)b.AddAbsolute(body, UiNodeKind::SelectionCard, 20, 44, 280, 150);
    const NodeId card = b.AddAbsolute(body, UiNodeKind::Paper, 22, 46, 276, 146);
    tr.Node(card).padX = 12, tr.Node(card).padY = 10, tr.Node(card).gap = 4;
    const NodeId hdr = b.AddNode(card, UiNodeKind::HStack, 36, UiSizeMode::Fixed);
    tr.Node(hdr).gap = 10;
    auto& in = tr.Node(b.AddNode(hdr, UiNodeKind::Icon, 32, UiSizeMode::Fixed));
    in.wMode = UiSizeMode::Fixed, in.fixedW = 32;
    in.icon = E72IconId::Security, in.iconSize = E72IconSize::S32;
    const NodeId titles = b.AddNode(hdr, UiNodeKind::VStack, 36, UiSizeMode::Fixed);
    AddVaultLabel(b, titles, 18, "Unlock Vault", E72FontFace::Bold14, kFlagDarkBg);
    AddVaultLabel(b, titles, 16, wrongPass ? "Wrong PIN · Retry" : "AES-256-GCM · Encrypted",
                  E72FontFace::Small13, 0U, wrongPass ? 0xC800U : 0x52AAU);
    (void)b.AddNode(card, UiNodeKind::DottedDivider, 2, UiSizeMode::Fixed);
    AddVaultLabel(b, card, 16, "Master PIN", E72FontFace::Small13, 0U, 0x52AAU);
    std::array<char, 40U> mask{};
    foundation::BufferWriter mw{mask};
    for (std::uint8_t i = 0U; i < std::min<std::uint8_t>(passLen, 10U); ++i)
    {
        mw.write("\xE2\x80\xA2");
    }
    AddSymbianInput(b, card, mw.view(), "Enter master PIN", true);
    (void)b.AddNode(card, UiNodeKind::DottedDivider, 2, UiSizeMode::Fixed);
    const NodeId keys = b.AddNode(card, UiNodeKind::HStack, 20, UiSizeMode::Fixed);
    AddVaultLabel(b, keys, 20, "Unlock", E72FontFace::Bold14, kFlagDarkBg);
    AddVaultLabel(b, keys, 20, "Exit", E72FontFace::Bold14, 0U, 0x52AAU, E72TextAlign::End);
}

inline void BuildVaultPolicyTab(const DesktopShell& shell, UiBuilder& b, NodeId body,
                                std::uint8_t autoLockIdx, std::uint8_t clipIdx,
                                std::uint8_t wipeIdx) noexcept
{
    using namespace api::user_interface::tree;
    const std::array<std::pair<SV, SV>, 4U> rows{{
        {"Auto-lock", kAutoLockOpts[autoLockIdx % 3U]},
        {"Clipboard clear", kClipOpts[clipIdx % 3U]},
        {"Wipe on fail", kWipeOpts[wipeIdx % 3U]},
        {"Device key", "ESP32 HMAC"},
    }};
    const std::size_t cur = std::min(shell.ActiveCursor(), rows.size() - 1U);
    for (std::size_t i = 0U; i < rows.size(); ++i)
    {
        const NodeId r = b.AddNode(body, UiNodeKind::SettingRow, 42, UiSizeMode::Fixed);
        b.Tree().Node(r).flags |= (i == cur) ? static_cast<std::uint8_t>(kFlagSelected) : 0U;
        b.SetTexts(r, rows[i].first, rows[i].second);
    }
    AddAppScrollbar(b, body, 48, 166, 4U, 8U, 0U);
}

inline void BuildFilesRootsView(const DesktopShell& shell, UiBuilder& b, NodeId body, bool liveMode,
                                bool flashMnt, std::uint16_t flashCnt, bool sdMnt,
                                std::uint16_t sdCnt) noexcept
{
    using namespace api::user_interface::tree;
    AddTabStrip(b, body, {"Roots", "Browse", "Info"}, 0U);
    const NodeId panel = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    auto& pn = b.Tree().Node(panel);
    pn.padX = 4, pn.padY = 8, pn.gap = 8;
    auto& sc = SharedScratch();
    const std::size_t sel = std::min<std::size_t>(shell.ActiveCursor(), 1U);
    constexpr std::array<SV, 2U> kNames{"Internal Flash", "microSD Card"};
    for (std::size_t i = 0U; i < 2U; ++i)
    {
        const bool mnt = (i == 0U) ? flashMnt : sdMnt;
        const std::uint16_t cnt = (i == 0U) ? flashCnt : sdCnt;
        std::array<char, 28U> ub{};
        (void)sc.labels[i].assign(liveMode ? (mnt ? foundation::BufferWriter{ub}
                                                        .write("Mounted · ")
                                                        .write_u64(cnt)
                                                        .write(" items")
                                                        .view()
                                                  : SV{"Not mounted"})
                                           : (i == 0U ? SV{"/flash (RO)"} : SV{"/sd"}));
        const NodeId bar = b.AddNode(panel, UiNodeKind::ProgressBar, 46, UiSizeMode::Fixed);
        auto& bn = b.Tree().Node(bar);
        bn.flags |= static_cast<std::uint8_t>(kFlagExpanded) |
                    (i == 1U ? static_cast<std::uint8_t>(kFlagAccent) : 0U) |
                    ((i == sel) ? static_cast<std::uint8_t>(kFlagActive) : 0U);
        bn.i0 = (liveMode && mnt)
                    ? static_cast<std::int32_t>(std::min<std::uint16_t>(cnt * 8U, 100U))
                    : (liveMode ? 0 : 25);
        bn.i1 = 100;
        b.SetTexts(bar, kNames[i], sc.labels[i].view());
    }
}

inline void BuildFilesPreviewView(UiBuilder& b, NodeId body, SV sizeOnly, SV modified, SV typeLabel,
                                  SV path, std::span<const foundation::StaticString<46U>> lines,
                                  std::size_t lineCount) noexcept
{
    using namespace api::graphics::e72;
    using namespace api::user_interface::tree;
    AddTabStrip(b, body, {"Roots", "Browse", "Info"}, 2U);
    AddInfoRow(b, body, "Size", sizeOnly, true);
    AddInfoRow(b, body, "Modified", modified);
    AddInfoRow(b, body, "Type", typeLabel);
    AddInfoRow(b, body, "Path", path);
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    auto& pn = b.Tree().Node(paper);
    pn.padX = 8, pn.padY = 4, pn.gap = 2;
    for (std::size_t i = 0U; i < lineCount && i < lines.size(); ++i)
    {
        const NodeId ln = b.AddNode(paper, UiNodeKind::Label, 18, UiSizeMode::Fixed);
        b.Tree().Node(ln).font = E72FontFace::Mono14, b.Tree().Node(ln).flags |= kFlagDarkBg;
        b.SetTexts(ln, lines[i].view());
    }
}

inline void BuildEmuHudRow(UiBuilder& b, NodeId body, bool s2, int score, int hp, int bkLv, int fl,
                           int gold, int dgLv, SV livesTxt) noexcept
{
    auto& sc = SharedScratch();
    std::array<char, 40U> lb{}, rb{};
    foundation::BufferWriter lw{lb}, rw{rb};
    lw.write(s2 ? (score < 10000 ? "Score 0" : "Score ") : "HP ")
        .write_u64(static_cast<std::uint32_t>(s2 ? score : hp))
        .write(s2 ? " · Level " : "/20 · Fl ")
        .write_u64(static_cast<std::uint32_t>(s2 ? bkLv : fl));
    rw.write("Au ")
        .write_u64(static_cast<std::uint32_t>(gold))
        .write(" · Lv ")
        .write_u64(static_cast<std::uint32_t>(dgLv));
    (void)sc.labels[0U].assign(lw.view()), (void)sc.labels[1U].assign(rw.view());
    auto& hn = b.Tree().Node(b.AddNode(body, UiNodeKind::InfoRow, 24, UiSizeMode::Fixed));
    hn.flags |= api::user_interface::tree::kFlagSelected, hn.customColor = s2 ? 0xE146U : 0x10A4U;
    b.SetTexts(static_cast<NodeId>(&hn - &b.Tree().Node(0U)), sc.labels[0U].view(),
               s2 ? livesTxt : sc.labels[1U].view());
}

template <typename Chip8T, typename GbT, typename NesT, typename ZmT, typename LibT>
inline bool LoadLiveRomTemplated(DesktopShell& sh, LibT& lib, std::size_t idx,
                                 foundation::StaticString<44U>& romLabel) noexcept
{
    struct NesStage
    {
        NesT vm{};
        std::array<std::uint8_t, 33792U> buf{};
    };
    struct ZmStage
    {
        ZmT vm{};
        std::array<std::uint8_t, ZmT::kMaxStoryBytes> buf{};
    };
    const auto* re = lib.RomAt(idx);
    if (!re)
    {
        return false;
    }
    const std::uint8_t core =
        CoreForRomName(re->filename.view(), static_cast<std::uint8_t>(re->system));
    sh.SetActiveEmulatorCore(core);
    std::array<char, 44U> lb{};
    (void)romLabel.assign(
        foundation::BufferWriter{lb}.write("ROM: ").write(re->filename.view()).view());
    if (core < 2U)
    {
        std::array<std::uint8_t, 4096U> buf{};
        const auto n = lib.LoadRomIntoArena(idx, buf);
        if (!n || !*n)
        {
            return false;
        }
        if (core == 0U)
        {
            auto* v0 = sh.EmplaceActiveState<Chip8T>();
            return v0 != nullptr && v0->LoadRom({buf.data(), *n}).is_ok() &&
                   ((void)v0->RunCycles(12U), true);
        }
        auto* v1 = sh.EmplaceActiveState<GbT>();
        return v1 != nullptr && v1->LoadRom({buf.data(), *n}).is_ok() &&
               ((void)v1->RunSteps(4096U), true);
    }
    if (core == 2U)
    {
        auto* ns = sh.EmplaceActiveState<NesStage>();
        const auto n = ns != nullptr ? lib.LoadRomIntoArena(idx, ns->buf)
                                     : foundation::Expected<std::size_t>{0U};
        return ns != nullptr && n && *n > 0U && ns->vm.LoadRom({ns->buf.data(), *n}).is_ok() &&
               ((void)ns->vm.RunSteps(3200U), true);
    }
    auto* zs = sh.EmplaceActiveState<ZmStage>();
    const auto n =
        zs != nullptr ? lib.LoadRomIntoArena(idx, zs->buf) : foundation::Expected<std::size_t>{0U};
    return zs != nullptr && n && *n > 0U && zs->vm.LoadStory({zs->buf.data(), *n}).is_ok() &&
           ((void)zs->vm.RunSteps(32U), true);
}

} // namespace gbx::apps::desktop_shell::views::app_seeds
