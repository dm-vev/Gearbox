#pragma once

#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/UserInterface/UiTree.hpp"

namespace gbx::api::user_interface::tree
{

// Two-pass zero-heap layout solver computing exact pixel rectangles on a UiTree.
class UiLayoutEngine final
{
public:
    UiLayoutEngine() = delete;

    static void ComputeLayout(UiTree& tree, const graphics::Rectangle& viewport) noexcept;
};

} // namespace gbx::api::user_interface::tree
