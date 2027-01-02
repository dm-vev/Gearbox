// Gearbox6 OS — bounded SD port for Pocket PIM host tests.
#pragma once
#include "gbx/Applications/PocketPim/PimStorageSync.hpp"
#include <cassert>

namespace gbx::test::pim
{
using namespace apps::pocket_pim;
using Sync = PimStorageSync;
using Model = PimNotebookModel;
using Text = std::string_view;
using foundation::Status;
using foundation::StatusCode;

struct Port final : IPimStoragePort
{
    struct File
    {
        bool exists{};
        unsigned writes{};
        foundation::StaticString<Sync::kFileBufferBytes> data{};
    };
    File cards{}, calendar{}, notes{}, tasks{};
    bool failRead{}, failWrite{};

    File& At(Text path) noexcept
    {
        if (path == "/sd/pim/contacts.vcf")
        {
            return cards;
        }
        if (path == "/sd/pim/calendar.ics")
        {
            return calendar;
        }
        if (path == "/sd/pim/notes.md")
        {
            return notes;
        }
        assert(path == "/sd/pim/tasks.txt");
        return tasks;
    }

    [[nodiscard]] foundation::Expected<std::size_t> ReadFile(Text path,
                                                             std::span<char> out) noexcept override
    {
        if (failRead)
        {
            return Status{StatusCode::InputOutputError};
        }
        const auto& file = At(path);
        if (!file.exists)
        {
            return Status{StatusCode::NotFound};
        }
        return file.data.view().copy(out.data(), out.size());
    }

    [[nodiscard]] Status WriteFile(Text path, Text value) noexcept override
    {
        if (failWrite)
        {
            return StatusCode::NoSpaceLeft;
        }
        auto& file = At(path);
        assert(file.data.assign(value));
        file.exists = true;
        ++file.writes;
        return Status::ok();
    }

    void Load(Model& model) noexcept
    {
        std::array<char, Sync::kFileBufferBytes> buffer{};
        assert(Sync::LoadAll(model, *this, buffer).is_ok());
    }
};
} // namespace gbx::test::pim
