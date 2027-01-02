// Layer: Hardware Realizations — bounded NMEA numeric conversion.
#pragma once
#include <cstdint>
#include <string_view>
namespace gbx::hardware::realizations
{
namespace
{

[[nodiscard]] std::string_view NextCsvField(std::string_view& rest) noexcept
{
    const std::size_t comma = rest.find(',');
    if (comma == std::string_view::npos)
    {
        const std::string_view field = rest;
        rest = {};
        return field;
    }
    const std::string_view field = rest.substr(0U, comma);
    rest = rest.substr(comma + 1U);
    return field;
}

[[nodiscard]] bool ParseUnsigned(std::string_view text, std::uint32_t& out) noexcept
{
    std::uint32_t val = 0U;
    for (char ch : text)
    {
        if (ch < '0' || ch > '9')
        {
            return false;
        }
        if (val > (UINT32_MAX - static_cast<std::uint32_t>(ch - '0')) / 10U)
            return false;
        val = (val * 10U) + static_cast<std::uint32_t>(ch - '0');
    }
    out = val;
    return !text.empty();
}

[[nodiscard]] bool ParseScaledDecimal(std::string_view text, std::uint32_t fracScale,
                                      std::int32_t& out) noexcept
{
    const bool neg = !text.empty() && text[0] == '-';
    if (neg)
    {
        text.remove_prefix(1U);
    }
    std::int64_t whole = 0, frac = 0;
    std::uint32_t div = fracScale;
    bool inFrac = false, digit = false;
    for (char ch : text)
    {
        if (ch == '.' && !inFrac)
        {
            inFrac = true;
            continue;
        }
        if (ch < '0' || ch > '9')
        {
            return false;
        }
        digit = true;
        if (!inFrac)
        {
            if (whole > INT32_MAX / 10)
                return false;
            whole = (whole * 10) + (ch - '0');
        }
        else if (div > 1U)
        {
            div /= 10U;
            frac += static_cast<std::int64_t>(ch - '0') * div;
        }
    }
    const std::int64_t val = (whole * static_cast<std::int64_t>(fracScale)) + frac;
    if (!digit || val > INT32_MAX)
        return false;
    out = static_cast<std::int32_t>(neg ? -val : val);
    return !text.empty();
}

[[nodiscard]] bool ParseNmeaCoordE7(std::string_view coord, std::string_view hemi, bool latitude,
                                    std::int32_t& outE7) noexcept
{
    const std::size_t dot = coord.find('.');
    if (coord.empty() || coord.front() < '0' || coord.front() > '9')
        return false;
    if (hemi.size() != 1 || dot != (latitude ? 4U : 5U) ||
        (latitude ? (hemi != "N" && hemi != "S") : (hemi != "E" && hemi != "W")))
    {
        return false;
    }
    std::uint32_t deg = 0U;
    std::int32_t minE7 = 0;
    if (!ParseUnsigned(coord.substr(0U, dot - 2U), deg) ||
        !ParseScaledDecimal(coord.substr(dot - 2U), 10000000U, minE7))
    {
        return false;
    }
    const auto limit = latitude ? 90U : 180U;
    if (minE7 < 0 || minE7 >= 600000000 || deg > limit || (deg == limit && minE7 != 0))
        return false;
    std::int64_t totalE7 =
        (static_cast<std::int64_t>(deg) * 10000000LL) + (static_cast<std::int64_t>(minE7) / 60LL);
    if (hemi[0] == 'S' || hemi[0] == 'W')
    {
        totalE7 = -totalE7;
    }
    else if (hemi[0] != 'N' && hemi[0] != 'E')
    {
        return false;
    }
    outE7 = static_cast<std::int32_t>(totalE7);
    return true;
}

} // namespace

} // namespace gbx::hardware::realizations
