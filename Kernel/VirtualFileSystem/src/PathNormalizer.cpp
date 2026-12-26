/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (VirtualFileSystem)
 * Module: GbxKernelVfs
 * File:   PathNormalizer.cpp
 *
 * Implements UTF-8 validation, '.'/'..' path collapsing with root-traversal
 * rejection, boundary-safe prefix checks, and mount-prefix stripping.
 */

#include "gbx/Kernel/VirtualFileSystem/PathNormalizer.hpp"

#include <array>

#include "gbx/Foundation/Utf8.hpp"

namespace gbx::kernel::virtual_file_system
{

bool PathNormalizer::IsValidUtf8(std::string_view text) noexcept
{
    std::size_t offset = 0U;
    while (offset < text.size())
    {
        const foundation::utf8::DecodedCodepoint decoded =
            foundation::utf8::decode_one(text.substr(offset));
        if (!decoded.valid || decoded.byte_length == 0U)
        {
            return false;
        }
        offset += decoded.byte_length;
    }
    return true;
}

foundation::Status PathNormalizer::Normalize(std::string_view rawPath,
                                             CanonicalPath& outPath) noexcept
{
    outPath.clear();
    if (rawPath.empty() || rawPath.front() != '/')
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (rawPath.size() >= kMaxPathBytes)
    {
        return foundation::StatusCode::PathTooLong;
    }
    if (rawPath.find('\0') != std::string_view::npos || !IsValidUtf8(rawPath))
    {
        return foundation::StatusCode::InvalidArgument;
    }

    std::array<std::string_view, kMaxComponents> components{};
    std::size_t depth = 0U;
    std::size_t cursor = 0U;
    while (cursor < rawPath.size())
    {
        while (cursor < rawPath.size() && rawPath[cursor] == '/')
        {
            ++cursor;
        }
        if (cursor >= rawPath.size())
        {
            break;
        }
        const std::size_t start = cursor;
        while (cursor < rawPath.size() && rawPath[cursor] != '/')
        {
            ++cursor;
        }
        const std::string_view part = rawPath.substr(start, cursor - start);
        if (part.size() >= kMaxNameBytes)
        {
            return foundation::StatusCode::PathTooLong;
        }
        if (part == ".")
        {
            continue;
        }
        if (part == "..")
        {
            if (depth == 0U)
            {
                return foundation::StatusCode::AccessDenied;
            }
            --depth;
            continue;
        }
        if (depth >= kMaxComponents)
        {
            return foundation::StatusCode::PathTooLong;
        }
        components[depth++] = part;
    }

    if (!outPath.append_char('/'))
    {
        return foundation::StatusCode::PathTooLong;
    }
    for (std::size_t i = 0U; i < depth; ++i)
    {
        if (i > 0U && !outPath.append_char('/'))
        {
            return foundation::StatusCode::PathTooLong;
        }
        if (!outPath.append(components[i]))
        {
            return foundation::StatusCode::PathTooLong;
        }
    }
    return foundation::Status::ok();
}

bool PathNormalizer::IsPathPrefix(std::string_view prefix, std::string_view canonicalPath) noexcept
{
    if (prefix.empty() || canonicalPath.empty())
    {
        return false;
    }
    if (prefix == "/")
    {
        return canonicalPath.front() == '/';
    }
    if (!canonicalPath.starts_with(prefix))
    {
        return false;
    }
    return (canonicalPath.size() == prefix.size()) || (canonicalPath[prefix.size()] == '/');
}

std::string_view PathNormalizer::StripMountPrefix(std::string_view mountPath,
                                                  std::string_view canonicalPath) noexcept
{
    if (mountPath == "/")
    {
        return canonicalPath;
    }
    if (canonicalPath.size() == mountPath.size())
    {
        return "/";
    }
    return canonicalPath.substr(mountPath.size());
}

} // namespace gbx::kernel::virtual_file_system
