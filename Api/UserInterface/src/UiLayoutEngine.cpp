/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   UiLayoutEngine.cpp
 *
 * Recursive fixed-stack layout solver for declarative UiTree nodes.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include "gbx/Api/UserInterface/UiLayoutEngine.hpp"

#include <algorithm>

namespace gbx::api::user_interface::tree
{
namespace
{

void LayoutNode(UiTree& tree, NodeId id, std::int32_t x, std::int32_t y, std::int32_t w,
                std::int32_t h) noexcept;

void LayoutHStack(UiTree& tree, const UiNode& node, std::int32_t innerX, std::int32_t innerY,
                  std::int32_t innerW, std::int32_t innerH) noexcept
{
    std::int32_t fixedSum = 0;
    std::int32_t fillCount = 0;
    std::int32_t flowCount = 0;
    for (NodeId c = node.firstChild; c != kInvalidNode; c = tree.Node(c).nextSibling)
    {
        const UiNode& cn = tree.Node(c);
        if ((cn.flags & kFlagAbsolute) != 0U)
        {
            continue;
        }
        ++flowCount;
        (cn.wMode == UiSizeMode::Fixed) ? (fixedSum += cn.fixedW) : (++fillCount);
    }
    const std::int32_t gaps = std::max<std::int32_t>(flowCount - 1, 0) * node.gap;
    const std::int32_t rem = std::max<std::int32_t>(innerW - fixedSum - gaps, 0);
    const std::int32_t fillW = (fillCount > 0) ? (rem / fillCount) : 0;
    std::int32_t curX = innerX;
    for (NodeId c = node.firstChild; c != kInvalidNode; c = tree.Node(c).nextSibling)
    {
        UiNode& cn = tree.Node(c);
        if ((cn.flags & kFlagAbsolute) != 0U)
        {
            LayoutNode(tree, c, cn.x, cn.y, cn.w, cn.h);
            continue;
        }
        const std::int32_t cw = (cn.wMode == UiSizeMode::Fixed) ? cn.fixedW : fillW;
        const std::int32_t ch =
            (cn.hMode == UiSizeMode::Fixed && cn.fixedH > 0) ? cn.fixedH : innerH;
        LayoutNode(tree, c, curX, innerY, cw, ch);
        curX += cw + node.gap;
    }
}

void LayoutVStack(UiTree& tree, const UiNode& node, std::int32_t innerX, std::int32_t innerY,
                  std::int32_t innerW, std::int32_t innerH) noexcept
{
    std::int32_t fixedSum = 0;
    std::int32_t fillCount = 0;
    std::int32_t flowCount = 0;
    for (NodeId c = node.firstChild; c != kInvalidNode; c = tree.Node(c).nextSibling)
    {
        const UiNode& cn = tree.Node(c);
        if ((cn.flags & kFlagAbsolute) != 0U)
        {
            continue;
        }
        ++flowCount;
        (cn.hMode == UiSizeMode::Fixed) ? (fixedSum += cn.fixedH) : (++fillCount);
    }
    const std::int32_t gaps = std::max<std::int32_t>(flowCount - 1, 0) * node.gap;
    const std::int32_t rem = std::max<std::int32_t>(innerH - fixedSum - gaps, 0);
    const std::int32_t fillH = (fillCount > 0) ? (rem / fillCount) : 0;
    std::int32_t curY = innerY;
    for (NodeId c = node.firstChild; c != kInvalidNode; c = tree.Node(c).nextSibling)
    {
        UiNode& cn = tree.Node(c);
        if ((cn.flags & kFlagAbsolute) != 0U)
        {
            LayoutNode(tree, c, cn.x, cn.y, cn.w, cn.h);
            continue;
        }
        const std::int32_t cw =
            (cn.wMode == UiSizeMode::Fixed && cn.fixedW > 0) ? cn.fixedW : innerW;
        const std::int32_t ch = (cn.hMode == UiSizeMode::Fixed) ? cn.fixedH : fillH;
        LayoutNode(tree, c, innerX, curY, cw, ch);
        curY += ch + node.gap;
    }
}

void LayoutNode(UiTree& tree, NodeId id, std::int32_t x, std::int32_t y, std::int32_t w,
                std::int32_t h) noexcept
{
    if (id == kInvalidNode || id >= tree.NodeCount())
    {
        return;
    }
    UiNode& node = tree.Node(id);
    if ((node.flags & kFlagAbsolute) == 0U)
    {
        node.x = static_cast<std::int16_t>(x);
        node.y = static_cast<std::int16_t>(y);
        node.w = static_cast<std::int16_t>(std::max<std::int32_t>(w, 0));
        node.h = static_cast<std::int16_t>(std::max<std::int32_t>(h, 0));
    }
    if (node.firstChild == kInvalidNode)
    {
        return;
    }
    const std::int32_t innerX = node.x + node.padX;
    const std::int32_t innerY = node.y + node.padY;
    const std::int32_t innerW = std::max<std::int32_t>(node.w - 2 * node.padX, 0);
    const std::int32_t innerH = std::max<std::int32_t>(node.h - 2 * node.padY, 0);
    if (node.kind == UiNodeKind::HStack)
    {
        LayoutHStack(tree, node, innerX, innerY, innerW, innerH);
    }
    else if (node.kind == UiNodeKind::Overlay)
    {
        for (NodeId c = node.firstChild; c != kInvalidNode; c = tree.Node(c).nextSibling)
        {
            const UiNode& cn = tree.Node(c);
            ((cn.flags & kFlagAbsolute) != 0U)
                ? LayoutNode(tree, c, cn.x, cn.y, cn.w, cn.h)
                : LayoutNode(tree, c, innerX, innerY, innerW, innerH);
        }
    }
    else
    {
        LayoutVStack(tree, node, innerX, innerY, innerW, innerH);
    }
}

} // namespace

void UiLayoutEngine::ComputeLayout(UiTree& tree, const graphics::Rectangle& viewport) noexcept
{
    if (tree.Root() == kInvalidNode)
    {
        return;
    }
    LayoutNode(tree, tree.Root(), viewport.x, viewport.y, viewport.width, viewport.height);
}

} // namespace gbx::api::user_interface::tree
