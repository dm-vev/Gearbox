/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Image Loader (World0)
 * Module: GbxKernelImageLoader
 * File:   GbxManifestParser.cpp
 *
 * Zero-heap JSON manifest parser supporting both compact integer schemas and
 * standard app manifests (main_thread_stack_bytes + string-array capabilities).
 */
#include "gbx/Kernel/ImageLoader/GbxImageLoader.hpp"

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::kernel::loader
{

namespace
{

[[nodiscard]] bool ParseDecimalOrHex(std::string_view token, std::uint64_t& outValue) noexcept
{
    if (token.empty())
    {
        return false;
    }
    const bool isHex = token.size() > 2U && token[0] == '0' && (token[1] == 'x' || token[1] == 'X');
    std::uint64_t acc = 0ULL;
    for (std::size_t i = isHex ? 2U : 0U; i < token.size(); ++i)
    {
        const char ch = token[i];
        std::uint64_t digit = 0ULL;
        if (ch >= '0' && ch <= '9')
        {
            digit = static_cast<std::uint64_t>(ch - '0');
        }
        else if (isHex && ch >= 'a' && ch <= 'f')
        {
            digit = static_cast<std::uint64_t>(10 + ch - 'a');
        }
        else if (isHex && ch >= 'A' && ch <= 'F')
        {
            digit = static_cast<std::uint64_t>(10 + ch - 'A');
        }
        else
        {
            return false;
        }
        if (acc > (UINT64_MAX - digit) / (isHex ? 16U : 10U))
            return false;
        acc = isHex ? ((acc << 4U) | digit) : (acc * 10ULL + digit);
    }
    outValue = acc;
    return true;
}

[[nodiscard]] bool ExtractJsonString(std::string_view json, std::string_view key,
                                     std::string_view& outValue) noexcept
{
    const std::size_t keyPos = json.find(key);
    const std::size_t colon = (keyPos != std::string_view::npos)
                                  ? json.find(':', keyPos + key.size())
                                  : std::string_view::npos;
    const std::size_t q0 =
        (colon != std::string_view::npos) ? json.find('"', colon + 1U) : std::string_view::npos;
    const std::size_t q1 =
        (q0 != std::string_view::npos) ? json.find('"', q0 + 1U) : std::string_view::npos;
    if (q1 == std::string_view::npos)
    {
        return false;
    }
    outValue = json.substr(q0 + 1U, q1 - (q0 + 1U));
    return true;
}

// Counts opaque string tokens in a JSON `"capabilities": [ ... ]` array without
// leaking higher-layer OS/application capability names into Layer 1 Kernel.
[[nodiscard]] bool ParseCapabilitiesArray(std::string_view json,
                                          std::uint8_t& outTokenCount) noexcept
{
    const std::size_t keyPos = json.find("\"capabilities\"");
    const std::size_t colon =
        (keyPos != std::string_view::npos) ? json.find(':', keyPos + 14U) : std::string_view::npos;
    if (colon == std::string_view::npos)
    {
        return false;
    }
    std::size_t pos = colon + 1U;
    while (pos < json.size() &&
           (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\n' || json[pos] == '\r'))
    {
        ++pos;
    }
    if (pos >= json.size() || json[pos] != '[')
    {
        return false;
    }
    const std::size_t closePos = json.find(']', pos + 1U);
    if (closePos == std::string_view::npos)
    {
        return false;
    }
    std::uint8_t count = 0U;
    std::size_t cursor = pos + 1U;
    while (cursor < closePos)
    {
        const std::size_t q0 = json.find('"', cursor);
        if (q0 == std::string_view::npos || q0 >= closePos)
        {
            break;
        }
        const std::size_t q1 = json.find('"', q0 + 1U);
        if (q1 == std::string_view::npos || q1 > closePos)
        {
            break;
        }
        if (q1 > q0 + 1U && count < 255U)
        {
            ++count;
        }
        cursor = q1 + 1U;
    }
    outTokenCount = count;
    return true;
}

} // namespace

bool GbxImageLoader::ExtractJsonU64(std::string_view json, std::string_view key,
                                    std::uint64_t& outValue) noexcept
{
    const std::size_t keyPos = json.find(key);
    const std::size_t colon = (keyPos != std::string_view::npos)
                                  ? json.find(':', keyPos + key.size())
                                  : std::string_view::npos;
    if (colon == std::string_view::npos)
    {
        return false;
    }
    std::size_t start = colon + 1U;
    while (start < json.size() && (json[start] == ' ' || json[start] == '\t' || json[start] == '"'))
    {
        ++start;
    }
    std::size_t end = start;
    while (end < json.size() && json[end] != ',' && json[end] != '}' && json[end] != '\n' &&
           json[end] != '\r' && json[end] != ' ' && json[end] != '"')
    {
        ++end;
    }
    return ParseDecimalOrHex(json.substr(start, end - start), outValue);
}

foundation::Expected<ParsedAppManifest>
GbxImageLoader::ParseManifestJson(std::string_view jsonText) noexcept
{
    jsonText = foundation::AsciiText::TrimWhitespace(jsonText);
    constexpr auto malformed = foundation::Status{foundation::StatusCode::MalformedPayload};
    if (!jsonText.starts_with('{') || !jsonText.ends_with('}') ||
        jsonText.find('\0') != std::string_view::npos)
        return malformed;
    ParsedAppManifest manifest{};
    std::string_view idVal{};
    if (!ExtractJsonString(jsonText, "\"id\"", idVal) &&
        !ExtractJsonString(jsonText, "\"app_id\"", idVal))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::string_view trimmed = foundation::AsciiText::TrimWhitespace(idVal);
    if (trimmed.empty() || !manifest.appId.assign(trimmed))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    std::uint64_t value = 0ULL;
    if (jsonText.find("\"psram_quota_bytes\"") != std::string_view::npos)
    {
        if (!ExtractJsonU64(jsonText, "\"psram_quota_bytes\"", value) || value > UINT32_MAX)
            return malformed;
        manifest.psramQuotaBytes = static_cast<std::uint32_t>(value);
    }
    if (ExtractJsonU64(jsonText, "\"main_thread_stack_bytes\"", value) ||
        ExtractJsonU64(jsonText, "\"stack_bytes\"", value))
    {
        if (value > UINT32_MAX)
            return malformed;
        manifest.stackBytes = static_cast<std::uint32_t>(value);
    }
    std::uint8_t capTokens = 0U;
    if (ParseCapabilitiesArray(jsonText, capTokens))
    {
        manifest.capabilityTokenCount = capTokens;
        // Service names belong to World1. The binary profile carries the resolved rules.
        manifest.capabilities =
            GBX_CAP_VFS_READ | GBX_CAP_IPC_ENDPOINT_CONNECT | GBX_CAP_MEMORY_MAP_EXECUTABLE;
        if (jsonText.find("\"read_write\"") != std::string_view::npos)
            manifest.capabilities |= GBX_CAP_VFS_WRITE;
    }
    else if (ExtractJsonU64(jsonText, "\"capabilities\"", value))
    {
        manifest.capabilities = static_cast<GbxCapabilityMask>(value);
    }
    else if (jsonText.find("\"capabilities\"") != std::string_view::npos)
        return malformed;
    std::string_view xipVal{};
    if (ExtractJsonString(jsonText, "\"xip\"", xipVal) && xipVal == "flash")
    {
        manifest.preferredXip = GBX_XIP_FLASH_CACHE;
    }
    if (manifest.psramQuotaBytes == 0U || manifest.stackBytes == 0U)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::QuotaExceeded});
    }
    return manifest;
}

foundation::Status GbxImageLoader::FormatAppPath(std::string_view appId, std::string_view fileName,
                                                 std::span<char> outPath) noexcept
{
    if (appId.empty() || outPath.size() < 24U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    foundation::BufferWriter writer{outPath};
    writer.write("/sd/apps/").write(appId).write("/").write(fileName);
    return writer.truncated() ? foundation::StatusCode::BufferTooSmall : foundation::Status::ok();
}

} // namespace gbx::kernel::loader
