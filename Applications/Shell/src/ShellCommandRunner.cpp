#include "gbx/Applications/Shell/ShellCommandRunner.hpp"

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/PathView.hpp"

namespace gbx::apps::shell
{
namespace
{
using namespace gbx::foundation;

struct KvEntry
{
    std::string_view key;
    std::string_view value;
};

constexpr std::array<KvEntry, 7U> kDirListings = {{
    {"/", "sd/ flash/ dev/ sys/ srv/\n"},
    {"/sd", "apps/ README.md\n"},
    {"/sd/apps", "launcher.gbx\n"},
    {"/flash", "kernel.bin\n"},
    {"/sys", "version\n"},
    {"/dev", "lora0 gps0\n"},
    {"/srv", "meshd syncd\n"},
}};

constexpr std::array<KvEntry, 2U> kVirtualFiles = {{
    {"/sd/README.md", "Gearbox6 OS microSD workspace\n"},
    {"/sys/version", "Gearbox6 OS 0.1.0-alpha\n"},
}};

[[nodiscard]] std::string_view Lookup(std::span<const KvEntry> table, std::string_view key) noexcept
{
    for (const auto& entry : table)
        if (entry.key == key)
            return entry.value;
    return {};
}

[[nodiscard]] Expected<std::size_t> CopyText(std::span<char> dst, std::string_view text) noexcept
{
    if (dst.empty() || text.size() >= dst.size())
        return unexpected(Status{StatusCode::BufferTooSmall});
    for (std::size_t i = 0U; i < text.size(); ++i)
        dst[i] = text[i];
    dst[text.size()] = '\0';
    return text.size();
}

[[nodiscard]] Status ResolveAbsPath(std::string_view cwd, std::string_view input,
                                    StaticString<ShellCommandRunner::kMaxPathBytes>& out) noexcept
{
    if (input.empty())
        return out.assign(cwd) ? Status::ok() : Status{StatusCode::PathTooLong};
    if (input[0] == '/')
        return normalize_lexical_path(input, out);
    StaticString<ShellCommandRunner::kMaxPathBytes * 2U> joined{};
    if (!joined.assign(cwd) || (!joined.ends_with("/") && !joined.append_char('/')) ||
        !joined.append(input))
        return Status{StatusCode::PathTooLong};
    return normalize_lexical_path(joined.view(), out);
}

[[nodiscard]] bool IsShellSpace(char ch) noexcept
{
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

} // namespace

ShellCommandRunner::ShellCommandRunner() noexcept
{
    (void)m_cwd.assign("/sd");
    (void)m_activeProfile.assign("Normal");
    (void)m_activeRadio.assign("MeshCore");
}

Expected<std::size_t>
ShellCommandRunner::Tokenize(std::string_view line,
                             std::span<StaticString<kMaxArgBytes>> outArgs) noexcept
{
    std::size_t count = 0U;
    std::size_t pos = 0U;
    while (pos < line.size())
    {
        while (pos < line.size() && IsShellSpace(line[pos]))
            ++pos;
        if (pos >= line.size())
            break;
        if (count >= outArgs.size())
            return unexpected(Status{StatusCode::OutOfRange});
        StaticString<kMaxArgBytes>& arg = outArgs[count];
        arg.clear();
        char quote = '\0';
        while (pos < line.size())
        {
            const char ch = line[pos];
            if (quote == '\0' && IsShellSpace(ch))
                break;
            if (quote == '\0' && (ch == '"' || ch == '\''))
            {
                quote = ch;
                ++pos;
                continue;
            }
            if (quote != '\0' && ch == quote)
            {
                quote = '\0';
                ++pos;
                continue;
            }
            if (quote == '"' && ch == '\\' && (pos + 1U) < line.size())
                ++pos;
            if (!arg.append_char(line[pos++]))
                return unexpected(Status{StatusCode::BufferTooSmall});
        }
        if (quote != '\0')
            return unexpected(Status{StatusCode::MalformedPayload});
        ++count;
    }
    return count;
}

Expected<std::size_t> ShellCommandRunner::Execute(std::string_view commandLine,
                                                  std::span<char> outBuffer) noexcept
{
    const std::string_view trimmed = AsciiText::TrimWhitespace(commandLine);
    if (trimmed.empty())
        return CopyText(outBuffer, "");
    if (trimmed.size() > kMaxCommandBytes)
        return unexpected(Status{StatusCode::OutOfRange});
    PushHistory(trimmed);
    std::array<StaticString<kMaxArgBytes>, kMaxArgs> args{};
    const auto n = Tokenize(trimmed, args);
    if (!n.has_value())
        return unexpected(n.error());
    return Dispatch(std::span<const StaticString<kMaxArgBytes>>{args.data(), n.value()}, outBuffer);
}

Expected<std::size_t> ShellCommandRunner::Dispatch(std::span<const StaticString<kMaxArgBytes>> args,
                                                   std::span<char> outBuffer) noexcept
{
    const std::string_view cmd = args[0].view();
    if (cmd == "help")
        return CopyText(outBuffer, "help ls cd pwd cat ps free uptime profile radio clear echo\n");
    if (cmd == "pwd")
    {
        StaticString<kMaxPathBytes + 2U> line{};
        (void)line.assign(m_cwd.view());
        (void)line.append_char('\n');
        return CopyText(outBuffer, line.view());
    }
    if (cmd == "cd" || cmd == "ls" || cmd == "cat")
    {
        if (cmd == "cat" && args.size() < 2U)
            return unexpected(Status{StatusCode::InvalidArgument});
        const std::string_view def = (cmd == "cd") ? std::string_view{"/sd"} : m_cwd.view();
        return HandlePathCmd(cmd, (args.size() > 1U) ? args[1].view() : def, outBuffer);
    }
    if (cmd == "clear")
    {
        m_clearRequested = true;
        return CopyText(outBuffer, "");
    }
    if (cmd == "echo")
    {
        StaticString<256U> out{};
        for (std::size_t i = 1U; i < args.size(); ++i)
        {
            if ((i > 1U && !out.append_char(' ')) || !out.append(args[i].view()))
                return unexpected(Status{StatusCode::BufferTooSmall});
        }
        if (!out.append_char('\n'))
            return unexpected(Status{StatusCode::BufferTooSmall});
        return CopyText(outBuffer, out.view());
    }
    return HandleSystemCmd(cmd, outBuffer);
}

Expected<std::size_t> ShellCommandRunner::HandlePathCmd(std::string_view cmd, std::string_view arg,
                                                        std::span<char> outBuffer) noexcept
{
    StaticString<kMaxPathBytes> target{};
    if (const Status st = ResolveAbsPath(m_cwd.view(), arg, target); !st.is_ok())
        return unexpected(st);
    if (cmd == "cd")
    {
        if (Lookup(kDirListings, target.view()).empty())
            return unexpected(Status{StatusCode::NotFound});
        m_cwd = target;
        return CopyText(outBuffer, "");
    }
    const std::string_view hit =
        (cmd == "ls") ? Lookup(kDirListings, target.view()) : Lookup(kVirtualFiles, target.view());
    if (hit.empty())
        return unexpected(Status{StatusCode::NotFound});
    return CopyText(outBuffer, hit);
}

Expected<std::size_t> ShellCommandRunner::HandleSystemCmd(std::string_view cmd,
                                                          std::span<char> outBuffer) const noexcept
{
    StaticString<192U> line{};
    if (cmd == "ps")
        return CopyText(outBuffer, "1 init\n2 meshd\n3 syncd\n4 shell\n");
    if (cmd == "free" || cmd == "uptime" || cmd == "profile" || cmd == "radio")
    {
        if (cmd == "free")
        {
            (void)line.assign("sram_free=");
            (void)line.append_unsigned(m_sramFreeBytes);
            (void)line.append(" psram_free=");
            (void)line.append_unsigned(m_psramFreeBytes);
        }
        else if (cmd == "uptime")
        {
            (void)line.assign("up ");
            (void)line.append_unsigned(m_uptimeMs / 1000ULL);
            (void)line.append_char('s');
        }
        else
        {
            (void)line.assign((cmd == "profile") ? m_activeProfile.view() : m_activeRadio.view());
        }
        (void)line.append_char('\n');
        return CopyText(outBuffer, line.view());
    }
    return unexpected(Status{StatusCode::NotFound});
}

void ShellCommandRunner::PushHistory(std::string_view line) noexcept
{
    if (m_historyCount == 0U || HistoryAt(m_historyCount - 1U) != line)
    {
        if (m_historyCount < kMaxHistory)
        {
            (void)m_history[(m_historyStart + m_historyCount) % kMaxHistory].assign(line);
            ++m_historyCount;
        }
        else
        {
            (void)m_history[m_historyStart].assign(line);
            m_historyStart = (m_historyStart + 1U) % kMaxHistory;
        }
    }
    m_historyCursor = m_historyCount;
}

Expected<std::size_t> ShellCommandRunner::SaveCheckpoint(std::span<std::uint8_t> dst) const noexcept
{
    std::array<std::uint8_t, kMaxPayloadBytes> payload{};
    BinaryWriter w{payload};
    bool ok = w.WriteLengthPrefixedString(m_cwd.view()).is_ok() &&
              w.WriteLengthPrefixedString(m_activeProfile.view()).is_ok() &&
              w.WriteLengthPrefixedString(m_activeRadio.view()).is_ok() &&
              w.WriteU64(m_uptimeMs).is_ok() &&
              w.WriteU16(static_cast<std::uint16_t>(m_historyCount)).is_ok();
    for (std::size_t i = 0U; i < m_historyCount && ok; ++i)
        ok = w.WriteLengthPrefixedString(HistoryAt(i)).is_ok();
    if (!ok)
        return unexpected(w.GetStatus());
    return CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchemaVersion, w.WrittenSpan(),
                                    dst);
}

Status ShellCommandRunner::RestoreCheckpoint(std::span<const std::uint8_t> env) noexcept
{
    const auto p = CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchemaVersion, env);
    if (!p.has_value())
        return p.error();
    BinaryReader r{p.value()};
    const auto cwd = r.ReadLengthPrefixedString();
    const auto prof = r.ReadLengthPrefixedString();
    const auto radio = r.ReadLengthPrefixedString();
    const auto up = r.ReadU64();
    const auto cnt = r.ReadU16();
    if (!cwd || !prof || !radio || !up || !cnt)
        return Status{StatusCode::CheckpointCorrupt};
    if (cnt.value() > kMaxHistory || Lookup(kDirListings, cwd.value()).empty() ||
        cwd.value().size() > kMaxPathBytes || prof.value().size() > 24U ||
        radio.value().size() > 24U)
        return Status{StatusCode::MalformedPayload};
    std::array<StaticString<kMaxCommandBytes>, kMaxHistory> nextHist{};
    for (std::uint16_t i = 0U; i < cnt.value(); ++i)
    {
        const auto item = r.ReadLengthPrefixedString();
        if (!item.has_value())
            return Status{StatusCode::CheckpointCorrupt};
        if (item.value().size() > kMaxCommandBytes || !nextHist[i].assign(item.value()))
            return Status{StatusCode::MalformedPayload};
    }
    if (!r.IsAtEnd())
        return Status{StatusCode::CheckpointCorrupt};
    if (prof.value().size() > 24U || radio.value().size() > 24U)
        return Status{StatusCode::MalformedPayload};
    (void)m_cwd.assign(cwd.value());
    (void)m_activeProfile.assign(prof.value());
    (void)m_activeRadio.assign(radio.value());
    m_uptimeMs = up.value();
    m_history = nextHist;
    m_historyStart = 0U;
    m_historyCount = cnt.value();
    m_historyCursor = m_historyCount;
    return Status::ok();
}

} // namespace gbx::apps::shell
