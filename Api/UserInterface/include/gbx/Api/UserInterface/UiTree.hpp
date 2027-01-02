/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   UiTree.hpp
 * Fixed-arena declarative UI tree builder and node pool for embedded shells.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

#include "gbx/Api/Graphics/E72Renderer.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"

namespace gbx::api::user_interface::tree
{

using NodeId = std::uint16_t;
inline constexpr NodeId kInvalidNode = 0xFFFFU;
inline constexpr std::size_t kMaxTreeNodes = 96U;
inline constexpr std::size_t kTextPoolBytes = 2048U;

using graphics::e72::E72FontFace;
using graphics::e72::E72IconId;
using graphics::e72::E72IconSize;
using graphics::e72::E72TextAlign;
using graphics::e72::E72ThemeId;

enum class UiNodeKind : std::uint8_t
{
    Screen = 0U,
    VStack = 1U,
    HStack = 2U,
    Overlay = 3U,
    Paper = 4U,
    Panel = 5U,
    StatusHeader = 6U,
    SoftKeyBar = 7U,
    Scrollbar = 8U,
    DottedDivider = 9U,
    Label = 10U,
    Icon = 11U,
    AnalogClock = 12U,
    StandbyShortcut = 13U,
    StandbyRow = 14U,
    VoicemailPill = 15U,
    MenuGridItem = 16U,
    ListRow = 17U,
    SettingRow = 18U,
    MailFilterBar = 19U,
    MailGroupHeader = 20U,
    MailItemRow = 21U,
    ChatHeader = 22U,
    ChatMessage = 23U,
    SearchBar = 24U,
    TextInput = 25U,
    ProgressBar = 26U,
    CalendarGrid = 27U,
    MapViewport = 28U,
    TerminalPane = 29U,
    MusicDeckCard = 30U,
    PopupMenu = 31U,
    TaskCarousel = 32U,
    PixelViewport = 33U,
    SelectionCard = 34U,
    TabStrip = 35U,
    ActionStrip = 36U,
    InfoRow = 37U,
    EqMeter = 38U,
    KeypadGrid = 39U,
};

enum class UiSizeMode : std::uint8_t
{
    Fill = 0U,
    Fixed = 1U,
};

enum UiNodeFlag : std::uint8_t
{
    kFlagNone = 0U,
    kFlagSelected = 1U << 0,
    kFlagActive = 1U << 1,
    kFlagDarkBg = 1U << 2,
    kFlagExpanded = 1U << 3,
    kFlagOffline = 1U << 4,
    kFlagAccent = 1U << 5,
    kFlagAbsolute = 1U << 6,
    kFlagUseLightText = 1U << 7,
};

struct UiTextSlice
{
    std::uint16_t offset{0U};
    std::uint16_t length{0U};
};

inline constexpr std::int32_t kStatusBatteryUnknown = 0x1000;
inline constexpr std::int32_t kStatusBatteryLow = 0x2000;
inline constexpr std::int32_t kStatusSevenBars = 0x800; // StatusHeader i2, native seven-tick scale.
// Compact POD scene/widget node stored in a flat zero-heap pool inside UiTree.
struct UiNode
{
    NodeId parent{kInvalidNode};
    NodeId firstChild{kInvalidNode};
    NodeId nextSibling{kInvalidNode};
    UiNodeKind kind{UiNodeKind::VStack};
    E72ThemeId theme{E72ThemeId::ZodiumGraphite};
    E72IconId icon{E72IconId::Calendar};
    E72IconSize iconSize{E72IconSize::S32};
    E72FontFace font{E72FontFace::Title16};
    E72TextAlign align{E72TextAlign::Start};
    UiSizeMode wMode{UiSizeMode::Fill};
    UiSizeMode hMode{UiSizeMode::Fill};
    std::uint8_t flags{kFlagNone};
    std::uint8_t alpha{255U};
    std::uint8_t padX{0U};
    std::uint8_t padY{0U};
    std::uint8_t gap{0U};
    std::int16_t fixedW{0};
    std::int16_t fixedH{0};
    std::int16_t x{0};
    std::int16_t y{0};
    std::int16_t w{0};
    std::int16_t h{0};
    std::uint16_t scaleQ8{256U};
    std::uint16_t angleDeg{0U};
    std::int32_t i0{0};
    std::int32_t i1{0};
    std::int32_t i2{0};
    std::uint16_t customColor{0U};
    UiTextSlice text0{};
    UiTextSlice text1{};
    UiTextSlice text2{};
    NodeId lastChild{kInvalidNode};
    const void* userData{nullptr};
};

// Flat zero-heap UI Tree allocated statically in .bss (never on MCU stack).
class UiTree final
{
public:
    void Reset(const void* owner = nullptr) noexcept
    {
        m_owner = owner;
        m_nodeCount = 0U;
        m_textUsed = 0U;
        m_root = kInvalidNode;
    }

    [[nodiscard]] NodeId AllocNode(UiNodeKind kind, E72ThemeId theme) noexcept
    {
        if (m_nodeCount >= kMaxTreeNodes)
        {
            return kInvalidNode;
        }
        const NodeId id = static_cast<NodeId>(m_nodeCount++);
        m_nodes[id] = UiNode{};
        m_nodes[id].kind = kind;
        m_nodes[id].theme = theme;
        return id;
    }

    UiTextSlice InternText(std::string_view text) noexcept
    {
        if (text.empty() || m_textUsed >= kTextPoolBytes)
        {
            return {};
        }
        const std::size_t avail = kTextPoolBytes - m_textUsed;
        const std::size_t n = (text.size() < avail) ? text.size() : avail;
        std::memmove(m_textPool.data() + m_textUsed, text.data(), n);
        const UiTextSlice slice{static_cast<std::uint16_t>(m_textUsed),
                                static_cast<std::uint16_t>(n)};
        m_textUsed += n;
        return slice;
    }

    [[nodiscard]] std::string_view TextOf(UiTextSlice slice) const noexcept
    {
        if (slice.length == 0U || (slice.offset + slice.length) > m_textUsed)
        {
            return {};
        }
        return {m_textPool.data() + slice.offset, slice.length};
    }

    void AddChild(NodeId parentId, NodeId childId) noexcept
    {
        if (parentId >= m_nodeCount || childId >= m_nodeCount)
        {
            return;
        }
        m_nodes[childId].parent = parentId;
        m_nodes[childId].nextSibling = kInvalidNode;
        auto& parent = m_nodes[parentId];
        auto& link = parent.lastChild == kInvalidNode ? parent.firstChild
                                                      : m_nodes[parent.lastChild].nextSibling;
        link = childId;
        parent.lastChild = childId;
    }
    [[nodiscard]] bool OwnedBy(const void* owner) const noexcept { return m_owner == owner; }
    bool ReplaceText(UiTextSlice slice, std::string_view text) noexcept
    {
        if (text.empty() || TextOf(slice).size() != text.size())
        {
            return false;
        }
        std::memmove(m_textPool.data() + slice.offset, text.data(), text.size());
        return true;
    }
    void SetRoot(NodeId id) noexcept { m_root = id; }
    [[nodiscard]] NodeId Root() const noexcept { return m_root; }
    [[nodiscard]] std::size_t NodeCount() const noexcept { return m_nodeCount; }
    [[nodiscard]] UiNode& Node(NodeId id) noexcept { return m_nodes[id]; }
    [[nodiscard]] const UiNode& Node(NodeId id) const noexcept { return m_nodes[id]; }

private:
    std::array<UiNode, kMaxTreeNodes> m_nodes{};
    std::array<char, kTextPoolBytes> m_textPool{};
    std::size_t m_nodeCount{0U};
    std::size_t m_textUsed{0U};
    NodeId m_root{kInvalidNode};
    const void* m_owner{};
};

// Fluent declarative builder over a UiTree. Apps construct frames purely via UiBuilder
// without issuing raw framebuffer/canvas draw calls.
class UiBuilder final
{
public:
    UiBuilder(UiTree& tree, E72ThemeId theme) noexcept
        : m_tree(tree)
        , m_theme(theme)
    {
    }

    NodeId BeginScreen() noexcept
    {
        const NodeId id = m_tree.AllocNode(UiNodeKind::Screen, m_theme);
        if (id != kInvalidNode)
        {
            auto& n = m_tree.Node(id);
            n.wMode = UiSizeMode::Fixed;
            n.hMode = UiSizeMode::Fixed;
            n.fixedW = 320;
            n.fixedH = 240;
            m_tree.SetRoot(id);
        }
        return id;
    }

    NodeId AddNode(NodeId parent, UiNodeKind kind, std::int16_t fixedH = 0,
                   UiSizeMode hMode = UiSizeMode::Fill) noexcept
    {
        const NodeId id = m_tree.AllocNode(kind, m_theme);
        if (id != kInvalidNode)
        {
            auto& n = m_tree.Node(id);
            n.hMode = hMode;
            n.fixedH = fixedH;
            m_tree.AddChild(parent, id);
        }
        return id;
    }

    NodeId AddAbsolute(NodeId parent, UiNodeKind kind, std::int16_t x, std::int16_t y,
                       std::int16_t w, std::int16_t h) noexcept
    {
        const NodeId id = m_tree.AllocNode(kind, m_theme);
        if (id != kInvalidNode)
        {
            auto& n = m_tree.Node(id);
            n.flags |= kFlagAbsolute;
            n.wMode = UiSizeMode::Fixed;
            n.hMode = UiSizeMode::Fixed;
            n.x = x;
            n.y = y;
            n.w = n.fixedW = w;
            n.h = n.fixedH = h;
            m_tree.AddChild(parent, id);
        }
        return id;
    }

    void AddStatusHeader(NodeId parent, std::string_view title, std::string_view rightDate,
                         std::string_view radioLabel, bool offline, std::uint8_t sigBars,
                         std::uint8_t batPercent, std::int32_t statusExtras = 0) noexcept
    {
        const NodeId id = AddNode(parent, UiNodeKind::StatusHeader, 24, UiSizeMode::Fixed);
        if (id == kInvalidNode)
        {
            return;
        }
        auto& n = m_tree.Node(id);
        SetTexts(id, title, rightDate, radioLabel);
        n.i0 = sigBars;
        n.i1 = batPercent;
        n.i2 = statusExtras;
        if (offline)
        {
            n.flags |= kFlagOffline;
        }
    }

    void AddSoftKeyBar(NodeId parent, std::string_view left, std::string_view center,
                       std::string_view right, bool darkBar = false,
                       bool clockRightOfCenter = false) noexcept
    {
        const NodeId id = AddNode(parent, UiNodeKind::SoftKeyBar, 24, UiSizeMode::Fixed);
        if (id == kInvalidNode)
        {
            return;
        }
        auto& n = m_tree.Node(id);
        SetTexts(id, left, center, right);
        n.i0 = clockRightOfCenter ? 1 : 0;
        if (darkBar)
        {
            n.flags |= kFlagDarkBg;
        }
    }

    void SetTexts(NodeId id, std::string_view t0, std::string_view t1 = {},
                  std::string_view t2 = {}) noexcept
    {
        if (id == kInvalidNode)
        {
            return;
        }
        auto& n = m_tree.Node(id);
        n.text0 = m_tree.InternText(t0);
        n.text1 = m_tree.InternText(t1);
        n.text2 = m_tree.InternText(t2);
    }

    [[nodiscard]] UiTree& Tree() noexcept { return m_tree; }
    [[nodiscard]] E72ThemeId Theme() const noexcept { return m_theme; }

private:
    UiTree& m_tree;
    E72ThemeId m_theme;
};

} // namespace gbx::api::user_interface::tree
