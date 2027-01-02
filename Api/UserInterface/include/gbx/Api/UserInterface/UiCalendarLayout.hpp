// Gearbox6 OS — E72 calendar bounds shared by painting and touch input.
#pragma once

namespace gbx::api::user_interface::tree::calendar_layout
{
inline constexpr int kMonthRows[]{43, 72, 102, 131, 160, 190, 219};

inline constexpr int FirstColumn(int weekday, int day) noexcept
{
    return (weekday + 36 - day) % 7;
}

inline constexpr int Column(int day, int active) noexcept
{
    constexpr int edges[]{38, 66, 93, 121, 150, 178, 206, 233};
    return edges[day] + (day > active ? 82 : 0);
}
} // namespace gbx::api::user_interface::tree::calendar_layout
