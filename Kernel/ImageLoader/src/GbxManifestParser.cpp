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
#include "gbx/Kernel/ImageLoader/PackageVerifier.hpp"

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

// Recognize fields only in their owning object. Unknown metadata is skipped at bounded depth.
class ManifestReader
{
public:
    explicit ManifestReader(std::string_view input) noexcept
        : m_input(input)
    {
    }

    bool Read(ParsedAppManifest& out) noexcept
    {
        if (!Take('{'))
            return false;
        do
        {
            std::string_view key;
            if (!String(key) || !Take(':') || !Field(key, out))
                return false;
        } while (Take(','));
        if (!Take('}') || !Remaining().empty() || (m_seen & 7U) != 7U)
            return false;
        if (out.serviceTokens)
        {
            // Service tokens are opaque to the kernel. PackGbx resolves only VFS read scopes.
            out.capabilities = out.scopeCount ? GBX_CAP_VFS_READ : GBX_CAP_NONE;
        }
        return true;
    }

private:
    std::string_view Remaining() noexcept
    {
        m_input = foundation::AsciiText::TrimWhitespace(m_input);
        return m_input;
    }
    bool Take(char ch) noexcept
    {
        if (!Remaining().starts_with(ch))
            return false;
        m_input.remove_prefix(1);
        return true;
    }
    bool String(std::string_view& value) noexcept
    {
        if (!Take('"'))
            return false;
        const auto end = m_input.find('"');
        if (end == std::string_view::npos)
            return false;
        value = m_input.substr(0, end);
        for (const auto c : value)
            if (static_cast<unsigned char>(c) < 32U || c == '\\')
                return false;
        m_input.remove_prefix(end + 1U);
        return true;
    }
    bool Number(std::uint64_t& value) noexcept
    {
        std::string_view token;
        if (Remaining().starts_with('"'))
            return String(token) && ParseDecimalOrHex(token, value);
        token = m_input.substr(0, m_input.find_first_of(",}] \t\r\n"));
        m_input.remove_prefix(token.size());
        return ParseDecimalOrHex(token, value);
    }
    bool Skip(unsigned depth) noexcept
    {
        if (!depth)
            return false;
        std::string_view token;
        if (Remaining().starts_with('"'))
            return String(token);
        const bool object = Take('{');
        if (object || Take('['))
        {
            const auto end = object ? '}' : ']';
            if (Take(end))
                return true;
            do
            {
                if ((object && (!String(token) || !Take(':'))) || !Skip(depth - 1U))
                    return false;
            } while (Take(','));
            return Take(end);
        }
        token = m_input.substr(0, m_input.find_first_of(",}] \t\r\n"));
        m_input.remove_prefix(token.size());
        std::uint64_t number{};
        return token == "true" || token == "false" || token == "null" ||
               ParseDecimalOrHex(token, number);
    }
    bool Once(unsigned bit) noexcept
    {
        if (m_seen & bit)
            return false;
        m_seen |= bit;
        return true;
    }
    bool Capabilities(ParsedAppManifest& out) noexcept
    {
        if (!Take('['))
            return Number(out.capabilities);
        out.serviceTokens = true;
        if (Take(']'))
            return true;
        do
        {
            std::string_view token;
            if (!String(token) || token.empty() || token.find_first_of(" \t") != token.npos ||
                out.capabilityTokenCount == UINT8_MAX)
                return false;
            ++out.capabilityTokenCount;
        } while (Take(','));
        return Take(']');
    }
    bool Scope(GbxCapabilityRule& rule) noexcept
    {
        std::string_view key, path, access;
        if (!Take('{'))
            return false;
        do
        {
            if (!String(key) || !Take(':'))
                return false;
            if (key == "path" && path.empty())
            {
                if (!String(path) || !path.starts_with('/') || path.size() >= sizeof(rule.pattern))
                    return false;
            }
            else if (key == "access" && access.empty())
            {
                if (!String(access) || (access != "read_only" && access != "read_write"))
                    return false;
            }
            else
                return false;
        } while (Take(','));
        if (!Take('}') || path.empty() || access.empty())
            return false;
        rule.kind = GBX_SCOPE_VFS_PATH_PREFIX;
        rule.access_flags = GBX_CAP_SCOPE_ACCESS_READ;
        rule.pattern_length = static_cast<std::uint16_t>(path.size());
        path.copy(rule.pattern, path.size());
        return true;
    }
    bool Scopes(ParsedAppManifest& out) noexcept
    {
        if (!Take('['))
            return false;
        if (Take(']'))
            return true;
        do
        {
            if (out.scopeCount == out.scopes.size() || !Scope(out.scopes[out.scopeCount]))
                return false;
            ++out.scopeCount;
        } while (Take(','));
        return Take(']');
    }
    bool Field(std::string_view key, ParsedAppManifest& out) noexcept
    {
        std::string_view text;
        if (key == "app_id" || key == "id")
            return Once(1) && String(text) && !text.empty() && out.appId.assign(text);
        const bool quota = key == "psram_quota_bytes";
        if (quota || key == "main_thread_stack_bytes" || key == "stack_bytes")
        {
            std::uint64_t bytes{};
            if (!Once(quota ? 2 : 4) || !Number(bytes) || bytes > UINT32_MAX)
                return false;
            (quota ? out.psramQuotaBytes : out.stackBytes) = static_cast<std::uint32_t>(bytes);
            return true;
        }
        if (key == "capabilities")
            return Once(8) && Capabilities(out);
        if (key == "directory_scopes")
            return Once(16) && Scopes(out);
        if (key == "xip")
        {
            if (!Once(32) || !String(text))
                return false;
            if (text == "flash")
                out.preferredXip = GBX_XIP_FLASH_CACHE;
            return true;
        }
        return Skip(6);
    }
    std::string_view m_input;
    unsigned m_seen{};
};
bool ValidId(std::string_view id) noexcept
{
    if (id.empty() || id.size() > 31 || id == "." || id.find("..") != id.npos)
        return false;
    for (const auto c : id)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '-' || c == '.'))
            return false;
    return true;
}
} // namespace

bool ParsedAppManifest::Allows(const GbxCapabilityProfile& profile) const noexcept
{
    if (profile.rule_count > GBX_MAX_CAPABILITY_RULES || scopeCount > scopes.size())
        return false;
    if (!serviceTokens && !scopeCount)
        return true;
    if (profile.mask && !profile.rule_count)
        return false;
    for (std::size_t i = 0; i < profile.rule_count; ++i)
    {
        const auto& rule = profile.rules[i];
        bool found = false;
        for (std::size_t j = 0; j < scopeCount; ++j)
        {
            const auto& grant = scopes[j];
            if (rule.kind == grant.kind && rule.access_flags == grant.access_flags &&
                rule.pattern_length == grant.pattern_length &&
                rule.pattern_length < sizeof(rule.pattern) &&
                std::string_view{rule.pattern, rule.pattern_length} ==
                    std::string_view{grant.pattern, grant.pattern_length})
                found = true;
        }
        if (!found)
            return false;
    }
    return true;
}

foundation::Expected<ParsedAppManifest>
GbxImageLoader::ParseManifestJson(std::string_view jsonText) noexcept
{
    ParsedAppManifest manifest{};
    if (jsonText.size() > kManifestScratchBytes || !ManifestReader{jsonText}.Read(manifest) ||
        !ValidId(manifest.appId.view()))
        return foundation::Status{foundation::StatusCode::MalformedPayload};
    if (!manifest.stackBytes || manifest.stackBytes > manifest.psramQuotaBytes ||
        manifest.stackBytes > PackageVerifier::kMaxMainStackBytes ||
        manifest.psramQuotaBytes > PackageVerifier::kMaxHeapQuotaBytes)
        return foundation::Status{foundation::StatusCode::QuotaExceeded};
    return manifest;
}

foundation::Status GbxImageLoader::FormatAppPath(std::string_view appId, std::string_view fileName,
                                                 std::span<char> outPath) noexcept
{
    if (!ValidId(appId) || outPath.size() < 24U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    foundation::BufferWriter writer{outPath};
    writer.write("/sd/apps/").write(appId).write("/").write(fileName);
    return writer.truncated() ? foundation::StatusCode::BufferTooSmall : foundation::Status::ok();
}

} // namespace gbx::kernel::loader
