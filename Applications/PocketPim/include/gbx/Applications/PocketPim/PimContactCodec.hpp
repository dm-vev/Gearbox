// Gearbox6 OS — vCard 3.0 address book.
#pragma once
#include "gbx/Applications/PocketPim/PimCodecText.hpp"

namespace gbx::apps::pocket_pim::codec
{
struct ContactCodec
{
    [[nodiscard]] static Size SerializeVCard(const Model& pim, std::span<char> out) noexcept
    {
        Writer w{out};
        auto field = [&](Text label, Text value)
        {
            w.write(label);
            Escape(w, value, label.size());
            w.write("\r\n");
        };
        for (std::size_t i = 0; i < pim.GetContactCount(); ++i)
        {
            const auto c = pim.GetContactAt(i);
            w.write("BEGIN:VCARD\r\nVERSION:3.0\r\nN:");
            Escape(w, c->name.view(), 2);
            w.write(";;;;\r\n");
            field("FN:", c->name.view());
            field("NICKNAME:", c->handle.view());
            field("TEL:", c->phone.view());
            field("EMAIL:", c->email.view());
            field("NOTE:", c->notes.view());
            field("X-GBX-MESH:", c->mesh.view());
            field("X-GBX-GROUP:", c->group.view());
            w.write("END:VCARD\r\n");
        }
        return Finish(w);
    }

    static bool Property(Text line, Contact& c) noexcept
    {
        const auto colon = line.find(':');
        if (colon == Text::npos)
        {
            return false;
        }
        const auto key = line.substr(0, colon);
        const auto value = line.substr(colon + 1);
        if (key == "FN")
        {
            return Decode(value, c.name);
        }
        if (key == "TEL")
        {
            return Decode(value, c.phone);
        }
        if (key == "EMAIL")
        {
            return Decode(value, c.email);
        }
        if (key == "NOTE")
        {
            return Decode(value, c.notes);
        }
        if (key == "NICKNAME")
        {
            return Decode(value, c.handle);
        }
        if (key == "X-GBX-MESH")
        {
            return Decode(value, c.mesh);
        }
        if (key == "X-GBX-GROUP")
        {
            return Decode(value, c.group);
        }
        return key == "N" || key == "VERSION";
    }

    [[nodiscard]] static Status ParseVCard(Text text, Model& pim) noexcept
    {
        while (!text.empty())
        {
            const auto first = Line(text);
            if (first.empty())
            {
                continue;
            }
            if (first != "BEGIN:VCARD")
            {
                return StatusCode::InvalidArgument;
            }
            Contact c{};
            bool closed = false;
            while (!text.empty())
            {
                auto line = Line(text);
                if (line == "END:VCARD")
                {
                    closed = true;
                    break;
                }
                foundation::StaticString<223> unfolded{};
                if (!unfolded.assign(line))
                {
                    return StatusCode::BufferTooSmall;
                }
                while (text.starts_with(' ') || text.starts_with('\t'))
                {
                    if (!unfolded.append(Line(text).substr(1)))
                    {
                        return StatusCode::BufferTooSmall;
                    }
                }
                if (!Property(unfolded.view(), c))
                {
                    return StatusCode::InvalidArgument;
                }
            }
            if (!closed)
            {
                return StatusCode::InvalidArgument;
            }
            const auto id =
                pim.AddContact(c.name.view(), c.handle.view(), c.phone.view(), c.email.view(),
                               c.notes.view(), c.mesh.view(), c.group.view());
            if (!id)
            {
                return id.error();
            }
        }
        return Status::ok();
    }
};
} // namespace gbx::apps::pocket_pim::codec
