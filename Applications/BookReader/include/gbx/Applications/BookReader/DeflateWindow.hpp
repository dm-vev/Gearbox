// Gearbox6 OS | BookReader | Bounded DEFLATE input and history adapters.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace gbx::apps::book_reader
{
struct DeflateInput
{
    std::span<const std::uint8_t> bytes{};
    void* context{};
    bool (*next)(void*, std::uint8_t&) noexcept {};

    [[nodiscard]] bool Read(std::size_t pos, std::uint8_t& value) const noexcept
    {
        return next ? next(context, value) : (pos < bytes.size() && (value = bytes[pos], true));
    }
};

struct DeflateWindow
{
    std::span<std::uint8_t> bytes;
    std::size_t limit;
    void* context{};
    bool (*emit)(void*, std::uint8_t) noexcept {};

    [[nodiscard]] bool Put(std::size_t pos, std::uint8_t value) const noexcept
    {
        if (pos >= limit || bytes.empty())
            return false;
        bytes[pos % bytes.size()] = value;
        return !emit || emit(context, value);
    }

    [[nodiscard]] std::uint8_t Previous(std::size_t pos) const noexcept
    {
        return bytes[pos % bytes.size()];
    }
};
} // namespace gbx::apps::book_reader
