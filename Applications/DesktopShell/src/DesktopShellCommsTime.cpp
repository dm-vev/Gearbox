// Gearbox6 OS - display timestamps for mail and messages.
#include "DesktopShellCommsLive.hpp"
namespace gbx::apps::desktop_shell::views::live_comms
{
SV FormatClockHm(const LiveWallClockSnapshot& clk, std::span<char, 12U> out) noexcept
{
    const std::uint64_t h = clk.hour % 24U;
    const std::uint64_t m = clk.minute % 60U;
    return foundation::BufferWriter{out}
        .write_u64(h)
        .write(m < 10U ? ":0" : ":")
        .write_u64(m)
        .view();
}

SV FormatClockDateHm(const LiveWallClockSnapshot& clk, std::span<char, 40U> out) noexcept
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

SV FormatTime12h(std::uint32_t mins, std::span<char, 16U> out) noexcept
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

SV FormatMailDate(const DesktopShell& sh, std::uint64_t tsMs, std::uint64_t dayMs,
                  std::span<char, 40U> out) noexcept
{
    if (sh.LiveContext() && sh.LiveContext()->mail && sh.LiveClock().synced)
    {
        return FormatClockDateHm(sh.LiveClock(), out);
    }
    std::array<char, 16U> tb{};
    const auto mins = static_cast<std::uint32_t>((tsMs / 60000ULL) % 1440ULL);
    return foundation::BufferWriter{out}
        .write(tsMs >= dayMs ? "Fri, 25 Dec 2026, " : "Thu, 24 Dec 2026, ")
        .write(FormatTime12h(mins, tb))
        .view();
}

} // namespace gbx::apps::desktop_shell::views::live_comms
