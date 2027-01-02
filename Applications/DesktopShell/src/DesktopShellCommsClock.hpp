// Gearbox6 OS — timestamp presentation for communication views.
#pragma once
#include "gbx/Api/System/TimeZone.hpp"
namespace gbx::apps::desktop_shell::views::live_comms
{

inline SV FormatClockHm(const LiveWallClockSnapshot& clk, std::span<char, 12U> out) noexcept
{
    const std::uint64_t h = clk.hour % 24U;
    const std::uint64_t m = clk.minute % 60U;
    return foundation::BufferWriter{out}
        .write_u64(h)
        .write(m < 10U ? ":0" : ":")
        .write_u64(m)
        .view();
}

inline SV FormatClockDateHm(const LiveWallClockSnapshot& clk, std::span<char, 40U> out) noexcept
{
    const std::uint64_t h = clk.hour % 24U;
    const std::uint64_t m = clk.minute % 60U;
    return foundation::BufferWriter{out}
        .write_u64(clk.year)
        .write(clk.month < 10U ? "-0" : "-")
        .write_u64(clk.month)
        .write(clk.day < 10U ? "-0" : "-")
        .write_u64(clk.day)
        .write(", ")
        .write_u64(h)
        .write(m < 10U ? ":0" : ":")
        .write_u64(m)
        .view();
}

inline SV FormatTime12h(std::uint32_t mins, std::span<char, 16U> out) noexcept
{
    const std::uint32_t h = (mins / 60U) % 24U;
    const std::uint32_t m = mins % 60U;
    return foundation::BufferWriter{out}
        .write_u64((h % 12U) ? (h % 12U) : 12U)
        .write(m < 10U ? ":0" : ":")
        .write_u64(m)
        .write(h >= 12U ? " pm" : " am")
        .view();
}

inline SV FormatMailDate(const DesktopShell& sh, std::uint64_t tsMs, std::uint64_t dayMs,
                         std::span<char, 40U> out) noexcept
{
    if (sh.LiveContext())
    {
        if (!tsMs)
            return "Unknown";
        const auto date = api::system::CivilDateTime::civil_from_days(tsMs / dayMs);
        const auto mins = tsMs / 60000ULL;
        return foundation::BufferWriter{out}
            .write_u64(date.day)
            .write(".")
            .write_u64(date.month)
            .write(".")
            .write_u64(date.year)
            .write(" ")
            .write_u64(mins / 60 % 24)
            .write(mins % 60 < 10 ? ":0" : ":")
            .write_u64(mins % 60)
            .write(" UTC")
            .view();
    }
    std::array<char, 16U> tb{};
    const auto mins = static_cast<std::uint32_t>((tsMs / 60000ULL) % 1440ULL);
    return foundation::BufferWriter{out}
        .write(tsMs >= dayMs ? "Fri, 25 Dec 2026, " : "Thu, 24 Dec 2026, ")
        .write(FormatTime12h(mins, tb))
        .view();
}

inline void StepMeshNodeCursor(DesktopShell& sh, ShellKey k) noexcept
{
    if (auto* ctx = sh.LiveContext();
        ctx != nullptr && ctx->mesh != nullptr && (k == ShellKey::Up || k == ShellKey::Down))
    {
        ctx->mesh->ScrollNodeCursor(k == ShellKey::Up ? -1 : 1);
    }
}

} // namespace gbx::apps::desktop_shell::views::live_comms
