#pragma once

#include <string_view>

namespace gbx::foundation
{

// Freestanding, locale-independent ASCII text helpers.
class AsciiText
{
public:
    [[nodiscard]] static char ToLower(char ch) noexcept;
    [[nodiscard]] static char ToUpper(char ch) noexcept;
    [[nodiscard]] static bool EqualsIgnoreCase(std::string_view lhs, std::string_view rhs) noexcept;
    [[nodiscard]] static bool ContainsIgnoreCase(std::string_view haystack,
                                                 std::string_view needle) noexcept;
    [[nodiscard]] static std::string_view TrimWhitespace(std::string_view text) noexcept;
};

} // namespace gbx::foundation
