// Gearbox6 OS — File Manager checks on the production FAT32 bridge.
#pragma once

void CheckSdFiles(sys::TDeckStorageClock& clock, gbx::apps::file_manager::FileBrowserLiveVfs& files,
                  tw::MockSdDevice& sd) noexcept
{
    using gbx::apps::file_manager::ClipboardOp;
    auto& fs = clock.Vfs();
    const auto caller = sys::VfsStorageFileAdapter::SystemCaller();
    const auto initial = fs.OpenDescriptorCount();
    constexpr std::string_view src = "/sd/from/test.bin", dst = "/sd/into/test.bin";
    Check(fs.Mkdir("/sd/from", caller) && fs.Mkdir("/sd/into", caller), "Create copy directories");
    std::array<std::uint8_t, 8193> data{};
    for (std::size_t i = 0; i < data.size(); ++i)
        data[i] = static_cast<std::uint8_t>((i * 37U) + i / 512U);
    std::array<std::uint8_t, 512> scratch{};
    auto matches = [&](std::string_view path, std::span<const std::uint8_t> expected)
    {
        std::array<std::uint8_t, 8194> read{};
        const auto n = sys::detail::ReadByteFile(clock, path, read);
        return n && *n == expected.size() &&
               std::equal(expected.begin(), expected.end(), read.begin());
    };
    for (const auto size : {0U, 511U, 512U, 513U, 8193U})
    {
        const auto payload = std::span{data}.first(size);
        Check(fs.WriteFileAtomic(src, payload, caller) && files.NavigateTo("/sd/from") &&
                  files.StageSelected(ClipboardOp::Copy) && files.NavigateTo("/sd/into") &&
                  files.PasteIntoCurrent(scratch),
              "Copy through Files");
        Check(matches(dst, payload) && matches(src, payload), "Copy must preserve every byte");
    }
    Check(files.NavigateTo("/sd/from") && !files.PasteIntoCurrent(scratch) && matches(src, data),
          "Reject same-file paste without overwriting the source");
    Check(!files.NavigateTo("/sd/no-such-dir") && files.CurrentPath() == "/sd/from" &&
              files.EntryCount() == 1,
          "Failed enumeration must preserve the previous directory");
    constexpr std::array<std::uint8_t, 3> old{9, 8, 7};
    Check(fs.WriteFileAtomic(dst, old, caller) && files.NavigateTo("/sd/into"), "Seed destination");
    Check(!files.PasteIntoCurrent({}) && matches(dst, old), "Reject empty scratch");
    for (auto* fault : {&sd.failReadData, &sd.failWriteData})
    {
        *fault = std::span{data}.subspan(512, 512);
        Check(!files.PasteIntoCurrent(scratch) && fault->empty(), "Propagate second-sector fault");
        *fault = {};
        Check(matches(dst, old) && matches(src, data), "Failed copy preserves both files");
        Check(files.Refresh() && files.EntryCount() == 1 && fs.OpenDescriptorCount() == initial,
              "Failed copy releases descriptors and removes staging file");
    }
    Check(files.PasteIntoCurrent(scratch) && matches(dst, data), "Retry the staged copy");
    Check(fs.OpenDescriptorCount() == initial, "Successful copy releases descriptors");
}
