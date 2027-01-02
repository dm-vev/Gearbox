/*
 * Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
 * Layer: Layer 4 — World1 Applications | Module: Emulators
 * File: EmulatorLiveRuntime.cpp
 */
#include "gbx/Applications/Emulators/EmulatorLiveRuntime.hpp"
#include "gbx/Foundation/AsciiText.hpp"

namespace gbx::apps::emulators
{
using System = EmulatorSystemKind;
using foundation::Status;
using foundation::StatusCode;

bool EmulatorLiveLibrary::Matches(System system, std::string_view filename) noexcept
{
    const auto dot = filename.rfind('.');
    if (dot == 0 || dot == std::string_view::npos)
    {
        return false;
    }
    const auto ext = filename.substr(dot);
    const auto is = [ext](std::string_view suffix)
    { return foundation::AsciiText::EqualsIgnoreCase(ext, suffix); };
    switch (system)
    {
    case System::Root:
        return false;
    case System::Chip8:
        return is(".ch8") || is(".chip8");
    case System::Nes:
        return is(".nes");
    case System::GameBoy:
        return is(".gb") || is(".gbc");
    case System::GameBoyColor:
        return is(".gbc");
    case System::InteractiveFiction:
        return is(".z3") || is(".z5");
    }
    return false;
}

Status EmulatorLiveLibrary::ScanSystemRoms(System system) noexcept
{
    m_romCount = m_cursor = 0;
    std::uint64_t cookie = 0;
    return AppendDirectory(system, cookie);
}

Status EmulatorLiveLibrary::AppendDirectory(System system, std::uint64_t& cookie) noexcept
{
    auto dst = std::span{m_roms}.subspan(m_romCount);
    std::fill(dst.begin(), dst.end(), RomCatalogEntry{});
    const auto dir = RomDirFor(system);
    const auto count = m_storage.ListPage(dir, dst, cookie);
    if (!count)
    {
        return count.error();
    }
    if (*count > dst.size())
    {
        return StatusCode::OutOfRange;
    }
    for (auto& entry : dst.first(*count))
    {
        const auto name = entry.filename.view();
        auto detected = system;
        if (system == System::Root)
        {
            for (auto kind : {System::GameBoyColor, System::GameBoy, System::Nes, System::Chip8,
                              System::InteractiveFiction})
            {
                if (Matches(kind, name))
                {
                    detected = kind;
                    break;
                }
            }
        }
        if (!Matches(detected, name) || name.find('/') != name.npos)
        {
            continue;
        }
        if (!entry.path.assign(dir) || !entry.path.append_char('/') || !entry.path.append(name))
        {
            return StatusCode::PathTooLong;
        }
        entry.system = detected;
        m_roms[m_romCount++] = entry;
    }
    return Status::ok();
}

// A page can span several directories. Resume at the VFS cookie of the
// first unconsumed file when a single system fills the bounded catalog.
Status EmulatorLiveLibrary::ScanAll(bool next) noexcept
{
    if (!next || !HasNextPage())
    {
        m_directory = 0U;
        m_cookie = 0U;
    }
    m_cursor = m_romCount = 0;
    Status result = Status::ok();
    while (HasNextPage() && m_romCount < kMaxRoms)
    {
        const auto previous = m_cookie;
        const auto st = AppendDirectory(static_cast<System>(m_directory), m_cookie);
        if (!st && st.code() != StatusCode::NotFound)
        {
            result = st;
        }
        if (!st || m_cookie == 0 || m_cookie == previous)
        {
            ++m_directory;
            m_cookie = 0U;
        }
    }
    return result;
}

foundation::Expected<std::size_t>
EmulatorLiveLibrary::LoadRomIntoArena(std::size_t index, std::span<std::uint8_t> dst) noexcept
{
    const auto* rom = RomAt(index);
    if (!rom || rom->sizeBytes > dst.size())
    {
        return foundation::unexpected(Status{StatusCode::OutOfRange});
    }
    const auto n = m_storage.ReadBinary(rom->path.view(), dst);
    if (n && (!*n || *n > dst.size() || (rom->sizeBytes && *n != rom->sizeBytes)))
    {
        return foundation::unexpected(Status{StatusCode::InputOutputError});
    }
    return n;
}

Status EmulatorLiveLibrary::WriteState(std::span<const std::uint8_t> data) noexcept
{
    foundation::StaticString<64U> path{};
    if (!FormatSavePath(m_session.crc, ".state", path))
    {
        return StatusCode::PathTooLong;
    }
    return m_storage.WriteBinary(path.view(), data);
}

foundation::Expected<std::size_t>
EmulatorLiveLibrary::ReadState(std::span<std::uint8_t> dst) noexcept
{
    foundation::StaticString<64U> path{};
    if (!FormatSavePath(m_session.crc, ".state", path))
    {
        return foundation::unexpected(Status{StatusCode::PathTooLong});
    }
    return m_storage.ReadBinary(path.view(), dst);
}
} // namespace gbx::apps::emulators
