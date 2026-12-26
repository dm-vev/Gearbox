/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   UiLayoutEngine.hpp
 *
 * Declarative UI node tree layout pass resolving pixel rectangles deterministically.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/UserInterface/UiTree.hpp"

namespace gbx::api::user_interface::tree
{

/// @brief Two-pass zero-heap layout solver computing exact pixel rectangles on a UiTree.
class UiLayoutEngine final
{
public:
    UiLayoutEngine() = delete;

    /// @brief Resolves bounds for every visible node in @p tree inside @p viewport.
    static void ComputeLayout(UiTree& tree, const graphics::Rectangle& viewport) noexcept;
};

} // namespace gbx::api::user_interface::tree
