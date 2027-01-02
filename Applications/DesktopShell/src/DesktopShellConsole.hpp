// Layer: Applications. Bounded per-view shell output and history.
#pragma once
#include "gbx/Applications/Shell/ShellLiveBindings.hpp"
namespace gbx::apps::desktop_shell::views
{
struct ShellViewState
{
    shell::ShellCommandRunner runner{};
    std::array<foundation::StaticString<50U>, 32U> log{};
    std::size_t logCount{0U};
    std::array<char, 65U> input{};
    std::size_t inputLen{0U};
    std::uint8_t tab{0U}, popupCursor{0U}, scrollOffset{0U};
    bool popupOpen{}, large{};
    shell::ShellLiveSession* live{};
    ~ShellViewState() noexcept
    {
        if (live)
            live->Cancel();
    }
    shell::ShellCommandRunner& Runner() noexcept { return live ? live->Runner() : runner; }
    std::size_t Rows() const noexcept { return large ? 6U : 11U; }
    std::size_t Columns() const noexcept { return large ? 24U : 48U; }
    std::size_t VisualLines() const noexcept
    {
        std::size_t lines = 0;
        for (std::size_t i = 0; i < logCount; ++i)
            lines += std::max<std::size_t>(1, (log[i].size() + Columns() - 1) / Columns());
        return lines;
    }
    std::size_t MaxScroll() const noexcept
    {
        const auto total = VisualLines();
        return total > Rows() ? total - Rows() : 0;
    }
    std::size_t Fill(std::span<std::string_view> lines) const noexcept
    {
        const auto total = VisualLines();
        const auto end = total - std::min<std::size_t>(scrollOffset, MaxScroll());
        const auto start = end > Rows() ? end - Rows() : 0;
        std::size_t pos = 0, count = 0;
        for (std::size_t i = 0; i < logCount && pos < end; ++i)
        {
            const auto text = log[i].view();
            for (std::size_t off = 0; off < std::max<std::size_t>(1, text.size()) && pos < end;
                 off += Columns())
                if (pos++ >= start)
                    lines[count++] = text.substr(off, Columns());
        }
        return count;
    }

    void Show(foundation::Expected<std::size_t> n, std::span<const char> out) noexcept
    {
        scrollOffset = 0;
        if (n)
            return PushMultiline({out.data(), std::min(*n, out.size())});
        using C = foundation::StatusCode;
        switch (n.error().code())
        {
        case C::WouldBlock:
            return PushLine("[INF] Pending");
        case C::Busy:
            return PushLine("[ERR] Busy");
        case C::NotFound:
            return PushLine("[ERR] Not found");
        case C::InvalidArgument:
            return PushLine("[ERR] Invalid argument");
        case C::DeviceOffline:
            return PushLine("[ERR] Offline");
        case C::HostUnreachable:
            return PushLine("[ERR] No route or DNS");
        case C::NotSupported:
            return PushLine("[ERR] Unsupported");
        case C::TimedOut:
            return PushLine("[ERR] Timed out");
        case C::ProtocolError:
            return PushLine("[ERR] Invalid reply");
        case C::BufferTooSmall:
            return PushLine("[ERR] Too large");
        case C::ConnectionReset:
            return PushLine("[ERR] Connection reset");
        default:
            return PushLine("[ERR] Operation failed");
        }
    }

    void PushLine(std::string_view text) noexcept
    {
        text = text.substr(0, 50U);
        if (logCount < log.size())
        {
            return static_cast<void>(log[logCount++].assign(text));
        }
        std::copy(log.begin() + 1, log.end(), log.begin()), (void)log.back().assign(text);
    }

    void PushMultiline(std::string_view text) noexcept
    {
        for (std::size_t s = 0U; s < text.size();)
        {
            const std::size_t nl = text.find('\n', s);
            const std::string_view seg =
                text.substr(s, ((nl == std::string_view::npos) ? text.size() : nl) - s);
            for (std::size_t off = 0U; off < seg.size(); off += 48U)
            {
                PushLine(seg.substr(off, 48U));
            }
            s = (nl == std::string_view::npos) ? text.size() : (nl + 1U);
        }
    }

    void SetInput(std::string_view text) noexcept
    {
        inputLen = std::min(text.size(), input.size() - 1U);
        std::copy_n(text.data(), inputLen, input.data()), input[inputLen] = '\0';
    }
};

} // namespace gbx::apps::desktop_shell::views
