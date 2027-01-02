// Gearbox6 OS — common bounded PIM text primitives.
#pragma once
#include "gbx/Applications/PocketPim/PimNotebookModel.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::pocket_pim::codec
{
using Text = std::string_view;
using Writer = foundation::BufferWriter;
using Size = foundation::Expected<std::size_t>;
using Model = PimNotebookModel;
using foundation::Status;
using foundation::StatusCode;

[[nodiscard]] inline Size Finish(const Writer& w) noexcept
{
    if (w.truncated())
    {
        return Status{StatusCode::BufferTooSmall};
    }
    return w.size();
}

inline Text Line(Text& text) noexcept
{
    const auto end = text.find('\n');
    auto line = text.substr(0, end);
    text.remove_prefix(end == Text::npos ? text.size() : end + 1);
    if (line.ends_with('\r'))
    {
        line.remove_suffix(1);
    }
    return line;
}

template <class T> bool Number(Text text, T& value, std::uint32_t maximum = UINT32_MAX) noexcept
{
    if (text.empty())
    {
        return false;
    }
    std::uint32_t n = 0;
    for (char ch : text)
    {
        if (ch < '0' || ch > '9')
        {
            return false;
        }
        const auto digit = static_cast<std::uint32_t>(ch - '0');
        if (digit > maximum || n > (maximum - digit) / 10)
        {
            return false;
        }
        n = n * 10 + digit;
    }
    value = static_cast<T>(n);
    return true;
}

template <class T> bool Decode(Text value, T& out) noexcept
{
    out.clear();
    while (!value.empty())
    {
        char ch = value.front();
        value.remove_prefix(1);
        if (ch == '\\')
        {
            if (value.empty())
            {
                return false;
            }
            ch = value.front();
            value.remove_prefix(1);
            switch (ch)
            {
            case 'n':
            case 'N':
                ch = '\n';
                break;
            case 'r':
                ch = '\r';
                break;
            case 't':
                ch = '\t';
                break;
            case '\\':
            case ';':
            case ',':
                break;
            default:
                return false;
            }
        }
        if (!out.append_char(ch))
        {
            return false;
        }
    }
    return true;
}

// Fold vCard lines by octet count, without splitting a UTF-8 codepoint.
inline void Escape(Writer& w, Text value, std::size_t column = 0) noexcept
{
    for (char ch : value)
    {
        if (column >= 72 && !foundation::utf8::is_continuation_byte(static_cast<std::uint8_t>(ch)))
        {
            w.write("\r\n ");
            column = 1;
        }
        const auto start = w.size();
        switch (ch)
        {
        case '\n':
            w.write("\\n");
            break;
        case '\r':
            w.write("\\r");
            break;
        case '\t':
            w.write("\\t");
            break;
        case '\\':
        case ';':
        case ',':
            w.write_char('\\').write_char(ch);
            break;
        default:
            w.write_char(ch);
        }
        if (column)
        {
            column += w.size() - start;
        }
    }
}
} // namespace gbx::apps::pocket_pim::codec
