/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   FrameCompositor.hpp
 *
 * Damage-tracked RGB565 layer compositor emitting bounded dirty spans in
 * ascending (zOrder, layerId) order with zero idle redraw and lock redaction.
 * Zero-heap fixed arrays for deterministic World1 frame pacing.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Rgb565Canvas.hpp"

namespace gbx::environment::display_compositor
{

/// Descriptor for a single composited surface layer.
struct CompositorLayerDesc
{
    std::uint16_t m_layerId{0U};         ///< Stable caller-assigned layer identifier.
    std::uint8_t m_zOrder{0U};           ///< Ascending draw priority (0 = backmost).
    api::graphics::Rectangle m_bounds{}; ///< Destination screen-space bounds.
    const api::graphics::Rgb565Canvas* m_source{nullptr}; ///< Non-owning source pixel buffer.
    bool m_visible{true};                                 ///< Layer skipped during draw when false.
    bool m_sensitive{false};                              ///< Redacted to solid black while locked.
};

/// Summary returned by Composite() describing emitted damage spans.
struct CompositeReport
{
    std::uint64_t m_frameSequence{0ULL};
    std::uint32_t m_pixelsComposed{0U};
    std::size_t m_dirtySpanCount{0U};
    std::array<api::graphics::Rectangle, 16U> m_spans{};
};

/// Damage-tracked RGB565 layer compositor emitting bounded dirty spans
/// in ascending (zOrder, layerId) order with zero idle redraw and lock redaction.
class FrameCompositor
{
public:
    static constexpr std::size_t kMaxLayers = 8U;
    static constexpr std::size_t kMaxDirtySpans = 16U;
    static constexpr std::uint32_t kMergeWasteAllowancePx = 512U;

    explicit FrameCompositor(api::graphics::ColorRgb565 clearColor =
                                 api::graphics::ColorRgb565::from_raw(0x10A4U)) noexcept;

    void Reset() noexcept;
    void SetClearColor(api::graphics::ColorRgb565 clearColor) noexcept;
    void SetScreenLocked(bool locked) noexcept;
    [[nodiscard]] bool IsScreenLocked() const noexcept { return m_screenLocked; }

    [[nodiscard]] bool UpsertLayer(const CompositorLayerDesc& desc) noexcept;
    [[nodiscard]] bool RemoveLayer(std::uint16_t layerId) noexcept;
    [[nodiscard]] bool SetLayerVisible(std::uint16_t layerId, bool visible) noexcept;

    void MarkDirty(const api::graphics::Rectangle& rect) noexcept;
    void MarkFullScreenDirty() noexcept;
    void ClearDamage() noexcept { m_dirtyCount = 0U; }

    [[nodiscard]] bool HasDamage() const noexcept { return m_dirtyCount > 0U; }
    [[nodiscard]] std::size_t DirtySpanCount() const noexcept { return m_dirtyCount; }
    [[nodiscard]] std::span<const api::graphics::Rectangle> DirtySpans() const noexcept;
    [[nodiscard]] std::uint64_t FrameSequence() const noexcept { return m_frameSequence; }

    /// Composes all pending dirty spans into target and clears damage state.
    [[nodiscard]] CompositeReport Composite(api::graphics::Rgb565Canvas& target) noexcept;

private:
    struct LayerSlot
    {
        bool m_occupied{false};
        CompositorLayerDesc m_desc{};
    };

    [[nodiscard]] LayerSlot* FindLayer(std::uint16_t layerId) noexcept;
    [[nodiscard]] std::size_t
    CollectSortedLayers(std::array<const LayerSlot*, kMaxLayers>& outSorted) const noexcept;
    void InsertCoalescedSpan(api::graphics::Rectangle candidate) noexcept;
    void MergeBestPair(const api::graphics::Rectangle& candidate) noexcept;
    void RemoveDirtyAt(std::size_t index) noexcept;
    void RenderSpan(api::graphics::Rgb565Canvas& target, const api::graphics::Rectangle& span,
                    const std::array<const LayerSlot*, kMaxLayers>& sorted,
                    std::size_t layerCount) const noexcept;
    [[nodiscard]] static std::uint32_t
    ComputeMergeWaste(const api::graphics::Rectangle& a,
                      const api::graphics::Rectangle& b) noexcept;

    api::graphics::Rectangle m_screenBounds{0, 0, api::graphics::Rgb565Canvas::kDefaultWidth,
                                            api::graphics::Rgb565Canvas::kDefaultHeight};
    api::graphics::ColorRgb565 m_clearColor{};
    bool m_screenLocked{false};
    std::array<LayerSlot, kMaxLayers> m_layers{};
    std::array<api::graphics::Rectangle, kMaxDirtySpans> m_dirtySpans{};
    std::size_t m_dirtyCount{0U};
    std::uint64_t m_frameSequence{0ULL};
};

} // namespace gbx::environment::display_compositor
