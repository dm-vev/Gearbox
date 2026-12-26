#pragma once

#include <cstdint>

namespace gbx::apps::desktop_shell::e72_ui
{

enum class E72HomeMode : std::uint8_t
{
    Business = 0U,
    Personal = 1U,
    Basic = 2U,
};

enum class E72MenuStyle : std::uint8_t
{
    Grid = 0U,
    List = 1U,
};

enum class E72FolderId : std::uint8_t
{
    Root = 0U,
    Office = 1U,
    Media = 2U,
    Games = 3U,
    Emulators = 4U,
    ControlPanel = 5U,
};

} // namespace gbx::apps::desktop_shell::e72_ui
