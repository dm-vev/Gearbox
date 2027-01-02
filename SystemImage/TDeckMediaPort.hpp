/* Gearbox6 OS — TDeckMediaPort.hpp */
#pragma once
#include "TDeckRadioAudioPump.hpp"
#include "gbx/Applications/MediaPlayer/MediaLiveAudioBinding.hpp"

namespace gbx::system_image::detail
{
namespace fnd = gbx::foundation;
class PumpMediaAudioPort final : public apps::media_player::IMediaAudioPort
{
public:
    PumpMediaAudioPort(TDeckStorageClock& sc, TDeckRadioAudioPump& ra) noexcept
        : m_sc(sc)
        , m_ra(ra)
    {
    }
    fnd::Expected<std::size_t>
    ListAudioDirectory(std::string_view dir,
                       std::span<apps::media_player::MediaLibraryFile> out) noexcept override
    {
        const auto caller = VfsStorageFileAdapter::SystemCaller();
        const bool memos = dir == "/sd/recordings";
        std::size_t count = 0;
        std::uint64_t cookie = 0;
        while (!out.empty() && (memos || count < out.size()))
        {
            GbxDirectoryEntry entry{};
            const auto read = m_sc.Vfs().ReadDir(dir, cookie, entry, caller);
            if (!read)
            {
                if (read.error().code() == fnd::StatusCode::NotFound &&
                    m_sc.Vfs().StatFs("/sd", caller))
                    break;
                return fnd::unexpected(read.error());
            }
            if (!*read)
                break;
            if (entry.next_cookie == cookie)
                return fnd::unexpected(fnd::Status{fnd::StatusCode::InputOutputError});
            cookie = entry.next_cookie;
            const std::string_view name{entry.name, entry.name_length};
            if (entry.type == GBX_NODE_DIRECTORY || name.find_first_of("/\\") != name.npos)
                continue;
            const auto dot = name.rfind('.');
            if (dot == name.npos ||
                (memos && !fnd::AsciiText::EqualsIgnoreCase(name.substr(dot), ".wav")))
                continue;
            apps::media_player::MediaLibraryFile file{};
            if (!file.path.assign(dir) || !file.path.append_char('/') || !file.path.append(name))
                continue;
            if (!m_ra.ProbeFile(file))
                continue;
            if (memos || file.title.empty())
                (void)file.title.assign(memos || !dot ? name : name.substr(0, dot));
            // FAT can reuse an earlier directory slot. Keep the highest memo numbers
            // visible, even if the directory exceeds the bounded catalog.
            const auto number = memos ? file.MemoNumber() : 0U;
            if (count == out.size())
            {
                if (number < out.front().MemoNumber())
                    continue;
                std::move(out.begin() + 1, out.end(), out.begin());
                --count;
            }
            auto index = count++;
            while (memos && index && number < out[index - 1].MemoNumber())
            {
                out[index] = out[index - 1];
                --index;
            }
            out[index] = file;
        }
        return count;
    }
    apps::media_player::AudioProgress Progress() const noexcept override { return m_ra.Progress(); }
    fnd::Status ResumePlayback() noexcept override { return m_ra.ResumePlayback(); }
    fnd::Status DeleteRecording(std::string_view path) noexcept override
    {
        constexpr std::string_view root = "/sd/recordings/";
        if (!path.starts_with(root) || path.size() <= root.size() + 4 ||
            path.find_first_of("/\\", root.size()) != path.npos ||
            !fnd::AsciiText::EqualsIgnoreCase(path.substr(path.size() - 4), ".wav"))
            return fnd::StatusCode::AccessDenied;
        return m_sc.Vfs().Unlink(path, VfsStorageFileAdapter::SystemCaller());
    }
    std::uint64_t QuerySdFreeBytes() const noexcept override
    {
        const auto st = m_sc.Vfs().StatFs("/sd", VfsStorageFileAdapter::SystemCaller());
        return st.has_value() ? st->freeBytes : 0ULL;
    }
    fnd::Status StartPlayback(std::string_view path, std::uint32_t posMs) noexcept override
    {
        return m_ra.StartPlayback(path, posMs);
    }
    fnd::Status PausePlayback() noexcept override { return m_ra.PausePlayback(); }
    fnd::Status StopPlayback() noexcept override { return m_ra.StopPlayback(); }
    fnd::Status SetOutputVolume(std::uint8_t percent, bool muted) noexcept override
    {
        return m_ra.SetMediaVolume(percent, muted);
    }
    fnd::Status SetEqBandGainDb(std::size_t band, std::int8_t gainDb) noexcept override
    {
        return m_ra.SetEqBandGainDb(band, gainDb);
    }
    fnd::Status StartRecording(std::string_view outputPath) noexcept override
    {
        return m_ra.StartRecording(outputPath);
    }
    fnd::Status StopRecording() noexcept override { return m_ra.StopRecording(); }

private:
    TDeckStorageClock& m_sc;
    TDeckRadioAudioPump& m_ra;
};

} // namespace gbx::system_image::detail
