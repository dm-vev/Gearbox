/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   FrameCompositor.cpp
 *
 * Damage-span coalescing, z-order sorting, and lock-screen redaction
 * implementation for FrameCompositor. Zero heap allocation.
 */
#include "gbx/Environment/DisplayCompositor/FrameCompositor.hpp"

namespace gbx::environment::display_compositor
{

namespace
{

[[nodiscard]] bool LayerPrecedes(const CompositorLayerDesc& lhs,
                                 const CompositorLayerDesc& rhs) noexcept
{
    if (lhs.m_zOrder != rhs.m_zOrder)
    {
        return lhs.m_zOrder < rhs.m_zOrder;
    }
    return lhs.m_layerId < rhs.m_layerId;
}

} // namespace

FrameCompositor::FrameCompositor(api::graphics::ColorRgb565 clearColor) noexcept
    : m_clearColor(clearColor)
{
}

void FrameCompositor::Reset() noexcept
{
    for (LayerSlot& slot : m_layers)
    {
        slot = LayerSlot{};
    }
    m_dirtyCount = 0U;
    m_screenLocked = false;
    m_frameSequence = 0ULL;
}

void FrameCompositor::SetClearColor(api::graphics::ColorRgb565 clearColor) noexcept
{
    if (m_clearColor != clearColor)
    {
        m_clearColor = clearColor;
        MarkFullScreenDirty();
    }
}

void FrameCompositor::SetScreenLocked(bool locked) noexcept
{
    if (m_screenLocked != locked)
    {
        m_screenLocked = locked;
        MarkFullScreenDirty();
    }
}

bool FrameCompositor::UpsertLayer(const CompositorLayerDesc& desc) noexcept
{
    if (desc.m_source == nullptr || !desc.m_source->IsValid())
    {
        return false;
    }
    // Mark both old and new bounds dirty so moved/shrunk layers erase cleanly.
    LayerSlot* slot = FindLayer(desc.m_layerId);
    if (slot != nullptr)
    {
        MarkDirty(slot->m_desc.m_bounds);
        slot->m_desc = desc;
        MarkDirty(desc.m_bounds);
        return true;
    }
    for (LayerSlot& candidate : m_layers)
    {
        if (!candidate.m_occupied)
        {
            candidate.m_occupied = true;
            candidate.m_desc = desc;
            MarkDirty(desc.m_bounds);
            return true;
        }
    }
    return false;
}

bool FrameCompositor::RemoveLayer(std::uint16_t layerId) noexcept
{
    LayerSlot* slot = FindLayer(layerId);
    if (slot == nullptr)
    {
        return false;
    }
    MarkDirty(slot->m_desc.m_bounds);
    *slot = LayerSlot{};
    return true;
}

bool FrameCompositor::SetLayerVisible(std::uint16_t layerId, bool visible) noexcept
{
    LayerSlot* slot = FindLayer(layerId);
    if (slot == nullptr)
    {
        return false;
    }
    if (slot->m_desc.m_visible != visible)
    {
        slot->m_desc.m_visible = visible;
        MarkDirty(slot->m_desc.m_bounds);
    }
    return true;
}

void FrameCompositor::MarkDirty(const api::graphics::Rectangle& rect) noexcept
{
    const api::graphics::Rectangle clipped = m_screenBounds.intersection(rect);
    if (!clipped.is_empty())
    {
        InsertCoalescedSpan(clipped);
    }
}

void FrameCompositor::MarkFullScreenDirty() noexcept
{
    m_dirtySpans[0] = m_screenBounds;
    m_dirtyCount = 1U;
}

std::span<const api::graphics::Rectangle> FrameCompositor::DirtySpans() const noexcept
{
    return std::span<const api::graphics::Rectangle>{m_dirtySpans.data(), m_dirtyCount};
}

CompositeReport FrameCompositor::Composite(api::graphics::Rgb565Canvas& target) noexcept
{
    CompositeReport report{};
    report.m_frameSequence = m_frameSequence;
    if (!target.IsValid() || m_dirtyCount == 0U)
    {
        return report;
    }

    std::array<const LayerSlot*, kMaxLayers> sorted{};
    const std::size_t layerCount = CollectSortedLayers(sorted);
    const api::graphics::Rectangle prevClip = target.ClipRect();

    for (std::size_t idx = 0U; idx < m_dirtyCount; ++idx)
    {
        const api::graphics::Rectangle span = m_dirtySpans[idx].intersection(target.Bounds());
        if (span.is_empty())
        {
            continue;
        }
        RenderSpan(target, span, sorted, layerCount);
        report.m_spans[report.m_dirtySpanCount++] = span;
        report.m_pixelsComposed += span.area();
    }

    target.SetClipRect(prevClip);
    m_dirtyCount = 0U;
    ++m_frameSequence;
    report.m_frameSequence = m_frameSequence;
    return report;
}

FrameCompositor::LayerSlot* FrameCompositor::FindLayer(std::uint16_t layerId) noexcept
{
    for (LayerSlot& slot : m_layers)
    {
        if (slot.m_occupied && slot.m_desc.m_layerId == layerId)
        {
            return &slot;
        }
    }
    return nullptr;
}

std::size_t FrameCompositor::CollectSortedLayers(
    std::array<const LayerSlot*, kMaxLayers>& outSorted) const noexcept
{
    std::size_t count = 0U;
    for (const LayerSlot& slot : m_layers)
    {
        if (slot.m_occupied && slot.m_desc.m_visible && slot.m_desc.m_source != nullptr)
        {
            outSorted[count++] = &slot;
        }
    }
    // Insertion sort is optimal for kMaxLayers (8) and preserves determinism.
    for (std::size_t i = 1U; i < count; ++i)
    {
        const LayerSlot* key = outSorted[i];
        std::size_t j = i;
        while (j > 0U && LayerPrecedes(key->m_desc, outSorted[j - 1U]->m_desc))
        {
            outSorted[j] = outSorted[j - 1U];
            --j;
        }
        outSorted[j] = key;
    }
    return count;
}

void FrameCompositor::InsertCoalescedSpan(api::graphics::Rectangle candidate) noexcept
{
    for (std::size_t i = 0U; i < m_dirtyCount; ++i)
    {
        if (m_dirtySpans[i].contains_rect(candidate))
        {
            return;
        }
    }

    bool merged = true;
    while (merged)
    {
        merged = false;
        for (std::size_t i = 0U; i < m_dirtyCount; ++i)
        {
            const api::graphics::Rectangle& existing = m_dirtySpans[i];
            const bool touches = candidate.touches_or_intersects(existing);
            if (candidate.contains_rect(existing) ||
                (touches && ComputeMergeWaste(candidate, existing) <= kMergeWasteAllowancePx))
            {
                candidate = candidate.bounding_union(existing);
                RemoveDirtyAt(i);
                merged = true;
                break;
            }
        }
    }

    if (m_dirtyCount < kMaxDirtySpans)
    {
        m_dirtySpans[m_dirtyCount++] = candidate;
        return;
    }
    MergeBestPair(candidate);
}

void FrameCompositor::MergeBestPair(const api::graphics::Rectangle& candidate) noexcept
{
    std::size_t bestFirst = kMaxDirtySpans;
    std::size_t bestSecond = 0U;
    std::uint32_t bestWaste = 0xFFFFFFFFU;
    for (std::size_t i = 0U; i < m_dirtyCount; ++i)
    {
        const std::uint32_t withCandidate = ComputeMergeWaste(candidate, m_dirtySpans[i]);
        if (withCandidate < bestWaste)
        {
            bestWaste = withCandidate;
            bestFirst = kMaxDirtySpans;
            bestSecond = i;
        }
        for (std::size_t j = i + 1U; j < m_dirtyCount; ++j)
        {
            const std::uint32_t pairWaste = ComputeMergeWaste(m_dirtySpans[i], m_dirtySpans[j]);
            if (pairWaste < bestWaste)
            {
                bestWaste = pairWaste;
                bestFirst = i;
                bestSecond = j;
            }
        }
    }
    if (bestFirst == kMaxDirtySpans)
    {
        m_dirtySpans[bestSecond] = m_dirtySpans[bestSecond].bounding_union(candidate);
    }
    else
    {
        m_dirtySpans[bestFirst] = m_dirtySpans[bestFirst].bounding_union(m_dirtySpans[bestSecond]);
        m_dirtySpans[bestSecond] = candidate;
    }
}

void FrameCompositor::RemoveDirtyAt(std::size_t index) noexcept
{
    if (index < m_dirtyCount)
    {
        --m_dirtyCount;
        m_dirtySpans[index] = m_dirtySpans[m_dirtyCount];
    }
}

void FrameCompositor::RenderSpan(api::graphics::Rgb565Canvas& target,
                                 const api::graphics::Rectangle& span,
                                 const std::array<const LayerSlot*, kMaxLayers>& sorted,
                                 std::size_t layerCount) const noexcept
{
    target.SetClipRect(span);
    target.FillRect(span, m_clearColor);
    for (std::size_t i = 0U; i < layerCount; ++i)
    {
        const CompositorLayerDesc& layer = sorted[i]->m_desc;
        const api::graphics::Rectangle overlap = span.intersection(layer.m_bounds);
        if (overlap.is_empty())
        {
            continue;
        }
        if (m_screenLocked && layer.m_sensitive)
        {
            target.FillRect(overlap, api::graphics::colors::kBlack);
            continue;
        }
        const api::graphics::Rectangle srcRect =
            overlap.translated(static_cast<std::int32_t>(-layer.m_bounds.left()),
                               static_cast<std::int32_t>(-layer.m_bounds.top()));
        target.BlitRegion(*layer.m_source, srcRect, overlap.left(), overlap.top());
    }
}

std::uint32_t FrameCompositor::ComputeMergeWaste(const api::graphics::Rectangle& a,
                                                 const api::graphics::Rectangle& b) noexcept
{
    const api::graphics::Rectangle combined = a.bounding_union(b);
    const api::graphics::Rectangle overlap = a.intersection(b);
    const std::uint32_t exactArea = (a.area() + b.area()) - overlap.area();
    return (combined.area() >= exactArea) ? (combined.area() - exactArea) : 0U;
}

} // namespace gbx::environment::display_compositor
