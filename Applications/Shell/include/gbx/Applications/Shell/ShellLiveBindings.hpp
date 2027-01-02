/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: Shell
 * File:   ShellLiveBindings.hpp
 *
 * Live VFS and network command bindings for `ShellCommandRunner`, routing
 * `/sd`, `/flash`, `/dev`, `/sys`, and `/srv` operations (`ls`, `cd`, `cat`,
 * `mkdir`, `rm`, `cp`, `mv`, `touch`) to an injected portable VFS port and
 * `ping`, `wifi`, `dns`, and `http` utilities to an injected `IShellNetPort`.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Zero static mutable `.bss`/`.data`; caller supplies command scratch spans.
 *   - Falls back cleanly to built-in `ShellCommandRunner` commands when no
 *     live port handles a command.
 *
 * Concurrency:
 *   - Single-threaded shell session ownership.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/Shell/ShellCommandRunner.hpp"
#include "gbx/Applications/Shell/ShellPorts.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/PathView.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::shell
{

class ShellLiveSession
{
public:
    ShellLiveSession(ShellCommandRunner& runner, IShellVfsPort* vfs = nullptr,
                     IShellNetPort* net = nullptr) noexcept
        : m_runner(runner)
        , m_vfs(vfs)
        , m_net(net)
    {
        m_runner.SetActiveProfile("unavailable");
        m_runner.SetActiveRadio("unavailable");
    }

    [[nodiscard]] foundation::Status SaveLog(std::string_view text) noexcept
    {
        if (!m_vfs)
            return foundation::StatusCode::NotSupported;
        if (!m_vfs->IsDirectory("/sd/logs"))
        {
            auto st = m_vfs->MakeDir("/sd/logs");
            if (!st.is_ok())
                return st;
        }
        return m_vfs->WriteFile("/sd/logs/shell.log", text);
    }
    void SetVfsPort(IShellVfsPort* vfs) noexcept { m_vfs = vfs; }
    void SetNetPort(IShellNetPort* net) noexcept
    {
        Cancel();
        m_net = net;
    }
    ShellCommandRunner& Runner() noexcept { return m_runner; }
    bool Pending() const noexcept { return m_net && m_net->Pending(); }
    void Cancel() noexcept
    {
        if (m_net)
            m_net->Cancel();
    }
    [[nodiscard]] foundation::Expected<std::size_t> Poll(std::span<char> out) noexcept
    {
        if (!m_net)
            return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
        return m_net->Poll(out);
    }

    /// @brief Executes a shell line against live VFS/Net ports first, then core built-ins.
    [[nodiscard]] foundation::Expected<std::size_t> ExecuteLive(std::string_view line,
                                                                std::span<char> outBuffer) noexcept
    {
        const std::string_view trimmed = foundation::AsciiText::TrimWhitespace(line);
        if (trimmed.empty())
        {
            return CopyOut(outBuffer, "");
        }
        std::array<foundation::StaticString<ShellCommandRunner::kMaxArgBytes>,
                   ShellCommandRunner::kMaxArgs>
            args{};
        const auto argc = ShellCommandRunner::Tokenize(trimmed, args);
        if (!argc.has_value() || argc.value() == 0U)
        {
            return argc.has_value() ? CopyOut(outBuffer, "") : foundation::unexpected(argc.error());
        }
        const std::span<const foundation::StaticString<ShellCommandRunner::kMaxArgBytes>> argv{
            args.data(), argc.value()};
        const std::string_view cmd = argv[0].view();
        if (trimmed.size() > ShellCommandRunner::kMaxCommandBytes)
            return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
        if (cmd == "help")
        {
            m_runner.PushHistory(trimmed);
            return CopyOut(
                outBuffer,
                "ls cd pwd cat cp mv mkdir rm touch\nps free uptime profile radio clear echo\n"
                "ifconfig status ping dns http <http://host/path>\nwifi "
                "status|scan|profiles|on|off\n");
        }
        if (IsNetCmd(cmd) || IsVfsCmd(cmd))
            m_runner.PushHistory(trimmed);
        if (IsNetCmd(cmd))
        {
            return DispatchNet(argv, outBuffer);
        }
        if (IsVfsCmd(cmd))
        {
            if (!m_vfs)
                return foundation::unexpected(
                    foundation::Status{foundation::StatusCode::NotSupported});
            return DispatchVfs(argv, outBuffer);
        }
        return m_runner.Execute(trimmed, outBuffer);
    }

    [[nodiscard]] std::string_view WorkingDirectory() const noexcept { return m_cwd.view(); }

private:
    [[nodiscard]] static bool IsNetCmd(std::string_view cmd) noexcept
    {
        return cmd == "ping" || cmd == "wifi" || cmd == "dns" || cmd == "http" ||
               cmd == "ifconfig" || cmd == "status" || cmd == "ps" || cmd == "free";
    }

    [[nodiscard]] static bool IsVfsCmd(std::string_view cmd) noexcept
    {
        return cmd == "ls" || cmd == "cd" || cmd == "pwd" || cmd == "cat" || cmd == "mkdir" ||
               cmd == "rm" || cmd == "cp" || cmd == "mv" || cmd == "touch";
    }

    [[nodiscard]] static foundation::Expected<std::size_t> CopyOut(std::span<char> dst,
                                                                   std::string_view s) noexcept
    {
        if (dst.empty() || s.size() >= dst.size())
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::BufferTooSmall});
        }
        for (std::size_t i = 0U; i < s.size(); ++i)
        {
            dst[i] = s[i];
        }
        dst[s.size()] = '\0';
        return s.size();
    }

    [[nodiscard]] foundation::Status
    ResolvePath(std::string_view input,
                foundation::StaticString<ShellCommandRunner::kMaxPathBytes>& out) const noexcept
    {
        if (input.empty())
        {
            return out.assign(m_cwd.view())
                       ? foundation::Status::ok()
                       : foundation::Status{foundation::StatusCode::PathTooLong};
        }
        if (input[0] == '/')
        {
            return foundation::normalize_lexical_path(input, out);
        }
        foundation::StaticString<ShellCommandRunner::kMaxPathBytes * 2U> joined{};
        if (!joined.assign(m_cwd.view()) || (!joined.ends_with("/") && !joined.append_char('/')) ||
            !joined.append(input))
        {
            return foundation::Status{foundation::StatusCode::PathTooLong};
        }
        return foundation::normalize_lexical_path(joined.view(), out);
    }

    [[nodiscard]] foundation::Expected<std::size_t>
    DispatchNet(std::span<const foundation::StaticString<ShellCommandRunner::kMaxArgBytes>> argv,
                std::span<char> outBuf) noexcept
    {
        if (m_net == nullptr)
        {
            return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
        }
        const std::string_view cmd = argv[0].view();
        if (cmd == "wifi")
        {
            if (argv.size() > 3U)
                return foundation::unexpected(
                    foundation::Status{foundation::StatusCode::InvalidArgument});
            const std::string_view sub = (argv.size() > 1U) ? argv[1].view() : "status";
            const std::string_view arg = (argv.size() > 2U) ? argv[2].view() : "";
            return m_net->WifiCommand(sub, arg, outBuf);
        }
        if (cmd == "ifconfig" || cmd == "status" || cmd == "ps" || cmd == "free")
        {
            if (argv.size() != 1U)
                return foundation::unexpected(
                    foundation::Status{foundation::StatusCode::InvalidArgument});
            return m_net->Query(cmd, outBuf);
        }
        if (argv.size() != 2U || argv[1].view().empty())
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::InvalidArgument});
        }
        if (cmd == "ping")
        {
            return m_net->Ping(argv[1].view(), outBuf);
        }
        if (cmd == "dns")
        {
            return m_net->ResolveDns(argv[1].view(), outBuf);
        }
        return m_net->HttpGet(argv[1].view(), outBuf);
    }

    [[nodiscard]] foundation::Expected<std::size_t>
    DispatchTwoPathVfs(std::string_view cmd, std::string_view srcAbs, std::string_view rawDst,
                       std::span<char> outBuf) noexcept
    {
        foundation::StaticString<ShellCommandRunner::kMaxPathBytes> p2{};
        if (const auto st = ResolvePath(rawDst, p2); !st.is_ok())
        {
            return foundation::unexpected(st);
        }
        if (cmd == "mv")
        {
            const auto st = m_vfs->Move(srcAbs, p2.view());
            return st.is_ok() ? CopyOut(outBuf, "") : foundation::unexpected(st);
        }
        std::array<char, 513U> scratch{};
        const auto readLen = m_vfs->ReadFile(srcAbs, scratch);
        if (!readLen.has_value())
        {
            return foundation::unexpected(readLen.error());
        }
        if (*readLen >= scratch.size())
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::BufferTooSmall});
        const std::size_t count = *readLen;
        const auto st = m_vfs->WriteFile(p2.view(), {scratch.data(), count});
        return st.is_ok() ? CopyOut(outBuf, "") : foundation::unexpected(st);
    }

    [[nodiscard]] foundation::Expected<std::size_t>
    DispatchVfs(std::span<const foundation::StaticString<ShellCommandRunner::kMaxArgBytes>> argv,
                std::span<char> outBuf) noexcept
    {
        const std::string_view cmd = argv[0].view();
        if (cmd == "pwd")
        {
            foundation::StaticString<ShellCommandRunner::kMaxPathBytes + 2U> line{};
            (void)line.assign(m_cwd.view());
            (void)line.append_char('\n');
            return CopyOut(outBuf, line.view());
        }
        foundation::StaticString<ShellCommandRunner::kMaxPathBytes> p1{};
        const std::string_view raw1 =
            (argv.size() > 1U) ? argv[1].view()
                               : ((cmd == "cd") ? std::string_view{"/sd"} : m_cwd.view());
        if (const auto st = ResolvePath(raw1, p1); !st.is_ok())
        {
            return foundation::unexpected(st);
        }
        if (cmd == "ls")
        {
            return m_vfs->ListDirFormatted(p1.view(), outBuf);
        }
        if (cmd == "cd")
        {
            if (!m_vfs->IsDirectory(p1.view()))
            {
                return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
            }
            m_cwd = p1;
            return CopyOut(outBuf, "");
        }
        if (argv.size() < 2U)
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::InvalidArgument});
        }
        if (cmd == "cat")
        {
            return m_vfs->ReadFile(p1.view(), outBuf);
        }
        if (cmd == "mkdir")
        {
            const auto st = m_vfs->MakeDir(p1.view());
            return st.is_ok() ? CopyOut(outBuf, "") : foundation::unexpected(st);
        }
        if (cmd == "rm")
        {
            const auto st = m_vfs->Remove(p1.view());
            return st.is_ok() ? CopyOut(outBuf, "") : foundation::unexpected(st);
        }
        if (cmd == "touch")
        {
            const auto st = m_vfs->Touch(p1.view());
            return st.is_ok() ? CopyOut(outBuf, "") : foundation::unexpected(st);
        }
        if ((cmd == "mv" || cmd == "cp") && argv.size() >= 3U)
        {
            return DispatchTwoPathVfs(cmd, p1.view(), argv[2].view(), outBuf);
        }
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }

    ShellCommandRunner& m_runner;
    IShellVfsPort* m_vfs{nullptr};
    IShellNetPort* m_net{nullptr};
    foundation::StaticString<ShellCommandRunner::kMaxPathBytes> m_cwd{"/sd"};
};

} // namespace gbx::apps::shell
