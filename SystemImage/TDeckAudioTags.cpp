/* Gearbox6 OS — TDeckAudioTags.cpp */
#include "TDeckAudioProbe.hpp"
#include "gbx/Foundation/AsciiText.hpp"

namespace gbx::system_image::detail
{
namespace
{
using Bytes = std::span<const std::uint8_t>;
using Text = foundation::StaticString<47U>;
using File = apps::media_player::MediaLibraryFile;
using foundation::read_big_endian_u32;
using foundation::read_little_endian_u32;

std::string_view View(Bytes data) noexcept
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

Text* Field(File& file, std::string_view id) noexcept
{
    using foundation::AsciiText;
    if (id == "TIT2" || id == "TT2" || id == "INAM" || AsciiText::EqualsIgnoreCase(id, "TITLE"))
        return &file.title;
    if (id == "TPE1" || id == "TP1" || id == "IART" || AsciiText::EqualsIgnoreCase(id, "ARTIST"))
        return &file.artist;
    if (id == "TALB" || id == "TAL" || id == "IPRD" || id == "IALB" ||
        AsciiText::EqualsIgnoreCase(id, "ALBUM"))
        return &file.album;
    return nullptr;
}

void Decode(Text& target, Bytes data, unsigned encoding) noexcept
{
    if (encoding > 3U)
        return;
    bool little = false;
    if (encoding == 1U)
    {
        if (data.size() < 2U)
            return;
        const auto bom = foundation::read_big_endian_u16(data.data());
        if (bom != 0xfffeU && bom != 0xfeffU)
            return;
        little = bom == 0xfffeU;
        data = data.subspan(2U);
    }
    Text text{};
    while (!data.empty())
    {
        char32_t cp = data[0];
        if (encoding == 3U)
        {
            const auto decoded = foundation::utf8::decode_one(View(data));
            if (!decoded.valid)
                break;
            cp = decoded.codepoint;
            data = data.subspan(decoded.byte_length);
        }
        else if (encoding == 0U)
            data = data.subspan(1U);
        else
        {
            if (data.size() < 2U)
                break;
            cp = little ? foundation::read_little_endian_u16(data.data())
                        : foundation::read_big_endian_u16(data.data());
            data = data.subspan(2U);
            if (cp >= 0xd800U && cp <= 0xdbffU && data.size() >= 2U)
            {
                const auto low = little ? foundation::read_little_endian_u16(data.data())
                                        : foundation::read_big_endian_u16(data.data());
                if (low < 0xdc00U || low > 0xdfffU)
                    break;
                cp = 0x10000U + ((cp - 0xd800U) << 10U) + (low - 0xdc00U);
                data = data.subspan(2U);
            }
        }
        if (!cp || !text.append_codepoint(cp < 32U || cp == '|' ? U' ' : cp))
            break;
    }
    const auto value = foundation::AsciiText::TrimWhitespace(text.view());
    if (!value.empty())
        (void)target.assign(value);
}

std::uint32_t Synchsafe(const std::uint8_t* p) noexcept
{
    std::uint32_t n = 0;
    for (unsigned i = 0; i < 4; ++i)
    {
        if (p[i] & 128U)
            return 0;
        n = (n << 7U) | p[i];
    }
    return n;
}
} // namespace

void AudioProbe::ReadId3(File& file) noexcept
{
    if (m_size >= 128U)
    {
        const auto tag = At(m_size - 128U, 128U);
        if (tag.size() >= 128U && View(tag.first(3)) == "TAG")
        {
            Decode(file.title, tag.subspan(3, 30), 0);
            Decode(file.artist, tag.subspan(33, 30), 0);
            Decode(file.album, tag.subspan(63, 30), 0);
        }
    }
    const auto head = At(0, 10);
    if (head.empty() || View(head.first(3)) != "ID3" || head[3] < 2 || head[3] > 4 ||
        (head[5] & 0x80U))
        return;
    const auto version = head[3];
    const std::uint64_t limit = 10ULL + Synchsafe(head.data() + 6);
    if (limit > m_size)
        return;
    std::uint64_t pos = 10;
    if (head[5] & 0x40U)
    {
        const auto ext = At(pos, 4);
        if (ext.empty() || version == 2)
            return;
        pos += version == 4 ? Synchsafe(ext.data()) : 4ULL + read_big_endian_u32(ext.data());
    }
    const std::size_t header = version == 2 ? 6U : 10U;
    for (unsigned i = 0; i < 256 && pos + header <= limit; ++i)
    {
        const auto frame = At(pos, header);
        if (frame.empty() || !frame[0])
            break;
        const auto size = version == 4   ? Synchsafe(frame.data() + 4)
                          : version == 3 ? read_big_endian_u32(frame.data() + 4)
                                         : read_big_endian_u32(frame.data() + 2) & 0xffffffU;
        pos += header;
        if (!size || size > limit - pos)
            break;
        auto* field = Field(file, View(frame.first(version == 2 ? 3 : 4)));
        if (field && (version == 2 || frame[9] == 0))
        {
            const auto n = std::min<std::size_t>(size, 192U);
            const auto data = At(pos, n);
            if (!data.empty())
                Decode(*field, data.subspan(1, n - 1), data[0]);
        }
        pos += size;
    }
}

void AudioProbe::ReadInfo(File& file) noexcept
{
    std::uint64_t pos = 12U;
    for (unsigned chunk = 0; chunk < 128 && pos + 8 <= m_size; ++chunk)
    {
        const auto h = At(pos, 8);
        if (h.empty())
            return;
        const auto size = read_little_endian_u32(h.data() + 4);
        const auto endPos = pos + 8 + size;
        if (endPos > m_size)
            return;
        if (size >= 4 && View(h.first(4)) == "LIST")
        {
            const auto type = At(pos + 8, 4);
            if (!type.empty() && View(type.first(4)) == "INFO")
            {
                auto sub = pos + 12;
                for (unsigned item = 0; item < 128 && sub + 8 <= endPos; ++item)
                {
                    const auto tag = At(sub, 8);
                    if (tag.empty())
                        return;
                    const auto len = read_little_endian_u32(tag.data() + 4);
                    sub += 8;
                    if (len > endPos - sub)
                        return;
                    if (auto* field = Field(file, View(tag.first(4))); field && len)
                    {
                        const auto n = std::min<std::size_t>(len, 192U);
                        const auto data = At(sub, n);
                        if (!data.empty())
                            Decode(*field, data.first(n), 3);
                    }
                    sub += static_cast<std::uint64_t>(len) + (len & 1U);
                }
            }
        }
        pos = endPos + (size & 1U);
    }
}

void AudioProbe::ReadComments(File& file, std::uint64_t pos, std::uint64_t limit) noexcept
{
    if (limit - pos < 8)
        return;
    const auto vendor = At(pos, 4);
    if (vendor.empty())
        return;
    pos += 4ULL + read_little_endian_u32(vendor.data());
    if (pos + 4 > limit)
        return;
    const auto count = At(pos, 4);
    if (count.empty())
        return;
    const auto entries = std::min<std::uint32_t>(read_little_endian_u32(count.data()), 256U);
    pos += 4;
    for (std::uint32_t i = 0; i < entries && pos + 4 <= limit; ++i)
    {
        const auto length = At(pos, 4);
        if (length.empty())
            return;
        const auto len = read_little_endian_u32(length.data());
        pos += 4;
        if (len > limit - pos)
            return;
        if (!len)
            continue;
        const auto n = std::min<std::size_t>(len, 192U);
        const auto data = At(pos, n);
        if (data.empty())
            return;
        const auto str = View(data.first(n));
        const auto sep = str.find('=');
        if (sep != str.npos)
        {
            if (auto* field = Field(file, str.substr(0, sep)))
                Decode(*field, data.subspan(sep + 1, n - sep - 1), 3);
        }
        pos += len;
    }
}

void AudioProbe::ReadTags(ActiveAudioCodec codec, File& file) noexcept
{
    file.rateHz = rate;
    file.channels = static_cast<std::uint8_t>(channels);
    file.durationMs = DurationMs();
    if (codec == ActiveAudioCodec::Mp3)
        return ReadId3(file);
    if (codec == ActiveAudioCodec::Wav)
        return ReadInfo(file);
    std::uint64_t cursor = 4;
    for (unsigned i = 0; i < 128 && cursor + 4 <= m_size; ++i)
    {
        const auto block = At(cursor, 4);
        if (block.empty())
            return;
        const auto type = block[0];
        const auto size = read_big_endian_u32(block.data()) & 0xffffffU;
        cursor += 4;
        if (size > m_size - cursor)
            return;
        if ((type & 127U) == 4U)
            return ReadComments(file, cursor, cursor + size);
        if (type & 128U)
            return;
        cursor += size;
    }
}
} // namespace gbx::system_image::detail
