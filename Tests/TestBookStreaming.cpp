// Gearbox6 OS | Host ASan/UBSan | Range reads, pagination, EPUB and shell restart.
#include "../Applications/DesktopShell/src/DesktopShellBooksState.hpp"
#include "gbx/Foundation/Utf8.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>

namespace
{
using namespace gbx::apps::book_reader;
using namespace gbx::apps::desktop_shell;
using namespace gbx::foundation;

struct Books final : IBookStoragePort
{
    std::array<std::uint8_t, 160000> data{};
    std::array<std::uint8_t, 640> saved{};
    StaticString<96> path{};
    std::size_t size{}, savedSize{}, last{}, high{};
    bool epub{}, empty{}, fail{};
    Expected<std::size_t> ListBooks(std::string_view dir,
                                    std::span<BookCatalogEntry> out) noexcept override
    {
        assert(dir == "/sd/books");
        if (empty)
            return 0U;
        (void)out[0].path.assign(epub ? "/sd/books/story.epub" : "/sd/books/story.txt");
        (void)out[0].filename.assign(epub ? "story.epub" : "story.txt");
        out[0].sizeBytes = static_cast<std::uint32_t>(size);
        return 1U;
    }
    Expected<std::size_t> ReadAt(std::string_view file, std::uint64_t offset,
                                 std::span<std::uint8_t> out) noexcept override
    {
        assert(file.starts_with("/sd/books/story.") && out.size() <= 4096);
        if (fail)
            return unexpected(Status{StatusCode::MediaRemoved});
        last = offset;
        high = std::max(high, last);
        if (last >= size)
            return 0U;
        auto n = std::min({out.size(), size - last, std::size_t{307}});
        std::copy_n(data.data() + last, n, out.data());
        return n;
    }
    Expected<std::size_t> ReadFile(std::string_view file,
                                   std::span<std::uint8_t> out) noexcept override
    {
        if (file != path.view())
            return unexpected(Status{StatusCode::NotFound});
        assert(savedSize <= out.size());
        std::copy_n(saved.data(), savedSize, out.data());
        return savedSize;
    }
    Status WriteFile(std::string_view file, std::span<const std::uint8_t> input) noexcept override
    {
        assert(file.starts_with("/sd/books/.bookmarks/") && file.ends_with(".bmk"));
        assert(input.size() <= saved.size() && path.assign(file));
        savedSize = input.size();
        std::copy_n(input.data(), savedSize, saved.data());
        return Status::ok();
    }
    void Append(std::string_view text)
    {
        assert(size + text.size() <= data.size());
        std::memcpy(data.data() + size, text.data(), text.size());
        size += text.size();
    }
    void Le(std::uint32_t x, unsigned n = 2)
    {
        while (n--)
        {
            data[size++] = static_cast<std::uint8_t>(x);
            x >>= 8;
        }
    }
};

struct Member
{
    std::string_view path, body;
    std::uint32_t crc{}, unpacked{}, offset{};
};

void WriteEntry(Books& b, Member& e, bool directory)
{
    const bool compressed = e.unpacked != 0;
    if (!compressed)
        e.crc =
            Crc32::Compute({reinterpret_cast<const std::uint8_t*>(e.body.data()), e.body.size()});
    if (directory)
    {
        b.Le(0x02014b50, 4);
        b.Le(20);
    }
    else
    {
        e.offset = static_cast<std::uint32_t>(b.size);
        b.Le(0x04034b50, 4);
    }
    b.Le(20);
    b.Le(0);
    b.Le(compressed ? 8 : 0);
    b.Le(0, 4);
    b.Le(e.crc, 4);
    b.Le(static_cast<std::uint32_t>(e.body.size()), 4);
    b.Le(compressed ? e.unpacked : static_cast<std::uint32_t>(e.body.size()), 4);
    b.Le(static_cast<std::uint32_t>(e.path.size()));
    b.Le(0);
    if (directory)
    {
        b.Le(0, 4);
        b.Le(0);
        b.Le(0, 4);
        b.Le(e.offset, 4);
    }
    b.Append(e.path);
    if (!directory)
        b.Append(e.body);
}

void Archive(Books& b)
{
    // Raw DEFLATE for a chapter containing more than 32 KiB of repeated paragraphs.
    constexpr std::uint8_t compressed[] = {
        237, 202, 75,  10,  130, 80,  0,   64,  209, 173, 184, 131, 104, 46,  66,  165, 150, 125,
        236, 99,  255, 153, 132, 96,  80,  240, 48,  247, 79,  182, 142, 206, 240, 94,  78,  220,
        142, 147, 252, 217, 125, 250, 232, 209, 214, 161, 111, 186, 120, 52,  156, 56,  36,  85,
        253, 14,  175, 38,  154, 76,  103, 105, 150, 207, 23,  197, 114, 181, 222, 148, 219, 221,
        254, 80,  29,  79,  231, 203, 245, 118, 143, 71,  129, 227, 56,  142, 227, 56,  142, 227,
        56,  142, 227, 56,  142, 227, 56,  142, 227, 56,  142, 227, 56,  142, 227, 56,  142, 227,
        56,  142, 227, 56,  142, 227, 56,  142, 227, 56,  142, 227, 56,  142, 227, 56,  142, 227,
        56,  142, 227, 56,  142, 227, 56,  142, 227, 56,  142, 227, 56,  142, 227, 56,  142, 227,
        56,  142, 227, 56,  142, 227, 56,  142, 227, 56,  142, 227, 56,  142, 227, 56,  142, 227,
        56,  142, 227, 56,  142, 227, 56,  142, 227, 56,  142, 227, 56,  142, 227, 56,  142, 227,
        56,  142, 227, 56,  142, 227, 56,  142, 227, 56,  142, 227, 56,  142, 227, 56,  142, 227,
        254, 197, 101, 101, 26,  229, 197, 112, 127, 253, 5};
    std::array<char, 12000> large{};
    large.fill('x');
    std::array<Member, 5> entries{
        {{"META-INF/container.xml",
          R"(<container><rootfile full-path="OPS/book.opf"/></container>)"},
         {"OPS/book.opf",
          R"(<package><manifest><item id="a" href="a.xhtml"/><item id="b" href="b.xhtml"/></manifest><spine><itemref idref="a"/><itemref idref="b"/></spine></package>)"},
         {"OPS/b.xhtml", "<h1>Last chapter</h1><p>Goodbye &amp; hello</p>"},
         {"OPS/a.xhtml",
          {reinterpret_cast<const char*>(compressed), sizeof(compressed)},
          3851401333U,
          40038U},
         {"OPS/picture", {large.data(), large.size()}}}};
    b.epub = true;
    for (auto& e : entries)
        WriteEntry(b, e, false);
    const auto cd = static_cast<std::uint32_t>(b.size);
    for (auto& e : entries)
        WriteEntry(b, e, true);
    const auto len = static_cast<std::uint32_t>(b.size) - cd;
    b.Le(0x06054b50, 4);
    b.Le(0, 4);
    b.Le(5);
    b.Le(5);
    b.Le(len, 4);
    b.Le(cd, 4);
    b.Le(3);
    b.Append("end");
}

void TestEpub()
{
    Books books{};
    Archive(books);
    BookLibrarySession lib{books};
    BookReaderEngine engine{};
    BookStreamSession stream{};
    std::array<std::uint8_t, 640> scratch{};
    assert(lib.RefreshLibrary().is_ok());
    assert(lib.OpenBookAt(0, engine, stream, scratch).is_ok());
    assert(books.high > 8192 && engine.GetPageCount() > 128 && engine.GetChapterCount() == 2);
    assert(engine.GetChapterAt(0)->title == "First chapter");
    assert(engine.GoToChapter(1).is_ok());
    assert(engine.GetPageText(engine.GetCurrentPageIndex()).find("Goodbye & hello") !=
           std::string_view::npos);
    assert(engine.PrevPage());
    const auto page = engine.GetCurrentPageIndex();
    assert(engine.GetPageText(page).find("END FIRST") != std::string_view::npos);
    assert(engine.AddBookmark(page, "Last part") && lib.SaveBookmarks(engine, scratch).is_ok());
    BookReaderEngine fresh{};
    BookStreamSession reload{};
    assert(lib.OpenBookAt(0, fresh, reload, scratch).is_ok());
    assert(fresh.GetCurrentPageIndex() == page && fresh.GetBookmarkAt(0)->pageIndex == page);
    books.data[books.size - 6] ^= 1;
    assert(!lib.OpenBookAt(0, fresh, reload, scratch).is_ok());
}

void TestText()
{
    Books books{};
    books.Append("# Start\n");
    while (books.size < 4095)
        books.Append("a");
    books.Append("Ж界🙂\n");
    for (unsigned i = 0; i < 3200; ++i)
        books.Append("wrapped text and more\n");
    for (unsigned i = 0; i < 19; ++i)
        books.Append("# Another\nParagraph\n");
    books.Append("Chapter Twenty\nFINAL");
    BookLibrarySession lib{books};
    BookReaderEngine engine{};
    BookStreamSession stream{};
    std::array<std::uint8_t, 640> scratch{};
    assert(lib.RefreshLibrary().is_ok() && lib.OpenBookAt(0, engine, stream, scratch).is_ok());
    assert(engine.GetPageCount() > 512 && engine.GetChapterCount() == 21);
    bool unicode = false;
    do
    {
        auto text = engine.GetPageText(engine.GetCurrentPageIndex());
        assert(!text.empty() && std::count(text.begin(), text.end(), '\n') <= 6);
        while (!text.empty())
        {
            auto cp = utf8::decode_one(text);
            assert(cp.valid);
            unicode |= cp.codepoint == U'🙂';
            text.remove_prefix(cp.byte_length);
        }
    } while (engine.NextPage());
    assert(unicode && engine.GetProgressPercent() == 100);
    assert(engine.GoToPage(0).is_ok() && engine.GoToChapter(20).is_ok());
    auto end = engine.GetCurrentPageIndex();
    assert(engine.GetPageText(end).find("FINAL") != std::string_view::npos);
    for (unsigned i = 0; i < 16; ++i)
        assert(engine.AddBookmark(end - i, "12345678901234567890123"));
    assert(lib.SaveBookmarks(engine, scratch).is_ok() && books.savedSize > 512);
    assert(lib.OpenBookAt(0, engine, stream, scratch).is_ok());
    assert(engine.GetBookmarkCount() == 16 && engine.GetCurrentPageIndex() == end);
    books.saved[20] ^= 1;
    assert(!lib.OpenBookAt(0, engine, stream, scratch).is_ok());
    assert(!engine.GetBookmarkCount() && !engine.GetCurrentPageIndex());
    books.data[9000] ^= 1;
    assert(lib.OpenBookAt(0, engine, stream, scratch).is_ok());
    books.fail = true;
    assert(!engine.GoToPage(end).is_ok() && !engine.GetCurrentPageIndex());
}

void TestShell()
{
    Books books{};
    for (int i = 0; i < 550; ++i)
        books.Append("This is a real row.\n");
    books.Append("# Beyond\nTail");
    BookLibrarySession lib{books};
    DesktopShellLiveContext ctx{};
    DesktopShell shell{};
    shell.BindLiveContext(&ctx);
    auto open = [&]() { shell.OpenApp(ActiveAppId::BookReader, 1); };
    auto key = [&](ShellKey k, char ch = 0) { shell.HandleInput({k, ch, true}, 2); };
    auto state = [&]() { return shell.ActiveStateAs<views::books_detail::BooksViewState>(); };
    open();
    assert(state()->liveMode && !state()->hasBookLoaded);
    shell.ReturnHome();
    books.empty = true;
    ctx.books = &lib;
    open();
    key(ShellKey::Enter);
    assert(!lib.BookCount() && !state()->hasBookLoaded);
    shell.ReturnHome();
    books.empty = false;
    open();
    key(ShellKey::Enter);
    for (int i = 0; i < 82; ++i)
        key(ShellKey::Right);
    assert(state()->engine.GetCurrentPageIndex() == 82 && books.savedSize);
    key(ShellKey::Back);
    open();
    key(ShellKey::Enter);
    assert(state()->engine.GetCurrentPageIndex() == 82);
    key(ShellKey::Char, 'b');
    key(ShellKey::Tab);
    key(ShellKey::Tab);
    key(ShellKey::Enter);
    assert(state()->engine.GetCurrentPageIndex() > 82);
    key(ShellKey::Back);
    open();
    key(ShellKey::Enter);
    assert(state()->engine.GetCurrentPageIndex() > 82 && state()->engine.GetBookmarkCount() == 1);
    key(ShellKey::Tab);
    key(ShellKey::Tab);
    key(ShellKey::Right);
    key(ShellKey::Enter);
    assert(state()->engine.GetCurrentPageIndex() == 82);
    key(ShellKey::Char, 'b');
    key(ShellKey::Back);
    open();
    key(ShellKey::Enter);
    assert(!state()->engine.GetBookmarkCount());
}
} // namespace
int main()
{
    TestText();
    TestEpub();
    TestShell();
}
